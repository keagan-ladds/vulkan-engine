#pragma once

#include "ve/app/GameProject.hpp"

#include <filesystem>
#include <functional>

namespace ve {

/// How runGame() starts a project's game.
struct GameRunOptions {
    /// A packaged game: its code is linked in, its assets and shaders are next
    /// to the program (data.vepak). Off: they're in the project's folder.
    bool packaged = false;
    std::filesystem::path module;        ///< The code to load, a game.dll ("" = none). Not for a packaged game.
    std::filesystem::path scene;         ///< The scene to start in instead of the project's (asset path or full path).
    std::function<void(Engine&)> setup;  ///< Runs before the code and the scene: vfx::addDefaultEffects.
};

/// Runs a project's game until its window closes: loads the code, then the
/// start scene behind a loading screen, then GameModule::sceneLoaded().
/// @return the program's exit code
int runGame(const GameProject& project, const GameRunOptions& options);

} // namespace ve
