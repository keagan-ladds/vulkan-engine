#pragma once

// =============================================================================
// EffectWindow - the effect editor: one effect file on a small stage, its
// layers on a timeline below, its values on the right (docs/31-effect-files.md).
//
// A program of its own beside the editor, started by it for an effect file. It
// has no scene editor in it: the stage is made in code (EffectStage), and the
// only files it writes are effects.
// =============================================================================

#include "EffectSession.hpp"
#include "EffectStage.hpp"
#include "Fields.hpp"
#include "OneWindow.hpp"

#include <ve/app/GameModule.hpp>
#include <ve/app/GameProject.hpp>
#include <ve/core/Jobs.hpp>

#include <QMainWindow>

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QComboBox;
class QLabel;
class QSplitter;
class QToolButton;

namespace veditor {

class Viewport;

/// The effect editor's window.
class EffectWindow : public QMainWindow, public FieldHost {
public:
    /// @param viewport the engine's window; this one owns it from now on
    /// @param claim the project's claim, which other effect editors pass files to
    EffectWindow(ve::Engine& engine, ve::GameProject project, Viewport* viewport, OneWindow& claim);
    ~EffectWindow() override;

    ve::Engine& engine() { return m_engine; }              ///< The engine.
    const ve::GameProject& project() const { return m_project; } ///< The project whose effects these are.
    EffectSession& session() { return m_session; }         ///< The open effect.
    EffectStage& stage() { return m_stage; }               ///< What is round it.

    /// Opens an effect file. Changes of the one before stay until the program ends, which asks about them.
    /// @param path an asset path
    void open(const std::string& path);
    /// Makes a new effect file and opens it.
    /// @param path an asset path, "effects/spark.effect"
    /// @param content what is in it; null = an empty effect
    /// @return false if there is one already, or it can't be written (which it says)
    bool create(const std::string& path, const ve::Json& content = nullptr);
    /// Writes the open effect's changes. @return false if it can't (which it says)
    bool save();
    /// Brings the title, the menus and the stage's buttons up to date; a few times a second by itself.
    void refresh();
    /// Shows a short message for some seconds.
    void showStatus(const std::string& text);
    /// Whether the project's code was loaded, for its own kinds of layers.
    bool codeLoaded() const { return m_code && m_code->loaded(); }

    /// Runs `update` after a frame of the engine, at most every `seconds`.
    void every(double seconds, std::function<void()> update) { m_updates.push_back({seconds, 0.0, std::move(update)}); }
    /// Runs one frame and what waits for one.
    /// @return false once the program should end
    bool frame();
    /// Lets go of what uses the engine. Before it ends.
    void release();

    /// Puts the window and the stage as they were last time.
    void restoreLayout();
    /// Remembers that for next time.
    void saveLayout();

    std::vector<std::string> assetsOf(const std::string& extensions) override;
    bool canGoTo(const std::string& path) const override;
    void goTo(const std::string& path, const QWidget* from) override;

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    struct Update {
        double seconds, last;
        std::function<void()> run;
    };
    void addMenus();
    QWidget* stageBar();
    void openAsked();
    void makeAsked(bool copy);
    bool askUnsaved();
    void updateCode();
    void updateAssets();

    ve::Engine& m_engine;
    ve::GameProject m_project;
    OneWindow& m_claim;
    EffectSession m_session;
    EffectStage m_stage;
    std::unique_ptr<ve::GameCode> m_code;
    std::filesystem::path m_module;   ///< the code in use, or that couldn't be loaded
    std::filesystem::path m_loading;  ///< waits for the next frame
    std::vector<Update> m_updates;
    std::vector<QAction*> m_needFile; ///< actions for an open effect
    QAction *m_saveAction = nullptr, *m_revertAction = nullptr, *m_undoAction = nullptr, *m_redoAction = nullptr;
    QSplitter *m_side, *m_below;
    QWidget *m_values, *m_timeline;
    QComboBox* m_light;
    QToolButton *m_ground, *m_wall, *m_water;
    QLabel *m_message, *m_speed;
    double m_messageUntil = 0.0, m_countedFrom = 0.0;
    int m_frames = 0;
    bool m_inFrame = false, m_ending = false;
    bool m_codeMissing = false;       ///< the project has code that nobody built for this program

    struct Files;
    std::shared_ptr<Files> m_scan;    ///< being read by a worker
    ve::jobs::Handle m_scanJob;
    std::vector<std::string> m_files; ///< every asset file, sorted
    double m_scanned = -1e9;
    bool m_filesWanted = true;
};

} // namespace veditor
