#pragma once

// =============================================================================
// Editor - the in-engine scene editor (F2). See docs/05-editor.md.
//
// Modes: Off (the game), Edit (game paused; hierarchy, inspector, gizmo,
// picking, editor camera), Play (the game runs inside the editor; Stop
// restores every persistent object from the snapshot taken at Play).
//
// Games don't need to do anything to get it (EngineConfig::enableEditor).
// To make your own GameObject classes / components creatable and saved,
// register them with VE_REGISTER_TYPE (ve/scene/Reflection.hpp) and load
// your scene file at startup (ve::SceneSerializer::load).
// =============================================================================

#include "ve/assets/MaterialAsset.hpp"
#include "ve/editor/Gizmo.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/Vegetation.hpp"
#include "ve/world/WaterBody.hpp"
#include "ve/scene/ObjectRef.hpp"
#include "ve/scene/Reflection.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ve {

class Engine;
class GameObject;
class Component;
class PickingPass;
class Spline;
struct FieldInfo;

/// The in-engine scene editor (F2): hierarchy, inspector, gizmos, asset
/// browser, undo / redo, scene files (docs/05-editor.md). Engine::editor().
class Editor {
public:
    /// Off (playing, editor hidden), Edit (world paused, editing), Play (playing with the editor open).
    enum class Mode { Off, Edit, Play };

    /// Engine: sets up the editor (camera, panels).
    void init(Engine& engine);
    /// Engine: tears it down.
    void shutdown();

    /// Engine hooks (every frame).
    void beginFrame(float realDt); ///< shortcuts, editor camera, pick results
    void onGui();                  ///< panels, gizmo, debug shapes
    /// Whether the world is paused for editing (Edit mode).
    bool paused() const { return m_mode == Mode::Edit; }
    /// In Edit mode, or about to be (a game that starts in the editor): loading
    /// then shows the editor's progress bar instead of the game's loading screen.
    bool editing() const { return m_mode == Mode::Edit || (m_hasPending && m_pendingMode == Mode::Edit); }

    /// The current mode.
    Mode mode() const { return m_mode; }
    /// Switches mode (Edit pauses the world; leaving Edit for Play starts it).
    void setMode(Mode mode);

    /// The selected object, or null.
    GameObject* selected() const;
    /// Selects an object (null = nothing).
    void select(GameObject* object);
    /// Picks the object under a framebuffer pixel (result arrives a few frames later).
    void requestPick(glm::ivec2 pixel);

    /// Undo-able structural operations (also used by the menus).
    GameObject* createObject(const Json& json, GameObject* parent, const std::string& label);
    /// Deletes an object (undoable).
    void deleteObject(GameObject& object);
    /// Duplicates an object and its children with new ids (undoable); returns the copy.
    GameObject* duplicate(GameObject& object);
    /// Undoes the last edit.
    void undo();
    /// Redoes the last undone edit.
    void redo();

    /// Moves spline point `index` to `world` (one undo step), as dragging it
    /// does: a River's first or last point that lands within `slack` metres
    /// of other water snaps onto it and sets the river's branchesFrom /
    /// joinsInto; one that lands away from water clears it.
    void moveSplinePoint(Spline& spline, size_t index, const glm::vec3& world, float slack = 3.0f);
    /// Opens (or closes) the River profile window, shown while a River is
    /// selected, and starts (stops) point editing on the selection's spline.
    void showRiverProfile(bool open)
    {
        m_riverProfile = open;
        m_splineEdit = open;
    }

    /// Saves the scene's persistent objects to `path` (SceneSerializer::save).
    bool saveScene(const std::filesystem::path& path);
    /// Clears the scene and loads `path` (with loading progress).
    void openScene(const std::filesystem::path& path);
    /// Clears the scene's persistent objects (a new, empty scene).
    void newScene();

private:
    /// A snapshot of one object subtree (null = absent) for undo.
    struct ObjectState {
        uint64_t id = 0;
        uint64_t parent = 0;
        Json json; ///< null: the object doesn't exist in this state
    };
    struct UndoEntry {
        std::string label;
        std::vector<ObjectState> before, after;
    };

    // The member functions are defined in several files, one per part of the
    // editor (shared private helpers: EditorInternal.hpp).

    /// Editor.cpp: modes, shortcuts, menu bar, scene files.
    void handleShortcuts();
    void drawMenuBar();
    void drawLoading();
    void drawPlayToolbar();
    std::vector<std::string> listAssets(const std::string& extensions);

    /// EditorUndo.cpp: snapshots and undo / redo.
    ObjectState snapshot(uint64_t id) const;
    void restoreSnapshot(const Json& sceneJson);
    void applyStates(const std::vector<ObjectState>& states);
    void pushUndo(UndoEntry entry);
    void beginEdit(GameObject& object);
    void endEdit(const std::string& label);
    /// Re-takes the cached m_editBefore of the selection when stale (see m_editBefore).
    void refreshEditBefore(const GameObject& selection, float dt);
    void afterTransformEdit(GameObject& object);

