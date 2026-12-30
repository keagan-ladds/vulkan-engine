#pragma once

// The open project in the editor: its menus, its code (built and replaced while
// you work), Play, and what is written down in case the editor dies.

#include "CodeBuild.hpp"
#include "GameRun.hpp"
#include "Package.hpp"
#include "ProjectSettings.hpp"

#include <ve/app/GameModule.hpp>
#include <ve/app/GameProject.hpp>
#include <ve/core/Event.hpp>
#include <ve/editor/Editor.hpp>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace veditor {

/// A mistake the game's code made while running in the editor.
struct CaughtFault {
    ve::Fault fault;
    std::string object; ///< whose code it was ("" = the GameModule)
    int count = 1;      ///< how often in a row
};

/// One open project. Made after the Engine, gone before it.
class Session {
public:
    Session(ve::GameProject project, ve::Engine& engine);

    std::optional<std::filesystem::path> next; ///< The project to open after this one.
    bool playInWindow = true;                  ///< Play runs the game in its own process (else in the editor).

    /// The editor ends normally: nothing to recover next time.
    void close();
    /// Starts the game the way playInWindow says.
    void play();

    const CodeBuild& build() const { return m_build; }             ///< The code's builds.
    const GameRun& game() const { return m_game; }                 ///< The game in its own process.
    void stopGame() { m_game.stop(); }                             ///< Ends that game.
    int codeVersion() const { return m_code.version(); }           ///< How many times code was loaded.
    const std::string& codeError() const { return m_code.error(); } ///< Why the last load failed.
    const std::vector<CaughtFault>& faults() const { return m_faults; } ///< Caught since the code was loaded.
    /// The code that was loading when the editor died last time waits for a change or loadAnyway().
    bool safeStart() const { return !m_blocked.empty(); }
    void loadAnyway() { m_blocked.clear(); }                       ///< Loads it after all.
    /// A scene that wasn't saved when the editor died last time waits for an answer.
    bool canRecover() const { return m_recovery.is_object(); }
    /// Opens it (as unsaved changes) or throws it away.
    void recover(bool open);
    /// Writes code/<name>.cpp with an empty component and opens it.
    /// @return false if the name can't be used
    bool newComponent(const std::string& name);
    /// Selects the scene's own sky, clouds and fog (vfx::SceneEnvironment), adding it to a scene without one (undoable).
    void editEnvironment();

    ve::GameProject& project() { return m_project; }         ///< The project and its settings.
    ProjectSettings& settings() { return m_settings; }       ///< Game > Project settings.

private:
    void update();
    void loadCode();
    void openStartScene();
    void switchTo(const std::filesystem::path& folder);
    void writeRecovery();
    void writeEditorFiles();
    void drawFileMenu();
    void drawMenus();
    void drawPanels();
    void drawProblems();
    void drawPopups();
    std::filesystem::path recoveryFile() const { return m_project.generated() / "recovery" / "scene.json"; }
    std::filesystem::path loadingMark() const { return m_project.generated() / "recovery" / "loading-code.json"; }

    ve::GameProject m_project;
    ve::Engine& m_engine;
    ve::Editor& m_editor;
    ProjectSettings m_settings;
    ve::GameCode m_code;
    CodeBuild m_build;
    GameRun m_game;
    Package m_package;
    ve::Subscription m_shaderEvents;
    std::vector<BuildMessage> m_shaderErrors;
    std::string m_shaderFile; ///< the shader m_shaderErrors are about
    std::vector<CaughtFault> m_faults;
    std::filesystem::path m_loaded;  ///< the module in use
    std::filesystem::path m_blocked; ///< safeStart()
    std::filesystem::path m_wanted;  ///< the module being loaded between frames
    ve::Json m_recovery;             ///< {scene, path} of the last session
    bool m_opened = false;           ///< the start scene was opened
    bool m_panel = false;            ///< the Code window is open
    bool m_askName = false;          ///< open the New component question
    int m_seenBuilds = 0;            ///< builds already reported
    int m_markFrames = 0;            ///< frames until the loading mark goes (0 = none)
    ve::Editor::Mode m_mode = ve::Editor::Mode::Edit;
    std::chrono::steady_clock::time_point m_nextRecovery{};
    char m_name[64] = "NewComponent";
};

} // namespace veditor
