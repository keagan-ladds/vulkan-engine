#include "ve/net/Rendezvous.hpp"

#include "ve/core/Log.hpp"
#include "ve/net/RendezvousWire.hpp"

#include <algorithm>
#include <chrono>
#include <string>
#include <unordered_map>
#include <vector>

namespace ve::net {

namespace {
double nowSeconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

ENetSocket openSocket(uint16_t port)
{
    ENetSocket s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    if (s == ENET_SOCKET_NULL) return s;
    ENetAddress a{};
    a.host = ENET_HOST_ANY;
    a.port = port;
    enet_socket_set_option(s, ENET_SOCKOPT_NONBLOCK, 1);
    enet_socket_set_option(s, ENET_SOCKOPT_REUSEADDR, 0);
    if (enet_socket_bind(s, &a) != 0) {
        enet_socket_destroy(s);
        return ENET_SOCKET_NULL;
    }
    return s;
}

uint16_t portOf(ENetSocket s)
{
    ENetAddress a{};
    return enet_socket_get_address(s, &a) == 0 ? a.port : 0;
}
} // namespace

struct Rendezvous::Impl {
    /// A registered host.
    struct Session {
        ENetAddress host{};
        double lastSeen = 0.0;
    };
    /// Two sockets that forward between one client and one host. Each end
    /// talks to its own socket as if it were the other end; an end's address
    /// is learned from its first datagram (from the IP the server saw it on),
    /// so NATs that pick a new port per destination still work.
    struct Relay {
        std::string code;
        ENetAddress clientSeen{}; ///< where the client's join came from
        ENetAddress hostSeen{};   ///< where the host registered from
        ENetSocket toClient = ENET_SOCKET_NULL; ///< the client sends here
        ENetSocket toHost = ENET_SOCKET_NULL;   ///< the host sends here
        ENetAddress client{}, host{};            ///< learned ends (port 0 = not yet)
        double lastActivity = 0.0;
    };

    Settings settings;
    ENetSocket socket = ENET_SOCKET_NULL;
    bool enet = false;
    std::unordered_map<std::string, Session> sessions;
    std::vector<Relay> relays;
    Stats stats;
    double lastSweep = 0.0;
    std::vector<uint8_t> buffer = std::vector<uint8_t>(ENET_PROTOCOL_MAXIMUM_MTU);

    void closeRelay(Relay& r)
    {
        if (r.toClient != ENET_SOCKET_NULL) enet_socket_destroy(r.toClient);
        if (r.toHost != ENET_SOCKET_NULL) enet_socket_destroy(r.toHost);
        r.toClient = r.toHost = ENET_SOCKET_NULL;
    }

    /// The relay for this client of this session (made on first ask).
    Relay* relayFor(const std::string& code, const ENetAddress& client, const Session& s, double t)
    {
        for (Relay& r : relays)
            if (r.code == code && wire::same(r.clientSeen, client)) return &r;
        if (relays.size() >= settings.maxRelays) return nullptr;
        Relay r;
        r.code = code;
        r.clientSeen = client;
        r.hostSeen = s.host;
        r.toClient = openSocket(0);
        r.toHost = openSocket(0);
        r.lastActivity = t;
        if (r.toClient == ENET_SOCKET_NULL || r.toHost == ENET_SOCKET_NULL) {
            closeRelay(r);
            return nullptr;
        }
        relays.push_back(r);
        return &relays.back();
    }

    void onServerDatagram(const ENetAddress& from, std::span<const uint8_t> d, double t)
    {
        const auto type = wire::typeOf(d);
        if (!type) return;
        wire::Reader in{d};
        switch (*type) {
        case wire::Type::Register: {
            const std::string code = in.str();
            if (!in.ok || code.empty() || code.size() > wire::kMaxCode) return;
            auto it = sessions.find(code);
            if (it == sessions.end()) {
                if (sessions.size() >= settings.maxSessions) return;
                log::info("Rendezvous: session '{}' hosted from {}", code, wire::toString(from));
                it = sessions.emplace(code, Session{}).first;
            } else if (!wire::same(it->second.host, from) && t - it->second.lastSeen < settings.sessionTimeout) {
                return; // someone else's live code
            }
            it->second.host = from;
            it->second.lastSeen = t;
            wire::send(socket, from, wire::Packet(wire::Type::Registered).address(from).bytes);
            break;
        }
        case wire::Type::Unregister: {
            const std::string code = in.str();
            auto it = sessions.find(code);
            if (in.ok && it != sessions.end() && wire::same(it->second.host, from)) sessions.erase(it);
            break;
        }
        case wire::Type::Join: {
            const std::string code = in.str();
            if (!in.ok) return;
            auto it = sessions.find(code);
            if (it == sessions.end()) {
                wire::send(socket, from, wire::Packet(wire::Type::Error).str("No session with code " + code).bytes);
                return;
            }
            const Session& s = it->second;
            Relay* r = settings.maxRelays > 0 ? relayFor(code, from, s, t) : nullptr;
            const uint16_t clientRelay = r ? portOf(r->toClient) : 0;
            const uint16_t hostRelay = r ? portOf(r->toHost) : 0;
            // (Joins are resent until answered: each answer introduces again,
            // which is harmless and covers a lost introduction.)
            wire::send(socket, from, wire::Packet(wire::Type::Joined).address(s.host).port(clientRelay).bytes);
            wire::send(socket, s.host, wire::Packet(wire::Type::Introduce).address(from).port(hostRelay).bytes);
            ++stats.introductions;
            break;
        }
        default: break;
        }
    }

