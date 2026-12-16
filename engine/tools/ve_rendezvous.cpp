// ve_rendezvous: the rendezvous / relay server for games behind NAT
// (ve::net::Rendezvous). Run it on a machine with a public address and point
// games at it with Network::Config::rendezvous or VE_RENDEZVOUS=<host>[:port].
//
//   ve_rendezvous [--port 7778] [--relays 256] [--no-relay] [--for <seconds>]
//
// Needs one UDP port open (the --port), plus the ephemeral UDP ports the OS
// hands out for relays. Logs a line per minute of sessions, relays and traffic.

#include <ve/core/Log.hpp>
#include <ve/net/Rendezvous.hpp>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
volatile std::sig_atomic_t g_stop = 0;
void onSignal(int)
{
    g_stop = 1;
}
} // namespace

int main(int argc, char** argv)
{
    uint16_t port = 7778;
    double runFor = 0.0;
    ve::net::Rendezvous::Settings settings;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        const bool hasValue = i + 1 < argc;
        if (!std::strcmp(a, "--port") && hasValue) port = uint16_t(std::atoi(argv[++i]));
        else if (!std::strcmp(a, "--relays") && hasValue) settings.maxRelays = uint32_t(std::atoi(argv[++i]));
        else if (!std::strcmp(a, "--no-relay")) settings.maxRelays = 0;
        else if (!std::strcmp(a, "--for") && hasValue) runFor = std::atof(argv[++i]);
        else {
            std::printf("usage: ve_rendezvous [--port 7778] [--relays 256] [--no-relay] [--for <seconds>]\n");
            return !std::strcmp(a, "--help") ? 0 : 2;
        }
    }
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    ve::net::Rendezvous server;
    if (!server.start(port, settings)) return 1;
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    auto lastReport = start;
    while (!g_stop) {
        server.poll(100);
        const auto now = Clock::now();
        if (runFor > 0.0 && std::chrono::duration<double>(now - start).count() > runFor) break;
        if (now - lastReport > std::chrono::seconds(60)) {
            lastReport = now;
            const auto s = server.stats();
            ve::log::info("Rendezvous: {} sessions, {} relays, {} introductions, {} KB relayed", s.sessions, s.relays, s.introductions, s.bytesRelayed / 1024);
        }
    }
    const auto s = server.stats();
    ve::log::info("Rendezvous: stopping ({} introductions, {} packets / {} KB relayed)", s.introductions, s.packetsRelayed, s.bytesRelayed / 1024);
    return 0;
}
