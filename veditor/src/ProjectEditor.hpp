#pragma once

// One open project: the engine's editor with the project's files, menus and scenes.

#include <ve/app/GameProject.hpp>

#include <filesystem>
#include <optional>

namespace veditor {

/// Runs the editor on a project until it's closed.
/// @return another project to open next, nothing to end the program
std::optional<std::filesystem::path> runProject(ve::GameProject project);

} // namespace veditor
