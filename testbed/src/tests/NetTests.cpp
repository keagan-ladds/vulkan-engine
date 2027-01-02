// Networking checks that fit in one process: NAT punch-through and the relay
// (a Rendezvous server, a host and clients behind simulated NATs, all on
// localhost). net.session starts the testbed a second time: a host and a client.

#include "TestUtil.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Process.hpp>
#include <ve/net/Network.hpp>
#include <vfx/EffectPlayer.hpp>
#include <vfx/Vfx.hpp>
#include <ve/net/Rendezvous.hpp>
#include <ve/net/Transport.hpp>

#include <ve/scene/Prefab.hpp>
#include <ve/scene/Reflection.hpp>
#include <ve/scene/SaveGame.hpp>

#ifdef _WIN32
#include <windows.h>
#endif

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace tb;
using ve::net::Channel;
using ve::net::ConnectionId;
using ve::net::Rendezvous;
using ve::net::Transport;

double wallSeconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

Transport::Simulation natOf(Transport::Nat nat)
{
    Transport::Simulation s;
    s.nat = nat;
    return s;
}

std::vector<uint8_t> bytesOf(const std::string& s)
{
    return {s.begin(), s.end()};
}

/// One end of a connection: its transport and what it has seen.
struct End {
    Transport t;
    ConnectionId connected = 0;
    bool disconnected = false;
    std::vector<std::string> received;
    void poll()
    {
        t.poll([&](const Transport::Event& e) {
            if (e.type == Transport::Event::Type::Connected) connected = e.connection;
            if (e.type == Transport::Event::Type::Disconnected) disconnected = true;
            if (e.type == Transport::Event::Type::Received) received.emplace_back(e.data.begin(), e.data.end());
        });
    }
    bool got(const std::string& s) const
    {
        for (const std::string& r : received)
            if (r == s) return true;
        return false;
    }
};

class NatTraversal : public Test {
    enum class Step { Register, Direct, DirectTalk, Relay, RelayTalk, UnknownCode, NoPunch, Done };
    Rendezvous m_server;
    End m_host;
    std::unique_ptr<End> m_client;
    std::string m_serverSpec;
    Step m_step = Step::Register;
    double m_stepStart = 0.0;
    ConnectionId m_hostSide = 0; ///< the host's connection id of the current client

    void next(Step s)
    {
        m_step = s;
        m_stepStart = wallSeconds();
    }
    double elapsed() const { return wallSeconds() - m_stepStart; }
    /// A fresh client behind `nat`.
    End& client(Transport::Nat nat)
    {
        m_client = std::make_unique<End>();
        m_client->t.simulate(natOf(nat));
        m_client->t.directTimeout = 2.0f;
        return *m_client;
    }
    void pollAll()
    {
        m_server.poll(0);
        m_host.t.poll([&](const Transport::Event& e) {
            if (e.type == Transport::Event::Type::Connected) m_hostSide = e.connection;
            if (e.type == Transport::Event::Type::Received) m_host.received.emplace_back(e.data.begin(), e.data.end());
        });
        if (m_client) m_client->poll();
        m_server.poll(0);
    }

    void setup(Context& ctx) override
    {
        ctx.lookAt({0.0f, 2.0f, 6.0f}, {0.0f, 0.5f, 0.0f});
        const bool started = m_server.start(0);
        ctx.check("rendezvous server starts", started, "port " + std::to_string(m_server.port()));
        m_serverSpec = "127.0.0.1:" + std::to_string(m_server.port());
        // The host is behind a home router: only replies to what it sent get in.
        m_host.t.simulate(natOf(Transport::Nat::Restricted));
        const bool listening = m_host.t.listen(17861, 8);
        ctx.check("host listens", listening);
        m_host.t.advertise(m_serverSpec, "TESTBED");
        next(Step::Register);
        if (!started || !listening) ctx.fail("setup");
    }

