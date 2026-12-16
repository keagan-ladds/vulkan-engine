#include "ve/net/Transport.hpp"

#include "ve/core/Log.hpp"
#include "ve/net/RendezvousWire.hpp"

#include <enet/enet.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <random>
#include <unordered_map>
#include <vector>

namespace ve::net {

namespace wire {
namespace {
int g_users = 0;
std::mutex g_initMutex;
} // namespace

bool acquireEnet()
{
    std::lock_guard lock(g_initMutex);
    if (g_users++ == 0 && enet_initialize() != 0) {
        g_users = 0;
        log::error("Network: ENet failed to initialize");
        return false;
    }
    return true;
}

void releaseEnet()
{
    std::lock_guard lock(g_initMutex);
    if (g_users > 0 && --g_users == 0) enet_deinitialize();
}
} // namespace wire

namespace {

constexpr size_t kChannels = 2;

double nowSeconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

struct Transport::Impl {
    /// A packet held back by the simulation.
    struct Delayed {
        double due;
        ConnectionId connection;
        Channel channel;
        std::vector<uint8_t> bytes;
        bool disconnect = false; ///< not a packet: close the connection (after what was queued before it)
    };
    /// Our own counters (ENet resets its byte counts every second).
    struct Counters {
        uint64_t bytesSent = 0, bytesReceived = 0, packetsSent = 0, packetsReceived = 0;
    };
    ENetHost* host = nullptr;
    bool initialized = false;
    ConnectionId nextId = 1;
    std::unordered_map<ConnectionId, ENetPeer*> peers;
    std::unordered_map<ConnectionId, Counters> counters;
    Simulation sim;
    std::deque<Delayed> delayed; ///< sorted by due
    std::unordered_map<ConnectionId, double> lastReliableDue; ///< reliable packets keep their order
    std::mt19937 rng{12345};
    std::string failure;

    // --- Rendezvous (advertise / connectVia) ---------------------------------
    /// Datagrams the intercept took out of ENet's stream (handled after the service loop).
    struct Inbox {
        ENetAddress from;
        std::vector<uint8_t> bytes;
    };
    /// Sending punches to one address for a while.
    struct Punch {
        ENetAddress to;
        double until = 0.0, next = 0.0;
    };
    /// A client's join through the server.
    struct Join {
        enum class Phase { None, Asking, Direct, Relay, Connected };
        Phase phase = Phase::None;
        ConnectionId id = 0;
        bool relayed = false;
        double started = 0.0, nextAsk = 0.0, directStarted = 0.0;
        ENetAddress host{}, relay{};
    };
    bool hasServer = false;
    ENetAddress server{};
    std::string code;
    bool advertising = false, registered = false;
    double nextRegister = 0.0, registerStarted = 0.0;
    bool warnedUnregistered = false;
    std::vector<Inbox> inbox;
    std::vector<Punch> punches;
    std::vector<ENetAddress> relayEnds; ///< relay ports we were told about (the server's address)
    std::vector<ENetAddress> sentTo;    ///< the simulated NAT's allow list
    Join join;
    std::vector<Event> synthetic; ///< events made here, not by ENet (failed joins)

    static int onDatagram(void* self, ENetHost* host); ///< the intercept: NAT simulation, rendezvous datagrams
    void adopt(ENetHost* h);  ///< makes `h` our host (hooks the intercept)
    void destroyHost();       ///< destroys the host (unhooks it)

