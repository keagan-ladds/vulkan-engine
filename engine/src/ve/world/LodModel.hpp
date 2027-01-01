#pragma once

// =============================================================================
// LodModel - LOD chains authored in glTF (Blender), for foliage and grass.
//
//   auto lods = ve::loadLodModel(assets, "models/acacia.gltf");
//   for (auto& variant : lods.variants)        // one per distinct object
//       for (auto& level : variant.levels) ... // nearest first
//
// How a file is read:
//   - Nodes named `<name>_LOD0`, `<name>_LOD1`... (or just `LOD0`, `LOD1`...)
//     are the levels of variant `<name>`. A level node may be an empty with
//     mesh children: they are merged. Blender's `.001` suffixes are ignored.
//   - Nodes named `<name>_COL` / `COL` / `UCX_<name>` are collision shapes
//     (their convex hull), not drawn.
//   - Without LOD names, every root node with meshes under it is a variant
//     with one level ("rock_a, rock_b, rock_c" in one file).
//   - A level's position is ignored, its rotation and scale kept: in Blender
//     you can lay the levels out side by side.
//   - Several files separated by ';' ("grass_lod0.glb; grass_lod1.glb") are
//     the levels in order; variant i of each file goes to variant i.
//   - Several models separated by '|' ("rock_a.gltf | rock_b.gltf") are
//     variants one after another: each part (a file, or a ';' list of level
//     files) adds the variants it holds.
//
// buildLodChain() turns levels (authored and/or simplified from level 0) into
// the InstanceLod chain InstanceGroups / FoliageLayers draw:
//
//   ve::LodChainDesc c;
//   c.name = "tree";
//   c.levels = {{treeMesh, {}, {material}}};
//   c.simplify = {{.ratio = 0.35f, .maxError = 0.1f, .faceted = true}};
//   c.impostor = true;                                  // octahedral card last
//   c.switches = {{.screenSize = 0.12f}, {.screenSize = 0.04f}};
//   std::vector<ve::InstanceLod> lods = ve::buildLodChain(renderer, std::move(c));
// =============================================================================

#include "ve/render/Impostor.hpp"
#include "ve/render/Instancing.hpp"
#include "ve/assets/ModelData.hpp"
#include "ve/render/Mesh.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ve {

class AssetManager;
class Impostor;
struct ModelData;
struct ModelVariantLods;
struct ModelImpostorData;
class Material;
class Model;
class Renderer;

/// One LOD level's geometry, before upload.
struct LodGeometry {
    MeshData data;  ///< The level's mesh data.
    std::vector<Submesh> submeshes;                    ///< materialSlot indexes `materials`
    std::vector<std::shared_ptr<Material>> materials;  ///< Materials per submesh slot.
};

/// One variant of a model (a different tree), with its LOD levels.
struct LodVariant {
    std::string name;  ///< Variant name (from the glTF).
    std::vector<LodGeometry> levels; ///< nearest first
    MeshData collider;               ///< merged *_COL shapes (empty = none authored)
    /// What cooking generated for this variant (simplified levels, an
    /// impostor; ModelSettings), or null. Valid while the LodModel is.
    const ModelVariantLods* cooked = nullptr;
    /// The settings of the model it is from (its `.model` file; the first
    /// file's for "lod0.glb; lod1.glb"): generated levels, impostor, switches.
    ModelSettings settings;
};

/// A glTF LOD model: variants x levels (see the top of this file; loadLodModel).
struct LodModel {
    std::vector<LodVariant> variants;  ///< The variants found, in file order ('|' parts one after another).
    /// Keeps LodVariant::cooked alive: the cooked LODs of every model read that
    /// has some (empty = none was cooked with generated levels or an impostor).
    std::vector<std::shared_ptr<const std::vector<ModelVariantLods>>> cooked;
    uint32_t levelCount() const;     ///< most levels of any variant
};

/// Reads the LOD model(s) `paths` names: one glTF, "lod0.glb; lod1.glb" (one
/// file per level) or "a.gltf | b.gltf" (variants from several models, each
/// part read like a path of its own). Throws if a file can't be loaded or
/// holds no meshes.
LodModel loadLodModel(AssetManager& assets, const std::string& paths);
LodModel lodModelFrom(const Model& model);