    void update(Context& ctx, float) override
    {
        pollAll();
        switch (m_step) {
        case Step::Register:
            if (m_host.t.advertised()) {
                ctx.check("host registers its code", true, fmt(float(elapsed()), 2) + " s; " + std::to_string(m_server.stats().sessions) + " session");
                // A client behind its own router: both sides punch, then connect directly.
                client(Transport::Nat::Restricted).t.connectVia(m_serverSpec, "TESTBED");
                next(Step::Direct);
            } else if (elapsed() > 5.0) {
                ctx.fail("the host's code wasn't registered within 5 s");
            }
            break;
        case Step::Direct:
            if (m_client->connected && m_hostSide) {
                const auto s = m_client->t.stats(m_client->connected);
                ctx.check("restricted NATs: punched through, direct", !s.relayed, fmt(float(elapsed()), 2) + " s, relayed " + (s.relayed ? "yes" : "no"));
                m_client->t.send(m_client->connected, Channel::Reliable, bytesOf("hello host"));
                m_host.t.send(m_hostSide, Channel::Reliable, bytesOf("hello client"));
                next(Step::DirectTalk);
            } else if (m_client->disconnected || elapsed() > 8.0) {
                ctx.fail("restricted NATs: no connection (" + m_client->t.lastFailure() + ")");
            }
            break;
        case Step::DirectTalk:
            if (m_client->got("hello client") && m_host.got("hello host")) {
                ctx.check("direct: messages both ways", true);
                m_host.received.clear();
                m_hostSide = 0;
                const uint64_t relayedBefore = m_server.stats().packetsRelayed;
                ctx.check("direct: nothing went through the relay", relayedBefore == 0, std::to_string(relayedBefore) + " packets");
                // A client whose router never lets the host in: only the relay works.
                client(Transport::Nat::Blocked).t.connectVia(m_serverSpec, "TESTBED");
                next(Step::Relay);
            } else if (elapsed() > 5.0) {
                ctx.fail("direct: messages didn't arrive");
            }
            break;
        case Step::Relay:
            if (m_client->connected && m_hostSide) {
                const auto c = m_client->t.stats(m_client->connected);
                const auto h = m_host.t.stats(m_hostSide);
                ctx.check("blocked NAT: falls back to the relay", c.relayed && h.relayed,
                          fmt(float(elapsed()), 2) + " s; client relayed " + (c.relayed ? "yes" : "no") + ", host sees relayed " + (h.relayed ? "yes" : "no"));
                m_client->t.send(m_client->connected, Channel::Reliable, bytesOf("relayed hello host"));
                m_host.t.send(m_hostSide, Channel::Unreliable, bytesOf("relayed hello client"));
                next(Step::RelayTalk);
            } else if (m_client->disconnected || elapsed() > 12.0) {
                ctx.fail("blocked NAT: no relayed connection (" + m_client->t.lastFailure() + ")");
            }
            break;
        case Step::RelayTalk:
            if (m_client->got("relayed hello client") && m_host.got("relayed hello host")) {
                const auto s = m_server.stats();
                ctx.check("relay: messages both ways", s.packetsRelayed > 0,
                          std::to_string(s.packetsRelayed) + " packets / " + std::to_string(s.bytesRelayed) + " bytes relayed, " + std::to_string(s.relays) + " relays open");
                client(Transport::Nat::Open).t.connectVia(m_serverSpec, "NOSUCHCODE");
                next(Step::UnknownCode);
            } else if (elapsed() > 5.0) {
                ctx.fail("relay: messages didn't arrive");
            }
            break;
        case Step::UnknownCode:
            if (m_client->disconnected) {
                const std::string& why = m_client->t.lastFailure();
                ctx.check("unknown code: refused", why.find("No session") != std::string::npos && !m_client->connected, "\"" + why + "\"");
                // Without the server, the host's router turns a direct join away.
                m_hostSide = 0;
                client(Transport::Nat::Open).t.connect("127.0.0.1", 17861);
                next(Step::NoPunch);
            } else if (elapsed() > 5.0) {
                ctx.fail("unknown code: no answer");
            }
            break;
        case Step::NoPunch:
            if (m_client->connected || m_hostSide) {
                ctx.fail("a plain join got through the host's simulated NAT");
            } else if (elapsed() > 2.5) {
                ctx.check("restricted NAT without punching: plain join turned away", true, "no connection in 2.5 s");
                m_client.reset();
                m_host.t.close();
                m_server.stop();
                ctx.pass();
            }
            break;
        case Step::Done: break;
        }
    }
    float timeout() const override { return 1e6f; } // (frames of a fixed length: a fast GPU draws thousands while the sockets wait; every step has its own limit in real seconds)
};
TB_TEST(NatTraversal, "net.nat_traversal", "Rendezvous: punch-through behind restricted NATs, the relay behind a blocking one, unknown codes");

