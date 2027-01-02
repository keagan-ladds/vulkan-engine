// The menus and the toolbar.

#include "Form.hpp"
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
    shell.addCommand({.id = "scene.new", .menu = "File", .text = "New scene", .tip = "Starts an empty scene.", .shortcut = QKeySequence::New, .run = [&ed] { ed.confirmUnsaved([&ed] { ed.newScene(); }); }, .enabled = editing});
    shell.addCommand({.id = "scene.open", .menu = "File", .text = "Open scene...", .tip = "Opens another scene of this project.", .shortcut = QKeySequence::Open,
                      .run = [&shell, &ed] {
                          if (const auto path = pickAsset(&shell, shell, "Open scene", ".json", ed.scenePath(), "scenes/")) ed.confirmUnsaved([&ed, p = *path] { ed.openScene(p); });
                      },
                      .enabled = editing});
    auto saveAs = [&shell, &ed] {
        if (const std::string path = askScenePath(shell, ed.scenePath()); !path.empty()) ed.saveScene(path);
    };
    shell.addCommand({.id = "scene.save", .menu = "File", .text = "Save scene", .tip = "Saves the open scene.", .shortcut = QKeySequence::Save, .icon = "save",
                      .run = [&ed, saveAs] { ed.scenePath().empty() ? saveAs() : void(ed.saveScene(ed.scenePath())); }, .enabled = editing});
    shell.addCommand({.id = "scene.saveAs", .menu = "File", .text = "Save scene as...", .tip = "Saves the open scene to a new file.", .shortcut = QKeySequence("Ctrl+Shift+S"), .run = saveAs, .enabled = editing});
    shell.addCommand({.menu = "File", .text = "Switch project", .separator = true, .fill = [&shell, &session](QMenu& menu) {
                          for (const fs::path& p : recentProjects())
                              if (p != session.project().folder) menu.addAction(text(p), [&session, p] { session.switchTo(p); });
                          menu.addSeparator();
                          menu.addAction("Browse...", [&shell, &session] {
                              const QString folder = QFileDialog::getExistingDirectory(&shell, "Open project", text(session.project().folder.parent_path()));
                              if (!folder.isEmpty()) session.switchTo(folder.toStdWString());
                          });
                      }});
    shell.addCommand({.id = "project.folder", .menu = "File", .text = "Show project in Explorer", .tip = "Opens the project's folder.", .run = [&session] { openFolder(session.project().folder); }});
    shell.addCommand({.id = "exit", .menu = "File", .text = "Exit", .separator = true, .run = [&shell] { shell.engine().window().requestClose(); }});
}

void addEdit(Shell& shell)
{
    ve::Editor& ed = shell.editor();
    auto selected = [&ed] { return ed.mode() == Mode::Edit && ed.selected() != nullptr; };
    shell.addCommand({.id = "edit.undo", .menu = "Edit", .text = "Undo", .tip = "Undoes the last change.", .shortcut = QKeySequence::Undo, .icon = "undo", .separator = true, .run = [&ed] { ed.undo(); },
                      .enabled = [&ed] { return ed.mode() == Mode::Edit && !ed.undoLabel().empty(); }, .label = [&ed] { return QString::fromStdString("Undo " + ed.undoLabel()); }});
    shell.addCommand({.id = "edit.redo", .menu = "Edit", .text = "Redo", .tip = "Repeats the change that was undone.", .shortcut = QKeySequence("Ctrl+Y"), .icon = "redo", .run = [&ed] { ed.redo(); },
                      .enabled = [&ed] { return ed.mode() == Mode::Edit && !ed.redoLabel().empty(); }, .label = [&ed] { return QString::fromStdString("Redo " + ed.redoLabel()); }});
    shell.addCommand({.id = "edit.duplicate", .menu = "Edit", .text = "Duplicate", .tip = "Copies the selected objects in place.", .shortcut = QKeySequence("Ctrl+D"), .separator = true, .run = [&ed] { ed.duplicateSelection(); }, .enabled = selected});
    // (Delete itself is a key of the hierarchy and the view: in a text field it deletes text.)
    shell.addCommand({.id = "edit.delete", .menu = "Edit", .text = "Delete\tDel", .tip = "Removes the selected objects from the scene.", .run = [&ed] { ed.deleteSelection(); }, .enabled = selected});
    shell.addCommand({.id = "edit.group", .menu = "Edit", .text = "Group", .tip = "Puts the selected objects under a new empty object.", .shortcut = QKeySequence("Ctrl+G"), .run = [&ed] { ed.groupSelection(); }, .enabled = selected});
    shell.addCommand({.id = "edit.selectAll", .menu = "Edit", .text = "Select all", .tip = "Selects every object shown in the hierarchy.", .shortcut = QKeySequence::SelectAll, .separator = true, .run = [&ed] { ed.selectAllVisible(); },
                      .enabled = [&ed] { return ed.mode() == Mode::Edit; }});
    shell.addCommand({.id = "edit.selectNone", .menu = "Edit", .text = "Deselect all", .tip = "Clears the selection.", .run = [&ed] { ed.select(nullptr); }, .enabled = selected});
    shell.addCommand({.id = "edit.savePrefab", .menu = "Edit", .text = "Save as prefab...", .tip = "Saves the selection as a reusable asset. Several objects are grouped first.", .separator = true,
                      .run = [&shell, &ed] {
                          const std::string path = askAssetPath(shell, "Save as prefab", ed.prefabPathFor(*ed.selected()), "prefabs", ".prefab");
                          if (path.empty() || !ed.selected()) return;
                          if (ve::GameObject* o = ed.selection().size() > 1 ? ed.groupSelection() : ed.selected()) ed.savePrefab(*o, path);
                      },
                      .enabled = [&ed] { return ed.mode() == Mode::Edit && ed.selected() && ed.selected()->persistent; }});
}

