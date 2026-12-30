#include "ve/editor/Editor.hpp"

// The editor's code is split by panel (Editor.hpp lists which file holds what):
//   Editor.cpp          - lifecycle, modes, per-frame hooks, shortcuts, menu bar, scene files
//   EditorHierarchy.cpp - the hierarchy panel and the Create menu
//   EditorInspector.cpp - the inspector and its field widgets
//   EditorUndo.cpp      - snapshots, undo / redo and the undo-able operations
//   EditorProbes.cpp    - reflection probes: shapes, mirror balls, inspector tools
//   EditorViewport.cpp  - editor camera, picking, icons, gizmo, terrain brush
// Helpers they share are in EditorInternal.hpp.

#include "ve/assets/AssetManager.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/Input.hpp"
#include "ve/core/Window.hpp"
#include "ve/editor/EditorInternal.hpp"
#include "ve/editor/PickingPass.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/core/Log.hpp"
#include "ve/scene/Spline.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Prefab.hpp"
#include "ve/world/WorldStreamer.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"
#include "ve/ui/UiLayer.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace ve {

using namespace editor_internal;

namespace {

GameObject* persistentAncestorOrRoot(GameObject* o)
{
    GameObject* root = o;
    for (GameObject* g = o; g; g = g->transform().parent() ? &g->transform().parent()->gameObject() : nullptr) {
        if (g->persistent) return g;
        root = g;
    }
    return root;
}

} // namespace

// -----------------------------------------------------------------------------
// Setup / modes
// -----------------------------------------------------------------------------

void Editor::init(Engine& engine)
{
    m_engine = &engine;
    m_picking = &engine.renderer().graph().addPass<PickingPass>();
    m_thumbnails = std::make_unique<AssetThumbnails>(engine);
}

void Editor::shutdown()
{
    m_windows.clear(); // (they may hold textures)
    m_camera.reset();
    m_picking = nullptr;
    m_thumbnails.reset();
}

void Editor::setMode(Mode mode)
{
    // Before the game has run a couple of frames its camera isn't placed yet:
    // apply the switch once it is (e.g. a game that starts in the editor).
    if (m_frames < 3 || m_engine->loadStepsPending()) {
        m_pendingMode = mode;
        m_hasPending = true;
        return;
    }
    if (m_standalone && mode == Mode::Off) mode = Mode::Edit; // (nothing behind the editor to go back to)
    if (mode == m_mode) return;
    Scene& scene = m_engine->scene();
    Input& in = m_engine->input();

    if (m_mode == Mode::Play && mode != Mode::Play && !m_playSnapshot.is_null()) {
        // Stop: every persistent object back to how it was when Play was pressed.
        restoreSnapshot(m_playSnapshot);
        // The streamer's records too (what was streamed out when Play was
        // pressed is taken out again; in a sector-file world, Edit mode's own).
        if (auto* w = WorldStreamer::find(scene); w && m_playStreamer.is_object()) w->loadState(m_playStreamer);
        m_playSnapshot = Json();
        m_playStreamer = Json();
        m_status = "Stopped: scene restored";
        m_statusTime = 3.0f;
    }
    if (mode == Mode::Play) {
        m_playSnapshot = SceneSerializer::serializeScene(scene);
        m_playStreamer = Json();
        if (auto* w = WorldStreamer::find(scene)) {
            m_playStreamer = Json::object();
            w->saveState(m_playStreamer);
        }
    }

    if (mode == Mode::Edit) {
        in.setMouseCaptured(false);
        if (m_mode == Mode::Off) viewFromGameCamera();
        ensureCamera().setActive(true);
    } else if (GameObject* cam = camera()) {
        // Without a camera of the scene's own there would be nothing to see: play from the editor's.
        const bool keep = mode == Mode::Play && !gameCamera();
        cam->setActive(keep);
        if (keep) showStatus("The scene has no active Camera: showing it from the editor's");
        m_looking = false;
    }
    m_mode = mode;
    m_editBeforeValid = false;
}

// -----------------------------------------------------------------------------
// Frame
// -----------------------------------------------------------------------------

