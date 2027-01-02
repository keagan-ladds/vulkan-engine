#include "ve/editor/Editor.hpp"

// The editor's code is split by what it is about (Editor.hpp lists which file holds what):
//   Editor.cpp           - lifecycle, modes, per-frame hooks, shortcuts, scene files, the program around it
//   EditorObjects.cpp    - the hierarchy's filter, parenting, components, prefab instances
//   EditorSelection.cpp  - the selection set and what works on all of it
//   EditorPresets.cpp    - what the Create menu makes, saving prefabs
//   EditorUndo.cpp       - snapshots, undo / redo and the undo-able operations
//   EditorAssetFiles.cpp - the list of asset files, placing assets, cook settings
//   EditorAssets.cpp     - data files being edited (materials, biomes, plants)
//   EditorViewport.cpp   - editor camera, picking, icons, gizmo, terrain brush
//   EditorFoliage.cpp, EditorSpline.cpp, EditorProbes.cpp - the tools of those objects
// It draws only what lies over the view; panels are the program's (veditor/qt).
// Helpers they share are in EditorInternal.hpp.

#include "ve/assets/AssetManager.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/Input.hpp"
#include "ve/core/Window.hpp"
#include "ve/editor/EditorInternal.hpp"
#include "ve/editor/PickingPass.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/core/Log.hpp"
#include "ve/audio/Audio.hpp"
#include "ve/audio/Music.hpp"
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

Editor* Editor::install(Engine& engine)
{
    if (engine.isServer() || engine.nullGpu()) return nullptr;
    auto editor = std::make_unique<Editor>();
    Editor* made = editor.get();
    engine.setEditor(std::move(editor));
    made->init(engine);
    return made;
}

Editor* Editor::of(Engine& engine) { return dynamic_cast<Editor*>(engine.editor()); }

void Editor::init(Engine& engine)
{
    m_engine = &engine;
    m_picking = &engine.renderer().graph().addPass<PickingPass>();
    m_thumbnails = std::make_unique<AssetThumbnails>(engine);
}

void Editor::shutdown()
{
    m_documents.clear();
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
        // Stop. What the game made goes first, so that what the scene's objects make for themselves as they come back stays.
        if (m_standalone) {
            for (const auto* list : {&scene.objects(), &scene.pendingObjects()})
                for (const auto& o : *list)
                    if (!o->persistent && !o->hideInHierarchy && !o->transform().parent() && !o->isDestroyed() && !m_playRuntime.contains(o->id())) o->destroy();
            restoreRenderer();
        }
        // Every persistent object back to how it was when Play was pressed.
        restoreSnapshot(m_playSnapshot);
        // The streamer's records too (what was streamed out when Play was
        // pressed is taken out again; in a sector-file world, Edit mode's own).
        if (auto* w = WorldStreamer::find(scene); w && m_playStreamer.is_object()) w->loadState(m_playStreamer);
        m_playSnapshot = Json();
        m_playStreamer = Json();
        m_engine->time().timeScale = m_playTimeScale; // (stopped in a pause menu)
        m_status = "Stopped. The scene is as it was before.";
        m_statusTime = 3.0f;
    }
    if (mode == Mode::Play) {
        m_playSnapshot = SceneSerializer::serializeScene(scene);
        rememberForStop();
        m_playTimeScale = m_engine->time().timeScale;
        m_playStreamer = Json();
        if (auto* w = WorldStreamer::find(scene)) {
            m_playStreamer = Json::object();
            w->saveState(m_playStreamer);
        }
    }
    // Play and Stop: sounds start over, so nothing the game started or left at some volume goes on.
    m_engine->audio().music().setHeld(mode == Mode::Edit);
    if ((m_mode == Mode::Edit && mode == Mode::Play) || (m_mode == Mode::Play && mode == Mode::Edit)) m_engine->audio().restart(scene);

    if (mode == Mode::Edit) {
        in.setMouseCaptured(false);
        if (m_mode == Mode::Off) viewFromGameCamera();
        const bool gone = m_mode == Mode::Play && !camera(); // (the game cleared the scene)
        ensureCamera().setActive(true);
        if (gone) ensureCamera().transform().setPosition(m_playCamera);
    } else {
        // Without a camera of the scene's own there would be nothing to see: play from the editor's (updatePlayCamera).
        if (GameObject* cam = camera()) cam->setActive(mode == Mode::Play && !gameCamera());
        m_looking = false;
    }
    m_playFrames = 0;
    m_mode = mode;
}

