#pragma once

// =============================================================================
// FoliageSystem - streamed, rule-based scattering of instanced props (trees,
// bushes, rocks...) over a world of any size.
//
//   ve::FoliageWorld world;
//   world.boundsMin = {-2000, -2000}; world.boundsMax = {2000, 2000};
//   world.height = [&](glm::vec2 p) { return terrain.height(p.x, p.y); };   // thread-safe!
//   auto& foliage = scene.spawn<ve::FoliageSystem>(world);
//
//   ve::FoliageLayer trees;
//   trees.variants = {acaciaLods0, acaciaLods1};       // one LOD chain per mesh variant
//   trees.colliders = {ve::Collider::capsule(2.0f, 0.3f)};
//   trees.spacing = 9.0f;                              // at most one tree per 9x9 m
//   trees.density = [&](const ve::FoliageSample& s) { return biome.savannah(s.position); };
//   trees.viewDistance = 1500.0f;
//   const uint32_t treeLayer = foliage.addLayer(trees);
//
//   ve::FoliageLayer bushes = ...;
//   bushes.avoid = {{treeLayer, 3.0f}};                // keep 3 m from any tree
//   foliage.addLayer(bushes);
//   foliage.preload(spawnPosition);                    // no pop-in at the start
//
// Placement is a pure function of (layer seed, grid cell): each layer puts at
// most one candidate in every `spacing` square (jittered grid) and keeps it if
// it passes the rules (bounds, exclusion circles, probability, noise
// clustering, height/slope range, the density callback, distance to other
// layers' instances). So the same world appears whatever order cells load in,
// and nothing needs to be stored or saved.
//
// Streaming: the world is split into square cells (FoliageSettings::cellSize).
// Jobs on the engine's worker pool (ve/core/Jobs.hpp) generate (cell, layer)
// pairs nearest-first around the camera out to each layer's viewDistance. The main thread adds the results to the
// layer's InstanceGroups under a per-frame budget, and removes cells that fall
// behind. Static colliders are created only for cells within
// colliderDistance of the collider focus (the player), also budgeted.
//
// Thread safety: the FoliageWorld and layer callbacks run on worker threads
// (several at once). They must only read data that doesn't change while the
// system is alive. Add layers and exclusions before the first update/preload.
// =============================================================================

#include "ve/scene/Spline.hpp"
#include "ve/core/Jobs.hpp"
#include "ve/physics/Physics.hpp"
#include "ve/render/Instancing.hpp"
#include "ve/scene/GameObject.hpp"
#include "ve/scene/ObjectRef.hpp"
#include "ve/world/FoliageCook.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <atomic>
#include <cfloat>
#include <functional>
#include <memory>
#include <optional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <set>
#include <unordered_set>
#include <vector>

namespace ve {

/// What the generator needs to know about the ground.
struct FoliageWorld {
    glm::vec2 boundsMin{-1e6f};  ///< World x/z the instances stay within (minimum corner).
    glm::vec2 boundsMax{1e6f};   ///< ...maximum corner.
    std::function<float(glm::vec2)> height;     ///< required
    std::function<glm::vec3(glm::vec2)> normal; ///< optional: default = from height differences
};

/// A candidate position handed to FoliageLayer::density.
struct FoliageSample {
    glm::vec2 position; ///< world x/z
    float height;       ///< Ground height there (m).
    glm::vec3 normal;   ///< Ground normal there.
};

/// Stable identity of one placed instance: its layer and placement grid
/// square. Placement is deterministic, so the id is the same every run and can
/// be stored (save games, quest state).
struct FoliageInstanceId {
    uint32_t layer = 0xFFFFFFFFu; ///< Layer index (0xFFFFFFFF = none).
    int gx = 0;                   ///< Placement grid square x.
    int gz = 0;                   ///< Placement grid square z.
    /// Whether this refers to an instance (a default id doesn't).
    bool valid() const { return layer != 0xFFFFFFFFu; }
    /// The id as one 64-bit number (save games, maps).
    uint64_t packed() const
    {
        return (uint64_t(layer & 0xFFFFu) << 48) | (uint64_t(uint32_t(gx) & 0xFFFFFFu) << 24) | uint64_t(uint32_t(gz) & 0xFFFFFFu);
    }
    /// An id from packed().
    static FoliageInstanceId unpack(uint64_t k)
    {
        auto s24 = [](uint64_t v) { return int(int32_t(uint32_t(v & 0xFFFFFFu) << 8) >> 8); };
        return {uint32_t(k >> 48), s24(k >> 24), s24(k)};
    }
    bool operator==(const FoliageInstanceId&) const = default; ///< Same instance.
};

/// State value meaning "not there" (felled and cleared, harvested away...).
constexpr uint32_t kFoliageRemoved = 0xFFFFFFFFu;

/// Where one placed instance is and how it looks.
struct FoliageInstanceInfo {
    FoliageInstanceId id;                       ///< Its stable id.
    glm::vec3 position{0.0f};                   ///< World position.
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f}; ///< World rotation.
    float scale = 1.0f;                         ///< Uniform scale.
    uint32_t variant = 0;                       ///< Which mesh variant of its layer.
    uint32_t state = 0; ///< 0 = the layer's own look, n = FoliageLayer::states[n - 1], or kFoliageRemoved
};

