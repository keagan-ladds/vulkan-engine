#pragma once

// The window shown when no project is given: new, open, recent projects.

#include <filesystem>
#include <optional>
#include <string>

namespace veditor {

/// Runs the start window until a project is chosen or it's closed.
/// @param message shown at the top (why the last project couldn't be opened; "" = nothing)
/// @return the chosen project's folder, nothing if the window was closed
std::optional<std::filesystem::path> runHub(const std::string& message);

} // namespace veditor