/// State a host sends along with an object (NetworkObject::replicateSaveState).
class NetMemory : public ve::Component, public ve::Saveable {
public:
    int value = 0;
    void saveState(ve::Json& out) const override { out["value"] = value; }
    void loadState(const ve::Json& in) override { value = in.value("value", 0); }
};
VE_REGISTER_TYPE(NetMemory, "TestbedNetMemory")
{
    t.category("Tests");
}

/// A host and a client: this program, and itself once more (TESTBED_NET_JOIN says which port to join). Both run this
/// class; the client's checks count through its exit code.
class NetSession : public Test {
    static constexpr const char* kJoin = "TESTBED_NET_JOIN";
    static constexpr const char* kPrefab = "TESTBED_NET_PREFAB";
    static constexpr uint16_t kPort = 17843;
    static constexpr int kRequests = 300;

    bool m_client = false;
    std::filesystem::path m_prefab;
    ve::Process m_other;
    std::string m_printed;
    ve::GameObject* m_mover = nullptr;
    int m_step = 0;
    double m_stepAt = 0.0;
    // The host's side.
    int m_flood = 0;
    bool m_hostOnlyRan = false, m_watched = false, m_done = false;
    glm::vec3 m_from{0.0f};
    // The client's.
    int m_day = 0;
    std::string m_refused, m_kicked;
    bool m_accepted = false, m_far = false, m_near = false, m_go = false;
    glm::vec3 m_seen{0.0f};

    static ve::net::Network& net() { return ve::GameObject::net(); }
    static std::filesystem::path self()
    {
#ifdef _WIN32
        wchar_t path[1024] = {};
        GetModuleFileNameW(nullptr, path, 1023);
        return path;
#else
        return std::filesystem::read_symlink("/proc/self/exe");
#endif
    }
    double since() const { return wallSeconds() - m_stepAt; }
    void next()
    {
        ++m_step;
        m_stepAt = wallSeconds();
    }
    float timeout() const override { return 1e6f; } // (the other program runs in real time: update() watches the clock)

    void setup(Context& ctx) override
    {
        ve::net::Network& n = net();
        n.config = {};
        n.config.game = "testbed";
        n.config.relevanceRadius = 60.0f;
        n.config.maxRequestsPerSecond = 40.0f;
        n.config.historySeconds = 5.0f;
        ctx.lookAt({0.0f, 5.0f, 10.0f}, {0.0f, 0.0f, 0.0f});
        vfx::registerTypes();
        vfx::listenForEffects();
        m_stepAt = wallSeconds();
        const auto join = ve::env::get(kJoin);
        m_client = join.has_value();
        m_client ? setupClient(ctx, uint16_t(std::stoi(std::string(*join)))) : setupHost(ctx);
    }
    ~NetSession() override
    {
        ve::net::Network& n = net();
        for (const char* name : {"tb.ask", "tb.hostonly", "tb.flood", "tb.watched", "tb.done", "tb.far", "tb.near", "tb.go"}) n.off(name);
        n.worldSnapshot = nullptr;
        n.onJoined = nullptr;
        n.onDisconnected = nullptr;
        n.leave();
        if (m_client) return;
        m_other.kill();
        std::error_code ec;
        std::filesystem::remove(m_prefab, ec);
    }

