#pragma once

#include <filesystem>
#include <optional>

struct SDL_Window;

namespace veditor {

/// Whether this system has a folder dialog (Windows); elsewhere the path is typed.
bool hasFolderDialog();
/// Asks for a folder with the system's dialog (waits for it).
/// @param owner the window it belongs to
/// @param start the folder shown first
/// @return nothing if it was cancelled
std::optional<std::filesystem::path> pickFolder(SDL_Window* owner, const std::filesystem::path& start);

} // namespace veditor
