#pragma once

// =============================================================================
// TerrainLod - quadtree level of detail for ve::Terrain (engine internal).
//
// The world is covered by a quadtree of nodes. Every node is a 33 x 33 vertex
// grid: level 0 nodes sample every grid cell (chunkCells x cellSize metres
// wide), level L nodes every 2^L-th sample over 2^L times the area. Each frame
// the tree is walked from the root: a node splits into its four children
// while the camera is closer than lodFactor x its size, and its children all
// have meshes. So the coarsest available level always covers the ground:
// there are no holes while finer meshes are still being built.
//
// Seams:
//   - Geomorphing: every vertex also stores where it would be on its parent's
//     coarser grid (tangent.x = height, tangent.yzw = normal). terrain.vert
//     moves vertices there as the camera distance approaches the range at
//     which the node merges into its parent, so switching levels doesn't pop.
//   - Skirts: a short wall hangs down from every node edge and hides the
//     small cracks between neighbours of different levels.
//
// Meshes are built by jobs on the engine's worker pool (from the pure terrain
// generator, or the tile cache for the finest levels) and uploaded under a per-frame budget.
// After a terrain edit, nodes keep their old mesh until the new one is ready.
// =============================================================================

#include "ve/core/Jobs.hpp"
#include "ve/render/Mesh.hpp"
#include "ve/world/Terrain.hpp"

#include <glm/glm.hpp>

#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace ve {

class Renderer;

/// Quadtree LOD meshes for a Terrain (see the top of this file). Terrain internal.
class TerrainLod {
public:
    /// Quadtree parameters (from the Terrain's fields).
    struct Settings {
        int nodeCells = 32;          ///< cells per node side
        float lodFactor = 2.5f;      ///< split within lodFactor x node size
        size_t maxNodes = 1500;      ///< meshes kept (beyond this the least recently used are freed, never those the view needs)
        uint32_t uploadsPerFrame = 12; ///< Finished meshes uploaded per frame at most.
    };
    /// A node chosen for drawing this frame.
    struct Drawn {
        std::shared_ptr<Mesh> mesh; ///< Its mesh.
        int level;                  ///< Its LOD level (0 = finest).
    };
    /// Counters (F1 overlay).
    struct Stats {
        uint32_t drawn = 0;   ///< Nodes drawn.
        uint32_t pending = 0; ///< Meshes being built.
        uint32_t missing = 0; ///< nodes the view wants that have no mesh yet (a coarser one stands in)
    };

    explicit TerrainLod(Renderer& renderer); ///< Meshes are created with `renderer`.
    ~TerrainLod();

    /// New terrain (or edited): nodes rebuild lazily and keep their old mesh meanwhile.
    /// `changed` (world x0, z0, x1, z1): only brush edits there; other nodes keep their meshes.
    void setData(std::shared_ptr<const TerrainData> data, const TerrainLook& look, const Settings& settings,
                 const glm::vec4* changed = nullptr);
    /// Per frame: choose nodes for `camera`, queue missing meshes, upload finished ones.
    /// preload = build everything needed for this view first (synchronously).
    void update(const glm::vec3& camera, bool preload, bool uploadAll = false); ///< uploadAll: no per-frame budget (loading screens)

    const std::vector<Drawn>& drawn() const { return m_drawn; } ///< The nodes chosen by the last update().
    int levels() const { return m_levels; }                     ///< Number of LOD levels.
    /// The distance range over which a level-L node morphs into its parent (shader params).
    glm::vec2 morphRange(int level) const;
    const Stats& stats() const { return m_stats; } ///< Counters.

private:
    struct Key {
        int level, x, z;
        bool operator==(const Key&) const = default;
    };
    struct KeyHash {
        size_t operator()(const Key& k) const
        {
            return (size_t(uint32_t(k.x)) * 73856093u) ^ (size_t(uint32_t(k.z)) * 19349663u) ^ (size_t(k.level) * 83492791u);
        }
    };
    struct Node {
        std::shared_ptr<Mesh> mesh;
        uint64_t version = 0;  ///< data version the mesh was built from
        float minY = 0.0f, maxY = 0.0f;
        uint64_t lastUse = 0;
        bool queued = false;
    };
    struct Job {
        Key key;
        uint64_t version;
        int nodeCells;
        std::shared_ptr<const TerrainData> data;
        std::shared_ptr<const TerrainLook> look; ///< shared: jobs are queued every frame
    };
    struct Result {
        Key key;
        uint64_t version;
        MeshData mesh;
        float minY, maxY;
    };

    float nodeSize(int level) const; ///< metres
    bool exists(const Key& k) const;  ///< overlaps the world
    void select(const Key& k, const glm::vec3& camera, std::vector<Key>& want);
    void request(const Key& k, float priority);
    static MeshData build(const Job& job, float& minY, float& maxY);
    /// What the build jobs share with the main thread. Owned jointly, so this
    /// object can die without waiting for a build in flight.
    struct Queue {
        std::mutex mutex;
        std::deque<Job> jobs; ///< nearest / coarsest first
        std::vector<Result> results;
        int busy = 0;         ///< jobs being built
        bool quit = false;
    };
    static void drain(Queue& q, const std::atomic<bool>& cancelled); ///< a pool job
    void upload(Result& r);
    void evict();

    Renderer* m_renderer;
    std::shared_ptr<const TerrainData> m_data;
    std::shared_ptr<const TerrainLook> m_look;
    Settings m_settings;
    uint64_t m_version = 0;
    int m_levels = 1;
    uint64_t m_frame = 0;
    std::unordered_map<Key, Node, KeyHash> m_nodes;
    std::vector<Drawn> m_drawn;
    std::vector<std::pair<float, Key>> m_requests; ///< this frame's missing meshes, by priority
    Stats m_stats;

    std::shared_ptr<Queue> m_queue = std::make_shared<Queue>();
    jobs::DrainGroup m_drains;
};

} // namespace ve