/// An alternative look an instance can be switched to (picked, burnt, cut down).
struct FoliageState {
    std::string name;                               ///< The state's name (setState by name, save games).
    std::vector<std::vector<InstanceLod>> variants; ///< one per layer variant, or a single shared one; empty = invisible
    std::vector<Collider> colliders;                ///< none / one shared / one per variant
};

/// Placement and streaming rules: shared by FoliageLayer (code) and the
/// FoliageType scene component (editor / scene files), which derive from it.
struct FoliageRules {
    // ---- Where (all optional except spacing) ----
    float spacing = 4.0f;    ///< one candidate per spacing x spacing square
    float jitter = 0.8f;     ///< 0 = perfect grid, 1 = anywhere in the square (can touch neighbours)
    float probability = 1.0f;     ///< Chance (0..1) a candidate is kept, before the other rules.
    float minHeight = -FLT_MAX;   ///< Lowest ground height (m) it grows at.
    float maxHeight = FLT_MAX;    ///< Highest ground height (m) it grows at.
    float maxSlope = 1.0f;   ///< 1 - normal.y (0 = flat only, 1 = any)
    /// Noise clustering (groves, patches): 0 = off. Frequency in 1/m;
    /// coverage = rough fraction of the world the clusters cover.
    float clusterFrequency = 0.0f;
    float clusterCoverage = 0.5f;  ///< See clusterFrequency.

    // ---- How ----
    float minScale = 1.0f;      ///< Random uniform scale: smallest.
    float maxScale = 1.0f;      ///< ...largest.
    float tint = 0.1f;          ///< +-brightness variation (InstanceGroup custom.rgb, used by standard.vert)
    float alignToNormal = 0.0f; ///< 0 = upright, 1 = follow the slope
    float sink = 0.0f;          ///< push down into the ground (m at scale 1)

    // ---- Streaming / rendering ----
    float viewDistance = 500.0f;     ///< generated, loaded and drawn within this distance of the camera
    float shadowDistance = FLT_MAX;  ///< Casts shadows within this distance of the camera (m).
    bool castShadows = true;         ///< Casts shadows at all.
    float colliderDistance = 60.0f;  ///< colliders exist within this distance of the collider focus
    uint32_t maxInstances = 0;       ///< loaded at once; 0 = estimate from viewDistance/spacing
    /// Far list (> viewDistance; 0 = off): beyond viewDistance the layer is
    /// still drawn, out to this distance (m), from whole 256 m sectors of
    /// instances drawn with their last LOD only (the impostor): no colliders,
    /// states or promotion, so they cost a transform each. A far instance is
    /// hidden while its near cell is loaded; instances whose state was changed
    /// (chopped, removed) aren't drawn far. Big trees: a short viewDistance
    /// (a few hundred m) and a farDistance of kilometres.
    float farDistance = 0.0f;
    uint32_t farMaxInstances = 0;    ///< Far instances drawn at once; 0 = estimate from farDistance / spacing.
    uint32_t seed = 0;               ///< Placement seed (another seed = another arrangement).
};

/// A kind of foliage for a FoliageSystem (code side): the rules plus meshes,
/// colliders and biome density. Scenes use FoliageType components instead.
struct FoliageLayer : FoliageRules {
    std::string name = "foliage";    ///< The layer's name (debug UI, queries).

    // ---- What ----
    std::vector<std::vector<InstanceLod>> variants; ///< one LOD chain per mesh variant (picked at random)
    std::vector<Collider> colliders;                ///< none / one shared / one per variant
    uint32_t colliderUserValue = 0;                 ///< RaycastHit::userValue of this layer's colliders
    std::string colliderSurface;                    ///< their physics surface ("Wood", "Stone": footsteps, impacts)

    // ---- More "where" ----
    /// Biome rules: return the chance (0..1) of keeping a candidate.
    std::function<float(const FoliageSample&)> density;
    /// Keep at least `radius` metres from instances of an earlier layer.
    struct Avoid {
        uint32_t layer; ///< Index of the earlier layer.
        float radius;   ///< Metres to keep away.
    };
    std::vector<Avoid> avoid;        ///< Layers to keep away from (see Avoid).

