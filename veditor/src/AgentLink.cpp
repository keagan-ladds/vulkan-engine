#include "AgentLink.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <random>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cstdlib>
#include <signal.h>
#endif

namespace veditor {

namespace fs = std::filesystem;
using Json = nlohmann::json;

fs::path agentLinkFile(const fs::path& project) { return project / ".ve" / "mcp.json"; }

bool writeAgentLink(const fs::path& project, const AgentLink& link)
{
    const fs::path file = agentLinkFile(project);
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path part = file;
    part += ".tmp";
    {
        std::ofstream out(part, std::ios::binary);
        fs::permissions(part, fs::perms::owner_read | fs::perms::owner_write, ec); // (before there is anything in it)
        out << Json{{"pipe", link.pipe}, {"token", link.token}, {"process", link.process}, {"headless", link.headless}}.dump() << '\n';
        if (!out.flush()) return false;
    }
    fs::rename(part, file, ec);
    return !ec;
}

std::optional<AgentLink> readAgentLink(const fs::path& project)
{
    std::ifstream in(agentLinkFile(project), std::ios::binary);
    if (!in) return std::nullopt;
    const Json j = Json::parse(in, nullptr, false);
    if (!j.is_object()) return std::nullopt;
    AgentLink link;
    try {
        link = {j.value("pipe", ""), j.value("token", ""), j.value("process", int64_t(0)), j.value("headless", false)};
    } catch (const Json::exception&) {
        return std::nullopt;
    }
    // A project can come from anywhere: its file mustn't lead to another computer's pipe, or another file.
    const auto plain = [](unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '-'; };
    if (link.pipe.size() > 100 || !std::all_of(link.pipe.begin(), link.pipe.end(), plain)) return std::nullopt;
    if (!link.pipe.empty() && link.pipe.rfind("veditor-", 0) != 0) return std::nullopt;
    return link;
}

bool programRuns(int64_t process)
{
#ifdef _WIN32
    HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, DWORD(process));
    const bool there = handle && WaitForSingleObject(handle, 0) == WAIT_TIMEOUT;
    if (handle) CloseHandle(handle);
    return there;
#else
    return process > 0 && kill(pid_t(process), 0) == 0;
#endif
}

std::string randomToken(size_t bytes)
{
    static const char* digits = "0123456789abcdef";
    std::random_device random; // (the system's own source)
    std::string out;
    while (out.size() < bytes * 2) {
        const unsigned value = random();
        for (int i = 0; i < 8 && out.size() < bytes * 2; ++i) out += digits[value >> (i * 4) & 15u];
    }
    return out;
}

std::string agentPipePath(const std::string& name)
{
#ifdef _WIN32
    return "\\\\.\\pipe\\" + name;
#else
    const char* folder = std::getenv("TMPDIR"); // (where Qt puts them)
    return std::string(folder && *folder ? folder : "/tmp") + "/" + name;
#endif
}

} // namespace veditor