void addTransform(Shell& shell)
{
    ve::Editor& ed = shell.editor();
    auto handles = [&](const char* id, const char* text, const char* tip, const char* icon, ve::GizmoMode mode, bool separator) {
        shell.addCommand({.id = id, .menu = "Transform", .text = text, .tip = tip, .icon = icon, .separator = separator, .run = [&ed, mode] { ed.gizmoOptions().mode = mode; },
                          .checked = [&ed, mode] { return ed.gizmoOptions().mode == mode; }});
    };
    // (W, E, R are the view's own keys: in the rest of the window they are letters.)
    handles("view.move", "Move\tW", "Moves the selected objects (W).", "move", ve::GizmoMode::Translate, true);
    handles("view.rotate", "Rotate\tE", "Rotates the selected objects (E).", "rotate", ve::GizmoMode::Rotate, false);
    handles("view.scale", "Scale\tR", "Scales the selected objects (R).", "scale", ve::GizmoMode::Scale, false);
    shell.addCommand({.id = "view.world", .menu = "Transform", .text = "Use world axes", .tip = "Aligns the handles with the world. Off aligns them with the object.", .icon = "world", .separator = true,
                      .run = [&ed] { ed.gizmoOptions().local = !ed.gizmoOptions().local; }, .checked = [&ed] { return !ed.gizmoOptions().local; }});
    shell.addCommand({.id = "view.snap", .menu = "Transform", .text = "Snap to grid", .tip = "Moves and rotates in fixed steps, set below.", .icon = "snap", .run = [&ed] { ed.gizmoOptions().snap = !ed.gizmoOptions().snap; },
                      .checked = [&ed] { return ed.gizmoOptions().snap; }});
    auto steps = [&shell](const char* text, float ve::Gizmo::Options::*value, std::vector<float> choices, const char* unit) {
        shell.addCommand({.menu = "Transform", .text = text, .fill = [&ed = shell.editor(), value, choices, unit](QMenu& menu) {
                              for (const float step : choices) {
                                  QAction* a = menu.addAction(QString("%1 %2").arg(double(step)).arg(unit), [&ed, value, step] { ed.gizmoOptions().*value = step; });
                                  a->setCheckable(true);
                                  a->setChecked(ed.gizmoOptions().*value == step);
                              }
                          }});
    };
    steps("Move step", &ve::Gizmo::Options::snapMove, {0.05f, 0.1f, 0.25f, 0.5f, 1.0f, 2.0f, 5.0f, 10.0f}, "m");
    steps("Rotation step", &ve::Gizmo::Options::snapAngle, {1.0f, 5.0f, 10.0f, 15.0f, 30.0f, 45.0f, 90.0f}, "°");
    shell.addCommand({.id = "view.snapPoints", .menu = "Transform", .text = "Snap to attachment points", .tip = "Objects with attachment points, such as walls and doors, lock onto others nearby while they are moved.",
                      .run = [&ed] { ed.setSnapToPoints(!ed.snapsToPoints()); }, .checked = [&ed] { return ed.snapsToPoints(); }});
    shell.addCommand({.id = "view.pivot", .menu = "Transform", .text = "Pivot on active object", .tip = "Rotates and scales several objects around the one selected last. Off uses their center.",
                      .run = [&ed] { ed.setPivot(ed.pivot() == ve::Editor::Pivot::Active ? ve::Editor::Pivot::Center : ve::Editor::Pivot::Active); }, .checked = [&ed] { return ed.pivot() == ve::Editor::Pivot::Active; }});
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
                              if (const auto path = pickAsset(&shell, shell, title, extensions)) ed.placeAsset(*path, ed.placePoint());
                          },
                          .enabled = editing});
    };
    place("create.model", "Model...", "Add a model", ".gltf .glb", true);
    place("create.prefab", "Prefab...", "Add a prefab", ".prefab", false);
    // Every class that can be made, the project's own included.
    shell.addCommand({.menu = "Create", .text = "Game object", .separator = true, .fill = [&ed](QMenu& menu) {
                          std::map<std::string, std::vector<std::string>> groups;
                          for (const ve::TypeInfo* t : ve::TypeRegistry::get().all(false))
                              if (t->creatable && t->spawn && t->name != "GameObject") groups[t->category].push_back(t->name);
                          for (const auto& [group, names] : groups) {
                              QMenu* sub = menu.addMenu(QString::fromStdString(group));
                              for (const std::string& name : names)
                                  sub->addAction(titleOf(*ve::TypeRegistry::get().find(name)), [&ed, name] {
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
    shell.addCommand({.id = "scene.environment", .menu = "Scene", .text = "Environment", .tip = "Sky, sun, clouds, fog and weather of this scene, edited in the inspector.", .run = [&session] { session.editEnvironment(); }});
    shell.addCommand({.id = "scene.start", .menu = "Scene", .text = "Use as start scene", .tip = "The game opens with this scene.", .run = [&session] { session.startWithOpenScene(); },
                      .enabled = [&ed] { return !ed.scenePath().empty(); }, .checked = [&ed, &session] { return ed.scenePath() == session.project().startScene; }});
    auto builds = [&session] { return session.build().state() != CodeBuild::State::Unsupported; };
    shell.addCommand({.id = "code.new", .menu = "Code", .text = "New component...", .tip = "Creates a C++ component in the project's code folder and opens it.", .run = [&shell, &session] {
                          bool ok = false;
                          const QString name = QInputDialog::getText(&shell, "New component", "Class name (letters, digits and underscores):", QLineEdit::Normal, "NewComponent", &ok);
                          if (ok && !session.newComponent(name.toStdString())) QMessageBox::warning(&shell, "New component", "This name can't be used. It has to be a valid C++ class name that the project doesn't have yet.");
                      }});
    shell.addCommand({.id = "code.open", .menu = "Code", .text = "Open in VS Code", .tip = "Opens the project's folder in Visual Studio Code.", .run = [&session] { openSource(session.project().folder.generic_string() + "/", 0); }});
    shell.addCommand({.id = "code.build", .menu = "Code", .text = "Rebuild", .tip = "Compiles the game's code and loads it. This also happens whenever a source file is saved.", .run = [&session] { session.rebuildCode(); }, .enabled = builds});
    shell.addCommand({.id = "code.window", .menu = "Code", .text = "Problems and output", .tip = "Shows compiler errors and the output of builds and of the game.", .separator = true, .run = [&shell] { shell.showPanel("code"); }});

    auto running = [&ed, &session] { return session.game().running() || ed.mode() == Mode::Play; };
    shell.addCommand({.id = "game.play", .menu = "Game", .text = "Play", .tip = "Plays the scene in the viewport. Stopping restores it as it was.", .shortcut = QKeySequence("F2"), .icon = "play", .separator = true,
                      .run = [&shell, &ed, &session, running] {
                          if (!running()) {
                              ed.play();
                              if (!shell.viewport().quiet()) shell.viewport().requestActivate(); // (the keys go to the game)
                              return;
                          }
                          session.stopGame();
                          ed.setMode(Mode::Edit);
                      },
                      .enabled = [&shell] { return !shell.engine().loading(); }, .checked = running, .label = [running] { return QString(running() ? "Stop" : "Play"); }});
    shell.addCommand({.id = "game.standalone", .menu = "Game", .text = "Play in separate window", .tip = "Runs the game on its own. If it crashes, the editor is not affected.", .shortcut = QKeySequence("Shift+F2"), .icon = "playWindow",
                      .run = [&session] { session.playStandalone(); }, .enabled = [&shell, running] { return GameRun::available() && !shell.engine().loading() && !running(); }});
    shell.addCommand({.id = "game.settings", .menu = "Game", .text = "Project settings...", .tip = "Start scene, window, graphics and packaging options of the whole game.", .separator = true, .run = [&shell] { shell.showPanel("settings"); }});
    shell.addCommand({.id = "game.package", .menu = "Game", .text = "Package game", .tip = "Builds an optimized game with all its assets, ready to share, in the project's builds folder.", .run = [&session] { session.packageGame(); },
                      .enabled = [&session, builds] { return builds() && !session.package().running(); }});
    shell.addCommand({.id = "game.showPackage", .menu = "Game", .text = "Show package in Explorer", .tip = "Opens the folder of the last package.", .run = [&session] { openFolder(session.package().folder()); }, .enabled = [&session] { return session.package().ok(); }});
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
        box = new QMessageBox(QMessageBox::Question, "Unsaved work", "The editor closed unexpectedly last time, with unsaved changes to " + QString::fromStdString(scene.empty() ? "a new scene" : scene) + ". Do you want to restore them?", QMessageBox::NoButton, &shell);
        box->setObjectName("recovery");
        box->setAttribute(Qt::WA_DeleteOnClose);
        if (shell.testAttribute(Qt::WA_DontShowOnScreen)) box->setAttribute(Qt::WA_DontShowOnScreen);
        box->setModal(false);
        auto* open = box->addButton("Restore", QMessageBox::AcceptRole);
        auto* drop = box->addButton("Discard", QMessageBox::DestructiveRole);
        QObject::connect(open, &QPushButton::clicked, &shell, [&session] { session.recover(true); });
        QObject::connect(drop, &QPushButton::clicked, &shell, [&session] { session.recover(false); });
        box->show();
    });
}

void addView(Shell& shell)
{
    ve::Editor& ed = shell.editor();
    shell.addCommand({.id = "view.icons", .menu = "View", .text = "Icons", .tip = "Shows icons for lights, cameras, sounds and other objects without a model.", .separator = true, .run = [&ed] { ed.showIcons(!ed.iconsShown()); }, .checked = [&ed] { return ed.iconsShown(); }});
    shell.addCommand({.id = "view.code", .menu = "View", .text = "Objects created by code", .tip = "Also lists objects the game's code creates. They aren't saved with the scene.", .run = [&ed] { ed.showCodeObjects(!ed.codeObjectsShown()); }, .checked = [&ed] { return ed.codeObjectsShown(); }});
    shell.addCommand({.id = "view.probes", .menu = "View", .text = "Reflection probes", .tip = "Shows a mirror ball at each probe near the camera.", .run = [&ed] { ed.showReflectionProbes(!ed.reflectionProbesShown()); },
                      .checked = [&ed] { return ed.reflectionProbesShown(); }});
    bool& wireframe = shell.engine().renderer().settings().wireframe;
    shell.addCommand({.id = "view.wireframe", .menu = "View", .text = "Wireframe", .tip = "Draws the edges of triangles only.", .run = [&wireframe] { wireframe = !wireframe; }, .checked = [&wireframe] { return wireframe; }});
    bool& overlay = shell.engine().ui().debugOverlay;
    shell.addCommand({.id = "view.overlay", .menu = "View", .text = "Performance statistics\tF1", .tip = "Shows frame times, draw calls and memory over the view.", .run = [&overlay] { overlay = !overlay; }, .checked = [&overlay] { return overlay; }});

    shell.addCommand({.id = "window.reset", .menu = "Window", .text = "Reset layout", .tip = "Puts every panel back in its original place.", .separator = true, .run = [&shell] { shell.resetLayout(); }});
}

void addHelp(Shell& shell)
{
    shell.addCommand({.id = "help.shortcuts", .menu = "Help", .text = "Keyboard shortcuts", .tip = "Lists every shortcut of the editor.", .run = [&shell] {
                          QString rows;
                          const auto add = [&rows](const QString& keys, const QString& what) { rows += "<tr><td style='padding: 3px 24px 3px 0'><b>" + keys.toHtmlEscaped() + "</b></td><td>" + what.toHtmlEscaped() + "</td></tr>"; };
                          add("Right mouse + W A S D", "Fly through the scene");
                          add("W, E, R", "Move, rotate, scale");
                          for (const QAction* a : shell.findChildren<QAction*>())
                              if (!a->shortcut().isEmpty() && !a->text().isEmpty()) add(a->shortcut().toString(QKeySequence::NativeText), a->text().remove('&').section('\t', 0, 0));
                          QMessageBox box(QMessageBox::NoIcon, "Keyboard shortcuts", "<table>" + rows + "</table>", QMessageBox::Close, &shell);
                          box.exec();
                      }});
    shell.addCommand({.id = "help.about", .menu = "Help", .text = "About", .tip = "Shows which graphics card and Qt version the editor uses.", .run = [&shell] {
                          QMessageBox::about(&shell, "About", "<b>Vulkan Engine editor</b><br><br>Graphics card: " + QString::fromUtf8(shell.engine().renderer().device().properties().deviceName).toHtmlEscaped() + "<br>Qt " + qVersion());
                      }});
}

} // namespace

std::string askAssetPath(Shell& shell, const QString& title, const std::string& suggested, const std::string& folder, const std::string& extension)
{
    return askAssetFile(&shell, shell.session().project().assets(), title, suggested, folder, extension);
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
    addTransform(shell);
    addCreate(shell);
    addProject(shell);
    addRecovery(shell);
    addView(shell);
    addHelp(shell);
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
