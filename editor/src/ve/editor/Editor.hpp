#pragma once

// =============================================================================
// Editor - the scene editor's working part. See docs/05-editor.md.
//
// Modes: Off (the game), Edit (game paused; selection, gizmo, picking, editor
// camera), Play (the game runs inside the editor; Stop restores every
// persistent object from the snapshot taken at Play).
//
// It draws what lies over the view (gizmo, icons, brushes) and has no panels:
// the program around it does (veditor/qt).
//
// A program that edits links ve_editor and calls Editor::install(engine); games have none of it.
// To make your own GameObject classes / components creatable and saved,
// register them with VE_REGISTER_TYPE (ve/scene/Reflection.hpp) and load
// your scene file at startup (ve::SceneSerializer::load).
// =============================================================================

#include "ve/assets/AudioCook.hpp"
#include "ve/assets/ModelData.hpp"
#include "ve/assets/TextureSettings.hpp"
#include "ve/core/Jobs.hpp"
#include "ve/core/EditorHook.hpp"
#include "ve/editor/AssetDocument.hpp"
#include "ve/editor/AssetThumbnails.hpp"
#include "ve/editor/Gizmo.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/TerrainMaps.hpp"
#include "ve/world/Vegetation.hpp"
#include "ve/world/WaterBody.hpp"
#include "ve/scene/ObjectRef.hpp"
#include "ve/scene/Reflection.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace ve {

class Engine;
class GameObject;
class Component;
class Mesh;
class Material;
class PickingPass;
class ReflectionProbe;
class ReflectionProbeGrid;
class Spline;
class Foliage;
struct FoliageInstanceInfo;
struct SplinePoint;
struct FieldInfo;
struct TypeInfo;

/// What an asset file is, by its extension (what the lists of assets sort by).
/// Custom: another kind of data file, the engine's or the game's own (TypeBuilder::asset); which one, assetKindOf() tells.
enum class AssetType { Model, Texture, Prefab, Material, Biome, SubBiome, Foliage, Grass, Audio, Custom, Scene, Data, Other };
/// The type of an asset file (scenes: .json files under scenes/). Main thread only.
AssetType assetTypeOf(const std::string& path);
/// The type's name for menus and the filter ("Models").
const char* assetTypeName(AssetType type);
/// A short tag drawn on an asset's tile ("MDL").
const char* assetTypeBadge(AssetType type);
/// The type's colour (tiles, badges), as ImGui's packed ABGR.
uint32_t assetTypeColor(AssetType type);

/// How an asset file is shown.
struct AssetKind {
    std::string title;  ///< What one is called ("Model", "Music mood").
    std::string badge;  ///< The tag on its tile ("MDL").
    uint32_t color = 0; ///< As ImGui's packed ABGR.
};
/// How to show an asset file, by its extension. Main thread only.
AssetKind assetKindOf(const std::string& path);

/// One asset file, as the editor's scan of the asset folders found it.
struct AssetFile {
    std::string path;   ///< asset path ("models/hut.gltf")
    std::string folder; ///< its folder ("models"; "" = the top)
    std::string name;   ///< file name
    AssetType type = AssetType::Other; ///< What it is.
    uint64_t bytes = 0; ///< Its size.
};

/// Something of the Create menu that is more than one component: see Editor::createPreset.
struct CreatePreset {
    std::string group; ///< The menu inside Create it belongs in ("Water"; "" = Create itself).
    std::string name;  ///< Unique ("River").
    std::string tip;   ///< What it makes, for people.
};

/// What the left mouse button does in the view while an object that has tools is selected.
struct EditorTools {
    int terrain = -1;                ///< A selected Terrain: the brush in use (Terrain::Brush::Mode), -1 = none.
    Terrain::Brush brush;            ///< Its size, strength, height and biome (its mode is `terrain`).
    int foliage = -1;                ///< A selected Terrain: 0 = place plants by hand, 1 = take them out, -1 = neither.
    std::string foliageLayer;        ///< The plant (its file's name) placed or taken out.
    bool foliageAllLayers = false;   ///< Taking out: whatever layer it is.
    float foliageRadius = 8.0f;      ///< Taking out: how far around the mouse (m).
    /// Something whose place is shown on the ground.
    struct Spread {
        Terrain::Spread what = Terrain::Spread::Biome; ///< What kind of thing.
        std::string name;            ///< Its name, for a plant its file's.
        bool operator==(const Spread&) const = default; ///< The same thing.
    };
    std::optional<Spread> spread;    ///< Coloured on the scene's terrain where it is or grows (Editor::spreadStatus), if any.
    bool splinePoints = false;       ///< A selected Spline: its points are edited, not the object moved.
    bool splineSnap = true;          ///< Points that are added or dragged land on the ground.
};

/// What a program built around the editor (veditor) gives it: see Editor::setHost.
struct EditorHost {
    std::string title;               ///< Shown in the window's title before the scene ("My Game").
    std::function<void()> exit;      ///< File > Exit and closing the window, once unsaved changes are dealt with.
    std::function<void()> update;    ///< Runs every frame, in Edit and Play; may draw over the view (ImGui).
    /// Asked first when Play is pressed: true = it handled it, false = play in the editor's view.
    std::function<bool()> play;
    /// What to do about unsaved changes.
    enum class Unsaved { Save, Discard, Cancel };
    /// Asks the user about them. Without it nothing asks: they are lost.
    /// @param what the names of what has changes
    std::function<Unsaved(const std::vector<std::string>& what)> askUnsaved;
    /// Asks for the file to save a scene as.
    /// @param suggested an asset path to start from
    /// @return the asset path chosen ("scenes/main.json"), "" = cancelled
    std::function<std::string(const std::string& suggested)> askScenePath;
    Json newScene;                   ///< What File > New scene starts with (scene file JSON; null: nothing).
};