void Editor::rememberForStop()
{
    Scene& scene = m_engine->scene();
    m_playRuntime.clear();
    for (const auto* list : {&scene.objects(), &scene.pendingObjects()})
        for (const auto& o : *list)
            if (!o->persistent) m_playRuntime.insert(o->id());
    if (const GameObject* cam = camera()) m_playCamera = cam->transform().position();
    Renderer& r = m_engine->renderer();
    m_playRenderer = std::make_unique<RendererSettings>(r.settings());
    m_playPasses.clear();
    for (const auto& pass : r.graph().passes()) m_playPasses[pass->name()] = pass->enabled;
}

void Editor::restoreRenderer()
{
    if (!m_playRenderer) return;
    Renderer& r = m_engine->renderer();
    r.settings() = *m_playRenderer;
    m_playRenderer.reset();
    for (const auto& pass : r.graph().passes())
        if (const auto it = m_playPasses.find(pass->name()); it != m_playPasses.end()) pass->enabled = it->second;
}

void Editor::updatePlayCamera()
{
    ++m_playFrames;
    GameObject* cam = camera();
    if (!cam) return;
    // A game makes its camera once it plays (its player's), and may be without one for a while.
    const bool keep = !gameCamera();
    if (cam->activeSelf() != keep) cam->setActive(keep);
    if (keep && m_playFrames == 60) showStatus("The scene has no active camera, so the editor's view is shown.");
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
    m_statusTime = std::max(0.0f, m_statusTime - dt);
    m_browserScanAge += dt;
    updateTerrainMaps(dt);
    updateSpread(dt);
    updateTitle();
    if (m_mode == Mode::Play) updatePlayCamera();
    if (m_mode != Mode::Edit) return;
    // Prefab files written by something else (the world builder): once a second, but not in the middle of a drag.
    if ((m_prefabCheckAge += dt) > 1.0f && !in.mouseDown(MouseButton::Left)) {
        m_prefabCheckAge = 0.0f;
        if (const size_t n = prefab::reloadChanged(m_engine->scene())) showStatus("A prefab file changed. Updated " + counted(n, "instance") + ".");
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
    if (io.WantTextInput || m_looking) return;
    const bool ctrl = io.KeyCtrl;
    GameObject* sel = selected();
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Z)) io.KeyShift ? redo() : undo();
    else if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Y)) redo();
    else if (ctrl && ImGui::IsKeyPressed(ImGuiKey_S)) {
        const std::string path = m_scenePath.empty() && m_host.askScenePath ? m_host.askScenePath("") : m_scenePath;
        if (!path.empty()) saveScene(path);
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
            m_tools.splinePoints = !m_tools.splinePoints;
            m_splineDragging = false;
        }
        if (spline && m_tools.splinePoints) {
            // Editing points: Esc stops editing, Delete removes the point (not the object).
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) m_tools.splinePoints = false;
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
        if (m_host.update) m_host.update();
        return;
    }
    handleShortcuts();
    drawViewport();
    // A drag in progress (the move gizmo, a spline point, a panel's field):
    // terrain / foliage / grass rebuild once it ends (Engine::worldEditsHeld).
    // Terrain brushing stays live (each stroke is local and cheap).
    m_engine->setInteractiveEdit(m_gizmo.active() || m_splineDragging || m_multiEditing);

    updateAssetList();
    drawDropPoint();
    if (m_host.update) m_host.update();
}

// -----------------------------------------------------------------------------
// Scene files
// -----------------------------------------------------------------------------

