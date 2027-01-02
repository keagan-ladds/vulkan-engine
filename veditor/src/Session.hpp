#pragma once

// The open project in the editor, without its windows (veditor/qt): its code (built and replaced while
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
#include <utility>
#include <vector>

namespace veditor {

/// A mistake the game's code made while running in the editor.
struct CaughtFault {
    ve::Fault fault;
    std::string object; ///< whose code it was ("" = the GameModule)
    int count = 1;      ///< how often in a row
};

/// One line of the list of what is wrong: builds, shaders, mistakes of the running code, a game that stopped.
struct Problem {
    bool error = true;               ///< Else a warning.
    std::string where;               ///< "Player.cpp:12", or the object it happened in ("" = nowhere).
    std::string text;                ///< What is wrong.
    std::filesystem::path file;      ///< The source to open ("" = none).
    int line = 0;                    ///< The line in it (0 = none).
    std::vector<std::string> details; ///< More lines below it (the calls that led to a crash).
    bool operator==(const Problem&) const = default;
};

/// What is going on besides editing.
struct Activity {
    /// What kind.
    enum class Kind { None, Working, Failed, Playing };
    Kind kind = Kind::None; ///< None: `text` is empty.
    std::string text;       ///< For people.
};

/// One open project. Made after the Engine, gone before it.
class Session {
public:
    /// @param host the questions the program's interface asks (EditorHost::askUnsaved, askScenePath); the rest is filled in here
    Session(ve::GameProject project, ve::Engine& engine, ve::EditorHost host);

    std::optional<std::filesystem::path> next; ///< The project to open after this one.
    bool leftAlone = false; ///< closeUnsaved() was called: close() has nothing more to do.

    /// The editor ends normally: nothing to recover next time.
    void close();
    /// The editor ends without anybody there to ask about unsaved changes: the next start offers them.
    void closeUnsaved();
    /// Starts the game in a window and a process of its own, where nothing it does can hurt the
    /// editor (Editor::play() plays in the editor's view). Needs GameRun::available().
    void playStandalone();

    const CodeBuild& build() const { return m_build; }             ///< The code's builds.
    const GameRun& game() const { return m_game; }                 ///< The game in its own process.
    void rebuildCode() { m_build.rebuild(); }                      ///< Builds the code again now.
    const Package& package() const { return m_package; }           ///< The game being packaged, or packaged last.
    /// Makes the game to give away, once unsaved changes are dealt with.
    void packageGame();
    /// The game starts with the open scene from now on (saved in the project).
    void startWithOpenScene();
    /// Closes this project and opens another, once unsaved changes are dealt with.
    void switchTo(const std::filesystem::path& folder);
    /// Whether somebody should see the Code panel now: an error came up. True once for each.
    bool takeCodeNotice() { return std::exchange(m_codeNotice, false); }
    std::vector<Problem> problems() const;                         ///< What is wrong now, the newest build's messages first.
    Activity activity() const;                                     ///< Building, packaging, playing; or that the code doesn't build.
    std::string codeState() const;                                 ///< How the code's build is, for people.
    /// The scene of the last session waits for recover(), and the start scene is open: ask now.
    bool askRecovery() const;
    bool opened() const { return m_opened; }                       ///< The project's first scene was opened, or is loading.
    /// Whether the newest code is built (or failed to) and in use.
    /// @param looks the build's unchangedLooks() at a time before which every change of the code counts
    bool codeSettled(uint32_t looks) const;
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
    /// The scene file that scene belongs to ("" = a new scene).
    std::string recoveredScene() const { return m_recovery.is_object() ? m_recovery.value("path", std::string()) : std::string(); }
    /// Writes code/<name>.cpp with an empty component and opens it.
    /// @return false if the name can't be used
    bool newComponent(const std::string& name);
    /// Selects the scene's own sky, clouds and fog (vfx::SceneEnvironment), adding it to a scene without one (undoable).
    void editEnvironment();

    ve::GameProject& project() { return m_project; }         ///< The project and its settings.
    ProjectSettings& settings() { return m_settings; }       ///< Game > Project settings.

private:
    void update();
    void showCodeState(); ///< Says so when what is played isn't the newest code.
    void loadCode();
    void openStartScene();
    bool unsaved() const; ///< The scene or a data file has changes that aren't written.
    void writeRecovery();
    void writeEditorFiles();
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
    bool m_codeNotice = false;       ///< takeCodeNotice()
    int m_seenBuilds = 0;            ///< builds already reported
    int m_markFrames = 0;            ///< frames until the loading mark goes (0 = none)
    ve::Editor::Mode m_mode = ve::Editor::Mode::Edit;
    std::chrono::steady_clock::time_point m_lastFrame{}; ///< while the game runs: 30 frames a second are enough here
    std::chrono::steady_clock::time_point m_nextRecovery{};
};

} // namespace veditor
