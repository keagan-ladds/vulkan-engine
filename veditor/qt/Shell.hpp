#pragma once

// =============================================================================
// Shell - the editor's main window, and where everything in it is registered.
//
// A feature adds panels, commands and inspector parts here and gets the rest
// from it: docking, menus, the toolbar, shortcuts, a remembered layout. The
// built-in ones (Commands.cpp, HierarchyPanel.cpp, InspectorPanel.cpp) are made
// the same way. A new feature is a function in its own file:
//
//   void addStatistics(veditor::Shell& shell)
//   {
//       shell.addPanel({.id = "statistics", .title = "Statistics", .area = Area::Bottom,
//                       .make = [](Shell& s) { return new StatisticsPanel(s); }});
//       shell.addCommand({.id = "statistics.reset", .menu = "View", .text = "Reset statistics",
//                         .run = [&shell] { ... }});
//   }
//
// called from addBuiltins() (Commands.cpp). AI agents reach both without more
// code (docs/33-ai-agents.md); a widget that paints itself is the exception:
// give it an object name, and it gets the mouse from them.
// =============================================================================

#include "Fields.hpp"

#include <ve/editor/Editor.hpp>
#include <ve/scene/Reflection.hpp>

#include <QSize>
#include <QHash>
#include <QKeySequence>
#include <QMainWindow>
#include <QString>

#include <functional>
#include <memory>
#include <map>
#include <string>
#include <vector>

class QAction;
class QLabel;
class QMenu;
class QToolBar;

namespace ads {
class CDockManager;
class CDockWidget;
} // namespace ads

namespace veditor {

class Form;
class Session;
class Shell;
class Viewport;

/// Where a panel goes until the user moves it.
enum class Area {
    Left, Right, Bottom, Center,
    LeftBottom, ///< below the ones on the left
    Window, ///< a window of its own, closed until it is asked for
};

/// What a command does instead while a panel has the keyboard ("edit.undo" in the World Builder).
struct OwnCommand {
    QString id;                     ///< The command's.
    std::function<void()> run;      ///< Does it.
    std::function<bool()> enabled;  ///< Whether it can be done now (empty: always).
};

/// A dockable part of the window.
struct Panel {
    QString id;               ///< Names it in the saved layout: never change it.
    QString title;            ///< On its tab, and in the Window menu.
    Area area = Area::Left;   ///< Where it goes at first (a tab next to what is there already).
    std::function<QWidget*(Shell&)> make; ///< Makes its contents, once.
    bool closable = true;     ///< Whether the user can close it.
    QSize size{560, 640};     ///< Of an Area::Window, the first time.
    std::vector<OwnCommand> commands; ///< What is different while it has the keyboard.
};

/// Something the user can do: a menu item, with a shortcut and a place on the toolbar if it has them.
struct Command {
    QString id;               ///< Unique, "scene.save".
    QString menu;             ///< The menu it is in, "File"; "Create/Light" = a menu inside it; "" = none.
    QString text;             ///< What it's called.
    QString tip;              ///< More about it, shown over its toolbar button ("" = the text).
    QKeySequence shortcut;    ///< Works anywhere in the window (none: empty).
    QString icon;             ///< An icon's name (Theme.hpp); with one it is on the toolbar too.
    bool separator = false;   ///< A line before it, in the menu and on the toolbar.
    std::function<void()> run;       ///< Does it.
    std::function<bool()> enabled;   ///< Whether it can be done now (empty: always).
    std::function<bool()> checked;   ///< Whether it's on, for something that is switched (empty: it isn't).
    std::function<QString()> label;  ///< Its text now, if that changes ("Undo Move").
    std::function<void(QMenu&)> fill; ///< Instead of run: a menu filled each time it opens. It needs no id.
};

/// More for the inspector to show under a class or component, made when an object with it is selected.
/// @param objects what is selected, the active one last
/// @return the widget, or null for nothing
using InspectorPart = std::function<QWidget*(Shell& shell, const std::vector<ve::GameObject*>& objects)>;

/// Tools for what is selected: rows in the Tools panel. For anything that works with the mouse in the view
/// or changes an object in ways its fields don't.
struct ToolPart {
    /// Adds its rows for an object; nothing if it has none for it. Look components up each time
    /// a row is used: an undo makes them again.
    std::function<void(Shell& shell, ve::GameObject& object, Form& form)> fill;
    /// What the rows depend on, as text: another one and they are made again (empty: they never change).
    std::function<std::string(Shell& shell, ve::GameObject& object)> state;
};

/// The editor's main window.
class Shell : public QMainWindow, public FieldHost {
public:
    /// @param viewport the engine's window; the shell owns it from now on
    Shell(ve::Engine& engine, Session& session, Viewport* viewport);
    ~Shell() override;