/// Something else that is edited in the program, with changes of its own (the World Builder's land): they
/// are asked about before the program ends. See Editor::addDocument.
struct EditorDocument {
    std::string title;             ///< Its name in the question.
    std::function<bool()> unsaved; ///< Whether it has unsaved changes.
    std::function<bool()> save;    ///< Saves them; false = it couldn't.
};

/// What the editor says when something failed: "Couldn't save scenes/main.json: the file can't be written."
/// @param what what it tried, after "Couldn't" ("save scenes/main.json")
/// @param reason why it failed, without a capital; "" = not known
std::string failureText(const std::string& what, const std::string& reason = {});

/// The scene editor's working part: selection, the gizmo and tools in the view, undo / redo, scene
/// files, the list of assets (docs/05-editor.md). Editor::install().
class Editor : public EditorHook {
public:
    /// Puts an editor into a running engine: right after making the engine, before the scene is loaded.
    /// @return it, or null where there is nothing to look at (a server, the null GPU)
    static Editor* install(Engine& engine);
    /// The engine's editor, or null.
    static Editor* of(Engine& engine);

    /// Off (playing, editor hidden), Edit (world paused, editing), Play (playing with the editor open).
    enum class Mode { Off, Edit, Play };

    /// Engine: sets up the editor (picking, thumbnails).
    void init(Engine& engine);
    /// Engine: tears it down.
    void shutdown() override;

    /// Engine hooks (every frame).
    void beginFrame(float realDt) override; ///< shortcuts, editor camera, pick results
    void onGui() override;                  ///< gizmo, icons, debug shapes
    /// Whether the world is paused for editing (Edit mode).
    bool paused() const override { return m_mode == Mode::Edit; }
    /// In Edit mode, or about to be (a game that starts in the editor): loading
    /// then shows the editor's progress bar instead of the game's loading screen.
    bool editing() const override { return m_mode == Mode::Edit || (m_hasPending && m_pendingMode == Mode::Edit); }

    /// The current mode.
    Mode mode() const { return m_mode; }
    /// Switches mode (Edit pauses the world; leaving Edit for Play starts it).
    void setMode(Mode mode);

    /// Makes the editor a program of its own (veditor) instead of a layer over
    /// a running game: it is always open (Off means Edit), F2 switches between
    /// Edit and Play, File > Exit ends the program, closing the window asks
    /// about unsaved changes, and the window's title shows the scene. Call it
    /// once, after the Engine is made.
    void setHost(EditorHost host);
    /// Whether setHost() was called.
    bool standalone() const { return m_standalone; }
    /// Has a document's unsaved changes asked about when the program closes.
    void addDocument(EditorDocument document);
    /// Plays the game in the editor's view (Mode::Play), unless EditorHost::play handles it.
    /// The game's Engine::quit() then only stops playing.
    void play();
    /// Ends the program, also while playing, without asking about unsaved changes (confirmUnsaved does).
    void exitProgram();
    /// Whether the scene was edited since it was last saved, opened or made.
    bool unsavedChanges() const { return m_dirty; }
    /// Runs `then` now, or if there are unsaved changes first asks whether to
    /// save them (EditorHost::askUnsaved: `then` doesn't run on Cancel or when
    /// saving fails). What File > New, Open and Exit go through.
    /// @param everything also about data files and addDocument()'s (the program ends)
    void confirmUnsaved(std::function<void()> then, bool everything = false);
    /// The data files (materials, biomes, plants) with changes that aren't written yet.
    static std::vector<std::string> unsavedAssets();
    /// The scene file being edited, as an asset path ("" = never saved).
    const std::string& scenePath() const { return m_scenePath; }
    /// The scene as it is being edited, as scene file JSON (while playing: as it was before Play).
    Json editedScene() const;
    /// Puts a scene from JSON in place of the open one, as unsaved changes
    /// (work recovered after a crash).
    /// @param path the scene file it belongs to ("" = never saved)
    void replaceScene(const Json& scene, const std::string& path);
    /// Every object was destroyed and made again with the same ids (the game's
    /// code was replaced): forgets what it knew about the old ones.
    void sceneReplaced() override;
    /// Has a short message shown (status()).
    /// @param seconds how long it stays
    void showStatus(std::string text, float seconds = 3.0f)
    {
        m_status = std::move(text);
        m_statusTime = seconds;
    }

    /// The active selected object (the last one selected: the inspector's
    /// tools, the pivot "Active"), or null.
    GameObject* selected() const;
    /// Selects only `object` (null = nothing).
    void select(GameObject* object);
    /// Every selected object in the order they were selected, the active one
    /// (selected()) last; destroyed ones are left out.
    std::vector<GameObject*> selection() const;
    /// Whether `object` is selected (active or not).
    bool isSelected(const GameObject& object) const;
    /// Adds `object` to the selection and makes it the active one (Shift+click; null: no change).
    void addToSelection(GameObject* object);
    /// Ctrl+click: adds `object`, or takes it out if it was selected (the
    /// most recently selected of the rest becomes the active one).
    void toggleSelection(GameObject* object);
    /// Selects exactly `objects` (the last one is the active one; empty = nothing).
    void selectMany(const std::vector<GameObject*>& objects);
    /// Selects the objects whose screen box lies inside the rectangle
    /// `a`..`b` (window pixels, any two corners), as a box drag in the
    /// viewport does: whole persistent objects (as a click picks them),
    /// fully inside, in front of the camera. `additive`: added to the selection.
    /// Returns how many it found.
    size_t boxSelect(glm::vec2 a, glm::vec2 b, bool additive);

