#pragma once

// =============================================================================
// WorldStreamer - placed objects that load and unload around the player
// (docs/08-world-streaming.md, phase 4).
//
//   // In a scene (or spawned by code): one streamer per scene.
//   auto& streamer = scene.spawn<ve::WorldStreamer>();
//   streamer.loadDistance = 250.0f;
//   // On an object (the root of what streams together: a prefab instance, a camp):
//   camp.addComponent<ve::Streaming>();                  // Streamed, at the streamer's distance
//   // On what keeps the world loaded around it (the camera always does):
//   player.addComponent<ve::StreamingFocus>();           // a host: every player's avatar
//
// A streamed object exists only while a focus (the main camera, every
// StreamingFocus) is within its load distance. Beyond loadDistance x
// unloadFactor it's written to a record - its JSON (a prefab instance as
// prefab + overrides) and every Saveable state in it - and destroyed; back in
// range it's created again from the record, with the same ids (ObjectRefs
// resolve again) and its state. Records are kept per 256 m sector, so only the
// sectors around a focus are looked at. Work is spread over frames (budgetMs,
// nearest first); behind a loading screen the streamer holds it until the
// start area is settled.
//
// Rules:
//   - Only persistent root objects stream (the whole subtree goes together);
//     a Streaming component further down is ignored (warned once).
//   - Destroyed by gameplay while loaded = gone for good (no record).
//   - Save games: loaded objects save as usual; the streamer is Saveable and
//     keeps the records of the unloaded ones (Scene::setUnloaded keeps them
//     out of the save's "removed" list).
//   - The editor's Edit mode doesn't stream (everything stays loaded); Play
//     does, and so do loading screens (it's a runInEditor object that skips
//     Edit mode itself).
//   - Keep what shapes the world on always-loaded objects: terrain stamps,
//     roads, foliage exclusions on a streamed object would re-shape the world
//     each time it streams (and make cooked sectors stale).
//   - Objects replicated over the network (NetworkObject) shouldn't stream yet:
//     each machine streams around its own focus.
//   - Far proxies (Streaming::farDistance, docs/08-world-streaming.md phase 6):
//     an unloaded object can still be seen from afar. When it unloads, its
//     plain MeshRenderers (mesh, materials, world matrix) are kept with the
//     record, and while a focus is within farDistance a non-persistent proxy
//     object draws them (static, no shadows): no colliders, behaviour, lights
//     or skinned meshes. Proxies need the object to have been loaded once this
//     run (a record that only came from a save game has none until then).
//   - Scene files per sector (sectorFolder, docs/08-world-streaming.md phase
//     8): a big world's streamed objects live in one JSON file per 256 m
//     sector ("<folder>/<sx>_<sz>.json") instead of the scene file. They're
//     read only when a focus comes near (records first, objects when in
//     range), so neither the game nor the editor holds the whole world. The
//     editor's Edit mode streams too (around its camera), and saving the scene
//     writes the sectors whose objects changed (writeSectorFiles); sectors never
//     read stay as they are on disk, and so do files that can't be read (a
//     merge conflict): their objects are missing until they're repaired. Every
//     scene needs a folder of its own. Background cooks (terrain, foliage,
//     grass) then cover only the sectors within cookDistance of the camera
//     plus the ones edits made stale (cookScope).
// =============================================================================

#include "ve/scene/GameObject.hpp"
#include "ve/scene/SaveGame.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ve {

class Mesh;
class Material;

/// Marks the root of something that streams (WorldStreamer).
class Streaming : public Component {
public:
    /// Whether it streams.
    enum class Mode {
        AlwaysLoaded, ///< Stays (as without the component): e.g. to switch streaming off in the inspector.
        Streamed,     ///< Loads within loadDistance of a focus, unloads beyond it x WorldStreamer::unloadFactor.
    };
    Mode mode = Mode::Streamed; ///< See Mode.
    float loadDistance = 0.0f;  ///< Metres (horizontal); 0 = WorldStreamer::loadDistance.
    /// > 0: while unloaded, a far proxy (its meshes, no shadows or behaviour)
    /// is drawn within this distance (m, horizontal) of a focus. 0 = nothing
    /// is drawn while it's unloaded.
    float farDistance = 0.0f;
};

/// Keeps the streamed world loaded around its object (a player's avatar; the
/// main camera always counts).
class StreamingFocus : public Component {};