    // ---- Interaction (see FoliageSystem::setState / FoliageLink) ----
    std::vector<FoliageState> states; ///< extra looks, states 1..n
    /// > 0: instances this close to the FoliageSystem's collider focus become
    /// GameObjects (with a FoliageLink) so gameplay code can live on them; they
    /// turn back into instances further away.
    float promoteDistance = 0.0f;
    /// Creates the GameObject for a promoted instance (e.g. a registered
    /// ChoppableTree); null = a plain GameObject. The system positions it and,
    /// unless it has its own, adds the instance's mesh and collider.
    std::function<GameObject*(Scene&, const FoliageInstanceInfo&)> promote;
};

class FoliageSystem;

/// On every promoted GameObject: which instance it stands for, and the way to
/// change it (the change outlives the object: the system keeps it).
class FoliageLink : public Component {
public:
    FoliageInstanceInfo info;               ///< The instance it stands for.
    /// The system that owns the instance (null if it's gone).
    FoliageSystem* system() const;
    /// Changes the instance's state (0 = its own look, n = states[n - 1], kFoliageRemoved).
    void setState(uint32_t state);
    void setState(const std::string& name); ///< "" = the default look
    /// The instance's current state's name ("" = the default look).
    std::string stateName() const;

private:
    friend class FoliageSystem;
    uint64_t m_system = 0; ///< FoliageSystem object id
};

/// An area nothing is placed in: a circle, a box turned by `yaw` (radians,
/// about Y), or a corridor along a spline path (roads, fences, powerlines).
struct FoliageExclusionShape {
    glm::vec2 center{0.0f};           ///< World x, z.
    float radius = 0.0f;              ///< circle
    bool box = false;                 ///< A box (halfExtents, yaw) instead of a circle.
    glm::vec2 halfExtents{0.0f};      ///< box (local x, z)
    float yaw = 0.0f;                 ///< Box rotation about Y (radians).
    /// A corridor `halfWidth` (x the path's width factor) either side of this
    /// path instead (wins over circle / box; center unused).
    std::shared_ptr<const SplinePath> path;
    float halfWidth = 0.0f;           ///< path: half the corridor's width (m), scaled by the path's width factor.
    /// Wheel tracks: > 0 makes the path's corridor this many parallel lanes
    /// (ruts) `laneSpacing` apart (centre to centre), each `halfWidth` either
    /// side of its centre line (not scaled by the width factor), with ragged
    /// edges (laneEdge). What's between and beside them is outside.
    int lanes = 0;
    float laneSpacing = 1.7f;         ///< lanes: centre-to-centre distance (m).
    float edgeNoise = 0.0f;           ///< lanes: how far each edge wanders in and out (m).
    uint32_t edgeSeed = 0;            ///< lanes: which ragged edge (TerrainSpline::trackSeed).

    /// Distance from p to the shape's edge: <= 0 inside.
    float distance(glm::vec2 p) const;
    glm::vec4 bounds() const;         ///< world x0, z0, x1, z1
    /// A hash of the shape, the same every run (cooked foliage / grass stamps).
    uint64_t hash() const;
    bool operator==(const FoliageExclusionShape&) const = default; ///< Same shape.
    /// How far a lane edge is pushed out (> 0) or in at `along` metres down the
    /// path: -1..1, times edgeNoise for metres. Shared with the road's rut
    /// meshes (TerrainSpline) so the grass stops where the mesh does.
    /// @param edge 2 x lane index, + 1 for the edge on the right of travel.
    static float laneEdge(float along, int edge, uint32_t seed);
    /// Centre offset of lane `i` of `lanes` (m to the right of the path).
    static float laneOffset(int i, int lanes, float spacing) { return (float(i) - 0.5f * float(lanes - 1)) * spacing; }

};

/// A foliage instance placed by hand (FoliageSystem::setEdits), on top of
/// what the rules place: it stands on the ground at `position` and is drawn,
/// collided, chopped and saved like a placed one.
struct FoliageAddition {
    uint32_t layer = 0;       ///< Layer index.
    glm::vec2 position{0.0f}; ///< World x, z.
    float yaw = 0.0f;         ///< Radians about Y.
    float scale = 1.0f;       ///< Uniform scale.
    uint32_t variant = 0;     ///< Mesh variant (wraps around the layer's count).
    bool operator==(const FoliageAddition&) const = default; ///< Same addition.
};

