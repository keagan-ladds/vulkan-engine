#pragma once

// =============================================================================
// TerrainSpline - a road, path, track or riverbed laid along a spline: it
// shapes the terrain under it (flat across its width, blending back into the
// land over `falloff`), paints a biome along it, and can lay a surface mesh
// with its own material (asphalt, gravel, planks) for edges sharper than the
// terrain's 2 m samples.
//
//   Create > Spline > Road / Path in the editor, or:
//   auto& road = scene.spawn<ve::TerrainSpline>();
//   road.addComponent<ve::Spline>().setPoints({...});
//   road.width = 5.0f;          // flat surface
//   road.biome = "Dirt";        // painted under it (a Terrain biome's name)
//   road.material = "materials/gravel.material"; // optional surface mesh
//   road.tracks = 2;            // or: two ruts with grass between (a two-track)
//
// The Terrain applies every active TerrainSpline after its generator, stamps
// and brush edits, in scene order (later roads win where they cross). Moving a
// point re-shapes only the land around the road: sample tiles, LOD meshes,
// colliders and the foliage / grass nearby (like a brush stroke).
//
// With followGround on (the default) the road's height is the ground under
// it smoothed along its length (`smoothing` m), so point heights don't
// matter; off, it follows the spline's own height (ramps, embankments).
// Vegetation: give the object a FoliageExclusion with `spline` on (the presets
// do). Navmeshes aren't rebuilt by themselves: call NavMeshSurface::rebuild.
// =============================================================================

#include "ve/render/Mesh.hpp"
#include "ve/scene/GameObject.hpp"
#include "ve/world/Terrain.hpp"

#include <memory>
#include <string>
#include <vector>

namespace ve {

class Material;
class MeshRenderer;
class SplinePath;
class TypeRegistry;

/// A road / path along the Spline on this object (see the top of this file).
/// The terrain fields are TerrainSplineShape's.
class TerrainSpline : public GameObject, public TerrainSplineShape {
public:
    TerrainSpline();
    ~TerrainSpline() override;
    void start() override;
    void update(float dt) override;
    void onDestroy() override;

    // ---- Surface mesh (optional) ----
    /// A material file for a mesh laid over the road (empty = none: the
    /// painted biome is the road). Its UVs: u across (0..1 over the width;
    /// beyond in the edge fade), v along.
    std::string material;
    float surfaceWidth = 0.0f;   ///< Mesh width (m; 0 = `width`), times each point's width factor.
    float uvLength = 4.0f;       ///< Metres of road per texture repeat along it.
    float surfaceLift = 0.04f;   ///< Mesh height above the ground (m): keeps it from flickering into the terrain.
    bool castShadows = false;    ///< The surface mesh casts shadows (usually not needed).
    /// The surface fades out over this many metres beyond its width (and ruts
    /// beyond their raised edges), into the painted ground under it. Needs a
    /// material that blends: `"mode": "Ground"` (or "Transparent", which draws
    /// over water: Ground is drawn with the opaque scene, so a river covers
    /// it) and `"vertexColorWeight": 1` (the fade is the vertex alpha); opaque
    /// materials end sharply.
    float edgeFade = 1.0f;

    /// How much the surface takes on the colour of the land it runs through,
    /// 0..1: one road is redder in the savanna and darker in the jungle. Only
    /// its colour: the material's texture stays, multiplied so that its
    /// average comes this close to the land's (TerrainData::landColor, which
    /// leaves out `biome`, the road's own paint). 0 = the material as it is.
    /// Needs a material with `"vertexColorWeight": 1`.
    float landTint = 0.0f;

    // ---- Wheel tracks (optional): a two-track dirt road ----
    /// > 0: instead of one surface across the width, `material` is laid as
    /// this many ruts (2 = a two-track), each a strip `trackWidth` wide with a
    /// sunken floor and ragged edges; the ground between them (the crown) and
    /// beside them (the verges) stays the terrain's. Pair it with a
    /// FoliageExclusion with `spline` and `tracks` on, so grass grows on the
    /// crown and verges and not in the ruts, and a light `biomeStrength`.
    int tracks = 0;
    float trackSpacing = 1.7f;   ///< Centre-to-centre distance between neighbouring ruts (m; a car's track: 1.5-1.8).
    float trackWidth = 0.45f;    ///< Width of each rut (m).
    float trackDepth = 0.07f;    ///< How far a rut's floor lies below its edges (m).
    float trackEdgeNoise = 0.12f; ///< How far rut edges wander in and out (m; 0 = straight).
    int trackSeed = 1;           ///< Which ragged edges (another value: another pattern).

    static constexpr float kTintStep = 4.0f; ///< Metres of road between two of landTints().
    /// What `landTint` multiplies the surface's colour with along the road,
    /// one every kTintStep metres from its start (linear RGB). Empty: nothing
    /// (landTint is 0, or there's no material or terrain).
    std::vector<glm::vec3> landTints();
    /// Rebuild the surface (the inspector calls it after an edit).
    void markDirty() { m_dirty = true; }
    /// Something the Terrain compares to notice edits: the spline's version and the shape fields.
    std::string terrainState();
    /// The world-space area the road affects (x0, z0, x1, z1), or an empty one (x0 > x1).
    glm::vec4 bounds();

private:
    void buildSurface();
    void buildTracks(const SplinePath& path, const Terrain* terrain, std::shared_ptr<Material> mat); ///< tracks > 0
    /// Lays `mesh` (world space) with `mat` as this road's surface (our MeshRenderer).
    void setSurface(MeshData mesh, std::shared_ptr<Material> mat, const char* suffix);
    MeshRenderer* m_surface = nullptr; ///< ours (not saved), made on first use
    uint64_t m_splineVersion = 0;
    uint64_t m_terrainVersion = 0;
    bool m_dirty = true;
};

/// Removes the fields of a TerrainSpline that are only its surface mesh's
/// (material, tint, tracks) from its serialized fields, leaving what shapes
/// and paints the terrain.
void eraseRoadSurfaceFields(Json& fields);

/// Registers TerrainSpline with reflection (the Engine does at startup).
void registerTerrainSplineTypes(TypeRegistry& r);

} // namespace ve
