#pragma once

// =============================================================================
// WaterSurface - the visible surface of the rivers and lakes (docs/11-rivers.md).
//
// One per scene, made by the first River or Lake that starts. It builds the
// surface of each (water body, 256 m sector) from the terrain's water data at
// three levels of detail, on a worker thread whenever the terrain snapshot
// changes (the old surface stays until the new one is ready):
//
//   level   used                         river sections   across    lake cells   shader
//   Near    within nearDistance          step (2 m)       1 m       2 m          the full one
//   Mid     up to farDistance            midStep (8 m)    4 m       8 m          the full one
//   Far     beyond                       farStep (32 m)   2 verts   32 m         the far one (no depth read, no flow)
//
// Each (body, sector) picks its level from the camera's distance to the
// sector (with `hysteresis`); near meshes are only on the GPU while near.
// Every level cuts a river where its centre line crosses a sector border, so
// neighbouring chunks meet exactly whatever their levels (a cross-section is
// a straight line: more vertices along it change nothing). The full shader
// fades into the far one's look before farDistance, so the switch doesn't show.
//
// A river is a ribbon (a cross-section every step metres), a lake a grid
// aligned to the sectors; both reach `overlap` metres past the water line,
// under the banks (the shoreline is where the surface meets the ground). The
// vertices carry the flow:
//
//   position  surface point (relative to the chunk's object)
//   uv        u across a river (0 left .. 1 right), v metres along it; lakes: world x, z
//   tangent   xz flow (m/s, world), w phase offset (0..1, per body)
//   color     r turbulence (rapids, joins: 0..1), g shore distance (0 at the
//             water line .. 1 in the middle), b 1 flowing / 0 still,
//             a fade (0 where a tributary has merged into its parent)
//
// The engine draws nothing itself: the look is a plug-in. Effects code (the
// vfx module) registers a material factory with setMaterialFactory(); without
// one, no water is drawn. The sea is not part of this (vfx::Water).
//
// It also tracks the scene's WaterDisturbers (WaterInteraction.hpp) in
// lateUpdate: their depth and motion, their events, and the impulses() the
// effects module's ripple simulation reads; splash() adds one-off ones.
// =============================================================================

#include "ve/core/Jobs.hpp"
#include "ve/render/Mesh.hpp"
#include "ve/render/RendererSettings.hpp"
#include "ve/scene/GameObject.hpp"
#include "ve/world/WaterInteraction.hpp"