    void remember(const ENetAddress& a)
    {
        for (const ENetAddress& x : sentTo)
            if (wire::same(x, a)) return;
        sentTo.push_back(a);
    }
    void sendRaw(const ENetAddress& to, const std::vector<uint8_t>& bytes)
    {
        if (!host) return;
        remember(to);
        wire::send(host->socket, to, bytes);
    }
    bool isServerEnd(const ENetAddress& a) const
    {
        if (!hasServer || a.host != server.host) return false;
        if (a.port == server.port) return true;
        for (const ENetAddress& r : relayEnds)
            if (wire::same(r, a)) return true;
        return false;
    }
    /// The simulated NAT: whether a datagram from `a` gets in.
    bool natAllows(const ENetAddress& a) const
    {
        switch (sim.nat) {
        case Nat::Open: return true;
        case Nat::Blocked: return isServerEnd(a);
        case Nat::Restricted:
            for (const ENetAddress& x : sentTo)
                if (wire::same(x, a)) return true;
            return false;
        }
        return true;
    }
    void punch(const ENetAddress& to, double seconds)
    {
        const double t = nowSeconds();
        for (Punch& p : punches)
            if (wire::same(p.to, to)) {
                p.until = std::max(p.until, t + seconds);
                return;
            }
        punches.push_back({to, t + seconds, t});
    }
    void addRelayEnd(const ENetAddress& a)
    {
        for (const ENetAddress& x : relayEnds)
            if (wire::same(x, a)) return;
        relayEnds.push_back(a);
    }
    ENetAddress serverPort(uint16_t port) const
    {
        ENetAddress a = server;
        a.port = port;
        return a;
    }
    void failJoin(const std::string& why)
    {
        log::warn("Network: {}", why);
        failure = why;
        if (auto it = peers.find(join.id); it != peers.end()) {
            if (it->second) enet_peer_reset(it->second);
            peers.erase(it);
        }
        synthetic.push_back({Event::Type::Disconnected, join.id, {}});
        join = {};
    }
    /// Connects the join's connection id to `to` (a fresh ENet peer).
    void connectJoin(const ENetAddress& to)
    {
        if (auto it = peers.find(join.id); it != peers.end() && it->second) enet_peer_reset(it->second);
        remember(to);
        ENetPeer* peer = enet_host_connect(host, &to, kChannels, 0);
        if (!peer) {
            failJoin("Couldn't start a connection");
            return;
        }
        peer->data = reinterpret_cast<void*>(uintptr_t(join.id));
        peers[join.id] = peer;
    }
    void startRelay()
    {
        if (join.relay.port == 0) {
            failJoin("Couldn't reach the host directly, and the server has no relay for us");
            return;
        }
        log::info("Network: no direct route to {}; connecting through the relay {}", wire::toString(join.host), wire::toString(join.relay));
        join.phase = Join::Phase::Relay;
        join.relayed = true;
        connectJoin(join.relay);
    }
    void handleRendezvous(const Inbox& in)
    {
        const auto type = wire::typeOf(in.bytes);
        wire::Reader r{in.bytes};
        const bool fromServer = hasServer && wire::same(in.from, server);
        switch (*type) {
        case wire::Type::Registered:
            if (!fromServer || !advertising) return;
            if (!registered) log::info("Network: session code '{}' registered (the server sees us as {})", code, wire::toString(r.address()));
            registered = true;
            break;
        case wire::Type::Introduce: {
            if (!fromServer || !advertising) return;
            const ENetAddress client = r.address();
            const uint16_t relayPort = r.port();
            if (!r.ok) return;
            // Open our NAT to the client (direct) and to our side of its relay.
            punch(client, 10.0);
            if (relayPort != 0) {
                const ENetAddress relay = serverPort(relayPort);
                addRelayEnd(relay);
                punch(relay, 10.0);
            }
            break;
        }
        case wire::Type::Joined: {
            if (!fromServer || join.phase != Join::Phase::Asking) return;
            join.host = r.address();
            const uint16_t relayPort = r.port();
            if (!r.ok) return;
            if (relayPort != 0) {
                join.relay = serverPort(relayPort);
                addRelayEnd(join.relay);
            }
            log::info("Network: session '{}' is hosted at {}; punching through", code, wire::toString(join.host));
            join.phase = Join::Phase::Direct;
            join.directStarted = nowSeconds();
            connectJoin(join.host);
            break;
        }
        case wire::Type::Error:
            if (fromServer && join.phase == Join::Phase::Asking) failJoin(r.str());
            break;
        default: break; // punches: they only had to get here
        }
    }
    /// Keeps registrations, joins and punches going (every poll).
    void pumpRendezvous(float directTimeout)
    {
        const double t = nowSeconds();
        if (advertising && t >= nextRegister) {
            sendRaw(server, wire::Packet(wire::Type::Register).str(code).bytes);
            nextRegister = t + (registered ? 2.0 : 0.5);
            if (!registered && !warnedUnregistered && t - registerStarted > 10.0) {
                log::warn("Network: the rendezvous server {} hasn't answered; clients can't join by code yet", wire::toString(server));
                warnedUnregistered = true;
            }
        }
        if (join.phase == Join::Phase::Asking) {
            if (t - join.started > 10.0) {
                failJoin("The rendezvous server didn't answer");
            } else if (t >= join.nextAsk) {
                sendRaw(server, wire::Packet(wire::Type::Join).str(code).bytes);
                join.nextAsk = t + 0.5;
            }
        }
        if (join.phase == Join::Phase::Direct && t - join.directStarted > directTimeout) startRelay();
        const std::vector<uint8_t> punchBytes = wire::Packet(wire::Type::Punch).bytes;
        for (size_t i = 0; i < punches.size();) {
            Punch& p = punches[i];
            if (t > p.until) {
                punches.erase(punches.begin() + std::ptrdiff_t(i));
                continue;
            }
            if (t >= p.next) {
                sendRaw(p.to, punchBytes);
                p.next = t + 0.25;
            }
            ++i;
        }
    }

