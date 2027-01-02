// The menus and the toolbar.

#include "Picker.hpp"
#include "Session.hpp"
#include "Settings.hpp"
#include "Viewport.hpp"
#include "Shell.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Window.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/GameObject.hpp>
#include <ve/ui/UiLayer.hpp>

#include <QDesktopServices>
#include <QFileDialog>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QUrl>

namespace veditor {

namespace fs = std::filesystem;
using ve::Json;
using Mode = ve::Editor::Mode;

namespace {

QString text(const fs::path& path) { return QString::fromStdWString(path.wstring()); }

void openFolder(const fs::path& folder) { QDesktopServices::openUrl(QUrl::fromLocalFile(text(folder))); }

void addFile(Shell& shell)
{
    ve::Editor& ed = shell.editor();
    Session& session = shell.session();
    auto editing = [&ed, &shell] { return ed.mode() == Mode::Edit && !shell.engine().loading(); };
    shell.addCommand({.id = "scene.new", .menu = "File", .text = "New scene", .shortcut = QKeySequence::New, .run = [&ed] { ed.confirmUnsaved([&ed] { ed.newScene(); }); }, .enabled = editing});
    shell.addCommand({.id = "scene.open", .menu = "File", .text = "Open scene...", .shortcut = QKeySequence::Open,
                      .run = [&shell, &ed] {
                          if (const auto path = pickAsset(&shell, ed, "Open scene", ".json", ed.scenePath(), "scenes/")) ed.confirmUnsaved([&ed, p = *path] { ed.openScene(p); });
                      },
                      .enabled = editing});
    auto saveAs = [&shell, &ed] {
        if (const std::string path = askScenePath(shell, ed.scenePath()); !path.empty()) ed.saveScene(path);
    };
    shell.addCommand({.id = "scene.save", .menu = "File", .text = "Save scene", .shortcut = QKeySequence::Save, .icon = "save",
                      .run = [&ed, saveAs] { ed.scenePath().empty() ? saveAs() : void(ed.saveScene(ed.scenePath())); }, .enabled = editing});
    shell.addCommand({.id = "scene.saveAs", .menu = "File", .text = "Save scene as...", .shortcut = QKeySequence("Ctrl+Shift+S"), .run = saveAs, .enabled = editing});
    shell.addCommand({.id = "scene.start", .menu = "File", .text = "Start the game with this scene", .run = [&session] { session.startWithOpenScene(); },
                      .enabled = [&ed] { return !ed.scenePath().empty(); }, .checked = [&ed, &session] { return ed.scenePath() == session.project().startScene; }});
    shell.addCommand({.menu = "File", .text = "Open project", .separator = true, .fill = [&shell, &session](QMenu& menu) {
                          for (const fs::path& p : recentProjects())
                              if (p != session.project().folder) menu.addAction(text(p), [&session, p] { session.switchTo(p); });
                          menu.addSeparator();
                          menu.addAction("Browse...", [&shell, &session] {
                              const QString folder = QFileDialog::getExistingDirectory(&shell, "Open project", text(session.project().folder.parent_path()));
                              if (!folder.isEmpty()) session.switchTo(folder.toStdWString());
                          });
                      }});
    shell.addCommand({.id = "project.folder", .menu = "File", .text = "Show the project's folder", .run = [&session] { openFolder(session.project().folder); }});
    shell.addCommand({.id = "exit", .menu = "File", .text = "Exit", .separator = true, .run = [&shell] { shell.engine().window().requestClose(); }});
}

void addEdit(Shell& shell)
{
    ve::Editor& ed = shell.editor();
    auto selected = [&ed] { return ed.mode() == Mode::Edit && ed.selected() != nullptr; };
    shell.addCommand({.id = "edit.undo", .menu = "Edit", .text = "Undo", .tip = "Undo", .shortcut = QKeySequence::Undo, .icon = "undo", .separator = true, .run = [&ed] { ed.undo(); },
                      .enabled = [&ed] { return ed.mode() == Mode::Edit && !ed.undoLabel().empty(); }, .label = [&ed] { return QString::fromStdString("Undo " + ed.undoLabel()); }});
    shell.addCommand({.id = "edit.redo", .menu = "Edit", .text = "Redo", .tip = "Redo", .shortcut = QKeySequence("Ctrl+Y"), .icon = "redo", .run = [&ed] { ed.redo(); },
                      .enabled = [&ed] { return ed.mode() == Mode::Edit && !ed.redoLabel().empty(); }, .label = [&ed] { return QString::fromStdString("Redo " + ed.redoLabel()); }});
    shell.addCommand({.id = "edit.duplicate", .menu = "Edit", .text = "Duplicate", .shortcut = QKeySequence("Ctrl+D"), .separator = true, .run = [&ed] { ed.duplicateSelection(); }, .enabled = selected});
    // (Delete itself is a key of the hierarchy and the view: in a text field it deletes text.)
    shell.addCommand({.id = "edit.delete", .menu = "Edit", .text = "Delete\tDel", .run = [&ed] { ed.deleteSelection(); }, .enabled = selected});
    shell.addCommand({.id = "edit.group", .menu = "Edit", .text = "Group", .shortcut = QKeySequence("Ctrl+G"), .run = [&ed] { ed.groupSelection(); }, .enabled = selected});
    shell.addCommand({.id = "edit.selectAll", .menu = "Edit", .text = "Select all", .tip = "Everything the hierarchy lists", .shortcut = QKeySequence::SelectAll, .separator = true, .run = [&ed] { ed.selectAllVisible(); },
                      .enabled = [&ed] { return ed.mode() == Mode::Edit; }});
    shell.addCommand({.id = "edit.selectNone", .menu = "Edit", .text = "Select nothing", .run = [&ed] { ed.select(nullptr); }, .enabled = selected});
    shell.addCommand({.id = "edit.savePrefab", .menu = "Edit", .text = "Save as prefab...", .tip = "Makes a file to place again and again. Several objects are grouped first.", .separator = true,
                      .run = [&shell, &ed] {
                          const std::string path = askAssetPath(shell, "Save as prefab", ed.prefabPathFor(*ed.selected()), "prefabs", ".prefab");
                          if (path.empty() || !ed.selected()) return;
                          if (ve::GameObject* o = ed.selection().size() > 1 ? ed.groupSelection() : ed.selected()) ed.savePrefab(*o, path);
                      },
                      .enabled = [&ed] { return ed.mode() == Mode::Edit && ed.selected() && ed.selected()->persistent; }});
}

void addCreate(Shell& shell)
{
    ve::Editor& ed = shell.editor();
    auto editing = [&ed, &shell] { return ed.mode() == Mode::Edit && !shell.engine().loading(); };
    auto add = [&, editing](const QString& menu, const char* name, Json components, bool separator = false) {
        shell.addCommand({.id = QString("create.") + name, .menu = menu, .text = name, .separator = separator,
                          .run = [&ed, name, components] {
                              const glm::vec3 p = ed.placePoint();
                              Json j{{"type", "GameObject"}, {"name", name}, {"position", {p.x, p.y, p.z}}};
                              if (!components.empty()) j["components"] = components;
                              ed.createObject(j, nullptr, std::string("Create ") + name);
                          },
                          .enabled = editing});
    };
    auto one = [](const char* type, Json fields = Json::object()) { return Json::array({Json{{"type", type}, {"fields", std::move(fields)}}}); };
    add("Create", "Empty", Json::array());
    const char* shapes[] = {"Cube", "Sphere", "Cylinder", "Plane"};
    for (int i = 0; i < 4; ++i)
        add("Create/Shape", shapes[i], one("PrimitiveRenderer", {{"shape", i}, {"size", i == 3 ? Json{10.0f, 1.0f, 10.0f} : Json{1.0f, 1.0f, 1.0f}}}));
    add("Create/Light", "Point light", one("PointLight"));
    add("Create/Light", "Spot light", one("SpotLight"));
    add("Create/Light", "Directional light", one("DirectionalLight"));
    add("Create/Light", "Ambient probe", one("AmbientProbe"), true);
    add("Create/Light", "Reflection probe", one("ReflectionProbe"));
    add("Create/Light", "Reflection probe grid", one("ReflectionProbeGrid"));
    add("Create", "Camera", one("Camera"));
    for (const ve::CreatePreset& p : ve::Editor::createPresets())
        shell.addCommand({.id = "create." + QString::fromStdString(p.name), .menu = p.group.empty() ? QString("Create") : "Create/" + QString::fromStdString(p.group), .text = QString::fromStdString(p.name),
                          .tip = QString::fromStdString(p.tip), .run = [&ed, name = p.name] { ed.createPreset(name); }, .enabled = editing});
    auto place = [&, editing](const char* id, const char* text, const char* title, const char* extensions, bool separator) {
        shell.addCommand({.id = id, .menu = "Create", .text = text, .separator = separator,
                          .run = [&shell, &ed, title, extensions] {
                              if (const auto path = pickAsset(&shell, ed, title, extensions)) ed.placeAsset(*path, ed.placePoint());
                          },
                          .enabled = editing});
    };
    place("create.model", "Model...", "Add a model", ".gltf .glb", true);
    place("create.prefab", "Prefab...", "Add a prefab", ".prefab", false);
    // Every class that can be made, the project's own included.
    shell.addCommand({.menu = "Create", .text = "Object class", .separator = true, .fill = [&ed](QMenu& menu) {
                          std::map<std::string, std::vector<std::string>> groups;
                          for (const ve::TypeInfo* t : ve::TypeRegistry::get().all(false))
                              if (t->creatable && t->spawn && t->name != "GameObject") groups[t->category].push_back(t->name);
                          for (const auto& [group, names] : groups) {
                              QMenu* sub = menu.addMenu(QString::fromStdString(group));
                              for (const std::string& name : names)
                                  sub->addAction(QString::fromStdString(name), [&ed, name] {
                                      const glm::vec3 p = ed.placePoint();
                                      ed.createObject({{"type", name}, {"name", name}, {"position", {p.x, p.y, p.z}}}, nullptr, "Create " + name);
                                  });
                          }
                      }});
}

void addProject(Shell& shell)
{
    ve::Editor& ed = shell.editor();
    Session& session = shell.session();
    shell.addCommand({.id = "scene.environment", .menu = "Scene", .text = "Environment: sky, clouds, fog", .tip = "This scene's own, saved with it. Change it in the inspector.", .run = [&session] { session.editEnvironment(); }});
    auto builds = [&session] { return session.build().state() != CodeBuild::State::Unsupported; };
    shell.addCommand({.id = "code.new", .menu = "Code", .text = "New component...", .run = [&shell, &session] {
                          bool ok = false;
                          const QString name = QInputDialog::getText(&shell, "New component", "The name of its class (letters, digits, _):", QLineEdit::Normal, "NewComponent", &ok);
                          if (ok && !session.newComponent(name.toStdString())) QMessageBox::warning(&shell, "New component", "That name can't be used, or the project has such a file already.");
                      }});
    shell.addCommand({.id = "code.open", .menu = "Code", .text = "Open the project in VS Code", .run = [&session] { openSource(session.project().folder.generic_string() + "/", 0); }});
    shell.addCommand({.id = "code.build", .menu = "Code", .text = "Build again", .run = [&session] { session.rebuildCode(); }, .enabled = builds});
    shell.addCommand({.id = "code.window", .menu = "Code", .text = "Problems and output", .separator = true, .run = [&shell] { shell.showPanel("code"); }});

    auto running = [&ed, &session] { return session.game().running() || ed.mode() == Mode::Play; };
    shell.addCommand({.id = "game.play", .menu = "Game", .text = "Play", .tip = "Play here, with the scene as it is now. Stop puts everything back", .shortcut = QKeySequence("F2"), .icon = "play", .separator = true,
                      .run = [&shell, &ed, &session, running] {
                          if (!running()) {
                              ed.play();
                              shell.viewport().requestActivate(); // (the keys go to the game)
                              return;
                          }
                          session.stopGame();
                          ed.setMode(Mode::Edit);
                      },
                      .enabled = [&shell] { return !shell.engine().loading(); }, .checked = running, .label = [running] { return QString(running() ? "Stop" : "Play"); }});
    shell.addCommand({.id = "game.standalone", .menu = "Game", .text = "Play standalone", .tip = "Play in a window and a process of its own: nothing the game does can hurt the editor", .shortcut = QKeySequence("Shift+F2"), .icon = "playWindow",
                      .run = [&session] { session.playStandalone(); }, .enabled = [&shell, running] { return GameRun::available() && !shell.engine().loading() && !running(); }});
    shell.addCommand({.id = "game.settings", .menu = "Game", .text = "Project settings...", .tip = "The whole game's window, effects and renderer options", .separator = true, .run = [&shell] { shell.showPanel("settings"); }});
    shell.addCommand({.id = "game.package", .menu = "Game", .text = "Package the game", .tip = "One optimised program with its assets, in the project's builds folder.", .run = [&session] { session.packageGame(); },
                      .enabled = [&session, builds] { return builds() && !session.package().running(); }});
    shell.addCommand({.id = "game.showPackage", .menu = "Game", .text = "Show the package", .run = [&session] { openFolder(session.package().folder()); }, .enabled = [&session] { return session.package().ok(); }});
}

// Work of a session that ended badly. Not a modal question: the view stays alive behind it.
void addRecovery(Shell& shell)
{
    shell.every(0.5, &shell, [&shell, box = QPointer<QMessageBox>()]() mutable {
        Session& session = shell.session();
        if (!session.askRecovery()) {
            if (box) box->close();
            return;
        }
        if (box) return;
        const std::string scene = session.recoveredScene();
        box = new QMessageBox(QMessageBox::Question, "Unsaved work", "The editor didn't end normally last time. Changes to " + QString::fromStdString(scene.empty() ? "a new scene" : scene) + " weren't saved.", QMessageBox::NoButton, &shell);
        box->setObjectName("recovery");
        box->setAttribute(Qt::WA_DeleteOnClose);
        if (shell.testAttribute(Qt::WA_DontShowOnScreen)) box->setAttribute(Qt::WA_DontShowOnScreen);
        box->setModal(false);
        auto* open = box->addButton("Open them", QMessageBox::AcceptRole);
        auto* drop = box->addButton("Throw them away", QMessageBox::DestructiveRole);
        QObject::connect(open, &QPushButton::clicked, &shell, [&session] { session.recover(true); });
        QObject::connect(drop, &QPushButton::clicked, &shell, [&session] { session.recover(false); });
        box->show();
    });
}

void addView(Shell& shell)
{
    ve::Editor& ed = shell.editor();
    auto handles = [&](const char* id, const char* text, const char* tip, const char* icon, ve::GizmoMode mode, bool separator) {
        shell.addCommand({.id = id, .menu = "View", .text = text, .tip = tip, .icon = icon, .separator = separator, .run = [&ed, mode] { ed.gizmoOptions().mode = mode; },
                          .checked = [&ed, mode] { return ed.gizmoOptions().mode == mode; }});
    };
    // (W, E, R are the view's own keys: in the rest of the window they are letters.)
    handles("view.move", "Move\tW", "Move  (W in the view)", "move", ve::GizmoMode::Translate, true);
    handles("view.rotate", "Rotate\tE", "Rotate  (E in the view)", "rotate", ve::GizmoMode::Rotate, false);
    handles("view.scale", "Scale\tR", "Scale  (R in the view)", "scale", ve::GizmoMode::Scale, false);
    shell.addCommand({.id = "view.world", .menu = "View", .text = "World axes", .tip = "Handles along the world's axes; off: along the object's own", .icon = "world", .separator = true,
                      .run = [&ed] { ed.gizmoOptions().local = !ed.gizmoOptions().local; }, .checked = [&ed] { return !ed.gizmoOptions().local; }});
    shell.addCommand({.id = "view.snap", .menu = "View", .text = "Snap to steps", .tip = "Move and turn in steps", .icon = "snap", .run = [&ed] { ed.gizmoOptions().snap = !ed.gizmoOptions().snap; },
                      .checked = [&ed] { return ed.gizmoOptions().snap; }});
    auto steps = [&shell](const char* text, float ve::Gizmo::Options::*value, std::vector<float> choices, const char* unit) {
        shell.addCommand({.menu = "View", .text = text, .fill = [&ed = shell.editor(), value, choices, unit](QMenu& menu) {
                              for (const float step : choices) {
                                  QAction* a = menu.addAction(QString("%1 %2").arg(double(step)).arg(unit), [&ed, value, step] { ed.gizmoOptions().*value = step; });
                                  a->setCheckable(true);
                                  a->setChecked(ed.gizmoOptions().*value == step);
                              }
                          }});
    };
    steps("Move steps", &ve::Gizmo::Options::snapMove, {0.05f, 0.1f, 0.25f, 0.5f, 1.0f, 2.0f, 5.0f, 10.0f}, "m");
    steps("Turn steps", &ve::Gizmo::Options::snapAngle, {1.0f, 5.0f, 10.0f, 15.0f, 30.0f, 45.0f, 90.0f}, "degrees");
    shell.addCommand({.id = "view.snapPoints", .menu = "View", .text = "Snap parts together", .tip = "Moving an object with snap points (a wall, a door) snaps it to others nearby",
                      .run = [&ed] { ed.setSnapToPoints(!ed.snapsToPoints()); }, .checked = [&ed] { return ed.snapsToPoints(); }});
    shell.addCommand({.id = "view.pivot", .menu = "View", .text = "Turn around the active object", .tip = "With several selected: around the last one instead of their middle",
                      .run = [&ed] { ed.setPivot(ed.pivot() == ve::Editor::Pivot::Active ? ve::Editor::Pivot::Center : ve::Editor::Pivot::Active); }, .checked = [&ed] { return ed.pivot() == ve::Editor::Pivot::Active; }});
    shell.addCommand({.id = "view.icons", .menu = "View", .text = "Icons", .separator = true, .run = [&ed] { ed.showIcons(!ed.iconsShown()); }, .checked = [&ed] { return ed.iconsShown(); }});
    shell.addCommand({.id = "view.code", .menu = "View", .text = "Objects made by code", .run = [&ed] { ed.showCodeObjects(!ed.codeObjectsShown()); }, .checked = [&ed] { return ed.codeObjectsShown(); }});
    shell.addCommand({.id = "view.probes", .menu = "View", .text = "Reflection probes", .tip = "A mirror ball at each capture point near the camera", .run = [&ed] { ed.showReflectionProbes(!ed.reflectionProbesShown()); },
                      .checked = [&ed] { return ed.reflectionProbesShown(); }});
    bool& wireframe = shell.engine().renderer().settings().wireframe;
    shell.addCommand({.id = "view.wireframe", .menu = "View", .text = "Wireframe", .run = [&wireframe] { wireframe = !wireframe; }, .checked = [&wireframe] { return wireframe; }});
    bool& overlay = shell.engine().ui().debugOverlay;
    shell.addCommand({.id = "view.overlay", .menu = "View", .text = "Engine statistics\tF1", .run = [&overlay] { overlay = !overlay; }, .checked = [&overlay] { return overlay; }});

    shell.addCommand({.id = "window.reset", .menu = "Window", .text = "Reset layout", .separator = true, .run = [&shell] { shell.resetLayout(); }});
}

} // namespace

std::string askAssetPath(Shell& shell, const QString& title, const std::string& suggested, const std::string& folder, const std::string& extension)
{
    const fs::path assets = shell.session().project().assets();
    std::error_code ec;
    fs::create_directories(assets / folder, ec);
    const QString ending = QString::fromStdString(extension);
    QString file = QFileDialog::getSaveFileName(&shell, title, text(assets / fs::path(suggested)), "Files (*" + ending + ")");
    if (file.isEmpty()) return {};
    if (!file.endsWith(ending, Qt::CaseInsensitive)) file += ending;
    const std::string path = fs::relative(file.toStdWString(), assets, ec).generic_string();
    if (ec || path.rfind("..", 0) == 0 || (!folder.empty() && path.rfind(folder + "/", 0) != 0)) {
        QMessageBox::warning(&shell, title, "It has to be in the project's assets" + QString::fromStdString(folder.empty() ? folder : "/" + folder) + " folder.");
        return {};
    }
    return path;
}

std::string askScenePath(Shell& shell, const std::string& suggested)
{
    return askAssetPath(shell, "Save scene as", suggested.empty() ? "scenes/untitled.json" : suggested, "scenes", ".json");
}

ve::EditorHost::Unsaved askUnsaved(Shell& shell, const std::vector<std::string>& what)
{
    QStringList names;
    for (const std::string& w : what) names << QString::fromStdString(w);
    const auto answer = QMessageBox::question(&shell, "Unsaved changes", "Save the changes to " + names.join(", ") + "?", QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    return answer == QMessageBox::Save ? ve::EditorHost::Unsaved::Save : answer == QMessageBox::Discard ? ve::EditorHost::Unsaved::Discard : ve::EditorHost::Unsaved::Cancel;
}

void addBuiltins(Shell& shell)
{
    addFile(shell);
    addEdit(shell);
    addCreate(shell);
    addProject(shell);
    addRecovery(shell);
    addView(shell);
    // (In this order the ones below the view go between the hierarchy and the inspector.)
    addAssets(shell);
    addCode(shell);
    addHierarchy(shell);
    addInspector(shell);
    addAssetEditor(shell);
    addEffects(shell);
    addTools(shell);
    addSettings(shell);
    addWorldBuilder(shell);
    addRiverProfile(shell);
    addPreview(shell);
}

} // namespace veditor