    void setupHost(Context& ctx)
    {
        using ve::net::From;
        ve::net::Network& n = net();
        m_prefab = std::filesystem::temp_directory_path() / "ve_testbed_net.prefab";
        std::ofstream(m_prefab) << R"({"version": 1, "object": {"type": "GameObject", "name": "Mover", "components": [
            {"type": "NetworkObject", "fields": {"replicateSaveState": true}}, {"type": "NetworkTransform"}, {"type": "TestbedNetMemory"}]}})";
        n.playerName = "Host";
        n.on("tb.ask", [&n](ve::net::PeerId, ve::net::Reader& r) {
            if (r.read<int32_t>() < 0) n.reject("negative");
        }, From::Clients);
        n.on("tb.hostonly", [this](ve::net::PeerId, ve::net::Reader&) { m_hostOnlyRan = true; }, From::Host);
        n.on("tb.flood", [this](ve::net::PeerId, ve::net::Reader&) { ++m_flood; }, From::Clients);
        n.on("tb.watched", [this](ve::net::PeerId, ve::net::Reader&) { m_watched = true; }, From::Clients);
        n.on("tb.done", [this](ve::net::PeerId, ve::net::Reader&) { m_done = true; }, From::Clients);
        n.worldSnapshot = [](ve::net::PeerId) { return ve::Json{{"day", 7}}; };
        if (!ctx.check("hosting", n.host(kPort), n.lastError())) return ctx.fail("can't host");
        m_mover = n.spawn(m_prefab.generic_string(), {0.0f, 1.0f, 0.0f}); // (before anyone joins)
        if (!m_mover) return ctx.fail("can't spawn the prefab");
        if (auto* pi = m_mover->getComponent<ve::PrefabInstance>()) pi->saveInGame = false; // (our worldSnapshot doesn't have it)
        m_mover->getComponent<NetMemory>()->value = 5;
        const bool started = m_other.start(self(), {"--test", "net.session"},
                                           {.workingDirectory = {}, .environment = {{kJoin, std::to_string(kPort)}, {kPrefab, m_prefab.generic_string()}}, .captureOutput = true, .showWindow = false});
        if (!ctx.check("the client starts", started, m_other.error())) ctx.fail("no client");
    }
    void updateHost(Context& ctx)
    {
        ve::net::Network& n = net();
        const ve::net::PeerId client = n.peers().size() > 1 ? n.peers()[1].id : ve::net::kEveryone;
        m_printed += m_other.takeOutput();
        const auto send = [&](const char* name, glm::vec3 at) {
            m_mover->transform().setPosition(at);
            ve::net::Writer w;
            w.write(at);
            n.toClients(name, w);
        };
        switch (m_step) {
        case 0:
            if (client == ve::net::kEveryone) return;
            ctx.check("someone joined: their name and own id", n.peers()[1].name == "Visitor" && n.peers()[1].playerId.size() >= 8 && n.findPlayer(n.peers()[1].playerId) == client,
                      n.peers()[1].name + " " + n.peers()[1].playerId);
            m_from = m_mover->transform().position();
            next();
            break;
        case 1: { // it slides along while they watch
            m_mover->transform().setPosition(m_from + glm::vec3(2.0f * float(since()), 0.0f, 0.0f));
            if (!m_watched || since() < 1.0) return;
            const glm::vec3 now = m_mover->transform().position();
            glm::vec3 then = now;
            n.rewind(client, [&] { then = m_mover->transform().position(); });
            ctx.check("rewound to what they saw, then put back", then.x < now.x - 0.05f && then.x >= m_from.x && m_mover->transform().position() == now, fmt(now.x - then.x, 2) + " m back");
            m_mover->getComponent<NetMemory>()->value = 6;
            send("tb.far", {500.0f, 1.0f, 0.0f});
            next();
            break;
        }
        case 2:
            if (since() < 1.0) return;
            send("tb.near", {3.0f, 1.0f, 0.0f});
            vfx::playForEveryone("effects/fountain.effect", {3.0f, 1.0f, 0.0f}, {.direction = {1.0f, 0.0f, 0.0f}, .size = 2.0f, .follow = m_mover, .controls = {{"flow", 2.0f}}});
            next();
            break;
        case 3:
            if (!m_done) return;
            ctx.check("too many requests are dropped", m_flood > 0 && m_flood < kRequests && n.bandwidth().droppedRequests > 0, std::to_string(m_flood) + " of " + std::to_string(kRequests) + " handled");
            ctx.check("a client can't make the host run what only the host may send", !m_hostOnlyRan);
            n.kick(client, "test over");
            next();
            break;
        case 4:
            if (n.peers().size() > 1 || m_other.running()) return;
            ctx.check("sent away, they are gone", n.peers().size() == 1);
            m_printed += m_other.takeOutput();
            if (!ctx.check("the client's own checks", m_other.exitCode() == 0, "exit code " + std::to_string(m_other.exitCode()))) std::fprintf(stderr, "%s\n", m_printed.c_str());
            ctx.pass();
            break;
        }
    }

    void setupClient(Context& ctx, uint16_t port)
    {
        using ve::net::From;
        ve::net::Network& n = net();
        n.playerName = "Visitor";
        n.playerId = "testbed-visitor";
        n.onJoined = [this](const ve::Json& world) { m_day = world.value("day", 0); };
        n.onDisconnected = [this](const std::string& why) { m_kicked = why; };
        n.on("tb.far", [this](ve::net::PeerId, ve::net::Reader&) { m_far = true; }, From::Host);
        n.on("tb.near", [this](ve::net::PeerId, ve::net::Reader& r) {
            m_seen = r.read<glm::vec3>();
            m_near = true;
        }, From::Host);
        if (!n.join("127.0.0.1", port)) ctx.fail("can't join: " + n.lastError());
    }
    void updateClient(Context& ctx)
    {
        ve::net::Network& n = net();
        ve::GameObject* mover = ctx.root().scene().find("Mover");
        const auto ask = [&](int32_t v, ve::net::Network::Reply reply) {
            ve::net::Writer w;
            w.write(v);
            n.toServer("tb.ask", w, std::move(reply));
        };
        switch (m_step) {
        case 0:
            if (n.status() == ve::net::Status::Failed) return ctx.fail("not let in: " + n.lastError());
            if (n.status() != ve::net::Status::Connected || !mover) return;
            ctx.check("joined, with the host's world", m_day == 7 && n.isClient() && n.localPeer() != ve::net::kServer);
            m_seen = mover->transform().position();
            ask(-1, [this](bool ok, const std::string& why) { m_refused = ok ? "accepted" : why; });
            ask(1, [this](bool ok, const std::string&) { m_accepted = ok; });
            next();
            break;
        case 1:
            if (mover && mover->transform().position().x < m_seen.x + 1.0f) return;
            if (m_refused.empty() || !m_accepted) return;
            ctx.check("what the host moves moves here", mover != nullptr);
            ctx.check("a request refused says why, another goes through", m_refused == "negative" && m_accepted, m_refused);
            ctx.check("an object's saved state came along", mover && mover->getComponent<NetMemory>() && mover->getComponent<NetMemory>()->value == 5);
            n.toServer("tb.watched");
            next();
            break;
        case 2:
            if (!m_far || m_near) return;
            if (since() > 0.7 && mover && !m_go) {
                m_go = true;
                ctx.check("far away it isn't sent", mover->transform().position().x < 400.0f, "x " + fmt(mover->transform().position().x, 1));
                next();
            }
            break;
        case 3:
            if (!m_near || !mover || glm::distance(mover->transform().position(), m_seen) > 0.05f || mover->getComponent<NetMemory>()->value != 6) return;
            ctx.check("near again it catches up: place and state", true);
            {
                const vfx::EffectPlayer* seen = nullptr;
                ctx.root().scene().forEach<vfx::EffectPlayer>([&](vfx::EffectPlayer& p) { seen = &p; });
                ctx.check("the host's effect plays here too, on the same object", seen && seen->effect == "effects/fountain.effect" && seen->size == 2.0f && seen->seed != 0 &&
                              seen->controls.starts_with("flow:2") && mover && seen->transform().parent() == &mover->transform());
                vfx::playForEveryone("effects/fountain.effect", {0.0f, 0.0f, 0.0f});
                int players = 0;
                ctx.root().scene().forEach<vfx::EffectPlayer>([&](vfx::EffectPlayer&) { ++players; });
                ctx.check("a client can't start one", players == 1);
            }
            for (int i = 0; i < kRequests; ++i) n.toServer("tb.flood");
            n.toServer("tb.hostonly");
            next();
            break;
        case 4:
            if (since() < 1.5) return; // (its budget of requests fills up again)
            n.toServer("tb.done");
            next();
            break;
        case 5:
            if (m_kicked.empty()) return;
            ctx.check("sent away with the host's words", m_kicked.find("test over") != std::string::npos && !n.isClient(), m_kicked);
            ctx.pass();
            break;
        }
    }

    void update(Context& ctx, float) override
    {
        if (since() > 60.0) {
            if (!m_client) {
                m_printed += m_other.takeOutput();
                std::fprintf(stderr, "the client printed:\n%s\n", m_printed.c_str());
            }
            return ctx.fail("stuck at step " + std::to_string(m_step));
        }
        m_client ? updateClient(ctx) : updateHost(ctx);
        std::this_thread::sleep_for(std::chrono::milliseconds(2)); // (two programs share the GPU)
    }
};
TB_TEST(NetSession, "net.session", "A host and a client: joining, moving objects, state, requests, range, lag compensation, kicking");

} // namespace
