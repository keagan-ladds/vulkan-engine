#include "ve/core/Log.hpp"

#include <cstdio>
#include <deque>
#include <mutex>
#include <set>
#include <string>

namespace ve::log {

namespace {

struct Kept {
    std::mutex mutex;
    std::deque<Line> lines;
    uint64_t count = 0;
};

// Never destroyed: threads and static objects still log while the program ends.
Kept& kept()
{
    static Kept* k = new Kept;
    return *k;
}

} // namespace

void write(Level level, std::string_view message)
{
    // ANSI colour codes: grey, default, yellow, red.
    const char* tag = "";
    switch (level) {
    case Level::Trace: tag = "\033[90m[trace]\033[0m "; break;
    case Level::Info:  tag = "\033[36m[info]\033[0m  "; break;
    case Level::Warn:  tag = "\033[33m[warn]\033[0m  "; break;
    case Level::Error: tag = "\033[31m[error]\033[0m "; break;
    }
    std::fprintf(stderr, "%s%.*s\n", tag, static_cast<int>(message.size()), message.data());
    Kept& k = kept();
    std::lock_guard lock(k.mutex);
    k.lines.push_back({++k.count, level, std::string(message)});
    if (k.lines.size() > 2000) k.lines.pop_front();
}

std::vector<Line> history(uint64_t after)
{
    Kept& k = kept();
    std::lock_guard lock(k.mutex);
    std::vector<Line> out;
    for (const Line& line : k.lines)
        if (line.number > after) out.push_back(line);
    return out;
}

void warnOnce(std::string_view message)
{
    static std::set<std::string, std::less<>> said;
    if (said.find(message) != said.end()) return;
    said.emplace(message);
    write(Level::Warn, message);
}

void infoOnce(std::string_view message)
{
    static std::set<std::string, std::less<>> said;
    if (said.find(message) != said.end()) return;
    said.emplace(message);
    write(Level::Info, message);
}

} // namespace ve::log