    void sendNow(ConnectionId c, Channel channel, std::span<const uint8_t> bytes)
    {
        auto it = peers.find(c);
        if (it == peers.end() || !it->second || it->second->state != ENET_PEER_STATE_CONNECTED) return;
        ENetPacket* p = packet(channel, bytes);
        // On failure ENet doesn't take the packet: it's still ours to free.
        if (enet_peer_send(it->second, uint8_t(channel), p) != 0) {
            enet_packet_destroy(p);
            log::warn("Network: couldn't queue a {}-byte packet for connection {}", bytes.size(), c);
            return;
        }
        Counters& k = counters[c];
        k.bytesSent += bytes.size();
        ++k.packetsSent;
    }
    // Through the simulation: dropped, or held until its time.
    void sendSimulated(ConnectionId c, Channel channel, std::span<const uint8_t> bytes)
    {
        std::uniform_real_distribution<float> unit(0.0f, 1.0f);
        if (channel == Channel::Unreliable && unit(rng) < sim.loss) return;
        double due = nowSeconds() + (double(sim.latencyMs) + double(sim.jitterMs) * unit(rng)) / 1000.0;
        if (channel == Channel::Reliable) {
            double& last = lastReliableDue[c];
            due = std::max(due, last);
            last = due;
        }
        Delayed d{due, c, channel, {bytes.begin(), bytes.end()}, false};
        auto at = std::upper_bound(delayed.begin(), delayed.end(), due, [](double t, const Delayed& e) { return t < e.due; });
        delayed.insert(at, std::move(d));
    }
    void releaseDue()
    {
        const double t = nowSeconds();
        while (!delayed.empty() && delayed.front().due <= t) {
            Delayed d = std::move(delayed.front());
            delayed.pop_front();
            if (d.disconnect) {
                if (auto it = peers.find(d.connection); it != peers.end() && it->second) enet_peer_disconnect_later(it->second, 0);
                continue;
            }
            sendNow(d.connection, d.channel, d.bytes);
        }
    }

