#pragma once

// The window shown when no project is given: recent projects, open, new.

#include <filesystem>
#include <optional>

class QString;

namespace veditor {

/// Asks for a project (waits for the answer).
/// @param message shown at the top (why the last project couldn't be opened; "" = nothing)
/// @return its folder, or nothing if the window was closed
std::optional<std::filesystem::path> chooseProject(const QString& message);

} // namespace veditor
