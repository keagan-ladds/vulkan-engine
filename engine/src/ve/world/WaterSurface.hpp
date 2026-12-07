#pragma once

// =============================================================================
// WaterSurface - the visible surface of the rivers and lakes (docs/11-rivers.md).
//
// One per scene, made by the first River or Lake that starts. It builds a mesh
// per (water body, 256 m sector) from the terrain's water data: a ribbon along
// each river (a cross-section every `step` metres) and a grid over each lake,
// both reaching `overlap` metres past the water line, under the banks (the
// shoreline is where the surface meets the ground). The vertices carry the flow:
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
// =============================================================================

#include "ve/scene/GameObject.hpp"
#include "ve/render/Mesh.hpp"

#include <glm/glm.hpp>

#include <functional>
#include <memory>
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
    float shoreFoam = 0.5f;       ///< Foam where the water meets the ground (0 = none).
    float rapidsFoam = 1.0f;      ///< Foam and rough water where the river is turbulent (rapids, joins; 0 = none).
    float flowScale = 4.0f;       ///< Size of the flowing ripple pattern (m per repeat).
    float flowStrength = 0.5f;    ///< Normal strength of the flowing pattern (0 = flat).
    float rippleScale = 0.35f;    ///< Wind ripples: pattern frequency (larger = smaller ripples).
    float rippleStrength = 0.12f; ///< Wind ripples: normal strength.
    bool operator==(const WaterLook&) const = default; ///< Field-wise equality.
};

/// Makes or updates the material that draws one water body's surface.
/// `material` is null the first time (create it), else the one made before
/// (update its parameters). See WaterSurface.
using WaterMaterialFactory = std::function<void(Renderer& renderer, const WaterLook& look, std::shared_ptr<Material>& material)>;

/// The surface of every river and lake in the scene (see the top of this file).
class WaterSurface : public GameObject {
public:
    WaterSurface();
    void update(float dt) override;
    void onDestroy() override;

    /// The scene's WaterSurface, spawned if there is none.
    static WaterSurface& ensure(Scene& scene);
    /// Sets the function that makes the water materials (the vfx module does,
    /// in vfx::registerTypes). Null: no water is drawn.
    static void setMaterialFactory(WaterMaterialFactory factory);

    float step = 2.0f;     ///< Metres between a river's cross-sections (0.5..32).
    float across = 1.0f;   ///< Metres between a river's vertices across it (4..17 vertices).
    float lakeCell = 2.0f; ///< A lake's grid cell (m, 0.5..32).
    float overlap = 1.5f;  ///< The surface reaches this far past the water line, under the banks (m).

    /// One chunk's mesh: a water body's surface in one 256 m sector.
    struct ChunkMesh {
        uint64_t body = 0;        ///< River / Lake object id.
        glm::ivec2 sector{0};     ///< 256 m sector from the terrain's origin.
        glm::vec3 origin{0.0f};   ///< World position the vertices are relative to.
        MeshData data;            ///< Vertices (see the top of this file) and triangles.
    };
    /// Builds every chunk of `td`'s water (any thread). Settings as the fields above.
    static std::vector<ChunkMesh> buildChunks(const TerrainData& td, float step = 2.0f, float across = 1.0f,
                                              float lakeCell = 2.0f, float overlap = 1.5f);

    /// The chunks drawn now (body, sector, vertex count): for tests and stats.
    struct ChunkInfo {
        uint64_t body = 0;        ///< River / Lake object id.
        glm::ivec2 sector{0};     ///< 256 m sector.
        uint32_t vertices = 0;    ///< Vertex count.
    };
    /// See ChunkInfo.
    const std::vector<ChunkInfo>& chunks() const { return m_info; }
    /// How many times the chunks were built (tests: edits rebuild them).
    uint32_t builds() const { return m_builds; }
    /// Rebuilds next frame (after changing the settings from code).
    void markDirty() { m_dirty = true; }

private:
    void rebuild(const std::shared_ptr<const TerrainData>& td);
    void updateMaterials();
    void clearChunks();
    std::shared_ptr<const TerrainData> m_data;           ///< the snapshot the chunks were built from
    std::vector<uint64_t> m_chunkObjects;                ///< ids of the chunk objects
    std::vector<ChunkInfo> m_info;
    std::unordered_map<uint64_t, std::shared_ptr<Material>> m_materials; ///< per body
    std::unordered_map<uint64_t, WaterLook> m_looks;     ///< per body, as last applied
    uint32_t m_builds = 0;
    bool m_dirty = true;
    bool m_warned = false;
};

class TypeRegistry;
/// Registers WaterSurface's settings with reflection (the Engine does at startup).
void registerWaterSurfaceTypes(TypeRegistry& r);

} // namespace ve
