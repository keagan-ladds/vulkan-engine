#pragma once
// =============================================================================
// Rendezvous: the small public server that lets players behind home routers
// (NAT) reach each other. Hosts register a session code with it; a client
// asks for a code and both sides are told each other's public address, so
// they can punch through their NATs and connect directly. When that fails
// (symmetric NATs, strict firewalls) the server relays the connection.
//
//   ve::net::Rendezvous server;
//   server.start(7778);
//   for (;;) server.poll(100);      // the ve_rendezvous tool does this
//
// Games don't use it directly: Network::Config::rendezvous points sessions at
// a running server (ve_rendezvous, built with the engine's tools).
// =============================================================================

#include <cstdint>
#include <memory>

namespace ve::net {

/// Introduction and relay server for sessions behind NAT (see the file comment).
class Rendezvous {
public:
    /// Limits.
    struct Settings {
        uint32_t maxSessions = 1024;   ///< Registered hosts at once; more are refused.
        uint32_t maxRelays = 256;      ///< Relayed connections at once (each holds two UDP ports); 0 = never relay.
        float sessionTimeout = 30.0f;  ///< Seconds without a keep-alive before a host's code is forgotten.
        float relayIdleTimeout = 60.0f; ///< Seconds without traffic before a relay is closed.
    };
    /// What it has done.
    struct Stats {
        uint32_t sessions = 0;        ///< Hosts registered now.
        uint32_t relays = 0;          ///< Relays open now.
        uint64_t introductions = 0;   ///< Clients introduced to a host since start().
        uint64_t packetsRelayed = 0;  ///< Datagrams forwarded through relays since start().
        uint64_t bytesRelayed = 0;    ///< Bytes forwarded through relays since start().
    };

    Rendezvous();
    ~Rendezvous();
    Rendezvous(const Rendezvous&) = delete;
    Rendezvous& operator=(const Rendezvous&) = delete;

    /// Listens on UDP `port` (all interfaces; 0 = any free port, see port()). False if the port can't be opened.
    bool start(uint16_t port, const Settings& settings);
    /// start() with the default Settings.
    bool start(uint16_t port) { return start(port, Settings{}); }
    /// Closes every socket and forgets every session.
    void stop();
    /// Whether start() succeeded and stop() hasn't been called.
    bool running() const;
    /// The port it listens on (0 when not running).
    uint16_t port() const;
    /// Handles every waiting datagram; first waits up to `waitMs` milliseconds
    /// for one (0 = don't wait). Call it in a loop.
    void poll(uint32_t waitMs = 0);
    /// Counters.
    Stats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace ve::net