/// A rule override by hand (FoliageSystem::setAreas): inside the shape some
/// layers grow thinner or denser. Changes placement, so cooked cells it
/// reaches go stale (it's in their stamps, like an exclusion).
struct FoliageDensityArea {
    FoliageExclusionShape shape; ///< Where (circle, box or spline corridor; its distance() <= 0 inside).
    float falloff = 0.0f;        ///< Metres outside the shape over which the factor fades back to 1.
    /// Per layer index (missing = 1): 1 = unchanged, 0 = none, 0.3 = thinned
    /// to 30 %; > 1 = up to that many times the rules' keep chance (as far as
    /// the grid allows: each grid square holds at most one instance).
    std::vector<float> factors;
    /// The density factor for `layer` at `p` (1 outside the shape + falloff).
    float factor(uint32_t layer, glm::vec2 p) const;
    uint64_t hash() const;                      ///< The area's hash (cooking stamps; stable across runs).
    bool operator==(const FoliageDensityArea& o) const { return hash() == o.hash(); } ///< Same area.
};

/// How a FoliageSystem streams.
struct FoliageSettings {
    float cellSize = 64.0f;            ///< Streaming cell size (m): placement is generated per cell and layer.
    uint32_t instancesPerFrame = 6000; ///< budget for adding instances to groups
    uint32_t bodiesPerFrame = 300;     ///< budget for creating static bodies
    float unloadMargin = 1.15f;        ///< unload beyond viewDistance * margin (hysteresis)
    /// Loading screens wait for the cells this close to the viewer; farther
    /// ones (big trees are drawn kilometres away) keep streaming in, nearest
    /// first, once play starts. <= 0: wait for everything in view.
    float readyDistance = 300.0f;
};

/// A FoliageSystem's streaming counters.
struct FoliageStats {
    uint32_t cells = 0;      ///< (cell, layer) pairs loaded or loading
    uint32_t pending = 0;    ///< waiting for the worker
    uint32_t instances = 0;  ///< Instances loaded.
    uint32_t bodies = 0;     ///< Static collider bodies existing.
    uint32_t dropped = 0;    ///< instances skipped because a layer's maxInstances was reached
    float generateMs = 0.0f; ///< worker time per (cell, layer), smoothed
    uint32_t cellsFromCooked = 0; ///< (cell, layer)s loaded from cooked sectors so far...
    uint32_t cellsGenerated = 0;  ///< ...and placed live (no current cook)
    uint32_t sectorsCooked = 0;   ///< sectors the background cook wrote so far
    uint32_t farSectors = 0;      ///< (layer, sector) far lists loaded or loading (FoliageRules::farDistance)
    uint32_t farInstances = 0;    ///< far instances drawn
    uint32_t farPending = 0;      ///< far lists not fully drawn yet (queued, or waiting for the instance budget)
};

/// How a FoliageSystem uses cooked cells (FoliageCook.hpp). The Foliage
/// object fills it in; code-built systems can too.
struct FoliageCooking {
    std::shared_ptr<FoliageCellCache> cache; ///< Where sector files are (null = no cooking).
    /// Per layer: a hash of its rules and of what it places (stable across
    /// runs; layers it avoids are folded in by the system). 0 = never cook it.
    std::vector<uint64_t> layerHashes;
    /// Hash of the ground inputs (heights, normals, the density callbacks'
    /// data) in a world rectangle (x0, z0, x1, z1); 0 = unknown (not cooked).
    /// Runs on worker threads.
    std::function<uint64_t(glm::vec4 area)> groundStamp;
    bool read = true;        ///< Load current cells instead of placing them.
    bool background = false; ///< Cook stale sectors in the background (editor, development builds).
};

/// Streams procedurally placed instanced foliage (trees, rocks, bushes) around
/// the camera: deterministic placement per cell on worker threads, GPU
/// instancing, colliders near the focus, per-instance state (chopped trees)
/// and promotion to GameObjects up close. The Foliage scene object makes one.
class FoliageSystem : public GameObject {
public:
    /// A system over `world` (its ground); add layers before it starts.
    explicit FoliageSystem(FoliageWorld world, FoliageSettings settings = {});
    ~FoliageSystem() override;

    /// Adds a layer; returns its index (layers can avoid earlier layers).
    uint32_t addLayer(FoliageLayer layer);
    void addExclusion(glm::vec2 center, float radius); ///< nothing is placed inside (camps, roads...)
    void addExclusion(const FoliageExclusionShape& shape); ///< Nothing is placed inside the shape.
    /// Replaces every exclusion and places the cells around `area` (x0, z0, x1, z1)
    /// again: e.g. a building was placed. Instance states (chopped...) are kept.
    void setExclusions(std::vector<FoliageExclusionShape> shapes, glm::vec4 area);

    /// Synchronously loads everything visible from `viewer` (+ colliders).
    void preload(const glm::vec3& viewer);
    /// Fraction of the cells within settings.readyDistance (all in view if <= 0)
    /// that are fully placed (loading screens).
    float streamProgress() const;