    /// Where the gizmo sits when several objects are selected.
    enum class Pivot {
        Center, ///< the middle of their positions
        Active, ///< the active object's position (and rotation, with local axes)
    };
    /// The multi-selection pivot (toolbar).
    Pivot pivot() const { return m_pivotMode; }
    /// Sets the multi-selection pivot.
    void setPivot(Pivot pivot) { m_pivotMode = pivot; }
    /// Moves, turns and scales the selected objects around the pivot, as the
    /// gizmo does (one undo step). Children of selected objects follow their
    /// parent instead of being moved twice; `scale` multiplies each object's
    /// own scale and its distance from the pivot.
    /// @param move world offset (m)
    /// @param rotate world rotation about the pivot
    /// @param scale per-axis factor in the pivot's axes
    void transformSelection(const glm::vec3& move, const glm::quat& rotate = glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
                            const glm::vec3& scale = glm::vec3(1.0f));
    /// Picks the object under a framebuffer pixel (result arrives a few frames later).
    void requestPick(glm::ivec2 pixel);
    /// Finds the object under a framebuffer pixel without selecting it.
    /// @param found gets it (null: nothing is there) a few frames later, in Edit mode
    void pickObject(glm::ivec2 pixel, std::function<void(GameObject*)> found);

    /// Undo-able structural operations.
    GameObject* createObject(const Json& json, GameObject* parent, const std::string& label);
    /// Deletes an object (undoable).
    void deleteObject(GameObject& object);
    /// Duplicates an object and its children with new ids (undoable); returns the copy.
    GameObject* duplicate(GameObject& object);
    /// Deletes every selected object (one undo step). Objects made by game code
    /// are left alone (a status message says so). Returns how many were deleted.
    size_t deleteSelection();
    /// Duplicates every selected object (one undo step: Ctrl+D) and selects
    /// the copies. Returns them.
    std::vector<GameObject*> duplicateSelection();
    /// Puts the selected objects under a new empty object at their centre
    /// (one undo step; under their common parent if they share one, otherwise
    /// at the top), keeping where they are in the world, and selects it.
    /// Null when nothing persistent is selected.
    GameObject* groupSelection(const std::string& name = "Group");
    /// Selects everything the hierarchy lists: the objects matching its filter,
    /// or with no filter every whole persistent object (Ctrl+A). Returns how many.
    size_t selectAllVisible();
    /// The hierarchy filter: words that must all appear in an object's name,
    /// and `t:Name` words matching its class or one of its components'
    /// (case-insensitive, part of the name is enough; "t:light" finds every light).
    std::string hierarchyFilter() const { return m_filter; }
    /// Sets the hierarchy filter (see hierarchyFilter; at most 63 characters).
    void setHierarchyFilter(const std::string& filter);
    /// Whether `object` matches the hierarchy filter (always, with none).
    bool matchesHierarchyFilter(const GameObject& object) const;
    /// What undo() would take back ("Move"), "" = nothing.
    std::string undoLabel() const { return m_undo.empty() ? std::string() : m_undo.back().label; }
    /// What redo() would do again, "" = nothing.
    std::string redoLabel() const { return m_redo.empty() ? std::string() : m_redo.back().label; }
    /// Undoes the last edit.
    void undo();
    /// Redoes the last undone edit.
    void redo();

    /// Everything until endGroup() becomes one undo step. For several changes that belong together;
    /// nothing in between may open a scene, undo or redo.
    void beginGroup();
    /// Ends it.
    /// @param label what Edit > Undo calls it
    void endGroup(const std::string& label);
    /// Ends it and takes everything since beginGroup() back, as if it had never been done.
    void cancelGroup();

    /// Moves spline point `index` to `world` (one undo step), as dragging it
    /// does: a River's first or last point that lands within `slack` metres
    /// of other water snaps onto it and sets the river's branchesFrom /
    /// joinsInto; one that lands away from water clears it.
    void moveSplinePoint(Spline& spline, size_t index, const glm::vec3& world, float slack = 3.0f);
    /// Makes an object that lays a sub-biome in a circle in front of the camera (a TerrainMask), selected.
    /// @param subBiome its name
    GameObject* createSubBiomeArea(const std::string& subBiome);
    /// The same with a biome, which then lies there over the land's own.
    /// @param biome its name
    GameObject* createBiomeArea(const std::string& biome);
    /// What the picture of EditorTools::spread shows or waits for ("Covers 12.5% of the area shown"); "" without one.
    const std::string& spreadStatus() const { return m_spreadStatus; }

    // --- Terrain maps (TerrainMaps.hpp) -------------------------------------------------
    /// How a terrain's baked maps (moisture, water, shade...) are.
    enum class TerrainMapsState {
        None,      ///< Nothing is baked.
        Checking,  ///< Not compared with the ground yet.
        Current,   ///< As a bake would make them now.
        OutOfDate, ///< The ground, the water or the settings changed since.
        Baking,    ///< Being baked, or waiting for the ground to settle.
        Failed,    ///< The last bake didn't work: terrainMapsError().
    };
    /// How the scene's terrain's maps are; they are compared again after each change.
    TerrainMapsState terrainMapsState(const Terrain& terrain) const;
    /// Why the last bake failed, or "".
    const std::string& terrainMapsError() const { return m_mapsError; }
    /// Bakes the maps on a worker, into Terrain::mapsFolder (chosen when it is empty: the
    /// world's baked/maps, or terrain/<scene>_maps). False while one is under way or a game plays.
    /// @param whenSettled first wait until the ground hasn't changed for a moment (after new land was baked)
    bool bakeTerrainMaps(Terrain& terrain, bool whenSettled = false);
    /// Whether a bake of the maps is waiting or under way.
    bool bakingTerrainMaps() const;
    /// What the maps are baked with: from the world's world.json, or settings.json beside the maps.
    TerrainMapSettings terrainMapSettings(const Terrain& terrain) const;
    /// Writes them there; the maps are out of date until they are baked. False when it can't.
    bool setTerrainMapSettings(const Terrain& terrain, const TerrainMapSettings& settings);

