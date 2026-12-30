#pragma once

// Game > Project settings: the window, the renderer's options and the effects
// of the whole game (game.veproject). Changes show in the editor at once and
// are saved when an edit ends.

#include <ve/app/GameProject.hpp>

#include <string>

namespace ve {
class Engine;
}

namespace veditor {

/// The Project settings window.
class ProjectSettings {
public:
    ProjectSettings(ve::GameProject& project, ve::Engine& engine) : m_project(project), m_engine(engine) {}

    bool open = false; ///< The window shows.

    /// Draws the window while `open`.
    void draw();
    /// Gives the running editor the project's settings and writes the project file.
    /// @return false if the file can't be written (error() says why)
    bool apply();
    const std::string& error() const { return m_error; } ///< Why the last apply() couldn't write ("" = it did).

private:
    void drawGame();
    void drawEffects();
    void drawRenderer();

    ve::GameProject& m_project;
    ve::Engine& m_engine;
    std::string m_error;
    bool m_edited = false;  ///< something changed that isn't applied yet
    bool m_restart = false; ///< something changed that waits for the next start
};

} // namespace veditor