    /// The ground changed inside `area` (world x0, z0, x1, z1; e.g. terrain
    /// brush edits): new world callbacks and layer densities (same layers, in
    /// order; empty function = keep), and the cells around the area are placed
    /// again. Everything else, and instance states, stay as they are.
    void refresh(FoliageWorld world, const std::vector<std::function<float(const FoliageSample&)>>& densities, glm::vec4 area);

    /// How likely a candidate of a layer is kept at a world x, z by where it is (0..1): heights, slope, clusters,
    /// density, areas and exclusions, but not its `probability` or what it avoids. A copy, for any thread.
    std::function<float(glm::vec2)> expected(uint32_t layer) const;

    /// Colliders are streamed around this object (e.g. the player); 0 / not
    /// found = the camera. An ObjectRef: the object may be deleted at any time.
    ObjectRef<> colliderFocus;
    void setColliderFocus(const GameObject* object) { colliderFocus = object; } ///< See colliderFocus.

    void update(float dt) override;
    void onGui() override;
    void onDestroy() override;
    /// Lets go of its instance groups and bodies now (destroy() only takes
    /// effect at the end of the frame). For a system about to be replaced:
    /// the new one's layers get the instance buffer room. It shows and
    /// streams nothing afterwards.
    void releaseInstances();
    /// Streaming counters (F1 overlay).
    const FoliageStats& stats() const { return m_stats; }

    /// Number of layers.
    uint32_t layerCount() const { return uint32_t(m_layers.size()); }
    /// Instances layer `layer` would place near `p` (deterministic, works for unloaded cells too).
    std::vector<glm::vec3> query(uint32_t layer, glm::vec2 p, float radius) const;

    // ---- Interaction: per-instance state that survives streaming ----
    /// The nearest instance of `layer` within `radius` (also in unloaded cells).
    std::optional<FoliageInstanceInfo> nearest(uint32_t layer, glm::vec2 p, float radius) const;
    std::optional<FoliageInstanceInfo> instance(FoliageInstanceId id) const; ///< null if the rules place nothing there
    /// Whether the instance is in a loaded (near) cell now: drawn, unless its state is kFoliageRemoved.
    bool isLoaded(FoliageInstanceId id) const;
    uint32_t state(FoliageInstanceId id) const; ///< An instance's state (0 = its own look).
    /// Switches an instance's look (and collider) now and whenever its cell streams in again.
    void setState(FoliageInstanceId id, uint32_t state);
    void remove(FoliageInstanceId id) { setState(id, kFoliageRemoved); } ///< Removes an instance (state kFoliageRemoved).
    int stateIndex(uint32_t layer, const std::string& name) const; ///< "" -> 0; -1 = unknown
    const std::string& stateName(uint32_t layer, uint32_t state) const; ///< The name of a layer's state ("" for 0).
    /// Every changed instance as (id.packed(), state): store it in a save game, give it back after loading.
    std::vector<std::pair<uint64_t, uint32_t>> overrides() const;
    void setOverrides(const std::vector<std::pair<uint64_t, uint32_t>>& states); ///< Restores what overrides() returned (touches only instances that differ).
    /// Bumps whenever an instance's state changes (save games / replication watch it).
    uint64_t overrideRevision() const { return m_overrideRevision; }
    /// The GameObject standing in for an instance while it's promoted (else null).
    GameObject* promoted(FoliageInstanceId id) const;

    // ---- Cooked cells (docs/08-world-streaming.md, phase 2) ----
    /// Sets how cells are cooked and read (again after the ground changes:
    /// cells whose stamps changed are placed live until recooked).
    void setCooking(FoliageCooking cooking);
    /// Sectors (256 m, world-aligned) covering the world bounds: x0, z0, x1, z1 inclusive.
    glm::ivec4 sectorRange() const;
    /// Whether every cooked layer's cells in sector (sx, sz) have current files.
    bool sectorCurrent(int sx, int sz) const;
    /// Places sector (sx, sz)'s cells (those not current) and writes its file. False (and `error`) on failure.
    bool cookSector(int sx, int sz, std::string* error = nullptr) const;
    /// Cooks every sector now on the worker pool, waiting (vecook --world, tests):
    /// the stale ones, or all with `force`. Returns how many were written; -1 (and `error`) on failure.
    int cookSectors(bool force = false, std::string* error = nullptr);
    /// Diagnostics (tests; slow): places every loaded cell again live and
    /// returns how many differ from what's loaded (0 = cooked cells match the rules).
    /// `layers` (optional) gets a few differing cells: "layer@cx,cz:loaded/live instances".
    size_t cellsDifferingFromLive(std::vector<std::string>* layers = nullptr) const;
    /// Diagnostics (tests): far instances drawn while their near cell is loaded
    /// too (x: drawn twice), and ones not drawn though no near cell covers them
    /// and their state wasn't changed (y: gaps), over the far lists fully loaded.
    glm::uvec2 farListErrors() const;