/// What buildLodChain uploads.
struct LodChainDesc {
    std::string name;                     ///< mesh debug names: "`<name>` LOD<i>"
    std::vector<LodGeometry> levels;      ///< nearest first; at least one
    /// More levels simplified (meshoptimizer) from levels[0], appended after
    /// `levels` (only for a single-submesh level 0). They use its materials.
    std::vector<SimplifyOptions> simplify;
    size_t maxLevels = SIZE_MAX;          ///< mesh levels kept (the impostor doesn't count)
    bool impostor = false;                ///< an octahedral impostor of level 0 as the last level (baked now, or from the cache)
    /// Bake `impostor` through the impostor cache (bakeImpostorCached); false:
    /// always bake it, uncompressed.
    bool cacheImpostor = true;
    /// A cooked impostor (ModelSettings::impostor) to use as the last level
    /// instead of baking one; wins over `impostor`. Must outlive the call.
    const ModelImpostorData* cookedImpostor = nullptr;
    ImpostorSettings impostorSettings;    ///< its bake settings (atlas size, edge colour...)
    /// Switch thresholds per level (impostor included): only screenSize and
    /// maxDistance are read; levels without an entry get InstanceLod's defaults.
    std::vector<InstanceLod> switches;
};

/// How a variant is drawn by its model's settings (LodVariant::settings): its
/// levels, the generated ones and the impostor (the cooked ones, else made
/// now), and the screen sizes they change at. For buildLodChain, while the
/// LodModel it is from is there. Missing materials become plain white ones.
/// @param name what the meshes are called in debug tools
LodChainDesc lodChainOf(Renderer& renderer, LodVariant variant, const std::string& name);

/// Optimizes and uploads every level (and bakes the impostor). Shared by the
/// FoliageType scene component, games' hand-built props and the templates.
std::vector<InstanceLod> buildLodChain(Renderer& renderer, LodChainDesc desc);

/// Generates the LOD levels and impostors a model's settings ask for, into
/// `data.lods` (the model cooker's world-side step: see ModelCook.hpp). Needs
/// the Engine's renderer (main thread) for impostors.
bool generateModelLods(ModelData& data, const Model& model, const ModelSettings& settings, std::string& error);
/// Registers generateModelLods with the model cooker (the Engine does at startup).
void registerModelLodGenerator();
/// An impostor from cooked atlases (null if the GPU can't use their format).
std::shared_ptr<Impostor> impostorFromCooked(Renderer& renderer, const ModelImpostorData& data);

/// Where the impostor cache keeps the bake of this geometry with these
/// materials and settings: `<cook cache>/generated/impostors/<key>.veimpostor`
/// (empty without an engine or a cook cache). The key covers the vertices,
/// indices and submeshes, each material's shader, parameters and textures
/// (name, size, and the source file's size and time) and the settings, so a
/// change to any of them bakes again (old files stay until the cache is cleared).
/// @param submeshes the mesh's submeshes (empty = one, using materials[0])
std::filesystem::path impostorCachePath(const MeshData& data, const std::vector<Submesh>& submeshes,
                                        const std::vector<std::shared_ptr<Material>>& materials, const ImpostorSettings& settings);
/// An impostor of `mesh` loaded from the impostor cache (BC7 atlases), or baked
/// now when it isn't there (or the GPU can't sample BC7). A fresh bake is
/// compressed and written to the cache: in the background when cooking on
/// demand (the live impostor switches to the compressed atlases when it's
/// done; until then it uses about 4x the memory), at once when cooking is
/// synchronous (VE_COOK=sync, vecook --world), never when cooking is off.
/// @param data the geometry `mesh` was made from (it keys the cache)
/// @param submeshes `mesh`'s submeshes (empty = one)
std::shared_ptr<Impostor> bakeImpostorCached(Renderer& renderer, const Mesh& mesh, const MeshData& data, const std::vector<Submesh>& submeshes,
                                             const std::vector<std::shared_ptr<Material>>& materials, const ImpostorSettings& settings);
/// Impostors loaded from the impostor cache so far in this run (tests).
uint32_t impostorCacheHits();

/// "LOD3" -> 3 (and base name), -1 if the name has no LOD suffix.
int parseLodSuffix(const std::string& nodeName, std::string* base = nullptr);

} // namespace ve
