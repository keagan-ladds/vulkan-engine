#pragma once

// =============================================================================
// Log - tiny logging facility built on std::format.
//
//   ve::log::info("Loaded {} meshes in {:.2f} ms", count, ms);
//   ve::log::warn(...);  ve::log::error(...);  ve::log::trace(...);
//
// Output goes to stderr with a coloured level tag, and the newest lines are kept
// (history()) for programs that show them. Swap the body of ve::log::write() to
// route logs elsewhere (file, in-game console...).
// =============================================================================

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ve::log {

enum class Level { Trace, Info, Warn, Error };

void write(Level level, std::string_view message);
/// Logs a warning the first time this exact message is seen (data errors that
/// would otherwise repeat every frame or on every rebuild).
void warnOnce(std::string_view message);
/// Logs an info line the first time this exact message is seen (hints).
void infoOnce(std::string_view message);

/// A line that was logged.
struct Line {
    uint64_t number = 0;       ///< The first one is 1; every line has a higher one than those before it.
    Level level = Level::Info; ///< How serious it is.
    std::string text;          ///< The message.
};
/// The newest lines, the oldest first. The last 2000 are kept. Any thread may ask.
/// @param after only lines with a higher number than this (0 = all that are kept)
std::vector<Line> history(uint64_t after = 0);

template <class... Args>
void trace(std::format_string<Args...> fmt, Args&&... args)
{
    write(Level::Trace, std::format(fmt, std::forward<Args>(args)...));
}
template <class... Args>
void info(std::format_string<Args...> fmt, Args&&... args)
{
    write(Level::Info, std::format(fmt, std::forward<Args>(args)...));
}
template <class... Args>
void warn(std::format_string<Args...> fmt, Args&&... args)
{
    write(Level::Warn, std::format(fmt, std::forward<Args>(args)...));
}
template <class... Args>
void error(std::format_string<Args...> fmt, Args&&... args)
{
    write(Level::Error, std::format(fmt, std::forward<Args>(args)...));
}

} // namespace ve::log