    // ---- Hand edits on the rules (docs/08-world-streaming.md, phase 7) ----
    /// Authored edits, applied on top of the rules (cooked or placed) as a
    /// cell's instances are built, so they never make cooked cells stale:
    /// `removed` = generated instances taken out (id.packed()); `added` =
    /// instances placed by hand. Unlike setState (save games), these are
    /// part of the level: the instances simply aren't / are there. Cells
    /// whose edits changed are placed again; instance states are kept.
    /// Rules don't react to edits (other layers' `avoid` doesn't see them).
    void setEdits(std::vector<uint64_t> removed, std::vector<FoliageAddition> added);
    /// The current hand edits (see setEdits).
    const std::vector<uint64_t>& removedByHand() const { return m_removedList; }
    const std::vector<FoliageAddition>& additions() const { return m_addedList; } ///< See setEdits.
    /// The stable id an addition gets (from its layer and position: two
    /// additions of a layer less than spacing / 16 apart share one).
    FoliageInstanceId additionId(const FoliageAddition& a) const;
    /// Whether an id is an addition's (additionId) rather than a placed instance's.
    static bool isAddition(FoliageInstanceId id) { return id.gz >= kAdditionBand - kAdditionReach && id.gz <= kAdditionBand + kAdditionReach; }
    /// Every instance of `layer` within `radius` of `p` (placed by the rules
    /// and not taken out by hand, or added by hand), whatever its state; also
    /// in unloaded cells (editor tools).
    std::vector<FoliageInstanceInfo> instancesNear(uint32_t layer, glm::vec2 p, float radius) const;
    /// Replaces the rule-override areas and places the cells around `area`
    /// (x0, z0, x1, z1) again (see FoliageDensityArea).
    void setAreas(std::vector<FoliageDensityArea> areas, glm::vec4 area);
    /// The current rule-override areas.
    const std::vector<FoliageDensityArea>& areas() const { return m_areas; }

    // ---- Obstacles (navmesh building) ----
    /// Every instance inside `area` (world x0, z0, x1, z1) whose current state
    /// has a collider, with its world transform. Works for unloaded cells too.
    void forEachCollider(glm::vec4 area, const std::function<void(const Collider&, const glm::mat4&)>& fn) const;
    /// Called when an instance changes state (chopped, removed, restored): e.g.
    /// a navmesh rebuilds around `position`. Returns an id for removeStateListener.
    using StateListener = std::function<void(FoliageInstanceId id, const glm::vec3& position)>;
    /// Adds a state listener; returns its id for removeStateListener.
    uint32_t addStateListener(StateListener fn);
    void removeStateListener(uint32_t id); ///< Removes a listener added with addStateListener.

private:
    struct Instance {
        int gx, gz; ///< placement grid square (the id)
        uint32_t variant;
        glm::vec3 position;
        glm::quat rotation;
        float scale;
        glm::vec4 custom;
    };
    struct Candidate {
        glm::vec2 p;
        float h;
        glm::vec3 n;
        uint32_t variant;
        float scale, yaw, tint;
    };
    enum class CellState { Queued, Ready, Loaded };
    struct LayerData {
        FoliageLayer desc;
        std::vector<std::vector<std::shared_ptr<InstanceGroup>>> groups; ///< [state][variant]; extra states created on first use
        uint32_t capacity = 0;                                          ///< per base variant group
        uint32_t capacityWarned = 0;
        std::vector<std::shared_ptr<InstanceGroup>> farGroups; ///< per variant: the last LOD (farDistance > 0)
        uint32_t farWarned = 0;
    };
    /// A run of a far list's instances that come from one cell.
    struct FarRange {
        int cx, cz;
        uint32_t begin, end;
    };
    /// One layer's far list for one 256 m sector (FoliageRules::farDistance).
    struct FarSector {
        uint32_t layer;
        int sx, sz;
        uint32_t ticket;
        CellState state = CellState::Queued;
        std::vector<Instance> instances;
        std::vector<FarRange> ranges;              ///< instances grouped by cell
        std::vector<InstanceGroup::Handle> handles; ///< per instance (kInvalid = not drawn)
        std::vector<int> groups;                    ///< per instance: farGroups index (-1 = not drawn)
        size_t appliedRanges = 0;                   ///< ranges added so far
    };
    /// What became of one generated instance.
    struct Slot {
        uint32_t state = 0;
        int group = -1; ///< index into the state's groups, -1 = not drawn
        InstanceGroup::Handle handle = InstanceGroup::kInvalid;
        uint32_t body = 0;
        bool hasBody = false;
        uint64_t promoted = 0; ///< GameObject id while promoted
    };
    struct Cell {
        uint32_t layer;
        int cx, cz;
        uint32_t ticket;
        CellState state = CellState::Queued;
        std::vector<Instance> instances;
        std::vector<Slot> slots;   ///< per applied instance
        size_t applied = 0;        ///< instances added so far
        size_t bodiesCreated = 0;  ///< instances [0, bodiesCreated) had their collider turn
        uint32_t bodies = 0;       ///< live bodies
        bool wantBodies = false;
    };
    struct Job {
        uint64_t key;
        uint32_t ticket;
        uint32_t layer;
        int cx, cz;     ///< cell (or sector, for a far list)
        float distance; ///< to the viewer when the queue was last sorted
        bool far = false; ///< a far list (sector cx, cz) instead of a cell
    };
    struct Result {
        uint64_t key;
        uint32_t ticket;
        std::vector<Instance> instances;
        float ms;
        bool far = false;
        std::vector<FarRange> ranges; ///< far lists
    };