    // --- World streaming (WorldStreamer.hpp) ----------------------------------------------
    /// A top-level object that could stream.
    struct StreamingCandidate {
        uint64_t id = 0;        ///< Its id.
        std::string name;       ///< Its name.
        bool suggested = false; ///< A plain object or prefab; false for the game's own classes, which may count on staying loaded.
    };
    /// The visible top-level objects that don't stream yet but could, in the scene's order. Left out is
    /// what the whole scene needs or what shapes the land: terrain, water, roads, stamps, clearings,
    /// navigation, networked objects.
    std::vector<StreamingCandidate> streamingCandidates() const;
    /// Makes the scene stream (one undo step): gives it a WorldStreamer with a sector folder named
    /// after the scene, where it has none, and `objects` a Streaming component. The next save splits the scene.
    /// @param objects ids of top-level objects
    /// @param loadDistance metres from the camera within which they are loaded
    /// @return false when not in Edit mode, or the scene has never been saved
    bool setUpStreaming(const std::vector<uint64_t>& objects, float loadDistance);

    // --- For panels -------------------------------------------------------------------
    /// Starts one undo step over the selected objects: call it before changing their fields, transforms or
    /// components, then endChange(). World rebuilds wait in between, so it can span a drag. Inside
    /// another change it does nothing.
    void beginChange();
    /// Ends it: one undo step, or none if nothing changed.
    /// @param label what Edit > Undo calls it
    /// @param moved transforms were changed: physics bodies follow
    void endChange(const std::string& label, bool moved = false);
    /// Between beginChange() and endChange().
    bool changing() const { return m_multiEditing; }
    /// Adds a component to every selected object that is saved in the scene (one undo step).
    void addComponent(const TypeInfo& type);
    /// Puts objects under another (one undo step), where they are in the world. Objects made by game
    /// code, and ones `parent` is inside of, stay.
    /// @param ids what to move; an object whose parent moves too goes with it
    /// @param parent null = the top level
    void moveUnder(const std::vector<uint64_t>& ids, GameObject* parent);
    /// Saves an object made by game code with the scene from now on, with its components (undoable).
    void makePersistent(GameObject& object);
    /// Writes a prefab instance's changes to its file: every instance follows. Can't be undone.
    /// @param root the instance's top object
    void applyPrefab(GameObject& root);
    /// Drops a prefab instance's own changes (undoable). It is made again: pointers to it are gone.
    void revertPrefab(GameObject& root);
    /// Makes a prefab instance a plain object, no longer linked to the file (undoable).
    void unpackPrefab(GameObject& root);
    /// Saves an object with its children as a prefab file; it becomes an instance of it (undoable; the file stays).
    /// @param path an asset path ("prefabs/hut.prefab")
    /// @return false if the file can't be written
    bool savePrefab(GameObject& object, const std::string& path);
    /// Where a prefab of `object` would go, from its name ("prefabs/old_hut.prefab").
    static std::string prefabPathFor(const GameObject& object);
    /// What createPreset() can make, in menu order: decals, splines, roads, water, sounds.
    static const std::vector<CreatePreset>& createPresets();
    /// Makes one of them where placePoint() is (one undo step) and selects it. Splines, roads and
    /// water start with their points being edited.
    /// @param name a CreatePreset's
    /// @return null for an unknown name
    GameObject* createPreset(const std::string& name);
    /// What is under a pixel of the engine's window: the ground there, or 8 m ahead.
    glm::vec3 pointUnder(glm::vec2 pixel) const;
    /// Marks a point in the view while something is dragged over it (nothing: no longer).
    void showDropPoint(std::optional<glm::vec3> point) { m_dropPoint = point; }
    /// Where the view is seen from.
    struct View {
        glm::vec3 position{0.0f}; ///< In the world (m).
        float yaw = 0.0f;         ///< Turned to the left by this much (radians); 0 = along -z.
        float pitch = 0.0f;       ///< Looking up by this much (radians), -1.55 to 1.55.
    };
    /// Where the editor's own camera is, also while a game's is used.
    View view() const;
    /// Puts it there, as flying there does.
    void setView(const View& view);
    /// Moves the view back or forward, without turning it, until the whole selection is seen (F).
    void frameSelection();
    /// Where new objects go: what the middle of the view looks at, or 8 m ahead.
    glm::vec3 placePoint() const;
    /// The move / rotate / scale handles' mode, axes and snapping.
    Gizmo::Options& gizmoOptions() { return m_gizmoOptions; }
    /// Whether objects made by game code are listed, and their icons shown.
    bool codeObjectsShown() const { return m_showCodeObjects; }
    /// Shows or hides them.
    void showCodeObjects(bool show) { m_showCodeObjects = show; }
    /// Whether the view has icons for lights, sounds and other invisible things.
    bool iconsShown() const { return m_showIcons; }
    /// Shows or hides them.
    void showIcons(bool show) { m_showIcons = show; }
    /// Whether moving an object with SnapPoints snaps it to others nearby.
    bool snapsToPoints() const { return m_snapToPoints; }
    /// Turns that on or off.
    void setSnapToPoints(bool on) { m_snapToPoints = on; }
    /// The last message of showStatus(), "" once its time is up.
    std::string status() const { return m_statusTime > 0.0f ? m_status : std::string(); }