void Editor::beginFrame(float dt)
{
    Input& in = m_engine->input();
    if (m_frames < 3) ++m_frames;
    // A pending switch waits for the game's camera: a few frames, and the level's load steps.
    if (m_hasPending && m_frames >= 3 && !m_engine->loadStepsPending()) {
        m_hasPending = false;
        setMode(m_pendingMode);
    }
    if (m_standalone && in.keyPressed(Key::F2)) m_mode == Mode::Play ? setMode(Mode::Edit) : play();
    else if (in.keyPressed(Key::F2)) setMode(m_mode == Mode::Off ? Mode::Edit : m_mode == Mode::Edit ? Mode::Off : Mode::Edit);
    m_statusTime = std::max(0.0f, m_statusTime - dt);
    m_browserScanAge += dt;
    updateTitle();
    if (m_mode != Mode::Edit) return;
    // Prefab files written by something else (the world builder): once a second, but not in the middle of a drag.
    if ((m_prefabCheckAge += dt) > 1.0f && !in.mouseDown(MouseButton::Left)) {
        m_prefabCheckAge = 0.0f;
        if (const size_t n = prefab::reloadChanged(m_engine->scene())) {
            m_editBeforeValid = false;
            m_overridesAge = 1e9f;
            showStatus("A prefab changed on disk: " + std::to_string(n) + " instance(s) rebuilt");
        }
    }

    updateCamera(dt);
    if (m_picking) {
        if (auto id = m_picking->result()) {
            GameObject* o = *id ? m_engine->scene().findById(*id) : nullptr;
            o = o ? persistentAncestorOrRoot(o) : nullptr;
            // Ctrl: toggle, Shift: add (an empty click then changes nothing).
            if (m_pickMode == 1) toggleSelection(o);
            else if (m_pickMode == 2) addToSelection(o);
            else select(o);
        }
    }
}

void Editor::handleShortcuts()
{
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput || m_looking || m_windowHasKeys) return;
    const bool ctrl = io.KeyCtrl;
    GameObject* sel = selected();
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Z)) io.KeyShift ? redo() : undo();
    else if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Y)) redo();
    else if (ctrl && ImGui::IsKeyPressed(ImGuiKey_S)) {
        if (m_scenePath.empty()) m_openSaveAs = true;
        else saveScene(m_scenePath);
    } else if (ctrl && ImGui::IsKeyPressed(ImGuiKey_D) && sel) {
        duplicateSelection();
    } else if (ctrl && ImGui::IsKeyPressed(ImGuiKey_G) && sel) {
        groupSelection();
    } else if (ctrl && ImGui::IsKeyPressed(ImGuiKey_A)) {
        selectAllVisible();
    } else if (!ctrl) {
        if (ImGui::IsKeyPressed(ImGuiKey_W)) m_gizmoOptions.mode = GizmoMode::Translate;
        if (ImGui::IsKeyPressed(ImGuiKey_E)) m_gizmoOptions.mode = GizmoMode::Rotate;
        if (ImGui::IsKeyPressed(ImGuiKey_R)) m_gizmoOptions.mode = GizmoMode::Scale;
        Spline* spline = sel ? sel->getComponent<Spline>() : nullptr;
        if (spline && ImGui::IsKeyPressed(ImGuiKey_Tab)) {
            m_splineEdit = !m_splineEdit;
            m_splineDragging = false;
        }
        if (spline && m_splineEdit) {
            // Editing points: Esc stops editing, Delete removes the point (not the object).
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) m_splineEdit = false;
            if (ImGui::IsKeyPressed(ImGuiKey_Delete)) removeSelectedSplinePoint(*spline);
        } else {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) select(nullptr);
            if (ImGui::IsKeyPressed(ImGuiKey_Delete) && sel) deleteSelection();
        }
        GameObject* cam = camera();
        if (ImGui::IsKeyPressed(ImGuiKey_F) && sel && cam) {
            // Frame the whole selection: its meshes' bounds, or its positions.
            AABB b, pts;
            bool meshes = false;
            for (GameObject* o : selection()) {
                meshes |= subtreeBounds(*o, b);
                pts.expand(o->transform().position());
            }
            if (!meshes) b = pts;
            const glm::vec3 c = b.center();
            const float r = std::max(glm::length(b.extents()), meshes ? 0.5f : 2.0f);
            cam->transform().setPosition(c - cam->transform().forward() * (r * 2.5f + 1.0f));
        }
    }
}