    /// Forwards what arrives on one side of a relay to the other side.
    void pumpRelay(Relay& r, bool fromClient, double t)
    {
        ENetSocket in = fromClient ? r.toClient : r.toHost;
        ENetSocket out = fromClient ? r.toHost : r.toClient;
        ENetAddress& self = fromClient ? r.client : r.host;
        const ENetAddress& seen = fromClient ? r.clientSeen : r.hostSeen;
        const ENetAddress& other = fromClient ? r.host : r.client;
        for (;;) {
            ENetAddress from{};
            ENetBuffer b = wire::buffer(buffer.data(), buffer.size());
            const int n = enet_socket_receive(in, &from, &b, 1);
            if (n <= 0) return;
            // Only the machine the server introduced may use this side (same IP).
            if (self.port == 0) {
                if (from.host != seen.host) continue;
                self = from;
            } else if (!wire::same(from, self)) {
                continue;
            }
            r.lastActivity = t;
            const std::span<const uint8_t> d(buffer.data(), size_t(n));
            if (wire::typeOf(d) == wire::Type::Punch) continue;
            if (other.port == 0) continue; // the other end hasn't spoken yet (ENet resends)
            ENetBuffer o = wire::buffer(buffer.data(), size_t(n));
            enet_socket_send(out, &other, &o, 1);
            ++stats.packetsRelayed;
            stats.bytesRelayed += uint64_t(n);
        }
    }

    void sweep(double t)
    {
        for (auto it = sessions.begin(); it != sessions.end();) {
            if (t - it->second.lastSeen > settings.sessionTimeout) {
                log::info("Rendezvous: session '{}' expired", it->first);
                it = sessions.erase(it);
            } else {
                ++it;
            }
        }
        for (size_t i = 0; i < relays.size();) {
            if (t - relays[i].lastActivity > settings.relayIdleTimeout) {
                closeRelay(relays[i]);
                relays.erase(relays.begin() + std::ptrdiff_t(i));
            } else {
                ++i;
            }
        }
    }
};

Rendezvous::Rendezvous() : m(std::make_unique<Impl>()) {}

Rendezvous::~Rendezvous()
{
    stop();
}

bool Rendezvous::start(uint16_t port, const Settings& settings)
{
    stop();
    if (!(m->enet = wire::acquireEnet())) return false;
    m->settings = settings;
    m->socket = openSocket(port);
    if (m->socket == ENET_SOCKET_NULL) {
        log::error("Rendezvous: can't listen on UDP port {} (in use?)", port);
        stop();
        return false;
    }
    m->stats = {};
    log::info("Rendezvous: listening on UDP port {} (relays: up to {})", portOf(m->socket), settings.maxRelays);
    return true;
}

void Rendezvous::stop()
{
    for (Impl::Relay& r : m->relays) m->closeRelay(r);
    m->relays.clear();
    m->sessions.clear();
    if (m->socket != ENET_SOCKET_NULL) enet_socket_destroy(m->socket);
    m->socket = ENET_SOCKET_NULL;
    if (m->enet) wire::releaseEnet();
    m->enet = false;
}

bool Rendezvous::running() const
{
    return m->socket != ENET_SOCKET_NULL;
}

uint16_t Rendezvous::port() const
{
    return running() ? portOf(m->socket) : 0;
}

void Rendezvous::poll(uint32_t waitMs)
{
    if (!running()) return;
    if (waitMs > 0) {
        ENetSocketSet set;
        ENET_SOCKETSET_EMPTY(set);
        ENetSocket highest = m->socket;
        ENET_SOCKETSET_ADD(set, m->socket);
        for (const Impl::Relay& r : m->relays) {
            ENET_SOCKETSET_ADD(set, r.toClient);
            ENET_SOCKETSET_ADD(set, r.toHost);
            highest = std::max({highest, r.toClient, r.toHost});
        }
        enet_socketset_select(highest, &set, nullptr, waitMs);
    }
    const double t = nowSeconds();
    for (;;) {
        ENetAddress from{};
        ENetBuffer b = wire::buffer(m->buffer.data(), m->buffer.size());
        const int n = enet_socket_receive(m->socket, &from, &b, 1);
        if (n <= 0) break;
        m->onServerDatagram(from, std::span<const uint8_t>(m->buffer.data(), size_t(n)), t);
    }
    for (Impl::Relay& r : m->relays) {
        m->pumpRelay(r, true, t);
        m->pumpRelay(r, false, t);
    }
    if (t - m->lastSweep > 1.0) {
        m->sweep(t);
        m->lastSweep = t;
    }
}

Rendezvous::Stats Rendezvous::stats() const
{
    Stats s = m->stats;
    s.sessions = uint32_t(m->sessions.size());
    s.relays = uint32_t(m->relays.size());
    return s;
}

} // namespace ve::net
