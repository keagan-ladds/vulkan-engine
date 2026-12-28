// Networking checks that fit in one process: NAT punch-through and the relay
// (a Rendezvous server, a host and clients behind simulated NATs, all on
// localhost). The two-process session test is tools/nettest.sh.

#include "TestUtil.hpp"

#include <ve/net/Rendezvous.hpp>
#include <ve/net/Transport.hpp>

#include <chrono>
#include <memory>
#include <string>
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
    float timeout() const override { return 120.0f; }
};
TB_TEST(NatTraversal, "net.nat_traversal", "Rendezvous: punch-through behind restricted NATs, the relay behind a blocking one, unknown codes");

} // namespace
