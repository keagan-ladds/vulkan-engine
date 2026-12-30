#pragma once

// What the editor's program does besides opening a window, and starting it again.

#include <filesystem>
#include <optional>

namespace veditor {

/// Runs `--new <folder> [name]` or `--package <folder> [out]` if that is what was asked for.
/// @return the program's exit code; nothing if it was neither
std::optional<int> runCommand(int argc, char** argv);
/// Starts this program again for another project (one per process: the asset folders are fixed
/// when the Engine starts).
/// @param argv0 the program's first argument
/// @return false if it can't be started
bool startAgain(const char* argv0, const std::filesystem::path& project);

} // namespace veditor