    /// Saves the scene's persistent objects to `path` (SceneSerializer::save), and the streamed ones
    /// of a big world to its sector files (WorldStreamer::sectorFolder). Under another path than
    /// scenePath() the new scene gets a sector folder of its own. When a sector file can't be
    /// written nothing else is, and the status says why.
    /// @return whether it is saved
    bool saveScene(const std::filesystem::path& path);
    /// Clears the scene and loads `path` (with loading progress). A file that
    /// can't be read leaves the scene as it is, with a message.
    void openScene(const std::filesystem::path& path);
    /// Clears the scene's persistent objects (a new, empty scene, or EditorHost::newScene).
    void newScene();

    // --- Assets (EditorAssetFiles.cpp) --------------------------------------------
    /// Adds an asset to the scene at `position` (one undo step), and selects it: a model
    /// (a ModelInstance), a prefab (a linked instance), a sound (an
    /// AudioSource), an image (a decal projecting it down), a data file that a component uses
    /// (AssetTypeInfo::component). Null for files that can't be placed (materials, other data files, scenes).
    GameObject* placeAsset(const std::string& path, const glm::vec3& position);
    /// Whether placeAsset() makes something of this kind of file.
    static bool canPlace(const std::string& path);
    /// Lists the asset files again; it also does so by itself every 5 s while
    /// somebody asks for them (assetFiles(), listAssets()). A worker reads the folders, so this
    /// returns at once and the new list appears some frames later, in Edit
    /// mode. Called while a scan is running, another one follows it, so files
    /// written just before the call aren't missed.
    void refreshAssetBrowser() { scanBrowser(); }
    /// Whether a scan is under way that hasn't reached the list yet.
    bool assetBrowserScanning() const { return m_browserScan != nullptr; }
    /// Whether the list, as last scanned, has the asset `path` ("models/hut.gltf").
    bool assetBrowserLists(const std::string& path) const;
    /// The asset files, as last scanned, with one of `extensions` (".gltf
    /// .glb"; empty = every one): what the pickers and menus list. Sorted
    /// paths, without the settings files kept next to assets. Empty until the
    /// first scan is in; never reads the disk itself.
    std::vector<std::string> listAssets(const std::string& extensions);
    /// Selects an asset: a panel shows its folder, details and cook settings ("" = none).
    void browseTo(const std::string& path);
    /// The asset selected with browseTo() ("" = none).
    const std::string& browsedAsset() const { return m_browserSelected; }
    /// Another number after each browseTo(), also with the asset that is selected already.
    uint32_t browseRequests() const { return m_browseRequests; }
    /// Writes an image's `<image>.texture` settings and reloads the texture
    /// in place if it's loaded (AssetManager::reloadTexture): materials show
    /// the change at once, and the cooked copy is made again in the background.
    /// False if the file can't be written.
    bool saveTextureSettings(const std::string& imagePath, const TextureSettings& settings);
    /// Writes a model's `<model>.model` settings; the next load of the model
    /// uses them (it's dropped from the cache). `cookNow`: cook it right away
    /// (LODs, impostors; waits). False if the file can't be written or the cook fails.
    bool saveModelSettings(const std::string& modelPath, const ModelSettings& settings, bool cookNow = false);
    /// Writes a sound's `<sound>.audio` cook settings (used by its next cook). False if the file can't be written.
    bool saveAudioSettings(const std::string& soundPath, const AudioSettings& settings);
    /// Deletes an asset's settings file (`.texture`, `.model`, `.audio`): back
    /// to the defaults; reloads a loaded texture. False if there was none.
    bool resetAssetSettings(const std::string& path);
    /// The pictures of assets (null before init()).
    AssetThumbnails* thumbnails() { return m_thumbnails.get(); }
    /// Shows a mirror ball at the capture point of each ReflectionProbe near
    /// the camera (View > Show reflection probes), in Edit mode.
    void showReflectionProbes(bool on) { m_showProbes = on; }
    /// Whether they are shown.
    bool reflectionProbesShown() const { return m_showProbes; }
    /// Every asset file as last scanned, sorted by path. Asking keeps the list fresh: call it
    /// while it is shown (a few times a second), and see assetListVersion() for changes.
    const std::vector<AssetFile>& assetFiles()
    {
        m_assetListsShown = true;
        return m_browserEntries;
    }
    /// Every folder of the assets, sorted ("" = the top, first).
    const std::vector<std::string>& assetFolders() const { return m_browserFolders; }
    /// Another number after every scan that found something else.
    uint32_t assetListVersion() const { return m_assetListVersion; }
    // --- Tools of what is selected ----------------------------------------------------
    /// What the mouse does in the view: for a panel to show and set.
    EditorTools& tools() { return m_tools; }
    /// One stroke of a brush over a terrain without the mouse (one undo step).
    /// @param path where the brush goes, world x and z (m); one point = it stays there
    /// @param seconds how long each place on the way is brushed, as if the mouse were held there
    void brushTerrain(Terrain& terrain, const Terrain::Brush& brush, const std::vector<glm::vec2>& path, float seconds);
    /// Places plants by hand, one at each point, turned and sized at random (one undo step).
    /// @param layer the plant's file name without its extension, as in EditorTools::foliageLayer
    /// @param points world x and z (m)
    /// @return how many; 0 when the terrain grows no such plant
    size_t placePlants(Terrain& terrain, const std::string& layer, const std::vector<glm::vec2>& points);
    /// Takes plants out by hand (one undo step). Only near the view, where they are loaded.
    /// @param layer which plant, "" = all
    /// @param points world x and z (m)
    /// @param radius how far around each point (m)
    /// @return how many
    size_t erasePlants(Terrain& terrain, const std::string& layer, const std::vector<glm::vec2>& points, float radius);
    /// Takes back every brush stroke on a terrain (undoable).
    void clearTerrainEdits(Terrain& terrain);
    /// Takes back every plant placed or taken out by hand (undoable).
    void clearFoliageEdits(Terrain& terrain);
    /// The selected points of a spline: the active one first (valid indices only).
    std::vector<int> selectedSplinePoints(const Spline& spline) const;
    /// Starts editing points with this one selected (-1: none).
    void selectSplinePoint(int index);
    /// Starts editing points with all of them selected.
    void selectAllSplinePoints(const Spline& spline);
    /// Removes the active selected point (undoable).
    void removeSelectedSplinePoint(Spline& spline);
    /// What setSelectedSplinePoints() changes besides a channel.
    static constexpr int kSplinePosition = -2, kSplineWidth = -1;
    /// Changes the selected points: a position only the active one's, a width or channel all of them.
    /// Between beginChange() and endChange().
    /// @param point the active point as it should be
    /// @param channel kSplinePosition, kSplineWidth or an index into Spline::channels()
    void setSelectedSplinePoints(Spline& spline, const SplinePoint& point, int channel);
    /// How a spline's named value per point is edited.
    struct SplineChannel {
        std::string name;       ///< "depth"
        std::string tooltip;    ///< What it does ("" = not known: a game's own).
        float max = 100.0f;     ///< Its values go from 0 to this.
        float base = -1.0f;     ///< What it multiplies, in `unit` (-1: nothing to show).
        std::string unit = "m"; ///< That one's unit.
        bool toggle = false;    ///< On (1) or off (0) instead of a number.
    };
    /// @param index into Spline::channels()
    static SplineChannel splineChannel(const Spline& spline, size_t index);
    /// Turns the spline around: its last point becomes the first (undoable).
    void reverseSpline(Spline& spline);
    /// Puts every point on the terrain (undoable).
    void dropSplineToGround(Spline& spline);
    /// The water at an end of a river.
    struct RiverJoin {
        std::string water;  ///< The river's or lake's name, "" = none.
        bool named = false; ///< The river says so itself; otherwise they only touch.
    };
    /// @param mouth its last point; false = its first
    RiverJoin riverJoin(const River& river, bool mouth) const;
    /// The river no longer names the water at that end (undoable).
    void unjoinRiver(River& river, bool mouth);
    /// What is wrong with where a probe captures from, "" = nothing.
    std::string probeProblem(const ReflectionProbe& probe) const;
    /// Whether it has been captured, for people.
    std::string probeState(const ReflectionProbe& probe) const;
    /// Captures every probe of the scene again, each when the camera comes near.
    void captureProbes();
    /// Fills a grid with probes, instead of those it placed before (undoable).
    void placeProbes(ReflectionProbeGrid& grid);
    /// Removes the ones it placed (undoable).
    void removeProbes(ReflectionProbeGrid& grid);