bool Editor::saveScene(const std::filesystem::path& path)
{
    // A big world: its streamed objects go to their sectors' files (the ones that changed). Those come
    // first: the scene file leaves the objects out, so it may only be written once they are safe.
    const std::string to = path.generic_string();
    std::string message = "Saved " + to, error;
    bool ok = true, damaged = false;
    if (auto* w = WorldStreamer::find(m_engine->scene())) {
        const std::string folder = w->sectorFolder;
        std::vector<std::string> behind;
        // Another file ("Save scene as"): with a folder of its own, or both scenes would write to one.
        const bool moved = w->usesSectorFiles() && !m_scenePath.empty() && to != m_scenePath;
        if (moved) behind = w->setSectorFolder(WorldStreamer::freeSectorFolder(to));
        const int n = w->writeSectorFiles(&error);
        ok = n >= 0;
        if (moved && ok) renameSectorFolder(w->id(), folder, w->sectorFolder);
        if (moved && !ok) w->setSectorFolder(folder);
        const auto listed = [](const std::vector<std::string>& files) { return (files.size() == 1 ? ": " : ", such as ") + files[0]; };
        if (!behind.empty()) message += " without the objects of " + counted(behind.size(), "damaged sector file") + listed(behind);
        else if (const auto bad = w->damagedSectorFiles(); ok && !bad.empty()) message += ", but not " + counted(bad.size(), "damaged sector file") + listed(bad);
        else if (ok && n > 0) message += " and " + counted(size_t(n), "sector file");
        damaged = !ok || !behind.empty() || !w->damagedSectorFiles().empty();
    }
    ok = ok && SceneSerializer::save(m_engine->scene(), path);
    if (ok) {
        m_scenePath = to;
        m_dirty = false;
    }
    if (!ok) message = failureText("save " + to, error.empty() ? "the file can't be written" : error);
    showStatus(message, damaged ? 10.0f : 3.0f);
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
            showStatus(failureText("open " + path.generic_string(), m_engine->assets().exists(path) ? "the file is damaged or can't be read" : "the file doesn't exist"), 6.0f);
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
        if ((m_dirty || !unsavedAssets().empty() || std::any_of(m_documents.begin(), m_documents.end(), [](const EditorDocument& d) { return d.unsaved(); })) && m_mode == Mode::Play) setMode(Mode::Edit);
        confirmUnsaved([this] { m_host.exit ? m_host.exit() : exitProgram(); }, true);
        return false;
    };
    // A game's own "Quit" ends the game, not the editor around it. Asked from the game's code: the switch waits for the next frame.
    m_engine->onQuitRequested = [this] {
        if (m_mode != Mode::Play || m_exiting) return true;
        m_pendingMode = Mode::Edit;
        m_hasPending = true;
        return false;
    };
    setMode(Mode::Edit);
}

void Editor::play()
{
    if (m_host.play && m_host.play()) return;
    setMode(Mode::Play);
}

void Editor::exitProgram()
{
    m_exiting = true;
    m_engine->quit();
}

void Editor::addDocument(EditorDocument document) { m_documents.push_back(std::move(document)); }

std::vector<std::string> Editor::unsavedAssets()
{
    std::vector<std::string> files = DataAssets::cachedPaths();
    std::erase_if(files, [](const std::string& f) { return !DataAssets::dirty(f); });
    return files;
}

void Editor::confirmUnsaved(std::function<void()> then, bool everything)
{
    std::vector<const EditorDocument*> documents;
    std::vector<std::string> files; // (materials, biomes, plants)
    if (everything) {
        for (const EditorDocument& d : m_documents)
            if (d.unsaved()) documents.push_back(&d);
        files = unsavedAssets();
    }
    if (m_host.askUnsaved && (m_dirty || !documents.empty() || !files.empty())) {
        std::vector<std::string> what;
        if (m_dirty) what.push_back(m_scenePath.empty() ? "New scene" : m_scenePath);
        for (const EditorDocument* d : documents) what.push_back(d->title);
        what.insert(what.end(), files.begin(), files.end());
        const EditorHost::Unsaved answer = m_host.askUnsaved(what);
        if (answer == EditorHost::Unsaved::Cancel) return;
        if (answer == EditorHost::Unsaved::Save) {
            bool saved = true;
            for (const EditorDocument* d : documents) saved &= d->save();
            for (const std::string& f : files) saved &= saveAsset(f);
            if (saved && m_dirty) {
                const std::string path = m_scenePath.empty() && m_host.askScenePath ? m_host.askScenePath("") : m_scenePath;
                saved = !path.empty() && saveScene(path);
            }
            if (!saved) return;
        }
    }
    then();
}

std::string failureText(const std::string& what, const std::string& reason)
{
    std::string text = "Couldn't " + what + (reason.empty() ? "" : ": " + reason);
    if (!text.ends_with('.')) text += '.';
    return text;
}

void Editor::updateTitle()
{
    if (!m_standalone) return;
    const std::string title = (m_scenePath.empty() ? std::string("New scene") : m_scenePath) + (m_dirty ? "*" : "") + " - " + m_host.title;
    if (title == m_title) return;
    m_title = title;
    m_engine->window().setTitle(title);
}

// From the scan of the asset folders (EditorAssetFiles.cpp): never reads the disk here.
std::vector<std::string> Editor::listAssets(const std::string& extensions)
{
    m_assetListsShown = true; // keeps the scan fresh
    if (auto it = m_assetLists.find(extensions); it != m_assetLists.end()) return it->second;
    std::vector<std::string> found;
    for (const AssetFile& e : m_browserEntries) // (sorted by path)
        if (matchesExtensions(e.path, extensions)) found.push_back(e.path);
    return m_assetLists[extensions] = std::move(found);
}

// -----------------------------------------------------------------------------
// While playing in the view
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

} // namespace ve
