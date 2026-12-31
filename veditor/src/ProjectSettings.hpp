#pragma once

// Game > Project settings: the window, the renderer's options and the effects
// of the whole game (game.veproject), put to use and saved. The panel that shows
// them is veditor/qt/SettingsPanel.cpp.

#include <ve/app/GameProject.hpp>

#include <string>

namespace ve {
class Engine;
}

namespace veditor {

/// The project's settings in the running editor.
class ProjectSettings {
public:
    ProjectSettings(ve::GameProject& project, ve::Engine& engine) : m_project(project), m_engine(engine) {}

    bool open = false; ///< Asks for the panel; it sets this back when it comes forward.

    /// Gives the running editor the project's settings and writes the project file.
    /// @return false if the file can't be written (error() says why)
    bool apply();
    /// Playing in the editor's view ended, which put the renderer back as it was before: changes made
    /// with apply() in the meantime are given to it again.
    void played();
    const std::string& error() const { return m_error; } ///< Why the last apply() couldn't write ("" = it did).

private:
    void use();
    ve::GameProject& m_project;
    ve::Engine& m_engine;
    std::string m_error;
    bool m_changed = false; ///< apply() was called since played()
};

} // namespace veditor