/// A WorldStreamer's counters (F1 overlay, tests).
struct WorldStreamerStats {
    uint32_t loaded = 0;   ///< Streamed objects in the scene now.
    uint32_t unloaded = 0; ///< Streamed objects kept as records.
    uint32_t pending = 0;  ///< Loads / unloads waiting for budget.
    uint32_t loads = 0;    ///< Objects created from records so far.
    uint32_t unloads = 0;  ///< Objects turned into records so far.
    uint32_t focuses = 0;  ///< Focus points last frame (camera + StreamingFocus).
    uint32_t proxies = 0;  ///< Far proxies drawn now (Streaming::farDistance).
    uint32_t sectorFiles = 0; ///< Sector files (sectorFolder) present.
    uint32_t sectorsRead = 0; ///< ...of which read so far.
};

/// Which sectors background world cooks look at (WorldStreamer::cookScope).
struct WorldCookScope {
    bool limited = false;     ///< false: every sector (as without sector files)
    glm::vec2 center{0.0f};   ///< world x, z the radius is around (the camera)
    float radius = 0.0f;      ///< m
    /// Whether a sector with these bounds (min x, min z, max x, max z) is in
    /// range; a sector edits made stale is cooked whatever this says.
    bool contains(glm::vec4 bounds) const
    {
        if (!limited) return true;
        const glm::vec2 c = glm::clamp(center, glm::vec2(bounds.x, bounds.y), glm::vec2(bounds.z, bounds.w));
        return glm::length(c - center) <= radius;
    }
};

/// Loads and unloads Streaming objects around the focus points. One per scene.
class WorldStreamer : public GameObject, public Saveable {
public:
    WorldStreamer();
    /// The scene's streamer (the first one), or null.
    static WorldStreamer* find(const Scene& scene);

    float loadDistance = 200.0f; ///< Default load distance (m, horizontal) for Streaming objects without their own.
    float unloadFactor = 1.25f;  ///< Unload beyond loadDistance x this (hysteresis: no flicker at the edge).
    float budgetMs = 2.0f;       ///< Main-thread time per frame for loads and unloads (at least one each frame).
    /// Folder (under the assets) of the per-sector scene files, e.g.
    /// "scenes/bigworld.sectors"; empty = streamed objects live in the scene
    /// file (no sector files, nothing streams in the editor's Edit mode).
    std::string sectorFolder;
    /// Sector files, while editing: background world cooks only within this
    /// distance (m) of the camera, plus the sectors edits made stale; 0 = all.
    float cookDistance = 1000.0f;

    void start() override;
    void update(float dt) override;
    void onDestroy() override;
    /// Save games: the records of the objects streamed out (prefab / JSON + state).
    void saveState(Json& out) const override;
    /// Restores them: objects the save had streamed out are taken out again.
    void loadState(const Json& in) override;
    /// Changes whenever the records change (see Saveable::saveRevision).
    uint64_t saveRevision() const override { return m_revision; }

    /// Loads (and unloads) everything for a focus at `p` now, ignoring the
    /// budget (after a teleport, before a cut to a new place).
    void settleAround(glm::vec3 p);
    /// Whether this id is a streamed object's root that's unloaded right now.
    bool isUnloaded(uint64_t id) const { return m_records.count(id) != 0; }
    /// The far proxy object drawn for unloaded root `id` right now (0 = none).
    uint64_t proxyOf(uint64_t id) const;
    /// Streaming counters.
    const WorldStreamerStats& stats() const { return m_stats; }