    ve::Engine& engine() { return m_engine; }      ///< The engine.
    ve::Editor& editor();                          ///< The scene being edited: selection, undo, files.
    Session& session() { return m_session; }       ///< The open project: its code, Play, packaging.
    Viewport& viewport() { return *m_viewport; }   ///< The engine's window.

    /// Adds a panel. Before restoreLayout().
    void addPanel(Panel panel);
    /// Adds a command. Menus and the toolbar show them in the order they were added.
    void addCommand(Command command);
    /// Adds to the inspector below the fields of a class or component.
    /// @param type its registered name ("Terrain")
    void addInspectorPart(const std::string& type, InspectorPart part) { m_parts[type].push_back(std::move(part)); }
    /// What was added for a class or component.
    const std::vector<InspectorPart>& inspectorParts(const std::string& type) { return m_parts[type]; }
    /// Adds tools for a kind of object to the Tools panel.
    void addTools(ToolPart part) { m_tools.push_back(std::move(part)); }
    /// What was added.
    const std::vector<ToolPart>& tools() const { return m_tools; }
    /// Runs `update` after a frame of the engine, at most every `seconds`, while `owner` exists.
    void every(double seconds, QObject* owner, std::function<void()> update);

    /// Every command that was added, submenus filled as they open (Command::fill) included.
    const std::vector<Command>& commands() const { return m_commands; }
    /// Every panel that was added.
    const std::vector<Panel>& panels() const { return m_panels; }
    /// The contents of a panel, or null.
    QWidget* panel(const QString& id) const;
    /// Has asset files of a kind opened somewhere else than in the Asset panel.
    /// @param extension ".effect"
    /// @param open called with the asset path of one the user opens
    void setOpener(const std::string& extension, std::function<void(const std::string& path)> open) { m_openers[extension] = std::move(open); }
    /// Shows the user the place an asset file is edited in: what setOpener() was given, or the Asset panel.
    /// @param path an asset path
    void showEditorOf(const std::string& path);
    std::vector<std::string> assetsOf(const std::string& extensions) override;
    bool canGoTo(const std::string& path) const override;
    void goTo(const std::string& path, const QWidget* from) override;
    /// Opens a panel and brings it to the front.
    void showPanel(const QString& id);
    /// Whether a panel can be seen: open, and not behind another tab.
    bool panelVisible(const QString& id) const;
    /// The menu or list that is open over the windows, or null. Also one that isn't on the screen, in a run without a window: Qt doesn't count those.
    static QWidget* openPopup();
    /// Shows a panel, or closes it if it is shown: its entry in the Window menu.
    void togglePanel(const QString& id);
    /// A command's action (menus, buttons), or null.
    QAction* action(const QString& id) const { return m_actions.value(id); }

    /// Puts the panels where they were last time, or where they belong the first time.
    void restoreLayout();
    /// Puts the panels back where they belong.
    void resetLayout();
    /// Remembers the layout for next time.
    void saveLayout();
    /// Makes a panel a window of its own (true) or puts it back into the main window.
    void floatPanel(const QString& id, bool floating);
    /// Whether a panel is a window of its own.
    bool panelFloating(const QString& id) const;

    /// Deletes every panel but the engine's window. Before the engine ends: they use it.
    void closePanels();

    /// Runs one frame and what waits for one.
    /// @return false once the editor should end
    bool frame();
    /// Refreshes texts, checks and what is enabled. Done several times a second.
    void refreshCommands();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    QMenu* menuFor(const QString& path);
    /// Gives the docked panels their default shares of the window.
    void defaultSizes();
    /// Adds a panel's switch to the Window menu.
    void addToWindowMenu(QAction* action);
    const OwnCommand* ownCommand(const QString& id) const;
    ads::CDockWidget* dock(const QString& id) const;

