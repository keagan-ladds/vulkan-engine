#pragma once

// =============================================================================
// GameProject - a game as a folder of assets and code (docs/29-game-projects.md):
//
//   MyGame/
//     game.veproject   name, start scene, window and renderer settings (JSON)
//     assets/          scenes/, models/, textures/, ... (asset paths start here)
//     code/            .cpp and .hpp: the game's components and objects (another folder: "code" in game.veproject)
//     shaders/         the game's own GLSL
//     .ve/             generated: build files, cooked assets, recovery (delete it any time)
//
// veditor opens and makes them; veplayer runs them.
// =============================================================================

#include "ve/core/Engine.hpp"
#include "ve/scene/Reflection.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <string>

namespace ve {

/// A game project on disk: its folder and what its game.veproject says.
struct GameProject {
    /// The project file's name in every project folder.
    static constexpr const char* kFileName = "game.veproject";

    std::filesystem::path folder;                 ///< The project's folder (absolute).
    std::string name = "My Game";                 ///< The game's name: window title, save folder, the packaged .exe.
    std::string startScene = "scenes/main.json";  ///< The scene opened first (an asset path).
    std::string codeFolder = "code";              ///< The folder with the game's C++ files, inside the project's.
    int width = 1600;                             ///< The game window's width in pixels (0: see DisplaySettings::width).
    int height = 900;                             ///< The game window's height in pixels (0: as width).
    WindowMode windowMode = WindowMode::Windowed; ///< How the game's window starts.
    bool effects = true;                          ///< Add the effects module's default passes (sky, fog, bloom...).
    /// Render passes switched on (true) or off (false), by RenderPass::name(): "Bloom", "Contact shadows"... Ones
    /// not listed are as the engine has them. vfx::addProjectEffects applies it.
    std::map<std::string, bool> passes;
    RendererSettings renderer;                    ///< The renderer's options (the project file holds those of videoSettings()).

    /// The project file.
    std::filesystem::path file() const { return folder / kFileName; }
    /// Where the game's assets are.
    std::filesystem::path assets() const { return folder / "assets"; }
    /// Where the game's C++ files are (may not exist: a game without code).
    std::filesystem::path code() const { return folder / codeFolder; }
    /// Where the game's own GLSL files are (may not exist).
    std::filesystem::path shaders() const { return folder / "shaders"; }
    /// Everything the tools generate; safe to delete.
    std::filesystem::path generated() const { return folder / ".ve"; }

    /// Opens a project: its folder or its project file.
    /// @param error why it couldn't be opened (missing, damaged, made by a newer engine)
    static std::optional<GameProject> open(const std::filesystem::path& path, std::string* error = nullptr);
    /// Makes a new project in `folder` (made if needed; it must be empty): the
    /// project file, a start scene with ground, light, a camera and a crate, and
    /// the folders above.
    /// @param error why it couldn't be made
    static std::optional<GameProject> create(const std::filesystem::path& folder, const std::string& name, std::string* error = nullptr);
    /// The settings in a project file's JSON, without a folder (a packaged game carries its own).
    static GameProject fromJson(const Json& settings);
    /// Those settings as JSON (what a new project file holds).
    Json toJson() const;
    /// Writes the project file. Settings in it this version doesn't know are kept.
    bool save(std::string* error = nullptr) const;

    /// How to start the Engine for this project: its window, renderer settings,
    /// asset folder and cook cache.
    EngineConfig config() const;

    /// A small lit scene (ground, sun, camera, a crate that falls) as scene file JSON, with new object ids.
    static Json starterScene();
};

} // namespace ve