void Editor::onGui()
{
    if (m_engine->loadingInEditor()) drawLoading();
    if (m_mode != Mode::Edit) m_engine->setInteractiveEdit(false);
    updateProbeBalls();
    if (m_mode == Mode::Off) return;
    if (m_mode == Mode::Play) {
        drawPlayToolbar();
        if (m_host.panels) m_host.panels();
        return;
    }
    handleShortcuts();
    drawMenuBar();
    drawHierarchy();
    drawInspector();
    if (auto* river = dynamic_cast<River*>(selected())) drawRiverProfile(*river);
    drawViewport();
    // A drag in progress (the move gizmo, a spline point, an inspector field):
    // terrain / foliage / grass rebuild once it ends (Engine::worldEditsHeld).
    // Terrain brushing stays live (each stroke is local and cheap).
    m_engine->setInteractiveEdit(m_gizmo.active() || m_splineDragging || ImGui::IsAnyItemActive());
    drawAssetEditor();

    if (m_openSaveAs) {
        m_openSaveAs = false;
        pickSavePath("Save scene as", ".json", m_saveAsBuffer, [this](const std::string& path) {
            std::snprintf(m_saveAsBuffer, sizeof(m_saveAsBuffer), "%s", path.c_str());
            saveScene(path);
        });
    }
    if (m_openSavePrefab) {
        m_openSavePrefab = false;
        pickSavePath("Save as prefab", ".prefab", m_prefabBuffer, [this](const std::string& path) {
            GameObject* sel = selected();
            if (!sel) return;
            const bool ok = prefab::save(*sel, path);
            // The object becomes an instance of it (its parts matched to the file's).
            if (ok && sel->persistent && !sel->getComponent<PrefabInstance>()) {
                ObjectState before = snapshot(sel->id());
                auto& link = sel->addComponent<PrefabInstance>();
                link.persistent = true;
                link.prefab = path;
                prefab::adoptParts(*sel);
                pushUndo({"Save as prefab", {before}, {snapshot(sel->id())}});
            }
            m_status = ok ? "Saved prefab " + path : "Prefab: can't write the file";
            m_statusTime = 3.0f;
            m_browserScanAge = 1e9f; // list it in Create > Prefab
        });
    }
    drawAssetBrowser();
    handleAssetDrop();
    drawAssetPicker();
    drawSavePicker();
    drawUnsavedPrompt();
    m_windowHasKeys = false;
    for (AddedWindow& w : m_windows)
        if (w.open) m_windowHasKeys |= w.window.draw(w.open);
    if (m_host.panels) m_host.panels();
}

// -----------------------------------------------------------------------------
// Scene files
// -----------------------------------------------------------------------------

bool Editor::saveScene(const std::filesystem::path& path)
{
    bool ok = SceneSerializer::save(m_engine->scene(), path);
    // A big world: its streamed objects go to their sectors' files (the ones that changed).
    std::string sectors;
    if (auto* w = WorldStreamer::find(m_engine->scene()); ok && w && w->usesSectorFiles()) {
        std::string error;
        const int n = w->writeSectorFiles(&error);
        ok = n >= 0;
        sectors = n >= 0 ? " (" + std::to_string(n) + " sector file(s) written)" : " (" + error + ")";
    }
    if (ok) {
        m_scenePath = path.generic_string();
        m_dirty = false;
    }
    m_status = (ok ? "Saved " + path.generic_string() : "Save failed: " + path.generic_string()) + sectors;
    m_statusTime = 3.0f;
    return ok;
}

void Editor::openScene(const std::filesystem::path& path)
{
    if (m_engine->loading()) return; // one at a time
    // Through the engine's loading: terrain, foliage and navmeshes register
    // load tasks, and the progress shows in the editor (drawLoading) while
    // the world fills in.
    m_engine->beginLoading(nullptr);
    m_engine->addLoadStep("Opening " + path.filename().generic_string(), [this, path] {
        // Read first: a missing or damaged file must not cost the scene that is open
        // (or be saved over with an empty one).
        const std::optional<Json> json = SceneSerializer::read(path);
        if (!json) {
            showStatus("Can't open " + path.generic_string() + " (see the log)", 6.0f);
            return;
        }
        select(nullptr);
        SceneSerializer::clearPersistent(m_engine->scene());
        const auto roots = SceneSerializer::loadJson(m_engine->scene(), *json, path);
        log::info("Scene loaded: {} ({} root objects)", path.generic_string(), roots.size());
        if (m_standalone && m_scenePath != path.generic_string()) viewFromGameCamera();
        m_scenePath = path.generic_string();
        m_undo.clear();
        m_redo.clear();
        m_dirty = false;
        m_status = "Opened " + m_scenePath;
        m_statusTime = 3.0f;
    });
}