    ve::Engine& m_engine;
    Session& m_session;
    Viewport* m_viewport;
    ads::CDockManager* m_docks;
    QToolBar* m_toolbar;
    QLabel *m_message, *m_activity, *m_scene, *m_speed;
    QHash<QString, QMenu*> m_menus;
    QHash<QString, QAction*> m_actions;
    bool m_playing = false; ///< the play button shows Stop
    std::vector<Command> m_commands;
    std::vector<Panel> m_panels;
    std::map<std::string, std::vector<InspectorPart>> m_parts;
    std::vector<ToolPart> m_tools;
    std::map<std::string, std::function<void(const std::string&)>> m_openers; ///< by extension
    struct Update {
        double seconds, last;
        QObject* owner;
        std::shared_ptr<std::function<void()>> run;
    };
    std::vector<Update> m_updates;
    QByteArray m_defaultLayout;
    bool m_inFrame = false, m_ending = false;
    int m_frames = 0;
    double m_countedFrom = 0.0;
};

/// Asks where to save a scene (waits for the answer).
/// @param suggested an asset path to start from
/// @return an asset path under scenes/, "" = cancelled
std::string askScenePath(Shell& shell, const std::string& suggested);
/// Asks where to save a file in the project's assets (waits for the answer).
/// @param title the question
/// @param suggested an asset path to start from
/// @param folder the folder of the assets it has to be in, "prefabs"; "" = any
/// @param extension what it ends in, ".prefab"
/// @return its asset path, "" = cancelled
std::string askAssetPath(Shell& shell, const QString& title, const std::string& suggested, const std::string& folder, const std::string& extension);
/// Asks what to do about unsaved changes (waits for the answer).
/// @param what the names of what has changes
ve::EditorHost::Unsaved askUnsaved(Shell& shell, const std::vector<std::string>& what);

/// Asks for a new data file's name and makes it with its usual values (waits for the answer).
/// @param extension its kind: ".material", ".biome", or any other of ve::TypeRegistry::assetTypes()
/// @param folder the folder of the assets to start in; "" = the kind's usual one
/// @return its asset path, "" = cancelled, or it can't be made (which it says)
std::string askNewAsset(Shell& shell, const std::string& extension, const std::string& folder = {});

/// Every built-in panel and command.
void addBuiltins(Shell& shell);
/// The tree of the scene's objects (HierarchyPanel.cpp).
void addHierarchy(Shell& shell);
/// The selection's fields (InspectorPanel.cpp).
void addInspector(Shell& shell);
/// The project's asset files (AssetsPanel.cpp).
void addAssets(Shell& shell);
/// Whether previewAsset can show this kind of file: a model, plant, grass, prefab or material.
/// @param path an asset path
bool canPreview(const std::string& path);
/// Shows an asset on its own in the Preview window (PreviewPanel.cpp).
/// @param path an asset path
void previewAsset(Shell& shell, const std::string& path);
/// Shows an asset: selected in the Assets panel, and open in the Asset panel if it is a file edited there.
/// @param path an asset path; one that isn't there gets a message
/// @param from the widget that asked: from the Asset panel, its Back button returns to the file open now
void goToAsset(Shell& shell, const std::string& path, const QWidget* from = nullptr);
/// Builds, problems and what the game printed (CodePanel.cpp).
void addCode(Shell& shell);
/// A material's, biome's or plant's values (AssetEditorPanel.cpp).
void addAssetEditor(Shell& shell);
/// Effect files open in the effect editor, a program of its own (EffectLinks.cpp).
void addEffects(Shell& shell);
/// The effect editor's file name, next to this program.
const char* effectEditorProgram();
/// What the mouse does in the view with a terrain, foliage, a spline (ToolsPanel.cpp).
void addTools(Shell& shell);
/// A river's heights from its source to its mouth (RiverPanel.cpp).
void addRiverProfile(Shell& shell);
/// One asset on its own, with its levels (PreviewPanel.cpp).
void addPreview(Shell& shell);
/// The land's map (WorldPanel.cpp). Nothing in a build without the world builder.
void addWorldBuilder(Shell& shell);
/// The project's settings (SettingsPanel.cpp).
void addSettings(Shell& shell);

} // namespace veditor