    /// Addition ids: gx = x on a spacing / 16 grid, gz = this + z on it (placed
    /// instances' grid squares never get near: |g| < kAdditionReach).
    static constexpr int kAdditionBand = 4194304;
    static constexpr int kAdditionReach = 2000000;
    static uint64_t cellKey(uint32_t layer, int cx, int cz);
    glm::ivec2 cellOfId(FoliageInstanceId id) const;   ///< the cell an instance belongs to (additions: by their id)
    bool addedInstance(FoliageInstanceId id, Instance* out) const; ///< an addition's instance (false: not one)
    /// What a cell holds: the rules' instances (cooked or placed) with the hand edits applied.
    void applyEdits(uint32_t layer, int cx, int cz, std::vector<Instance>& instances) const;
    void replaceAround(const std::vector<glm::vec2>& points); ///< cells around these places are placed again
    bool candidate(uint32_t layer, int gx, int gz, Candidate* out) const;
    bool makeInstance(uint32_t layer, int gx, int gz, Instance* out) const;
    int cellOf(uint32_t layer, int g) const; ///< cell column/row holding grid square g
    Cell* loadedCell(FoliageInstanceId id, size_t* index);
    InstanceGroup* groupFor(LayerData& layer, uint32_t state, uint32_t variant, int* index);
    const std::vector<Collider>& collidersFor(const LayerData& layer, uint32_t state) const;
    void showInstance(Cell& cell, size_t i);
    void hideInstance(Cell& cell, size_t i);
    void createBody(Cell& cell, size_t i);
    void destroyBody(Cell& cell, size_t i);
    void promote(Cell& cell, size_t i);
    void demote(Cell& cell, size_t i);
    void updatePromotion(glm::vec2 focus);
    std::vector<Instance> generate(uint32_t layer, int cx, int cz) const;
    /// A cell's instances: from its cooked sector when current, else generate().
    std::vector<Instance> cellInstances(uint32_t layer, int cx, int cz) const;
    /// Hash of everything cell (cx, cz) of `layer` is placed from (0 = can't be cooked).
    uint64_t cellStamp(const FoliageCooking& c, uint32_t layer, int cx, int cz) const;
    std::shared_ptr<const FoliageCooking> cooking() const; ///< the current settings (any thread)
    glm::ivec4 sectorCells(int sx, int sz) const;          ///< cells whose centres are in the sector (x0, z0, x1, z1 inclusive)
    void updateCooking(float dt);                          ///< the background cook
    void hashExclusions();                                 ///< m_exclusionHashes from m_exclusions
    float cellDistance(int cx, int cz, glm::vec2 p) const;
    bool cellInBounds(int cx, int cz) const;
    glm::ivec4 cellRange(int x0, int z0, int x1, int z1) const;
    void ensureGroups(LayerData& layer);
    /// An instance group for `layer` of `wanted` capacity, or smaller if the
    /// instance buffer is short (with a warning).
    std::shared_ptr<InstanceGroup> makeGroup(const LayerData& layer, const InstanceGroupDesc& g, uint32_t wanted);
    void stopWorkers();
    void replaceCells(glm::vec4 area); ///< unload the cells near area (and queued ones) to be placed again
    void drain(const std::atomic<bool>& cancelled); ///< a pool job: generates queued cells, nearest first
    size_t applyInstances(Cell& cell, size_t budget);
    // ---- Far lists ----
    float sectorDistance(int sx, int sz, glm::vec2 p, bool farthest = false) const; ///< nearest (or farthest) point
    std::vector<Instance> farInstances(uint32_t layer, int sx, int sz, std::vector<FarRange>* ranges) const; ///< (workers)
    FarSector* farSectorOf(uint32_t layer, int cx, int cz); ///< the far list holding cell (cx, cz), if loaded
    bool nearCovers(uint32_t layer, int cx, int cz) const;  ///< the cell is loaded near (its far instances hide)
    void showFar(FarSector& far, size_t i);
    void hideFar(FarSector& far, size_t i);
    void setFarCell(uint32_t layer, int cx, int cz, bool covered); ///< a near cell loaded / went
    size_t applyFar(FarSector& far, size_t budget);
    void unloadFar(FarSector& far);
    void updateFar(glm::vec2 viewer, std::vector<Job>& newJobs, bool& unloaded); ///< far lists in / out of range
    void unload(Cell& cell);
    void destroyBodies(Cell& cell);
    glm::vec3 viewerPosition() const;
    glm::vec3 focusPosition(const glm::vec3& viewer) const;

