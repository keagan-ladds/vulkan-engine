#pragma once
// =============================================================================
// Internal to ve/net: the datagrams Transport and Rendezvous exchange (NAT
// punch-through and relay), and the shared ENet start-up count. Not part of
// the engine API; included only by ve/net/*.cpp.
//
// Every datagram: "VERZ", a type byte, a payload. Addresses are an IPv4
// address as ENet stores it (4 bytes, network order) and a port (2 bytes,
// little-endian).
//   R code             host -> server   register / keep alive (every 2 s)
//   r ip port          server -> host   registered; how the server sees you
//   U code             host -> server   unregister (closing)
//   J code             client -> server ask to join (resent until answered)
//   j ip port relay    server -> client the host's address, your relay port
//   I ip port relay    server -> host   a client's address, your relay port
//   e message          server -> client no such session / relay full
//   P                  anyone           punch: opens a NAT mapping, ignored
// =============================================================================

#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <enet/enet.h>

namespace ve::net::wire {

inline constexpr uint8_t kMagic[4] = {'V', 'E', 'R', 'Z'}; ///< First four bytes of every rendezvous datagram.
inline constexpr uint16_t kDefaultServerPort = 7778;       ///< The rendezvous server's port unless told otherwise.
inline constexpr size_t kMaxCode = 64;                     ///< Longest session code (bytes).

/// Datagram types (the byte after the magic).
enum class Type : uint8_t {
    Register = 'R',
    Registered = 'r',
    Unregister = 'U',
    Join = 'J',
    Joined = 'j',
    Introduce = 'I',
    Error = 'e',
    Punch = 'P',
};

/// Builds one datagram.
struct Packet {
    std::vector<uint8_t> bytes; ///< The datagram so far.
    /// Starts a datagram of type `t`.
    explicit Packet(Type t) : bytes(kMagic, kMagic + 4) { bytes.push_back(uint8_t(t)); }
    /// Appends a length-prefixed string (at most 255 bytes).
    Packet& str(const std::string& s)
    {
        const size_t n = std::min<size_t>(s.size(), 255);
        bytes.push_back(uint8_t(n));
        bytes.insert(bytes.end(), s.begin(), s.begin() + std::ptrdiff_t(n));
        return *this;
    }
    /// Appends a port (little-endian).
    Packet& port(uint16_t p)
    {
        bytes.push_back(uint8_t(p & 0xff));
        bytes.push_back(uint8_t(p >> 8));
        return *this;
    }
    /// Appends an address (IPv4, then port).
    Packet& address(const ENetAddress& a)
    {
        uint8_t ip[4];
        std::memcpy(ip, &a.host, 4);
        bytes.insert(bytes.end(), ip, ip + 4);
        return port(a.port);
    }
};

/// Reads one datagram (any read past the end fails the reader).
struct Reader {
    std::span<const uint8_t> data; ///< The datagram.
    size_t at = 5;                 ///< Read position (after magic and type).
    bool ok = true;                ///< False once a read ran past the end.
    /// Reads a length-prefixed string.
    std::string str()
    {
        if (at >= data.size()) return ok = false, std::string();
        const size_t n = data[at++];
        if (at + n > data.size()) return ok = false, std::string();
        std::string s(reinterpret_cast<const char*>(data.data() + at), n);
        at += n;
        return s;
    }
    /// Reads a port.
    uint16_t port()
    {
        if (at + 2 > data.size()) return ok = false, uint16_t(0);
        const uint16_t p = uint16_t(data[at] | (data[at + 1] << 8));
        at += 2;
        return p;
    }
    /// Reads an address.
    ENetAddress address()
    {
        ENetAddress a{};
        if (at + 4 > data.size()) return ok = false, a;
        std::memcpy(&a.host, data.data() + at, 4);
        at += 4;
        a.port = port();
        return a;
    }
};

/// The type of a rendezvous datagram, or nullopt for anything else (ENet's own packets).
inline std::optional<Type> typeOf(std::span<const uint8_t> d)
{
    if (d.size() < 5 || std::memcmp(d.data(), kMagic, 4) != 0) return std::nullopt;
    return Type(d[4]);
}

/// Whether two addresses are the same endpoint.
inline bool same(const ENetAddress& a, const ENetAddress& b)
{
    return a.host == b.host && a.port == b.port;
}

/// An ENetBuffer over `n` bytes at `d` (its field order differs between platforms).
inline ENetBuffer buffer(void* d, size_t n)
{
    ENetBuffer b{};
    b.data = d;
    b.dataLength = n;
    return b;
}

/// Sends a datagram from `socket` to `to`.
inline void send(ENetSocket socket, const ENetAddress& to, const std::vector<uint8_t>& bytes)
{
    ENetBuffer b = buffer(const_cast<uint8_t*>(bytes.data()), bytes.size());
    enet_socket_send(socket, &to, &b, 1);
}

/// "1.2.3.4:5678" for logs.
inline std::string toString(const ENetAddress& a)
{
    char ip[64] = "?";
    enet_address_get_host_ip(&a, ip, sizeof(ip));
    return std::string(ip) + ":" + std::to_string(a.port);
}

/// Parses "host[:port]" (`defaultPort` without one). False if the host name doesn't resolve.
inline bool resolve(const std::string& spec, uint16_t defaultPort, ENetAddress& out)
{
    const size_t colon = spec.rfind(':');
    const std::string name = colon == std::string::npos ? spec : spec.substr(0, colon);
    out = {};
    if (enet_address_set_host(&out, name.c_str()) != 0) return false;
    out.port = colon == std::string::npos ? defaultPort : uint16_t(std::atoi(spec.c_str() + colon + 1));
    return true;
}

/// Counts ENet users: enet_initialize on the first, enet_deinitialize after the last (Transport.cpp).
bool acquireEnet();
/// Releases one acquireEnet().
void releaseEnet();

} // namespace ve::net::wire