    /// Whether this world keeps its streamed objects in sector files.
    bool usesSectorFiles() const { return !sectorFolder.empty(); }
    /// Keeps the streamed objects in another folder from now on ("" = in the
    /// scene file). All of them come along, also those of sectors not read yet;
    /// objects in files that are there already join them. The files are written
    /// by the next writeSectorFiles(), and the old ones stay on disk. Changing
    /// `sectorFolder` does the same at the next update.
    /// @return the damaged files of the old folder, whose objects stay behind
    std::vector<std::string> setSectorFolder(const std::string& folder);
    /// The folder for a scene's sector files: "scenes/big.sectors" for
    /// "scenes/big.json", or with a number ("scenes/big-2.sectors") when that
    /// one has files in it.
    /// @param scenePath the scene's asset path
    static std::string freeSectorFolder(const std::string& scenePath);
    /// Sector files that couldn't be read (asset paths): their objects are
    /// missing, and the files are left as they are.
    std::vector<std::string> damagedSectorFiles() const;
    /// Loads every streamed object, reading all sector files, and leaves them
    /// to the scene file: before this object goes, so that none goes with it.
    void releaseAll();
    /// Writes the sector files whose objects changed (loaded ones and records,
    /// by where each is now) and removes ones left empty; sectors never read
    /// aren't touched, nor are damaged files. If a damaged one has objects to
    /// save, nothing is written. The editor calls it when the scene is saved.
    /// @return files written or removed, -1 on an error (`error` says which).
    int writeSectorFiles(std::string* error = nullptr);
    /// Loads unloaded root `id` now (the editor's undo needs the object back). False if it isn't a record.
    bool loadNow(uint64_t id) { return load(id); }
    /// Background world cooks in `scene`: limited around the camera while a
    /// sector-file world is being edited, else every sector.
    static WorldCookScope cookScope(const Scene& scene);

private:
    /// One mesh of a far proxy.
    struct ProxyPart {
        std::shared_ptr<Mesh> mesh;
        std::vector<std::shared_ptr<Material>> materials;
        glm::mat4 world{1.0f};
    };
    struct Record {
        Json object;                ///< SceneSerializer::serializeObject (world transform)
        Json state;                 ///< save::captureObject
        glm::vec3 position{0.0f};   ///< where it was when unloaded
        float loadDistance = 0.0f;  ///< its own, or 0 = the streamer's
        std::vector<uint64_t> ids;  ///< the subtree's ids (Scene::setUnloaded)
        float farDistance = 0.0f;   ///< Streaming::farDistance
        std::vector<ProxyPart> parts; ///< its meshes when it unloaded (this run)
        uint64_t proxy = 0;         ///< the proxy object while drawn
        std::string name;           ///< (the proxy's name)
    };
    static int64_t sectorKey(glm::vec2 p);
    float distanceOf(float own) const { return own > 0.0f ? own : loadDistance; }
    void scan();                          ///< picks up Streaming roots (new or loaded)
    std::vector<glm::vec3> focusPoints() const;
    bool unload(uint64_t id);             ///< loaded -> record
    bool load(uint64_t id);               ///< record -> loaded
    void step(const std::vector<glm::vec3>& focus, bool unbounded);
    void addRecord(uint64_t id, Record record);
    static std::vector<ProxyPart> captureParts(const GameObject& root);
    void showProxy(Record& r);
    void hideProxy(Record& r);
    void takePendingLooks(); ///< see m_pendingLooks
    void listSectorFiles();               ///< which sector files exist (m_sectorFiles)
    std::vector<std::string> changeFolder(); ///< from m_listedFolder to sectorFolder, objects and all: the damaged files left behind
    bool isUnread(int64_t key) const;     ///< has a file that nobody tried to read
    void readAllSectors();                ///< every file not read yet -> records
    void readSector(int64_t key);         ///< its file -> records, or m_damaged
    std::string sectorFile(int64_t key) const; ///< "<sectorFolder>/<sx>_<sz>.json"
    bool streamsInEdit() const;           ///< Edit mode streams (sector files)

    std::unordered_map<uint64_t, Record> m_records;                    ///< unloaded roots by id
    std::unordered_map<int64_t, std::vector<uint64_t>> m_bySector;     ///< record ids per sector
    std::unordered_map<uint64_t, float> m_loaded;                      ///< loaded roots: own load distance
    float m_maxDistance = 0.0f;  ///< largest load distance seen (how far around a focus to look)
    float m_maxFar = 0.0f;       ///< largest far proxy distance of a record
    /// loadState: objects the save had streamed out, kept until their meshes
    /// exist (a far proxy's look; frames waited so far), then destroyed.
    std::vector<std::pair<uint64_t, int>> m_pendingLooks;
    float m_sinceScan = 1e9f;
    bool m_loadTask = false;     ///< a loading-screen task waits for the first settle
    bool m_settled = false;
    uint64_t m_revision = 1;
    WorldStreamerStats m_stats;
    std::string m_listedFolder;                   ///< sectorFolder when listSectorFiles ran
    std::unordered_set<int64_t> m_sectorFiles;    ///< sectors with a file
    std::unordered_set<int64_t> m_sectorsRead;    ///< sectors whose file was read (or that were written)
    std::unordered_set<int64_t> m_damaged;        ///< sectors whose file couldn't be read
};

class TypeRegistry;
/// Registers Streaming, StreamingFocus and WorldStreamer (Engine does this).
void registerStreamingTypes(TypeRegistry& r);

} // namespace ve