    FoliageWorld m_world;
    FoliageSettings m_settings;
    std::vector<LayerData> m_layers;
    std::vector<FoliageExclusionShape> m_exclusions;
    std::vector<FoliageDensityArea> m_areas;                        ///< rule-override areas (read by jobs)
    std::vector<std::pair<glm::vec4, uint64_t>> m_areaHashes;       ///< per area: reach (x0 z0 x1 z1), hash
    std::vector<uint64_t> m_removedList;                            ///< setEdits (as given)
    std::vector<FoliageAddition> m_addedList;                       ///< setEdits (as given)
    std::unordered_set<uint64_t> m_removed;                         ///< packed ids taken out by hand (read by jobs)
    std::unordered_map<uint64_t, Instance> m_added;                 ///< addition id -> instance (read by jobs)
    std::unordered_map<uint64_t, std::vector<uint64_t>> m_addedByCell; ///< cellKey -> addition ids (read by jobs)
    std::unordered_map<uint64_t, Cell> m_cells;
    bool m_released = false; ///< releaseInstances(): update() does nothing
    std::unordered_map<uint64_t, FarSector> m_far; ///< cellKey(layer, sx, sz) -> far list
    std::unordered_map<uint64_t, uint32_t> m_overrides; ///< instance id -> state (main thread only)
    uint64_t m_overrideRevision = 0; ///< overrideRevision()
    std::vector<FoliageInstanceId> m_promoted;          ///< instances currently stood in for by GameObjects
    std::vector<std::pair<uint32_t, StateListener>> m_stateListeners;
    uint32_t m_nextListener = 1;
    uint32_t m_nextTicket = 1;
    /// update() only redoes the expensive walks over every cell when something
    /// they depend on changed (big worlds have tens of thousands of cells).
    glm::vec2 m_scanViewer{1e30f}, m_scanFocus{1e30f};
    bool m_rescan = true;        ///< layers / preload changed the cell set
    bool m_readyWaiting = false; ///< ready cells not fully added (instance budget)
    bool m_bodiesWaiting = false; ///< colliders not all created (body budget)
    FoliageStats m_stats;

    /// Placement jobs (up to one per pool worker). They call generate() on this
    /// system, so the destructor and refresh() cancel *and wait* for them (a
    /// cell at most). m_jobs, m_results and m_quit are shared with them.
    jobs::DrainGroup m_drains;
    std::mutex m_mutex;
    mutable std::mutex m_cookMutex;
    std::shared_ptr<const FoliageCooking> m_cooking; ///< under m_cookMutex
    std::vector<std::pair<glm::vec4, uint64_t>> m_exclusionHashes; ///< per exclusion: bounds, hash (read by jobs)
    jobs::Handle m_cookJob;                   ///< background cook (reads this system: cancel + wait before changes)
    std::vector<glm::ivec2> m_cookOrder;      ///< sectors, nearest the viewer first
    std::set<std::pair<int, int>> m_cookDirty; ///< sectors re-placed by edits (cooked whatever the WorldCookScope)
    bool m_cookScoped = false;                 ///< m_cookOrder was cut to a WorldCookScope
    std::shared_ptr<std::atomic<size_t>> m_cookNext; ///< next index into m_cookOrder
    std::shared_ptr<std::atomic<uint32_t>> m_cookWritten = std::make_shared<std::atomic<uint32_t>>(0);
    float m_sinceCookCheck = 0.0f;
    mutable std::atomic<uint32_t> m_cellsCooked{0}, m_cellsGenerated{0};
    std::vector<Job> m_jobs; ///< sorted farthest-first: drains pop the nearest from the back
    std::vector<Result> m_results;
    bool m_quit = false;
};

} // namespace ve