    /// EditorHierarchy.cpp: the hierarchy panel and the Create menu.
    void drawHierarchy();
    void drawHierarchyNode(GameObject& object);
    void drawCreateMenu();

    /// EditorInspector.cpp: the inspector panel.
    void drawInspector();
    /// The inspector's Prefab section for the instance `root` that the selection belongs to (Apply / Revert / Unpack).
    void drawPrefabSection(GameObject& root, const GameObject& selection);
    /// owner: the object being edited (undo); null for asset files (no undo: Revert).
    bool drawField(const FieldInfo& field, void* object, GameObject* owner);

    /// EditorViewport.cpp: editor camera, icons, picking, gizmo, terrain tools.
    GameObject* camera() const; ///< the editor camera, null if gone (e.g. the scene was cleared)
    GameObject& ensureCamera(); ///< spawns it if needed
    void updateCamera(float dt);
    void drawViewport();
    void drawTerrainTools(Terrain& terrain);

    /// EditorAssets.cpp: the terrain's biome list and the asset editor (.biome,
    /// .foliage, .grass files: edited live through DataAssets, saved on demand).
    void drawTerrainBiomes(Terrain& terrain);
    void drawAssetsMenu();
    void drawAssetEditor();
    void drawNewAssetPopup();
    void openAsset(const std::string& path, bool keepHistory = false);
    void loadAssetCopy();
    /// A biome's foliage / grass list. owner: the terrain (in-scene biome: undo), null for a .biome file.
    /// `openNext` gets a plant file to open after the panel is drawn.
    bool drawPlantList(const char* label, std::vector<BiomePlant>& list, bool grass, std::string& openNext, GameObject* owner);
    void commitAssetCopy();
    /// Opens the "new asset" popup; onCreated runs with the new file's path.
    void newAssetDialog(const std::string& path, Json content, std::function<void(const std::string&)> onCreated);
    /// Terrain brush in the viewport (true = the tool owns the mouse this frame).
    bool terrainBrush(Terrain& terrain, const ViewProjector& view, DebugDraw& dd, glm::vec2 mouse);

    /// EditorFoliage.cpp: hand edits on a Foliage (FoliageEdits): place / erase.
    void drawFoliageTools(Foliage& foliage);
    /// Foliage brush in the viewport (true = the tool owns the mouse this frame).
    bool foliageBrush(Foliage& foliage, const ViewProjector& view, DebugDraw& dd, glm::vec2 mouse);

    /// EditorSpline.cpp: spline point editing.
    /// Where the mouse ray meets the ground: terrain or a (non-terrain) collider, whichever is nearer.
    std::optional<glm::vec3> groundUnder(const ViewProjector& view, glm::vec2 mouse) const;
    /// Draws the selected spline; while editing points, handles the mouse (true = it owns the mouse).
    bool splineViewport(Spline& spline, const ViewProjector& view, DebugDraw& dd, glm::vec2 mouse);
    void drawSplineTools(Spline& spline); ///< inspector: edit mode, selected point, tools
    void removeSelectedSplinePoint(Spline& spline);
    /// Sets a point's position (no undo step: inside an edit); river ends snap to water (moveSplinePoint).
    void placeSplinePoint(Spline& spline, size_t index, glm::vec3 world, float slack);
    /// The selected points: the primary one and the extra ones (Alt+click), valid indices only.
    std::vector<int> selectedSplinePoints(const Spline& spline) const;
    /// The selected river's profile window (River profile; Spline tools > "Profile").
    void drawRiverProfile(River& river);

    Engine* m_engine = nullptr;
    Mode m_mode = Mode::Off;
    Mode m_pendingMode = Mode::Off;
    bool m_hasPending = false;
    int m_frames = 0;
    std::vector<Component*> m_inspectScratch; ///< the selection's components while drawing the inspector
    /// By id, not pointer: the game may clear the scene (back to its menu) and
    /// take the camera object with it (docs/04-agent-handoff.md, gotchas).
    ObjectRef<> m_camera;
    glm::vec3 m_camPosition{0.0f}; ///< where a re-spawned camera starts
    float m_camYaw = 0.0f, m_camPitch = -0.3f, m_camSpeed = 12.0f;
    bool m_looking = false;
    ObjectRef<> m_selected;
    PickingPass* m_picking = nullptr;
    glm::vec2 m_pressPos{0.0f};
    bool m_pressInViewport = false;