    ConnectionId idOf(ENetPeer* p) { return ConnectionId(reinterpret_cast<uintptr_t>(p->data)); }
    ENetPacket* packet(Channel ch, std::span<const uint8_t> bytes)
    {
        const uint32_t flags = ch == Channel::Reliable ? ENET_PACKET_FLAG_RELIABLE : 0;
        return enet_packet_create(bytes.data(), bytes.size(), flags);
    }
};

namespace {
/// Who owns an ENetHost, for the intercept (ENetHost has no user pointer).
struct HostOwner {
    void* self = nullptr;
    int (*fn)(void*, ENetHost*) = nullptr;
};
std::mutex g_hostsMutex;
std::unordered_map<ENetHost*, HostOwner> g_hosts;

int ENET_CALLBACK intercept(ENetHost* host, ENetEvent*)
{
    HostOwner o;
    {
        std::lock_guard lock(g_hostsMutex);
        auto it = g_hosts.find(host);
        if (it == g_hosts.end()) return 0;
        o = it->second;
    }
    return o.fn(o.self, host);
}
} // namespace

int Transport::Impl::onDatagram(void* self, ENetHost* host)
{
    Impl* m = static_cast<Impl*>(self);
    if (!m->natAllows(host->receivedAddress)) return 1; // dropped by the "router"
    const std::span<const uint8_t> d(host->receivedData, host->receivedDataLength);
    if (!wire::typeOf(d)) return 0; // ENet's own
    m->inbox.push_back({host->receivedAddress, {d.begin(), d.end()}});
    return 1;
}

void Transport::Impl::adopt(ENetHost* h)
{
    host = h;
    std::lock_guard lock(g_hostsMutex);
    g_hosts[h] = {this, &Impl::onDatagram};
    h->intercept = intercept;
}

void Transport::Impl::destroyHost()
{
    {
        std::lock_guard lock(g_hostsMutex);
        g_hosts.erase(host);
    }
    enet_host_destroy(host);
    host = nullptr;
}

Transport::Transport() : m(std::make_unique<Impl>()) {}

Transport::~Transport()
{
    close();
    if (m->initialized) wire::releaseEnet();
}

bool Transport::active() const
{
    return m->host != nullptr;
}

bool Transport::listen(uint16_t port, uint32_t maxConnections)
{
    close();
    if (!m->initialized && !(m->initialized = wire::acquireEnet())) return false;
    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    address.port = port;
    if (ENetHost* h = enet_host_create(&address, maxConnections, kChannels, 0, 0)) m->adopt(h);
    if (!m->host) {
        log::error("Network: can't listen on port {} (in use?)", port);
        return false;
    }
    return true;
}

bool Transport::connect(const std::string& addressName, uint16_t port)
{
    close();
    if (!m->initialized && !(m->initialized = wire::acquireEnet())) return false;
    if (ENetHost* h = enet_host_create(nullptr, 1, kChannels, 0, 0)) m->adopt(h);
    if (!m->host) return false;
    ENetAddress address{};
    if (enet_address_set_host(&address, addressName.c_str()) != 0) {
        log::error("Network: unknown host '{}'", addressName);
        close();
        return false;
    }
    address.port = port;
    m->remember(address);
    ENetPeer* peer = enet_host_connect(m->host, &address, kChannels, 0);
    if (!peer) {
        close();
        return false;
    }
    const ConnectionId id = m->nextId++;
    peer->data = reinterpret_cast<void*>(uintptr_t(id));
    m->peers[id] = peer;
    return true;
}

bool Transport::advertise(const std::string& serverSpec, const std::string& code)
{
    if (!m->host) return false;
    if (!wire::resolve(serverSpec, wire::kDefaultServerPort, m->server)) {
        log::error("Network: unknown rendezvous server '{}'", serverSpec);
        return false;
    }
    m->hasServer = true;
    m->code = code.substr(0, wire::kMaxCode);
    m->advertising = true;
    m->registered = false;
    m->warnedUnregistered = false;
    m->registerStarted = m->nextRegister = nowSeconds();
    log::info("Network: advertising session code '{}' on {}", m->code, wire::toString(m->server));
    return true;
}

bool Transport::advertised() const
{
    return m->advertising && m->registered;
}

bool Transport::connectVia(const std::string& serverSpec, const std::string& code)
{
    close();
    m->failure.clear();
    if (!m->initialized && !(m->initialized = wire::acquireEnet())) return false;
    ENetAddress server{};
    if (!wire::resolve(serverSpec, wire::kDefaultServerPort, server)) {
        m->failure = "Unknown rendezvous server '" + serverSpec + "'";
        log::error("Network: {}", m->failure);
        return false;
    }
    if (ENetHost* h = enet_host_create(nullptr, 1, kChannels, 0, 0)) m->adopt(h);
    if (!m->host) return false;
    m->server = server;
    m->hasServer = true;
    m->code = code.substr(0, wire::kMaxCode);
    m->join = {};
    m->join.phase = Impl::Join::Phase::Asking;
    m->join.id = m->nextId++;
    m->join.started = m->join.nextAsk = nowSeconds();
    m->peers[m->join.id] = nullptr; // (no ENet peer until the server answers)
    log::info("Network: asking {} for session '{}'", wire::toString(server), m->code);
    return true;
}

const std::string& Transport::lastFailure() const
{
    return m->failure;
}

void Transport::disconnect(ConnectionId c)
{
    auto it = m->peers.find(c);
    if (it == m->peers.end()) return;
    if (!it->second) { // a join still asking the server
        m->peers.erase(it);
        m->join = {};
        return;
    }
    // Simulating latency: packets for it may still be held back; close after them.
    if (auto last = m->lastReliableDue.find(c); m->sim.active() && last != m->lastReliableDue.end() && last->second > nowSeconds()) {
        Impl::Delayed d{last->second, c, Channel::Reliable, {}, true};
        auto at = std::upper_bound(m->delayed.begin(), m->delayed.end(), d.due, [](double t, const Impl::Delayed& e) { return t < e.due; });
        m->delayed.insert(at, std::move(d));
        return;
    }
    enet_peer_disconnect_later(it->second, 0);
}

void Transport::close()
{
    if (!m->host) return;
    if (m->advertising) m->sendRaw(m->server, wire::Packet(wire::Type::Unregister).str(m->code).bytes);
    // Polite goodbyes (a short wait for the acks), then drop whoever is left.
    std::erase_if(m->peers, [](const auto& kv) { return kv.second == nullptr; });
    for (auto& [id, p] : m->peers) enet_peer_disconnect(p, 0);
    ENetEvent e;
    for (int i = 0; i < 10 && !m->peers.empty() && enet_host_service(m->host, &e, 10) >= 0; ++i) {
        if (e.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(e.packet);
        if (e.type == ENET_EVENT_TYPE_DISCONNECT) m->peers.erase(m->idOf(e.peer));
    }
    for (auto& [id, p] : m->peers) enet_peer_reset(p);
    m->peers.clear();
    m->counters.clear();
    m->delayed.clear();
    m->lastReliableDue.clear();
    m->destroyHost();
    m->hasServer = m->advertising = m->registered = false;
    m->inbox.clear();
    m->punches.clear();
    m->relayEnds.clear();
    m->sentTo.clear();
    m->synthetic.clear();
    m->join = {};
}

void Transport::poll(const std::function<void(const Event&)>& onEvent)
{
    if (!m->host) return;
    m->releaseDue();
    auto handleInbox = [&] {
        std::vector<Impl::Inbox> in;
        in.swap(m->inbox);
        for (const Impl::Inbox& d : in) m->handleRendezvous(d);
    };
    handleInbox();
    m->pumpRendezvous(directTimeout);
    auto flushSynthetic = [&] {
        std::vector<Event> ev;
        ev.swap(m->synthetic);
        for (const Event& x : ev) onEvent(x);
    };
    flushSynthetic();
    ENetEvent e;
    while (m->host && enet_host_service(m->host, &e, 0) > 0) {
        switch (e.type) {
        case ENET_EVENT_TYPE_CONNECT: {
            ConnectionId id = m->idOf(e.peer);
            if (id == 0) { // an incoming connection (ours already have an id)
                id = m->nextId++;
                e.peer->data = reinterpret_cast<void*>(uintptr_t(id));
                m->peers[id] = e.peer;
            }
            enet_peer_timeout(e.peer, 0, 10000, 20000); // loading screens can stall a few seconds
            if (id == m->join.id && m->join.phase != Impl::Join::Phase::None) {
                log::info("Network: connected to the host {}", m->join.relayed ? "through the relay" : "directly (punched through)");
                m->join.phase = Impl::Join::Phase::Connected;
            }
            onEvent({Event::Type::Connected, id, {}});
            break;
        }
        case ENET_EVENT_TYPE_DISCONNECT: {
            const ConnectionId id = m->idOf(e.peer);
            if (id != 0 && id == m->join.id && m->join.phase == Impl::Join::Phase::Direct) {
                e.peer->data = nullptr;
                m->peers[id] = nullptr; // (startRelay connects it again)
                m->startRelay();
                break;
            }
            m->peers.erase(id);
            m->counters.erase(id);
            m->lastReliableDue.erase(id);
            e.peer->data = nullptr;
            onEvent({Event::Type::Disconnected, id, {}});
            break;
        }
        case ENET_EVENT_TYPE_RECEIVE: {
            Impl::Counters& k = m->counters[m->idOf(e.peer)];
            k.bytesReceived += e.packet->dataLength;
            ++k.packetsReceived;
            onEvent({Event::Type::Received, m->idOf(e.peer), std::span<const uint8_t>(e.packet->data, e.packet->dataLength)});
            enet_packet_destroy(e.packet);
            break;
        }
        default: break;
        }
    }
    handleInbox(); // what arrived during the service loop
    flushSynthetic();
}

void Transport::send(ConnectionId c, Channel channel, std::span<const uint8_t> bytes)
{
    if (m->sim.active()) m->sendSimulated(c, channel, bytes);
    else m->sendNow(c, channel, bytes);
}

void Transport::broadcast(std::span<const ConnectionId> to, Channel channel, std::span<const uint8_t> bytes)
{
    if (!m->host) return;
    if (m->sim.active()) {
        for (const ConnectionId c : to) m->sendSimulated(c, channel, bytes);
        return;
    }
    ENetPacket* p = nullptr;
    for (const ConnectionId c : to) {
        auto it = m->peers.find(c);
        if (it == m->peers.end() || !it->second || it->second->state != ENET_PEER_STATE_CONNECTED) continue;
        if (!p) p = m->packet(channel, bytes);
        // (ENet reference-counts the packet: one copy of the bytes for everyone.)
        if (enet_peer_send(it->second, uint8_t(channel), p) != 0) {
            log::warn("Network: couldn't queue a {}-byte packet for connection {}", bytes.size(), c);
            continue;
        }
        Impl::Counters& k = m->counters[c];
        k.bytesSent += bytes.size();
        ++k.packetsSent;
    }
    // Nobody took it (every send failed): it's still ours to free.
    if (p && p->referenceCount == 0) enet_packet_destroy(p);
}

void Transport::flush()
{
    if (!m->host) return;
    m->releaseDue();
    enet_host_flush(m->host);
}

void Transport::simulate(const Simulation& sim)
{
    m->sim = sim;
    if (sim.active()) log::info("Network: simulating {} ms (+0..{}) latency, {:.0f}% loss", sim.latencyMs, sim.jitterMs, sim.loss * 100.0f);
    if (sim.nat != Nat::Open) log::info("Network: simulating a {} NAT", sim.nat == Nat::Restricted ? "restricted" : "blocking");
}

const Transport::Simulation& Transport::simulation() const
{
    return m->sim;
}

Transport::Simulation Transport::parseSimulation(const std::string& spec)
{
    Simulation sim;
    size_t start = 0;
    while (start < spec.size()) {
        size_t end = spec.find(',', start);
        if (end == std::string::npos) end = spec.size();
        const std::string item = spec.substr(start, end - start);
        const size_t eq = item.find('=');
        if (eq != std::string::npos) {
            const std::string key = item.substr(0, eq);
            const double v = std::atof(item.c_str() + eq + 1);
            if (key == "latency") sim.latencyMs = uint32_t(std::max(0.0, v));
            else if (key == "jitter") sim.jitterMs = uint32_t(std::max(0.0, v));
            else if (key == "loss") sim.loss = float(std::clamp(v, 0.0, 1.0));
            else if (key == "nat") {
                const std::string kind = item.substr(eq + 1);
                if (kind == "restricted") sim.nat = Nat::Restricted;
                else if (kind == "blocked") sim.nat = Nat::Blocked;
                else if (kind == "open") sim.nat = Nat::Open;
                else log::warn("VE_NET_SIM: nat is open, restricted or blocked, not '{}'", kind);
            } else log::warn("VE_NET_SIM: unknown setting '{}' (latency, jitter, loss, nat)", key);
        }
        start = end + 1;
    }
    return sim;
}

Transport::Stats Transport::stats(ConnectionId c) const
{
    Stats s;
    auto it = m->peers.find(c);
    if (it == m->peers.end() || !it->second) return s;
    const ENetPeer* p = it->second;
    s.relayed = c == m->join.id ? m->join.relayed : m->isServerEnd(p->address) && p->address.port != m->server.port;
    s.roundTripMs = p->roundTripTime;
    s.packetLoss = float(p->packetLoss) / float(ENET_PEER_PACKET_LOSS_SCALE);
    if (auto k = m->counters.find(c); k != m->counters.end()) {
        s.bytesSent = k->second.bytesSent;
        s.bytesReceived = k->second.bytesReceived;
        s.packetsSent = k->second.packetsSent;
        s.packetsReceived = k->second.packetsReceived;
    }
    return s;
}

} // namespace ve::net
