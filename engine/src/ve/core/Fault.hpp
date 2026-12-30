#pragma once

// =============================================================================
// Fault - surviving, or at least explaining, mistakes in code that is still
// being written (a game project's module, docs/29-game-projects.md).
//
//   ve::Fault fault;
//   if (!ve::guarded([&] { object.update(dt); }, fault))
//       log::error("{}", fault.summary()); // "null pointer (read at 0x8) in Torch::update, Torch.cpp:42"
//
// guarded() catches C++ exceptions everywhere, and with MSVC also what the
// processor reports: bad pointers, division by zero, stack overflow. After one
// of those the code's destructors have not run: a lock it held stays locked.
// It can't catch abort(), heap corruption (Windows ends the program) or an
// endless loop: only another process contains those (veplayer), which writes
// a crash report on its way out (installCrashReport).
//
// While a debugger is attached guarded() catches nothing, so the debugger stops
// at the mistake itself.
// =============================================================================

#include <filesystem>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace ve {

/// What went wrong in guarded code, and where.
struct Fault {
    std::string what;               ///< "null pointer (read at 0x8)", or an exception's message.
    std::string function;           ///< The function it happened in ("Torch::update"), "" if unknown.
    std::string file;               ///< Its source file (full path), "" if unknown.
    int line = 0;                   ///< The line in `file` (0 = unknown).
    std::vector<std::string> stack; ///< The calls that led there, innermost first ("Torch::update, Torch.cpp:42").
    bool crash = false;             ///< Not a C++ exception: destructors were skipped, locks may still be held.

    /// All of it but the stack, in one line.
    std::string summary() const;
};

namespace detail {
bool guardedCall(void (*fn)(void*), void* argument, Fault& fault);
}

/// Runs fn(). False if it failed, with the reason in `fault`.
template <class Fn>
bool guarded(Fn&& fn, Fault& fault)
{
    using F = std::remove_reference_t<Fn>;
    return detail::guardedCall([](void* f) { (*static_cast<F*>(f))(); }, const_cast<void*>(static_cast<const void*>(&fn)), fault);
}

/// Whether a debugger is attached to this program (always false outside Windows).
bool debuggerAttached();
/// Source files under this folder are "the game's": of the calls on the stack,
/// Fault::function / file / line name the innermost one in it. Empty = any with a known line.
void setFaultSourceFolder(const std::filesystem::path& folder);

/// From now on a crash of this program writes `folder`/crash.json (a Fault) and
/// crash.dmp (Windows: Visual Studio opens it at the failing line), then ends it.
void installCrashReport(const std::filesystem::path& folder);
/// Writes the report for a fault guarded() caught, for a program that gives up on it.
void writeCrashReport(const Fault& fault);
/// The report in `folder`, if there is one.
std::optional<Fault> readCrashReport(const std::filesystem::path& folder);
/// What a program's exit code says about its end: "" for a normal one,
/// "access violation", "heap corruption" (which leaves no report)...
std::string describeExitCode(int code);

} // namespace ve