    bool m_splineEdit = false;  ///< editing the selected spline's points (no move gizmo)
    bool m_splineSnap = true;   ///< dragged / added points land on the ground
    bool m_splineDragging = false;
    int m_splinePoint = -1;     ///< selected point, -1 = none
    glm::vec2 m_splineDragMouse{0.0f};
    float m_splineDragY = 0.0f;
    std::vector<int> m_splineMore; ///< extra selected points (Alt+click): channel / width edits apply to all

    bool m_riverProfile = false;                     ///< the River profile window is open
    std::shared_ptr<const TerrainData> m_profileData; ///< the snapshot m_profile was made from
    uint64_t m_profileRiver = 0;                     ///< the river m_profile is of
    RiverProfileView m_profile;                      ///< cached (sampling the ground is not free)
    int m_profileDrag = -1;                          ///< lock point being dragged in the profile, -1 = none
    float m_profileDragY = 0.0f, m_profileDragMouse = 0.0f; ///< its height and the mouse y when grabbed
    glm::vec2 m_profileRange{0.0f};                  ///< the plot's height range, frozen while dragging

    int m_foliageTool = -1;        ///< 0 = place, 1 = erase, -1 = off
    std::string m_foliageLayer;    ///< layer (FoliageType object name) placed / erased
    bool m_foliageAllLayers = false; ///< erase: every layer
    float m_foliageRadius = 8.0f;  ///< erase brush radius (m)
    bool m_foliageStroke = false;  ///< a place / erase stroke is under way (one undo step)
    glm::vec2 m_foliageLast{1e30f}; ///< where the stroke last placed (spacing)
    uint32_t m_foliageSeed = 1;    ///< placement randomness

    int m_terrainTool = -1; ///< Terrain::Brush::Mode, -1 = off
    Terrain::Brush m_brush;
    bool m_brushing = false;

    Gizmo m_gizmo;
    Gizmo::Options m_gizmoOptions;
    bool m_showCodeObjects = true;
    bool m_showIcons = true;
    /// Viewport icons, kept between frames to reuse their memory.
    struct IconCandidate {
        GameObject* object;
        int rank; ///< lower wins when an object has several
        const char* letter;
        uint32_t color;
    };
    struct Icon {
        glm::vec2 pos;
        uint64_t id;
    };
    std::vector<IconCandidate> m_iconCandidates;
    std::vector<Icon> m_icons;
    char m_filter[64] = {};

    Json m_playSnapshot;
    Json m_playStreamer; ///< the WorldStreamer's records when Play was pressed (restored on Stop)
    std::vector<UndoEntry> m_undo, m_redo;
    /// The selection's "before" state for one-frame edits (checkbox / combo,
    /// see drawField). Serializing the subtree is costly, so it's cached and
    /// re-taken only when stale: another selection, any undo-able change, undo /
    /// redo, or older than a second (runInEditor objects may change themselves).
    ObjectState m_editBefore;
    bool m_editBeforeValid = false;
    float m_editBeforeAge = 0.0f;
    bool m_editing = false;
    glm::vec3 m_eulerCache{0.0f};
    glm::quat m_eulerFor{0, 0, 0, 0};
    ObjectRef<> m_eulerObject; ///< (only compared, never looked up)

    std::string m_scenePath;
    char m_saveAsBuffer[256] = "scenes/untitled.json";
    bool m_openSaveAs = false;
    char m_prefabBuffer[256] = "prefabs/object.prefab";
    uint64_t m_overridesOf = 0;     ///< instance root whose override count is cached
    size_t m_overrideCount = 0;     ///< its overrides (prefab::countOverrides)
    float m_overridesAge = 1e9f;    ///< seconds since counted (diffing serializes the instance: not every frame)
    bool m_openSavePrefab = false;
    bool m_snapToPoints = true; ///< moving an object with SnapPoints snaps it to others nearby
    std::map<std::string, std::vector<std::string>> m_assetLists; ///< listAssets() by extensions
    float m_assetCacheAge = 1e9f; ///< all lists are re-scanned after 3 s (1e9 = now)
    std::string m_status;
    float m_statusTime = 0.0f;

    /// Asset editor (EditorAssets.cpp): an editable copy of one data file.
    std::string m_assetPath; ///< "" = closed
    std::vector<std::string> m_assetHistory; ///< Back
    uint64_t m_assetSeen = 0; ///< DataAssets::generation() the copy matches
    TerrainBiome m_assetBiome;
    std::unique_ptr<FoliageType> m_assetFoliage;
    std::unique_ptr<GrassLayer> m_assetGrass;
    MaterialAsset m_assetMaterial;
    bool m_openNewAsset = false;
    char m_newAssetBuffer[256] = {};
    std::string m_newAssetExt; ///< the extension the new file must keep
    Json m_newAssetContent;
    std::function<void(const std::string&)> m_newAssetDone;
};

} // namespace ve