void Editor::drawLoading()
{
    // A small panel at the bottom centre of the viewport: what's loading, how far.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos({vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y - 48.0f}, ImGuiCond_Always, {0.5f, 1.0f});
    ImGui::SetNextWindowBgAlpha(0.85f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
    if (ImGui::Begin("##editorLoading", nullptr, flags)) {
        static const char spin[] = "|/-\\";
        const int frame = int(ImGui::GetTime() * 8.0) % 4;
        ImGui::Text("%c  Loading: %s", spin[frame], m_engine->loadStatus().c_str());
        ImGui::ProgressBar(m_engine->loadProgress(), {320.0f, 0.0f});
    }
    ImGui::End();
}

void Editor::newScene()
{
    SceneSerializer::clearPersistent(m_engine->scene());
    if (m_host.newScene.is_object()) SceneSerializer::loadJson(m_engine->scene(), m_host.newScene);
    if (m_standalone) viewFromGameCamera();
    m_scenePath.clear();
    m_undo.clear();
    m_redo.clear();
    m_dirty = false;
    select(nullptr);
}

void Editor::replaceScene(const Json& scene, const std::string& path)
{
    if (m_mode == Mode::Play) setMode(Mode::Edit);
    SceneSerializer::clearPersistent(m_engine->scene());
    m_engine->scene().flushDestroyed(); // (the ids are used again)
    SceneSerializer::loadJson(m_engine->scene(), scene, path);
    m_scenePath = path;
    m_undo.clear();
    m_redo.clear();
    m_dirty = true;
    select(nullptr);
}

// -----------------------------------------------------------------------------
// The editor as a program of its own (veditor)
// -----------------------------------------------------------------------------

void Editor::setHost(EditorHost host)
{
    m_host = std::move(host);
    m_standalone = true;
    m_engine->onCloseRequested = [this] {
        // (While playing too: the question is asked in Edit mode, over the restored scene.)
        if ((m_dirty || windowsUnsaved()) && m_mode == Mode::Play) setMode(Mode::Edit);
        confirmUnsaved([this] { m_host.exit ? m_host.exit() : m_engine->quit(); }, true);
        return false;
    };
    setMode(Mode::Edit);
}

void Editor::play()
{
    if (m_host.play && m_host.play()) return;
    setMode(Mode::Play);
}

void Editor::addWindow(EditorWindow window)
{
    m_windows.push_back({std::move(window), false});
}

void Editor::showWindow(const std::string& title, bool open)
{
    for (AddedWindow& w : m_windows)
        if (w.window.title == title) w.open = open;
}

bool Editor::windowsUnsaved() const
{
    return std::any_of(m_windows.begin(), m_windows.end(), [](const AddedWindow& w) { return w.window.unsaved && w.window.unsaved(); });
}

void Editor::confirmUnsaved(std::function<void()> then, bool windows)
{
    m_unsavedWindows = windows && windowsUnsaved();
    if (!m_dirty && !m_unsavedWindows) {
        then();
        return;
    }
    m_afterUnsaved = std::move(then);
    m_openUnsaved = true;
}

void Editor::drawUnsavedPrompt()
{
    if (m_openUnsaved) {
        m_openUnsaved = false;
        ImGui::OpenPopup("Unsaved changes");
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos({vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.4f}, ImGuiCond_Always, {0.5f, 0.5f});
    if (!ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) return;
    ImGui::TextUnformatted("Save the changes to these?");
    if (m_dirty) ImGui::BulletText("%s", m_scenePath.empty() ? "the new scene" : m_scenePath.c_str());
    for (const AddedWindow& w : m_windows)
        if (m_unsavedWindows && w.window.unsaved && w.window.unsaved()) ImGui::BulletText("%s", w.window.title.c_str());
    ImGui::Spacing();
    auto go = [this] {
        ImGui::CloseCurrentPopup();
        if (auto then = std::exchange(m_afterUnsaved, {})) then();
    };
    if (ImGui::Button("Save", {110.0f, 0.0f})) {
        bool saved = true;
        for (const AddedWindow& w : m_windows)
            if (m_unsavedWindows && w.window.unsaved && w.window.unsaved()) saved &= w.window.save && w.window.save();
        if (!saved) {
            ImGui::CloseCurrentPopup(), m_afterUnsaved = {}; // (the window says why)
        } else if (!m_dirty) {
            go();
        } else if (!m_scenePath.empty()) {
            if (saveScene(m_scenePath)) go();
            else ImGui::CloseCurrentPopup(), m_afterUnsaved = {};
        } else {
            ImGui::CloseCurrentPopup();
            pickSavePath("Save scene as", ".json", "scenes/untitled.json", [this, then = std::exchange(m_afterUnsaved, {})](const std::string& path) {
                if (!path.empty() && saveScene(path) && then) then();
            });
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Don't save", {110.0f, 0.0f})) go();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", {110.0f, 0.0f}) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::CloseCurrentPopup();
        m_afterUnsaved = {};
    }
    ImGui::EndPopup();
}

void Editor::updateTitle()
{
    if (!m_standalone) return;
    const std::string title = (m_scenePath.empty() ? std::string("(unsaved scene)") : m_scenePath) + (m_dirty ? "*" : "") + " - " + m_host.title;
    if (title == m_title) return;
    m_title = title;
    m_engine->window().setTitle(title);
}

// From the asset browser's scan (EditorAssetBrowser.cpp): never reads the disk here.
std::vector<std::string> Editor::listAssets(const std::string& extensions)
{
    m_assetListsShown = true; // keeps the scan fresh with the browser closed too
    if (auto it = m_assetLists.find(extensions); it != m_assetLists.end()) return it->second;
    std::vector<std::string> found;
    for (const BrowserEntry& e : m_browserEntries) // (sorted by path)
        if (matchesExtensions(e.path, extensions)) found.push_back(e.path);
    return m_assetLists[extensions] = std::move(found);
}

void Editor::noAssetsText(const std::string& text) const
{
    ImGui::TextDisabled("%s", m_browserFolders.empty() ? "Reading the folders..." : text.c_str());
}

// -----------------------------------------------------------------------------
// Menu bar / toolbars
// -----------------------------------------------------------------------------

void Editor::drawPlayToolbar()
{
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, 6.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.6f);
    ImGui::Begin("##play", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove);
    ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "Playing");
    ImGui::SameLine();
    if (ImGui::Button("Stop (F2)")) setMode(Mode::Edit);
    ImGui::End();
}

void Editor::drawMenuBar()
{
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("New scene")) confirmUnsaved([this] { newScene(); });
        if (ImGui::BeginMenu("Open")) {
            bool any = false;
            for (const auto& f : listAssets(".json")) {
                if (f.rfind("scenes/", 0) != 0) continue;
                any = true;
                if (ImGui::MenuItem(f.c_str())) confirmUnsaved([this, f] { openScene(f); });
            }
            if (!any) noAssetsText("No scenes in assets/scenes/");
            ImGui::Separator();
            if (ImGui::MenuItem("Browse..."))
                pickAsset("Open scene", ".json", m_scenePath, [this](const std::string& path) {
                    if (!path.empty()) confirmUnsaved([this, path] { openScene(path); });
                });
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Save", "Ctrl+S")) {
            if (m_scenePath.empty()) m_openSaveAs = true;
            else saveScene(m_scenePath);
        }
        if (ImGui::MenuItem("Save as...")) {
            std::snprintf(m_saveAsBuffer, sizeof(m_saveAsBuffer), "%s",
                          m_scenePath.empty() ? "scenes/untitled.json" : m_scenePath.c_str());
            m_openSaveAs = true;
        }
        ImGui::Separator();
        if (m_host.fileMenu) {
            m_host.fileMenu();
            ImGui::Separator();
        }
        if (m_standalone) {
            if (ImGui::MenuItem("Exit")) m_engine->window().requestClose(); // (onCloseRequested asks about unsaved changes)
        } else if (ImGui::MenuItem("Exit editor", "F2")) {
            setMode(Mode::Off);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        const std::string u = m_undo.empty() ? "Undo" : "Undo " + m_undo.back().label;
        const std::string r = m_redo.empty() ? "Redo" : "Redo " + m_redo.back().label;
        if (ImGui::MenuItem(u.c_str(), "Ctrl+Z", false, !m_undo.empty())) undo();
        if (ImGui::MenuItem(r.c_str(), "Ctrl+Y", false, !m_redo.empty())) redo();
        GameObject* sel = selected();
        const size_t count = selection().size();
        if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, sel)) duplicateSelection();
        if (ImGui::MenuItem("Delete", "Del", false, sel)) deleteSelection();
        if (ImGui::MenuItem("Group", "Ctrl+G", false, sel && sel->persistent)) groupSelection();
        if (ImGui::MenuItem("Select all", "Ctrl+A")) selectAllVisible();
        if (ImGui::MenuItem("Select none", "Esc", false, sel)) select(nullptr);
        ImGui::Separator();
        if (ImGui::MenuItem(count > 1 ? "Save selection as prefab..." : "Save as prefab...", nullptr, false, sel && sel->persistent)) {
            // Several objects: grouped first (one undo step), the group becomes the prefab.
            if (count > 1) sel = groupSelection();
            if (sel) {
                std::string name = sel->name();
                for (char& c : name) c = std::isalnum(static_cast<unsigned char>(c)) ? char(std::tolower(static_cast<unsigned char>(c))) : '_';
                std::snprintf(m_prefabBuffer, sizeof(m_prefabBuffer), "prefabs/%s.prefab", name.c_str());
                m_openSavePrefab = true;
            }
        }
        ImGui::EndMenu();
    }
    drawCreateMenu();
    drawAssetsMenu();
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem("Show code objects", nullptr, &m_showCodeObjects);
        ImGui::MenuItem("Show icons", nullptr, &m_showIcons);
        ImGui::MenuItem("Show reflection probes", nullptr, &m_showProbes);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A mirror ball at each capture point near the camera");
        ImGui::MenuItem("Asset browser", nullptr, &m_browserOpen);
        for (AddedWindow& w : m_windows) ImGui::MenuItem(w.window.title.c_str(), nullptr, &w.open);
        ImGui::MenuItem("Engine overlay (F1)", nullptr, &m_engine->ui().debugOverlay);
        ImGui::MenuItem("Wireframe", nullptr, &m_engine->renderer().settings().wireframe);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Triangle edges over the textured scene.\nInstance LOD 0 green, 1 yellow, 2 orange, 3 red;\nimpostors magenta; other meshes white.");
        ImGui::EndMenu();
    }
    if (m_host.menus) m_host.menus();

    // Toolbar.
    ImGui::Separator();
    ImGui::BeginDisabled(m_engine->loading()); // not before the world is ready
    if (ImGui::Button("Play")) play();
    ImGui::EndDisabled();
    ImGui::Separator();
    auto modeButton = [&](const char* label, GizmoMode mode) {
        const bool on = m_gizmoOptions.mode == mode;
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(label)) m_gizmoOptions.mode = mode;
        if (on) ImGui::PopStyleColor();
    };
    modeButton("Move (W)", GizmoMode::Translate);
    modeButton("Rotate (E)", GizmoMode::Rotate);
    modeButton("Scale (R)", GizmoMode::Scale);
    if (ImGui::Button(m_gizmoOptions.local ? "Local" : "World")) m_gizmoOptions.local = !m_gizmoOptions.local;
    if (ImGui::Button(m_pivotMode == Pivot::Center ? "Pivot: centre" : "Pivot: active"))
        m_pivotMode = m_pivotMode == Pivot::Center ? Pivot::Active : Pivot::Center;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Where the gizmo sits when several objects are selected:\nthe middle of them, or the active (last selected) one");
    ImGui::Checkbox("Snap points", &m_snapToPoints);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Moving an object with SnapPoints snaps it onto other objects' points");
    ImGui::Checkbox("Snap", &m_gizmoOptions.snap);
    if (m_gizmoOptions.snap) {
        ImGui::SetNextItemWidth(60.0f);
        ImGui::DragFloat("##snapm", &m_gizmoOptions.snapMove, 0.05f, 0.01f, 100.0f, "%.2f m");
        ImGui::SetNextItemWidth(55.0f);
        ImGui::DragFloat("##snapa", &m_gizmoOptions.snapAngle, 0.5f, 1.0f, 90.0f, "%.0f deg");
    }
    ImGui::Separator();
    ImGui::TextDisabled("%s", ((m_scenePath.empty() ? std::string("(unsaved scene)") : m_scenePath) + (m_dirty ? "*" : "")).c_str());
    if (const size_t count = selection().size(); count > 1) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.35f, 1.0f), " %zu selected", count);
    }
    if (m_statusTime > 0.0f) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.4f, 1.0f), "  %s", m_status.c_str());
    }
    ImGui::SameLine(ImGui::GetWindowWidth() - 330.0f);
    ImGui::TextDisabled("RMB+WASD fly  F focus  F2 %s", m_standalone ? "play" : "exit");
    ImGui::EndMainMenuBar();
}

} // namespace ve