    /// What is known about an asset's cooked copy, for people ("" = it isn't cooked). Reads the
    /// disk and may hash the file: not every frame.
    std::string cookedState(const std::string& path) const;
    /// The material names of a glTF model: what ModelSettings::materials can replace. Reads the file.
    std::vector<std::string> materialSlots(const std::string& modelPath) const;
    /// The default action of an asset (double-click): place it, open it or edit it.
    void openOrPlaceAsset(const std::string& path);
    /// Opens a data file (.material, .biome, .mood, a game's own kind...) in the asset editor.
    /// @param keepHistory previousAsset() returns to the one open now
    void openAsset(const std::string& path, bool keepHistory = false);
    /// The file open there (its path is "" if none is).
    AssetDocument& asset() { return m_asset; }
    /// Another number each time somebody asks for a file to be opened: a panel comes to the front.
    uint32_t assetRequests() const { return m_assetRequests; }
    /// Whether there is one to go back to.
    bool hasPreviousAsset() const { return !m_assetHistory.empty(); }
    /// Back to the file this one was opened from.
    void previousAsset();
    /// Writes a data file's changes, and says so; false if it can't.
    bool saveAsset(const std::string& path);
    /// Makes a new data file (any extension of TypeRegistry::assetTypes()) with the type's defaults.
    /// @return false if there is one, or it can't be written
    bool createAsset(const std::string& path);
    bool createAsset(const std::string& path, const Json& content); ///< The same with this content.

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

    /// Editor.cpp: modes, shortcuts, scene files.
    void handleShortcuts();
    void drawLoading();
    void drawPlayToolbar();
    void updateTitle();

    /// EditorUndo.cpp: snapshots and undo / redo.
    ObjectState snapshot(uint64_t id) const;
    void restoreSnapshot(const Json& sceneJson);
    void applyStates(const std::vector<ObjectState>& states);
    void pushUndo(UndoEntry entry);
    /// EditorStreaming.cpp: called before `object` is destroyed. If it is the world's streamer, what it
    /// has streamed out is loaded first.
    void keepStreamed(GameObject& object);
    /// Undo steps from before a scene moved to another sector folder don't lead back to the old one.
    void renameSectorFolder(uint64_t streamer, const std::string& from, const std::string& to);
    void beginEdit(GameObject& object);
    void endEdit(const std::string& label);
    void afterTransformEdit(GameObject& object);
    /// Starts one undo step over several objects: snapshots them.
    void beginMultiEdit(const std::vector<GameObject*>& objects);
    /// Ends it: one undo entry with every object that changed.
    void endMultiEdit(const std::string& label);

    /// EditorSelection.cpp: the selection set and what works on all of it.
    /// The selected objects without those whose ancestor is selected too
    /// (moved, duplicated and deleted with it); persistent ones only if `persistentOnly`.
    std::vector<GameObject*> selectionRoots(bool persistentOnly = false) const;
    /// A click in the view with the modifiers held: plain = select, Ctrl = toggle, Shift = add.
    void clickSelect(GameObject* object);
    /// The multi-selection gizmo (a hidden pivot object it drives); true while it owns the mouse.
    bool multiGizmo(const ViewProjector& view, DebugDraw& dd);
    /// The pivot's world position for `objects` (Pivot mode).
    glm::vec3 pivotPoint(const std::vector<GameObject*>& objects) const;
    /// Moves `objects` from their remembered start state (m_multiStart) by a pivot change.
    void applyPivotDelta(const glm::vec3& pivot0, const glm::quat& rot0, const glm::vec3& pivot1, const glm::quat& rot1,
                         const glm::vec3& scale);