#include <glm/glm.hpp>

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace ve {

class Material;
class Renderer;
class Scene;
class TerrainData;

/// How a river or lake's surface looks (River and Lake have these fields;
/// the material factory turns them into material parameters).
struct WaterLook {
    glm::vec4 deepColor{0.05f, 0.09f, 0.06f, 1.0f};    ///< Colour of deep water (linear RGBA).
    glm::vec4 shallowColor{0.22f, 0.25f, 0.15f, 1.0f}; ///< Colour of shallow water near the shore (linear RGBA).
    float absorption = 1.2f;      ///< How quickly the colour goes from shallow to deep (per metre of water).
    /// Foam where the water meets the ground (0 = none, the default: still and slow fresh water has no foam
    /// at its edge; 1 = a plain line of it). Most of it only shows where the water is fast (over about 1 m/s);
    /// still water gets half. Foam from splashes and from things moving in the water is not this (WaterSimSettings::foam).
    float shoreFoam = 0.0f;
    float rapidsFoam = 1.0f;      ///< Foam and rough water where the river is turbulent (rapids, joins; 0 = none).
    float flowScale = 4.0f;       ///< Size of the flowing ripple pattern (m per repeat).
    float flowStrength = 0.5f;    ///< Normal strength of the flowing pattern (0 = flat).
    float rippleScale = 0.35f;    ///< Wind ripples: pattern frequency (larger = smaller ripples).
    float rippleStrength = 0.12f; ///< Wind ripples: normal strength.
    /// Caustics: the net of bright lines sunlight focused by the waves draws
    /// on the bed (0 = none, 1 = clear shallow water; fade with depth, in
    /// shade, with a low sun, and through murky water).
    float caustics = 0.7f;
    float causticScale = 0.6f;    ///< Size of a caustic cell (m across).
    /// Coloured edges on the caustic lines (each colour bent a little
    /// differently: 0 = white lines, 1 = the strongest; the lines stay white
    /// through their middle, the colours never part into separate lines).
    float causticDispersion = 0.35f;
    /// How much the bed seen through the water bends with the ripples
    /// (0 = none, 1 = strong).
    float refraction = 0.5f;
    /// Height of the wind's small waves where the surface is tessellated
    /// (m, trough to crest; 0 = flat between the ripples things make).
    float waveHeight = 0.03f;
    /// Under water (the effects module's UnderwaterPass): how thick the water
    /// looks from inside, as a factor on `absorption` (1 = the same water you
    /// look into from above; 0.5 = you see twice as far; 0 = no fog).
    float underwaterFog = 1.0f;
    /// Under water: shafts of sunlight through the water (0 = none, 1 = strong).
    float godRays = 0.6f;
    bool operator==(const WaterLook&) const = default; ///< Field-wise equality.
};

/// Which material a WaterMaterialFactory is asked for.
struct WaterMaterialKind {
    bool far = false;            ///< The far level's (cheap, no depth read) instead of the full one.
    float farDistance = 1500.0f; ///< Where the far level starts (m): the full material fades into the far look before it.
    /// How the full material is tessellated near the camera (off for the far one).
    WaterTessellationSettings tessellation;
};

/// Makes or updates the material that draws one water body's surface.
/// `material` is null the first time (create it), else the one made before
/// (update its parameters). See WaterSurface.
using WaterMaterialFactory =
    std::function<void(Renderer& renderer, const WaterLook& look, const WaterMaterialKind& kind, std::shared_ptr<Material>& material)>;

/// Mesh detail for WaterSurface::buildChunks.
struct WaterDetail {
    float step = 2.0f;     ///< Metres between a river's cross-sections (0.5..64).
    float across = 1.0f;   ///< Metres between a river's vertices across it.
    int minAcross = 4;     ///< Fewest vertices across a river (2..17; at most 17).
    float lakeCell = 2.0f; ///< A lake's grid cell (m; 256 is a whole number of them, else rounded so).
    float overlap = 1.5f;  ///< The surface reaches this far past the water line, under the banks (m).
};

/// The surface of every river and lake in the scene (see the top of this file).
class WaterSurface : public GameObject {
public:
    /// A level of detail (see the top of this file).
    enum Level { Near = 0, Mid = 1, Far = 2, LevelCount = 3 };

    WaterSurface();
    void update(float dt) override;
    void lateUpdate(float dt) override; ///< Tracks the disturbers (after everything moved).
    void onDestroy() override;

    /// The scene's WaterSurface, spawned if there is none.
    static WaterSurface& ensure(Scene& scene);
    /// Sets the function that makes the water materials (the vfx module does,
    /// in vfx::registerTypes). Null: no water is drawn.
    static void setMaterialFactory(WaterMaterialFactory factory);

    float step = 2.0f;           ///< Near: metres between a river's cross-sections.
    float across = 1.0f;         ///< Near: metres between a river's vertices across it.
    float lakeCell = 2.0f;       ///< Near: a lake's grid cell (m).
    float overlap = 1.5f;        ///< The surface reaches this far past the water line, under the banks (m; every level).
    float nearDistance = 500.0f; ///< The near level within this distance of the camera (m, to the sector).
    float midStep = 8.0f;        ///< Mid: metres between a river's cross-sections (4 m across, lake cells this size).
    float farDistance = 1500.0f; ///< The far level beyond this distance (m, to the sector).
    float farStep = 32.0f;       ///< Far: metres between a river's cross-sections (2 vertices across, lake cells this size).
    float hysteresis = 40.0f;    ///< A sector changes level only this far past the switch distance (m).

    /// The mesh detail of a level from the fields above.
    WaterDetail detail(Level level) const;

    /// One chunk's mesh: a water body's surface in one 256 m sector.
    struct ChunkMesh {
        uint64_t body = 0;        ///< River / Lake object id.
        glm::ivec2 sector{0};     ///< 256 m sector from the terrain's origin.
        glm::vec3 origin{0.0f};   ///< World position the vertices are relative to (the sector's corner).
        MeshData data;            ///< Vertices (see the top of this file) and triangles.
    };
    /// Builds every chunk of `td`'s water at one level of detail (any thread).
    static std::vector<ChunkMesh> buildChunks(const TerrainData& td, const WaterDetail& detail = {});

    /// The chunks now (body, sector, level drawn, vertex count): for tests and stats.
    struct ChunkInfo {
        uint64_t body = 0;        ///< River / Lake object id.
        glm::ivec2 sector{0};     ///< 256 m sector.
        int level = -1;           ///< Level drawn (Level), -1 none (no mesh at that level).
        uint32_t vertices = 0;    ///< Vertices drawn.
    };
    /// See ChunkInfo.
    std::vector<ChunkInfo> chunks() const;
    /// Whether any chunk is drawn at the near or mid level (the full shader):
    /// effects skip their per-frame water work (the refraction copy) otherwise.
    bool drawsFullShader() const;
    /// What the surface costs now (F1 > Water).
    struct Stats {
        std::array<uint32_t, LevelCount> chunks{};    ///< Chunks drawn at each level.
        std::array<uint32_t, LevelCount> triangles{}; ///< Triangles drawn at each level.
        uint32_t sectors = 0;      ///< 256 m sectors with any water.
        uint32_t bodies = 0;       ///< Rivers and lakes with a surface.
        float buildMs = 0.0f;      ///< The last rebuild of every level's meshes (worker thread, ms).
        float solveMs = 0.0f;      ///< The terrain snapshot's river / lake profile solve (ms).
    };
    /// See Stats.
    Stats stats() const;
    /// Draws stats() (the engine's F1 overlay, "Water" section).
    void drawStats() const;
    /// How river or lake `body` looks, as last applied (River's / Lake's
    /// WaterLook fields); null if it has no surface. For effects that style
    /// themselves by the water (the underwater pass).
    const WaterLook* look(uint64_t body) const;
    /// How many times the chunks were rebuilt from a new snapshot (tests).
    uint32_t builds() const { return m_builds; }
    /// Whether a build is running (tests: wait for it).
    bool building() const { return m_job.valid() && !m_job.done(); }
    /// Rebuilds next frame (after changing the settings from code).
    void markDirty() { m_dirty = true; }

    // --- Interaction (WaterInteraction.hpp) --------------------------------
    /// A one-off disturbance at `position` (world; the water surface there is
    /// used): a thrown rock, an explosion. `radius` in m; `strength` = how far
    /// it pushes the surface down (m, 0.05 a pebble .. 1 a boulder). Nothing
    /// happens where there is no water. Fed to the simulation next frame.
    void splash(const glm::vec3& position, float radius, float strength);
    /// Feeds the simulation a disturbance of your own next frame, as splash() does (its height is the water's).
    void disturb(const WaterImpulse& impulse) { m_splashes.push_back(impulse); }
    /// A level stretch of water that isn't the terrain's (vfx::Water): things splash, float and ripple in it too.
    struct Plane {
        uint64_t object = 0;     ///< Id of the object it belongs to; one plane each.
        glm::vec3 centre{0.0f};  ///< Its middle, at the height of the surface (world).
        glm::vec2 size{0.0f};    ///< Its width along world x and z (m).
        bool operator==(const Plane&) const = default; ///< Field-wise equality.
    };
    /// Adds an object's plane, or changes it.
    void setPlane(const Plane& plane);
    /// Takes an object's plane away.
    void removePlane(uint64_t object);
    /// The planes there are.
    const std::vector<Plane>& planes() const { return m_planes; }
    /// Goes up with every change of the planes.
    uint32_t planeChanges() const { return m_planeChanges; }
    /// This frame's disturbances for the ripple simulation: every disturber
    /// in the water, then the splashes (the effects module reads them).
    const std::vector<WaterImpulse>& impulses() const { return m_impulses; }
    /// Calls `listener` with every disturber's events; returns an id for unlisten().
    int listen(WaterListener listener);
    /// Stops calling a listener (listen()'s id).
    void unlisten(int id);
    /// Disturbers tracked last frame, and how many of them were in the water.
    struct DisturberStats {
        uint32_t tracked = 0;  ///< WaterDisturbers in the scene (active).
        uint32_t inWater = 0;  ///< Of those, in the water.
        uint32_t splashes = 0; ///< splash() calls fed last frame.
    };
    /// See DisturberStats.
    DisturberStats disturberStats() const { return m_disturberStats; }
    /// Sets what F1 > Water shows about the ripple simulation (the effects
    /// module's cascades and their cost; null: nothing).
    static void setSimulationPanel(std::function<void()> panel);

private:
    struct Built {
        std::array<std::vector<ChunkMesh>, LevelCount> levels;
        float ms = 0.0f; ///< how long the build took
    };
    struct Chunk {
        uint64_t body = 0;
        glm::ivec2 sector{0};
        glm::vec4 rect{0.0f};                                   ///< x0, z0, x1, z1
        std::array<const ChunkMesh*, LevelCount> data{};        ///< into m_built (null: nothing at that level)
        std::array<std::shared_ptr<Mesh>, LevelCount> mesh{};   ///< uploaded (near: only while near)
        int level = -1;                                         ///< drawn now
        uint64_t object = 0;                                    ///< its GameObject id
    };
    void updateDisturbers(float dt);
    static std::function<void()>& simulationPanel(); ///< setSimulationPanel's (drawStats calls it)
    void startBuild(std::shared_ptr<const TerrainData> td);
    void applyBuild();
    void updateMaterials();
    void updateLevels();
    void clearChunks();
    std::shared_ptr<Material> material(uint64_t body, bool far);

    std::shared_ptr<const TerrainData> m_data;            ///< the snapshot the chunks were (or are being) built from
    jobs::Handle m_job;
    std::shared_ptr<Built> m_result;                      ///< the job's output
    std::shared_ptr<Built> m_built;                       ///< what the chunks point into
    std::map<std::tuple<uint64_t, int, int>, Chunk> m_chunks;
    std::unordered_map<uint64_t, std::shared_ptr<Material>> m_materials;    ///< per body: the full material
    std::unordered_map<uint64_t, std::shared_ptr<Material>> m_farMaterials; ///< per body: the far one
    std::unordered_map<uint64_t, WaterLook> m_looks;      ///< per body, as last applied
    float m_appliedFar = -1.0f;                           ///< farDistance the materials were made for
    WaterTessellationSettings m_appliedTessellation;      ///< ...and the tessellation settings
    uint32_t m_builds = 0;
    float m_buildMs = 0.0f;                               ///< the applied build's time (Stats::buildMs)
    bool m_dirty = true;
    bool m_warned = false;
    std::vector<WaterImpulse> m_impulses;                 ///< this frame's (impulses())
    std::vector<WaterImpulse> m_splashes;                 ///< splash() calls since the last lateUpdate
    std::vector<Plane> m_planes;
    uint32_t m_planeChanges = 0;
    std::vector<std::pair<int, WaterListener>> m_listeners;
    int m_nextListener = 1;
    DisturberStats m_disturberStats;
};

class TypeRegistry;
/// Registers WaterSurface's settings with reflection (the Engine does at startup).
void registerWaterSurfaceTypes(TypeRegistry& r);

} // namespace ve
