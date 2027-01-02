#pragma once

// What the editor remembers between runs: the projects opened last, and whether agents may use it.

#include <filesystem>
#include <vector>

namespace veditor {

/// The folder of the editor's own settings: per user, or VEDITOR_SETTINGS_DIR.
std::filesystem::path settingsFolder();
/// Project folders, last opened first. Ones that are gone are left out.
std::vector<std::filesystem::path> recentProjects();
/// Puts a project at the top of the list (at most 12 are kept).
void rememberProject(const std::filesystem::path& folder);
/// Takes a project off the list (its files stay).
void forgetProject(const std::filesystem::path& folder);

/// Whether programs of this user may work the editor over MCP (docs/30-ai-agents.md): what
/// allowAgents() said, or VEDITOR_MCP=1 / 0. Off until somebody turns it on.
bool agentsAllowed();
/// Turns that on or off for this user. Editors that are open notice within a second or two.
/// @return false if it can't be written
bool allowAgents(bool allow);

} // namespace veditor