    /// EditorProbes.cpp: reflection probes.
    /// The selected object's probe box and capture point (red: inside something), or its probe grid's area.
    void drawProbeShapes(const GameObject& object, DebugDraw& dd);
    /// A mirror ball at each capture point near the camera while View > Show reflection probes is on.
    void updateProbeBalls();
    void updateTerrainMaps(float dt);
    void updateSpread(float dt); ///< EditorGrowth.cpp

    /// EditorViewport.cpp: editor camera, icons, picking, gizmo, terrain tools.
    GameObject* camera() const; ///< the editor camera, null if gone (e.g. the scene was cleared)
    GameObject& ensureCamera(); ///< spawns it if needed
    Camera* gameCamera() const; ///< the scene's own active camera with the highest priority (null = none)
    void viewFromGameCamera();  ///< moves the editor's view to where the scene's camera is, else over the middle of the world
    void updateCamera(float dt);
    void drawViewport();
    /// Terrain brush in the viewport (true = the tool owns the mouse this frame).
    bool terrainBrush(Terrain& terrain, const ViewProjector& view, DebugDraw& dd, glm::vec2 mouse);

    /// EditorAssetFiles.cpp: the list of asset files.
    void scanBrowser();     ///< starts reading the asset folders on a worker
    void updateAssetList(); ///< every frame in Edit mode: thumbnails, scans that are due or finished
    void drawDropPoint();   ///< showDropPoint()'s

    /// EditorFoliage.cpp: plants placed and taken out by hand (the Terrain's FoliageEdits).
    /// Place / erase brush in the viewport (true = the tool owns the mouse this frame).
    bool foliageBrush(Terrain& terrain, const ViewProjector& view, DebugDraw& dd, glm::vec2 mouse);

    /// Adds a plant to the edits, turned and sized at random. Inside an edit.
    void addPlant(Foliage& foliage, FoliageEdits& edits, const std::string& layer, glm::vec2 point);
    /// Takes plants out of the edits or what the rules placed. Inside an edit.
    void takeOutPlants(Foliage& foliage, FoliageEdits& edits, const std::vector<FoliageInstanceInfo>& plants);

    /// EditorSpline.cpp: spline point editing.
    /// Where the mouse ray meets the ground: terrain or a (non-terrain) collider, whichever is nearer.
    std::optional<glm::vec3> groundUnder(const ViewProjector& view, glm::vec2 mouse) const;
    /// Draws the selected spline; while editing points, handles the mouse (true = it owns the mouse).
    bool splineViewport(Spline& spline, const ViewProjector& view, DebugDraw& dd, glm::vec2 mouse);
    /// Sets a point's position (no undo step: inside an edit); river ends snap to water (moveSplinePoint).
    void placeSplinePoint(Spline& spline, size_t index, glm::vec3 world, float slack);

    Engine* m_engine = nullptr;
    Mode m_mode = Mode::Off;
    Mode m_pendingMode = Mode::Off;
    bool m_hasPending = false;
    int m_frames = 0;
    /// By id, not pointer: the game may clear the scene (back to its menu) and
    /// take the camera object with it (docs/04-agent-handoff.md, gotchas).
    ObjectRef<> m_camera;
    glm::vec3 m_camPosition{0.0f}; ///< where a re-spawned camera starts
    bool m_aboveGround = false;    ///< the view waits for the terrain to stand over it (viewFromGameCamera)
    float m_camYaw = 0.0f, m_camPitch = -0.3f, m_camSpeed = 12.0f;
    bool m_looking = false;
    ObjectRef<> m_selected;                     ///< the active selected object
    std::vector<ObjectRef<>> m_moreSelected;    ///< the other selected objects, oldest first
    Pivot m_pivotMode = Pivot::Center;
    ObjectRef<> m_pivot;                        ///< hidden object the multi-selection gizmo moves
    /// The multi-selection gizmo's drag: where each moved object started.
    struct MultiStart {
        uint64_t id;
        glm::vec3 position;  ///< world
        glm::quat rotation;  ///< world
        glm::vec3 scale;     ///< local
    };
    std::vector<MultiStart> m_multiStart;
    glm::vec3 m_pivotStartPos{0.0f};
    glm::quat m_pivotStartRot{1.0f, 0.0f, 0.0f, 0.0f};
    std::vector<ObjectState> m_multiBefore; ///< an edit of several objects: how they were before it
    bool m_multiEditing = false;
    int m_pickMode = 0;                         ///< the pending GPU pick: 0 = select, 1 = toggle (Ctrl), 2 = add (Shift)
    bool m_boxSelecting = false;                ///< a box drag in the viewport is under way
    std::function<void(GameObject*)> m_picked;  ///< pickObject(): gets the pending pick instead
    PickingPass* m_picking = nullptr;
    glm::vec2 m_pressPos{0.0f};
    bool m_pressInViewport = false;

    EditorTools m_tools;
    bool m_splineDragging = false;
    int m_splinePoint = -1;     ///< selected point, -1 = none
    glm::vec2 m_splineDragMouse{0.0f};
    float m_splineDragY = 0.0f;
    std::vector<int> m_splineMore; ///< extra selected points (Alt+click): channel / width edits apply to all

    bool m_foliageStroke = false;  ///< a place / erase stroke is under way (one undo step)
    glm::vec2 m_foliageLast{1e30f}; ///< where the stroke last placed (spacing)
    uint32_t m_foliageSeed = 1;    ///< placement randomness

    bool m_brushing = false;

    Gizmo m_gizmo;
    Gizmo::Options m_gizmoOptions;
    bool m_showCodeObjects = true;
    bool m_showIcons = true;
    bool m_showProbes = false; ///< mirror balls at the reflection probes' capture points
    std::vector<ObjectRef<GameObject>> m_probeBalls;
    std::shared_ptr<Mesh> m_probeBallMesh;
    std::shared_ptr<Material> m_probeBallMaterial;
    /// Viewport icons, kept between frames to reuse their memory.
    /// What stands for an object without a shape in the view.
    enum class Marker { Light, Sun, Ambient, Probe, Zone, Sound, Camera, Decal, Empty };
    struct IconCandidate {
        GameObject* object;
        int rank; ///< lower wins when an object has several
        Marker marker;
        uint32_t color;
    };
    struct Icon {
        glm::vec2 pos;
        uint64_t id;
    };
    std::vector<IconCandidate> m_iconCandidates;
    std::vector<Icon> m_icons;
    char m_filter[64] = {};

    /// Editor.cpp: what Play notes besides the scene's objects, for Stop.
    void rememberForStop();
    /// The renderer's options and which passes run, as they were when Play was pressed.
    void restoreRenderer();
    /// While playing: the game's camera, or the editor's as long as it has none.
    void updatePlayCamera();

    Json m_playSnapshot;
    std::set<uint64_t> m_playRuntime; ///< ids of the objects made at run time that were there when Play was pressed (a DayNightCycle's sun)
    std::unique_ptr<RendererSettings> m_playRenderer; ///< the renderer's options then
    std::map<std::string, bool> m_playPasses;         ///< which render passes ran then
    glm::vec3 m_playCamera{0.0f}; ///< where the editor's camera was then
    int m_playFrames = 0;         ///< frames since Play was pressed
    struct TerrainMapsWork;
    std::shared_ptr<TerrainMapsWork> m_mapsWork; ///< a bake or a check of the terrain's maps
    uint64_t m_mapsWanted = 0;    ///< id of the terrain whose maps to bake next (0: none)
    uint64_t m_mapsChecked = 0;   ///< id of the terrain m_mapsCurrent is about (0: not known)
    bool m_mapsCurrent = false;
    bool m_mapsLooked = false;    ///< a check for m_mapsVersion was started
    uint64_t m_mapsVersion = 0;   ///< Terrain::version() last seen
    float m_mapsSettled = 0.0f;   ///< seconds since that changed
    std::string m_mapsError;
    struct SpreadWork;
    std::shared_ptr<SpreadWork> m_spread, m_spreadNext; ///< the picture that is shown, and the one being made
    std::string m_spreadKey, m_spreadStatus; ///< what the picture should be for; spreadStatus()
    float m_spreadSettled = 0.0f;            ///< seconds since that changed
    float m_playTimeScale = 1.0f; ///< Time::timeScale when Play was pressed (restored on Stop)
    bool m_exiting = false;       ///< exitProgram() was called: quit() is no longer the game's
    Json m_playStreamer; ///< the WorldStreamer's records when Play was pressed (restored on Stop)
    std::vector<UndoEntry> m_undo, m_redo;
    std::optional<UndoEntry> m_group; ///< beginGroup(): what was done since
    bool m_groupDirty = false;        ///< unsavedChanges() before it
    ObjectState m_editBefore; ///< an edit of one object: how it was before it
    bool m_editing = false;

    std::string m_scenePath;
    bool m_standalone = false;            ///< setHost() was called
    EditorHost m_host;
    bool m_dirty = false;                 ///< unsavedChanges()
    std::vector<EditorDocument> m_documents; ///< addDocument()
    std::string m_title;                  ///< the window title set last
    float m_prefabCheckAge = 0.0f;  ///< seconds since prefab::reloadChanged
    std::optional<glm::vec3> m_dropPoint; ///< showDropPoint()
    bool m_snapToPoints = true; ///< moving an object with SnapPoints snaps it to others nearby
    std::map<std::string, std::vector<std::string>> m_assetLists; ///< listAssets() by extensions, of the last scan
    bool m_assetListsShown = false; ///< listAssets() was called since the last frame's check for a scan
    std::string m_status;
    float m_statusTime = 0.0f;

    /// The data file being edited (EditorAssets.cpp): an editable copy.
    AssetDocument m_asset;
    std::vector<std::string> m_assetHistory; ///< previousAsset()
    uint32_t m_assetRequests = 0;            ///< assetRequests()

    /// What a scan of the asset folders found (filled by a worker).
    struct BrowserScan {
        std::vector<AssetFile> entries; ///< sorted by path
        std::vector<std::string> folders;  ///< sorted ("" first)
        bool complete = false;             ///< it got to the end
    };
    /// The scan's job: reads only its arguments.
    static void readAssetFolders(const std::vector<std::filesystem::path>& roots, BrowserScan& out, const std::atomic<bool>& cancelled);
    std::shared_ptr<BrowserScan> m_browserScan; ///< the running scan's result (null = none runs)
    jobs::Handle m_browserScanJob;
    std::unique_ptr<AssetThumbnails> m_thumbnails;
    std::vector<AssetFile> m_browserEntries; ///< every asset file (as of the last finished scan)
    std::vector<std::string> m_browserFolders;  ///< every folder, sorted ("" first)
    uint32_t m_assetListVersion = 0;            ///< assetListVersion()
    float m_browserScanAge = 1e9f;              ///< seconds since the last scan started (1e9 = scan now)
    bool m_browserScanAgain = false;            ///< asked for while one was running
    uint32_t m_browseRequests = 0;              ///< browseRequests()
    std::string m_browserSelected;              ///< browsedAsset()
};

} // namespace ve
