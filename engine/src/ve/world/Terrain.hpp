#pragma once

// =============================================================================
// Terrain - a procedural heightfield with biomes, as a scene object.
//
// Height = base noise + waves + stamps (in hierarchy order) + border mountains
// + brush edits, then road splines (TerrainSpline: flat across their width,
// painting a biome; moving one re-shapes only the land around it).
// TerrainStamp components (usually on child objects you place with the gizmo)
// flatten areas to their height (camps, roads, lakes with noisy pools) or raise
// hills and ridges, and can paint a biome. Biomes (see TerrainBiome) colour the
// ground and tell vegetation what grows where; their weights are blended at
// the borders and can be queried anywhere (biomeWeight()).
//
// The terrain rebuilds itself when its fields change (everything) or a stamp,
// road or mask changes (only the land around it). While the editor drags
// something, rebuilds wait until it's released (Engine::worldEditsHeld()).
// Collider tiles are re-sampled on the job pool; the old tile stays until its
// replacement is ready. Systems that sample the terrain (foliage, grass) watch
// version(). Queries are thread-safe (they read an immutable snapshot).
//
//   ve::Terrain* t = ve::Terrain::find(scene);
//   float h = t->height(x, z);
//   float swamp = t->biomeWeight("Swamp", x, z);
// =============================================================================

#include "ve/core/Jobs.hpp"
#include "ve/scene/Spline.hpp"
#include "ve/scene/GameObject.hpp"
#include "ve/scene/ObjectRef.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/SaveGame.hpp"
#include "ve/world/TerrainCook.hpp"
#include "ve/world/TerrainMaps.hpp"

#include <glm/glm.hpp>

#include <array>
#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <string>
#include <set>
#include <vector>

namespace ve {

class Material;
class MeshRenderer;
class Scene;
class Shader;
class TerrainLod;
class TerrainPlants;
class Foliage;
class Texture;

/// A tiling ground material (splat layer). Every texture is optional: without
/// an albedo the layer keeps the biome's vertex colour but can still add normal,
/// roughness and AO detail. Normal maps use the OpenGL convention (green = up).
/// A height (the `height` map, or else the albedo's alpha, if any) sharpens the
/// borders between layers (sand fills the gaps between stones...) and, with
/// `heightScale`, gives the ground relief close to the camera (parallax
/// occlusion: stones stand out and hide what lies behind them). Normal,
/// roughness and AO are packed into one texture when the terrain loads them,
/// the height map into the albedo's alpha.
struct TerrainMaterial {
    std::string albedo;           ///< Colour texture (alpha, if any: a height for sharper layer borders).
    std::string normal;           ///< Normal map (OpenGL convention: green = up).
    std::string roughness;        ///< Roughness map (greyscale).
    std::string ao;               ///< Ambient-occlusion map (greyscale).
    std::string height;           ///< Height / displacement map (greyscale, white = high); empty = the albedo's alpha. Needs an albedo.
    /// Relief of the height map for the parallax close to the camera (m from
    /// its black to its white; a stony ground: 0.03-0.08). 0 = flat (no parallax).
    float heightScale = 0.0f;
    float size = 4.0f;            ///< metres per texture repeat
    glm::vec3 tint{1.0f};         ///< albedo multiplier
    float normalStrength = 1.0f;  ///< Normal-map strength (0 = flat).
    /// How far the occlusion map also shadows the sun and the lamps, 0..1: the
    /// pits between stones go dark when the light is low and stay lit when it
    /// stands high, which gives gravel and broken earth their grain without a
    /// single shadow ray. 0 = the map dims ambient light only. Needs an `ao`
    /// map that shows the texture's own pits (a scan's AO does).
    float microShadow = 0.0f;
    float roughnessValue = 0.9f;  ///< without a roughness map
    /// 0 = the albedo's own colours; 1 = the biome's colour (with its noise and
    /// patches) carrying the albedo's light/dark detail. Keeps a biome's palette
    /// art-directable while the texture adds pebbles, cracks, straw...
    float biomeColor = 0.0f;
    /// Set by Terrain (not saved): the albedo texture's average colour (linear
    /// RGB), what the layer fades to far away; x < 0 = unknown / no albedo.
    /// Terrain LOD meshes use it where a node can't blend this layer.
    glm::vec3 farColor{-1.0f};
    /// Whether any texture is set.
    bool textured() const { return !albedo.empty() || !normal.empty() || !roughness.empty() || !ao.empty(); }
};

/// Something that grows in a biome: a foliage (".foliage") or grass (".grass")
/// asset file and its density there (0..1; summed over the biomes at a point,
/// weighted by how much of each biome is there).
struct BiomePlant {
    std::string type;     ///< asset path, e.g. "foliage/acacia.foliage"
    /// How dense it grows where the biome is: 0..1 of the places its spacing
    /// allows. Where biomes meet, their densities mix by weight; one below 0
    /// or above 1 moves the edge of what grows further out or in.
    float density = 1.0f;
    bool operator==(const BiomePlant&) const = default; ///< Same type and density.
};

/// How the ground of a biome, or of a sub-biome that has its own, looks.
struct TerrainGround {
    /// Optional textured ground (otherwise the colours below, with detail noise).
    TerrainMaterial material;
    /// Ground colour: color mixed towards color2 by noise, plus an optional patch colour.
    glm::vec3 color{0.5f, 0.5f, 0.3f};
    glm::vec3 color2{0.5f, 0.5f, 0.3f};  ///< Second ground colour, mixed in by noise (linear RGB).
    float colorNoiseFrequency = 0.012f;  ///< Noise frequency (1/m) of the color -> color2 mix.
    int colorNoiseSeed = 31;             ///< Seed of that noise.
    glm::vec3 patchColor{0.5f};          ///< Colour of patches (worn, dry or wet spots).
    float patchFrequency = 0.0f; ///< 0 = no patches
    int patchSeed = 41;            ///< Seed of the patch noise.
    float patchCoverage = 0.35f;   ///< Fraction of the ground the patches cover (0..1).
    float patchStrength = 0.85f;   ///< How much patchColor replaces the ground colour (0..1).
};

/// Where a biome or sub-biome occurs on its own: height range, max slope
/// (1 - normal.y), and noise patches covering `coverage` of the area (frequency
/// 0 = everywhere the other rules allow).
struct TerrainPlacement {
    float minHeight = -1e9f;     ///< Lowest ground height (m) it occurs at.
    float maxHeight = 1e9f;      ///< Highest ground height (m) it occurs at.
    float maxSlope = 1.0f;       ///< Steepest slope (1 - normal.y) it occurs on.
    float coverage = 0.0f;       ///< 0 = only where something paints or lays it
    float coverageFrequency = 0.004f; ///< Frequency (1/m) of the coverage noise (0 = everywhere allowed).
    int coverageSeed = 61;           ///< Seed of the coverage noise.
    /// How much of it these rules put at world x, z (0..1).
    /// @param height the ground there (m)
    /// @param slope 1 - normal.y there
    float weight(glm::vec2 p, float height, float slope) const;
};

/// A biome: how the ground looks, where it occurs, and what grows on it.
/// An asset file ("biomes/savannah.biome", JSON: the fields below plus
/// "foliage" / "grass" lists) that terrains list, so scenes share it and the
/// editor edits it live (see docs/06-world.md). Code may make one without a
/// file; a scene doesn't save it. Stamps can paint it anywhere; biome 0 fills
/// what the others' placement leaves.
struct TerrainBiome : TerrainGround, TerrainPlacement {
    std::string name = "Biome";  ///< Identifies it (stamps, ambience and vegetation refer to biomes by name).
    /// The .biome file it comes from (empty = made by code). Not part of the file itself.
    std::string asset;
    /// What grows here (.foliage assets); the terrain grows it.
    std::vector<BiomePlant> foliage;
    std::vector<BiomePlant> grass;   ///< Grass that grows here (.grass assets).
};

/// A biome's content as JSON (the .biome file format: every field except
/// `asset`), and back. Missing keys keep their defaults; a missing name
/// becomes `fallbackName` (biome files: the file name).
Json biomeToJson(const TerrainBiome& biome);
TerrainBiome biomeFromJson(const Json& json, const std::string& fallbackName = "Biome");
/// A biome loaded from its .biome file (DataAssets: cached, reloaded on change).
TerrainBiome loadBiomeAsset(const std::string& path);

/// Biomes to choose from, for FieldRef::choices: the open scene's terrain's, then the project's
/// other .biome files ("not on this terrain").
std::vector<FieldChoice> biomeChoices();
/// Those, the terrain's sub-biomes, and "*" for everywhere: what parseBiomeWeights() reads.
std::vector<FieldChoice> biomeWeightChoices();
/// The sub-biomes of the open scene's terrain, then the project's other .subbiome files.
std::vector<FieldChoice> subBiomeChoices();

struct TerrainHeightmap;

/// The shape of a TerrainStamp (plain data, so terrain snapshots can copy it).
struct TerrainStampShape {
    /// Flatten the ground towards the stamp's height, raise a hill / dig a pit, or add the heights of an image.
    enum class Mode { Flatten, Raise, Image };
    Mode mode = Mode::Flatten; ///< What it does to the height.
    float radius = 10.0f;   ///< full effect inside (Image: unused, the image covers `imageSize`)
    float falloff = 10.0f;  ///< blends out over this distance (Image: inwards from the image's edges)
    /// Flatten: blend towards this object's height (+ noise pools).
    float noiseAmplitude = 0.0f;
    float noiseFrequency = 0.025f; ///< Flatten: frequency (1/m) of that noise.
    int noiseSeed = 7;             ///< Flatten: seed of that noise.
    /// Raise: height * profile^exponent (+ ridged noise). Negative = a pit.
    /// Image: the height (m) white adds to the ground; black adds none.
    float height = 10.0f;
    float exponent = 1.5f;         ///< Raise: profile shape (1 = cone, > 1 = steeper top, < 1 = rounder).
    float ridgeAmount = 0.0f;      ///< Raise: ridged-noise height added (m), for rocky hills.
    float ridgeFrequency = 0.03f;  ///< Raise: ridged-noise frequency (1/m).
    int ridgeSeed = 11;            ///< Raise: ridged-noise seed.
    /// Image: a grayscale image of heights (an asset path: a 16-bit PNG or a
    /// raw .r16, as Terrain::heightmap takes), laid over a square centred on
    /// the object and turned with it (its yaw). Unturned, the image's first row
    /// is at the lowest z and its first column at the lowest x.
    std::string image;
    float imageSize = 256.0f;      ///< Image: side of that square (m).
    std::shared_ptr<const TerrainHeightmap> imageData; ///< The loaded image (Terrain fills it in; null = none, the stamp adds nothing).
    float yaw = 0.0f;              ///< The object's turn about y (radians; Terrain fills it in).

    /// How far from its centre the stamp can change the terrain: heights and biome (m).
    float reach() const;
    /// Mode::Image: metres it adds to the ground at `offset` (world x, z from its centre); 0 outside the image.
    float imageHeight(glm::vec2 offset) const;
    /// Paint a biome (by name) with its own radius / falloff.
    std::string biome;
    float biomeRadius = 10.0f;     ///< Painted at full strength within this radius (m).
    float biomeFalloff = 10.0f;    ///< ...blending out over this distance (m).
    float biomeStrength = 1.0f;    ///< 0..1: how much of the biome is painted.
};

/// A stamp placed in the scene: shapes the terrain around its object (its
/// position is the centre; Flatten uses its height). See TerrainStampShape.
class TerrainStamp : public Component, public TerrainStampShape {};

/// What a road / path spline does to the terrain (plain data, copied into
/// every TerrainData). Used by TerrainSpline (world/TerrainSpline.hpp).
struct TerrainSplineShape {
    float width = 6.0f;          ///< Full width of the flat surface (m), times each point's width factor.
    float falloff = 6.0f;        ///< Blends back into the land over this distance each side (m): the embankments.
    bool flatten = true;         ///< Shape the ground to the road's height across its width.
    /// The road's height follows the ground under it, smoothed along its length
    /// (dirt roads, paths: no need to place point heights). Off: the spline's
    /// own height (embankments, cuttings, ramps).
    bool followGround = true;
    float smoothing = 24.0f;     ///< followGround: length (m) over which bumps along the road are smoothed out.
    float heightOffset = 0.0f;   ///< Road height relative to its spline / smoothed ground (m; < 0 sinks it).
    /// Paint a biome (by name) under the road (and blending out over biomeFalloff).
    std::string biome;
    float biomeStrength = 1.0f;  ///< 0..1: how much of the biome is painted.
    float biomeFalloff = 2.0f;   ///< The painted biome blends out over this distance beyond the width (m).
};

/// What a sub-biome does to one plant, or to all it doesn't list.
struct SubBiomePlant {
    std::string type;     ///< The plant's asset path, or "*": every plant that has no entry of its own.
    /// Whether `density` is how dense it grows here whatever the biome says
    /// (a plant the biome doesn't have then grows here only), or multiplies
    /// what the biome gives it. "*" always multiplies.
    enum class Amount { Set, Times };
    Amount amount = Amount::Set; ///< How `density` is meant.
    float density = 1.0f; ///< 0 = it doesn't grow here. Set: 0..1, as BiomePlant::density.
    float height = 1.0f;  ///< Grass: how much taller it is here (0.4 = mown).
    bool operator==(const SubBiomePlant&) const = default; ///< Same plant and values.
};

/// A sub-biome: what is different in some places of a biome, or of any: an
/// oasis or a salt flat in a desert, a clearing, the land under a powerline, a
/// river's bank. It overrides what it says and leaves the rest to the biome:
/// some plants (`foliage`, `grass`), the ground (`ownGround`). The biome itself
/// stays: what else goes by it (ambience, other plants) goes on. Somewhere
/// with nothing in common with its surroundings is a biome of its own.
///
/// It lies where a TerrainMask, a river or a lake lays it, and, with
/// `coverage` above 0, where its placement rules put it. An asset file
/// ("biomes/oasis.subbiome") that terrains list, so scenes share it.
struct TerrainSubBiome : TerrainGround, TerrainPlacement {
    std::string name;            ///< What TerrainMask::subBiome, rivers and lakes call it.
    std::string asset;           ///< The .subbiome file it comes from (empty = made by code). Not part of the file itself.
    /// The biome it is part of, by name: it lies only there, and fades out with it. Empty = it can lie in every biome.
    std::string parent;
    bool ownGround = false;      ///< The ground looks as TerrainGround says; off: as the biome's.
    std::vector<SubBiomePlant> foliage; ///< What is different about the plants here (.foliage assets); empty = nothing.
    std::vector<SubBiomePlant> grass;   ///< The same for grass (.grass assets).
};
/// A sub-biome's content as JSON (the .subbiome file format: every field except `asset`).
Json subBiomeToJson(const TerrainSubBiome& s);
/// A sub-biome from JSON; missing keys keep their defaults. Reads the keys of older files too ("layers", "grassHeight", "extraFoliage"...).
/// @param fallbackName its name when the JSON has none
TerrainSubBiome subBiomeFromJson(const Json& j, const std::string& fallbackName = {});
/// A sub-biome loaded from its .subbiome file (DataAssets: cached, reloaded on change).
TerrainSubBiome loadSubBiomeAsset(const std::string& path);

/// Where a biome, a sub-biome or both are laid (plain data, copied into every TerrainData).
struct TerrainMaskShape {
    /// The Terrain biome's name (empty = none). It takes the place of the biomes that are there
    /// by their own rules or a biome map; stamps, roads, water and the paint brush go over it.
    std::string biome;
    std::string subBiome;        ///< The Terrain sub-biome's name (empty = none). With `biome` too, it lies over that.
    float strength = 1.0f;       ///< 0..1: how much of them is laid at full effect.
    float width = 12.0f;         ///< On a spline: full width of the corridor (m), times each point's width factor.
    float radius = 10.0f;        ///< Without a spline: a circle around the object (m).
    float falloff = 4.0f;        ///< Blends out over this distance (m).
};

/// Lays a biome, a sub-biome or both along the Spline on this object (a corridor
/// `width` wide) or, without one, in a circle around it. See TerrainMaskShape.
class TerrainMask : public Component, public TerrainMaskShape {};

/// What a river or lake paints around itself (docs/11-rivers.md, phase 2):
/// biomes, a sub-biome along the shore, and vegetation kept out of the water.
struct TerrainWaterPaint {
    /// A Terrain biome (by name) painted on the banks, from the water line out
    /// to `biomeFalloff` beyond it (mud, river sand); empty = none.
    std::string biome;
    float biomeStrength = 1.0f;  ///< 0..1: how much of `biome` is painted.
    float biomeFalloff = 4.0f;   ///< How far beyond the water line the bank biome reaches (m); it fades out over its outer half.
    std::string bedBiome;        ///< A biome painted under the water (gravel, silt); empty = none.
    float bedBiomeStrength = 1.0f; ///< 0..1: how much of `bedBiome` is painted.
    /// A Terrain sub-biome (by name) laid along the shore, `bankSubBiomeWidth`
    /// either side of the water line (reed beds; no tall trees); empty = none.
    std::string bankSubBiome;
    float bankSubBiomeWidth = 6.0f; ///< Half width of that band (m); it fades out over 2 m more.
    bool clearFoliage = true;    ///< No foliage in the water or within `shoreMargin` of it.
    bool clearGrass = true;      ///< No grass in the water (except GrassLayers with `inWater`) or within `shoreMargin`.
    float shoreMargin = 1.0f;    ///< How far beyond the water line vegetation is kept out (m; < 0 lets it into the shallows).
};

/// What a river does to the terrain (plain data, copied into every
/// TerrainData). Used by River (world/Water.hpp; docs/11-rivers.md). Per-point
/// values are factors of these, from the spline's width factor and its
/// "depth", "bank", "noise" and "speed" channels.
struct TerrainRiverShape : TerrainWaterPaint {
    float width = 8.0f;          ///< Wet width at the water line (m), times each point's width factor.
    float depth = 1.5f;          ///< Water depth at the centre of the channel (m), times the "depth" channel.
    float bankFalloff = 6.0f;    ///< The banks blend back into the land over this distance each side (m), times the "bank" channel.
    /// Cross-section: 1 = a V, 2 = a U, 4 or more = a flat bed with steep sides.
    float bankShape = 2.0f;
    float edgeNoise = 1.0f;      ///< How far each shoreline wanders in and out (m), times the "noise" channel; 0 = smooth.
    float edgeNoiseScale = 14.0f; ///< Metres along the river per wiggle of the shoreline.
    int edgeSeed = 3;            ///< Which wiggles (another value: another pattern).
    /// Where the land beside the river is lower than the water, the banks are
    /// raised to at least this far above it (m): the water never spills over.
    float freeboard = 0.3f;
    /// Surface speed (m/s), times the "speed" channel; 0 = from depth and slope.
    float flowSpeed = 0.0f;
    float smoothing = 80.0f;     ///< The water surface follows the ground smoothed over this length (m).
    float surfaceOffset = 0.0f;  ///< Moves the computed water surface up / down (m).
};

/// What a lake, pond or swamp does to the terrain (plain data). Used by Lake
/// (world/Water.hpp): a closed spline is the shoreline, its object's height
/// the water level.
struct TerrainLakeShape : TerrainWaterPaint {
    /// Dig the bed (to `depth`); off: only fill what the terrain already has
    /// below the level inside the shoreline (a basin from a heightmap).
    bool carve = true;
    float depth = 3.0f;          ///< Deepest water (m), reached `shelf` metres in from the shore.
    float shelf = 12.0f;         ///< Distance from the shore to full depth (m).
    float bedNoise = 0.0f;       ///< Bumps on the bed (m): shallows, and islands where they break the surface (swamps).
    float bedNoiseScale = 30.0f; ///< Size of those bumps (m).
    int bedSeed = 5;             ///< Which bumps.
    float bankFalloff = 6.0f;    ///< The banks blend back into the land over this distance (m), times the "bank" channel.
    float edgeNoise = 1.5f;      ///< How far the shoreline wanders in and out (m), times the "noise" channel.
    float edgeNoiseScale = 18.0f; ///< Metres of shore per wiggle.
    int edgeSeed = 9;            ///< Which wiggles.
    float freeboard = 0.3f;      ///< Banks at least this far above the water within the falloff (m).
};

/// The water at a point (TerrainData::water, Terrain::water): rivers, lakes
/// and the terrain's waterLevel (the sea). Thread-safe to query.
struct WaterSample {
    bool wet = false;        ///< There is water above the ground here.
    float surface = 0.0f;    ///< Water surface height (m, world); meaningful when wet or near the shore (shore > -bankFalloff).
    float depth = 0.0f;      ///< Surface minus ground (m; 0 when dry).
    glm::vec2 flow{0.0f};    ///< Surface velocity (m/s, world x, z); 0 for lakes and the sea.
    /// Distance to the shoreline (m): > 0 in the water, < 0 on land (only
    /// known out to the body's bank falloff; -1e30 when no body is near).
    float shore = -1e30f;
    uint64_t body = 0;       ///< The River / Lake object's id; 0 = the sea (waterLevel) or none.
};

/// Everything laid over the generated terrain, in a TerrainData snapshot:
/// road splines (applied in order) and sub-biome masks.
struct TerrainOverlays {
    /// Road / path splines: world-space path and shape.
    std::vector<std::pair<std::shared_ptr<const SplinePath>, TerrainSplineShape>> roads;
    std::vector<TerrainSubBiome> subBiomes; ///< The terrain's sub-biome definitions.
    /// One area of a biome or sub-biome.
    struct Mask {
        std::shared_ptr<const SplinePath> path; ///< corridor along it (null: a circle at `centre`)
        glm::vec2 centre{0.0f};                 ///< circle centre (world x, z)
        TerrainMaskShape shape;                 ///< What is laid, how wide, how strong.
    };
    std::vector<Mask> masks; ///< Areas of biomes and sub-biomes, later ones over earlier ones.
    /// A river: world-space path (source to mouth) and shape.
    struct River {
        std::shared_ptr<const SplinePath> path; ///< Its spline, with the per-point channels.
        TerrainRiverShape shape;                ///< Width, depth, banks...
        uint64_t id = 0;                        ///< Its object's id (WaterSample::body).
        /// The River or Lake its mouth flows into (River::joinsInto's id; 0 =
        /// found by position: the water its last point is in).
        uint64_t joinsInto = 0;
        /// The River or Lake its source leaves (River::branchesFrom's id; 0 =
        /// found by position: the water its first point is in).
        uint64_t branchesFrom = 0;
    };
    std::vector<River> rivers; ///< Rivers (carved after brush edits, before roads).
    /// A lake: closed shoreline path and shape, water at `level`.
    struct Lake {
        std::shared_ptr<const SplinePath> path; ///< The shoreline (closed).
        TerrainLakeShape shape;                 ///< Depth, shelf, banks...
        float level = 0.0f;                     ///< Water surface height (m, world).
        uint64_t id = 0;                        ///< Its object's id (WaterSample::body).
    };
    std::vector<Lake> lakes; ///< Lakes, ponds and swamps.
    /// The sea (Terrain::waterLevel): ground below it counts as wet in
    /// water(); -1e30 = none.
    float seaLevel = -1e30f;
};

/// An imported heightmap: a grid of 16-bit heights (0 = the bottom of the
/// terrain's heightRange, 65535 = the top) laid over the terrain's square
/// extent, first row at the lowest z. Loaded from a 16-bit grayscale PNG (an
/// 8-bit one works, coarser) or a raw little-endian `.r16` (square).
struct TerrainHeightmap {
    int width = 0;  ///< Samples across (x).
    int height = 0; ///< Samples down (z).
    std::vector<uint16_t> samples; ///< Row-major, width x height.
    uint64_t hash = 0; ///< Hash of the size and samples (a stamp's image: cooked sector stamps notice a re-export).
    /// The value (0..1) at (u, v) in 0..1 across the image, interpolated.
    float sample(float u, float v) const;
    /// Hash of the image's size and its samples in columns lo.x..hi.x and rows lo.y..hi.y (both included, clamped
    /// to the image): what a cooked sector's stamp counts of the image. Kept once worked out; thread-safe.
    uint64_t areaHash(glm::ivec2 lo, glm::ivec2 hi) const;
    /// Continues hash `h` with the samples that sample(u, v) reads.
    uint64_t sampleHash(float u, float v, uint64_t h) const;
    /// Loads a heightmap (an asset path); throws with a message if it can't.
    static std::shared_ptr<const TerrainHeightmap> load(const std::string& path);

private:
    mutable std::mutex m_mutex;
    mutable std::map<std::array<int, 4>, uint64_t> m_areaHashes; ///< areaHash() memo (under m_mutex)
};

/// The terrain's shape parameters (plain data, copied into every TerrainData).
struct TerrainShape {
    int seed = 1;               ///< Seed of every noise (another seed = another landscape).
    float size = 640.0f;        ///< world extent (centred on the object), m
    float cellSize = 2.0f;      ///< m between height samples
    float baseHeight = 2.5f;    ///< Average ground height (m).
    float noiseFrequency = 0.0035f; ///< Hills: base frequency (1/m) of the fractal noise.
    float noiseAmplitude = 16.0f;   ///< Hills: height range (m).
    int noiseOctaves = 5;           ///< Hills: noise octaves (more = finer detail).
    glm::vec3 waves{1.5f, 0.011f, 0.013f}; ///< amplitude, x / z frequency
    float borderStart = 200.0f; ///< mountains rise from this distance from the centre...
    float borderEnd = 315.0f;   ///< ...to full height here
    float borderHeight = 55.0f;     ///< Height of the border mountains (m).
    float borderNoise = 60.0f;      ///< Distance (m) the border's start wanders by noise.
    float borderNoiseFrequency = 0.009f; ///< Frequency (1/m) of that wandering.
    /// Imported heights (an asset path: a 16-bit grayscale PNG or a raw .r16)
    /// covering the terrain's whole extent; "" = fully procedural. With one,
    /// it replaces baseHeight and the hills, and everything else (stamps,
    /// roads, border mountains, brush edits) is laid over it.
    std::string heightmap;
    glm::vec2 heightRange{0.0f, 1000.0f}; ///< Heights (m, relative to the terrain) of a heightmap's black and white.
    /// With a heightmap: how much of the procedural hills and waves to add on
    /// top (0 = none, 1 = all of noiseAmplitude / waves), e.g. small detail.
    float proceduralOnHeightmap = 0.0f;
    std::shared_ptr<const TerrainHeightmap> heightmapData; ///< The loaded heightmap (Terrain fills it in; null = none).
    /// Painted biome regions (an asset path: an 8-bit grayscale PNG, one pixel
    /// value per biome) covering the terrain's whole extent, first row at the
    /// lowest z; "" = none. Where a pixel's value is in `biomeMapNames` it
    /// replaces the biomes' own rules (height, slope, coverage); stamps,
    /// roads, water banks and the paint brush still go over it.
    std::string biomeMap;
    /// Which pixel value of `biomeMap` is which biome: "Desert:1, Savannah:2".
    /// Pixels with a value that isn't listed leave the place to the biomes' rules.
    std::string biomeMapNames;
    float biomeMapBlend = 12.0f; ///< Width (m) over which neighbouring regions of `biomeMap` fade into each other (at least one pixel).
    std::shared_ptr<const TerrainHeightmap> biomeMapData; ///< The loaded biome map (Terrain fills it in; null = none).
};

/// How the ground is coloured (plain data: the mesh builder thread copies it).
struct TerrainLook {
    float waterLevel = 0.0f;                  ///< Height (m) of the water surface: ground below turns to mud.
    glm::vec3 rockColor{0.50f, 0.46f, 0.41f}; ///< Rock on steep slopes (linear RGB).
    glm::vec3 mudColor{0.23f, 0.18f, 0.12f};  ///< Ground under water (linear RGB).
    float steepStart = 0.3f;      ///< Slope (1 - normal.y) where rock starts to take over.
    float steepEnd = 0.5f;        ///< Slope where it's all rock.
    float borderRockStart = 230.0f; ///< Distance from the centre (m) where the border mountains start turning to rock.
    float borderRockEnd = 300.0f;   ///< Distance where that reaches `borderRock`.
    float borderRock = 0.6f;        ///< How much rock covers the border mountains (0..1).
    float brightnessVariation = 0.2f; ///< Random light / dark variation of the ground (0..1).
    /// Optional texture for rock (steep slopes, border mountains), projected
    /// from three sides so cliffs don't stretch it.
    TerrainMaterial rockMaterial;
};

/// Tile coordinates <-> one hash-map key (z in the high 32 bits, x in the low):
/// shared by the edit tiles, the sample cache and the collider tiles.
/// The key of tile (tx, tz).
inline int64_t terrainTileKey(int tx, int tz) { return (int64_t(tz) << 32) | int64_t(uint32_t(tx)); }
/// The tile coordinates of a key.
inline glm::ivec2 terrainTileCoords(int64_t key) { return {int(uint32_t(key)), int(key >> 32)}; }

/// Hand-made changes on top of the generator (the editor's sculpt and paint
/// brushes): a height offset and a painted biome per grid sample, stored
/// sparsely in tiles of 64 cells (only where something was edited). Sample
/// coordinates are relative to the terrain's centre sample, so edits stay put
/// when the terrain is resized or moved. Tiles are shared between snapshots
/// (copy-on-write when brushing).
struct TerrainEdits {
    static constexpr int kTile = 64;         ///< Cells per edit tile side.
    static constexpr int kSide = kTile + 1;  ///< Samples per tile side (neighbouring tiles share their border samples).
    /// One tile's edits (kSide x kSide samples).
    struct Tile {
        std::vector<float> height = std::vector<float>(kSide * kSide, 0.0f);     ///< m
        std::vector<uint8_t> biome = std::vector<uint8_t>(kSide * kSide, 255);   ///< painted biome, 255 = none
        std::vector<uint8_t> paint = std::vector<uint8_t>(kSide * kSide, 0);     ///< paint strength 0..255
    };
    std::unordered_map<int64_t, std::shared_ptr<const Tile>> tiles; ///< Edited tiles by key (terrainTileKey).

    /// Whether nothing was edited.
    bool empty() const { return tiles.empty(); }
    float height(int gi, int gj) const;                         ///< offset at a sample
    void paint(int gi, int gj, int& biome, float& strength) const; ///< biome -1 = none
    static int64_t key(int tx, int tz) { return terrainTileKey(tx, tz); } ///< See terrainTileKey.
};

/// An immutable snapshot of a terrain: its generator inputs plus a cache of
/// sample tiles generated on demand, so worlds of any size cost memory only
/// where something looks (rendering, physics, foliage, grass, audio).
/// All queries are thread-safe; keep the shared_ptr while using it.
///
/// Samples lie on a grid of `res` x `res` points `cellSize` apart from
/// `origin`. Heights between samples follow the render mesh's triangles.
class TerrainData {
public:
    static constexpr int kTileCells = 64; ///< cells per cache tile side (65 x 65 samples)

    /// A snapshot of a terrain centred at `centre` (Terrain::data() makes them).
    /// @param stamps each stamp's position and shape.
    /// @param cacheBytes memory budget of the sample-tile cache.
    /// @param overlays road splines (applied in order over everything else) and sub-biome masks.
    TerrainData(const TerrainShape& shape, glm::vec3 centre, std::vector<TerrainBiome> biomes,
                std::vector<std::pair<glm::vec3, TerrainStampShape>> stamps, size_t cacheBytes, TerrainEdits edits = {},
                TerrainOverlays overlays = {});
    /// After brush edits only: reuse `old`'s cached sample tiles outside the
    /// world-space rectangle `changed` (x0, z0, x1, z1).
    void adoptTiles(const TerrainData& old, glm::vec4 changed);
    TerrainData(const TerrainData&) = delete;
    TerrainData& operator=(const TerrainData&) = delete;

    glm::vec2 origin{0.0f}; ///< world x/z of sample (0, 0)
    float cellSize = 2.0f;  ///< Metres between samples.
    int res = 0;            ///< samples per side
    std::vector<std::string> biomeNames; ///< Biome names, in index order.

    /// Ground height (m) at world x, z (following the render mesh's triangles).
    float height(float x, float z) const;
    /// Ground normal at world x, z.
    glm::vec3 normal(float x, float z) const;
    /// How much of biome `biome` (index) is at x, z (0..1; the weights sum to 1).
    float biomeWeight(int biome, float x, float z) const;
    /// A biome's index by name, or -1.
    int biomeIndex(const std::string& name) const;

    // ---- Sub-biomes (TerrainSubBiome, laid by TerrainMask areas) ----
    /// The sub-biome definitions.
    const std::vector<TerrainSubBiome>& subBiomes() const { return m_subBiomes; }
    /// A sub-biome's index by name, or -1.
    int subBiomeIndex(const std::string& name) const;
    /// How much of sub-biome `index` is at x, z (0..1; 0 when there is no such index).
    float subBiomeWeight(int index, float x, float z) const;
    /// Whether any sub-biome is laid by a TerrainMask anywhere (water bodies and placement rules
    /// lay theirs too: hasVegetationFactors() says whether the two below can change anything).
    bool hasSubBiomeAreas() const { return !m_masks.empty(); }
    /// How dense a foliage layer is at p, with what sub-biomes and water clearing make of it.
    /// @param layer its name (its file's)
    /// @param density what the biomes give it there (0..1)
    float foliageDensity(const std::string& layer, glm::vec2 p, float density) const;
    /// The same for a grass layer: x its density, y how much taller it is (1 = unchanged).
    /// @param inWater a layer that grows in water: water doesn't clear it (waterKeep)
    glm::vec2 grassDensity(const std::string& layer, glm::vec2 p, float density, bool inWater = false) const;
    /// Whether x, z is on the terrain, at least `margin` metres inside its edges.
    bool inBounds(float x, float z, float margin = 0.0f) const;
    /// The far corner (x, z) of the sample grid.
    glm::vec2 boundsMax() const { return origin + glm::vec2(float(res - 1) * cellSize); }

    /// Grid samples (indices clamped to the grid).
    float sampleHeight(int i, int j) const;
    float sampleBiome(int biome, int i, int j) const;  ///< Biome weight at grid sample (i, j).
    /// World x, z of grid sample (i, j).
    glm::vec2 samplePosition(int i, int j) const { return origin + glm::vec2(float(i), float(j)) * cellSize; }

    /// The generator itself: height at any world point (exact at sample points),
    /// and the biome weights for a point of that height and slope (1 - normal.y).
    float generateHeight(glm::vec2 p) const;  ///< including edits and road splines
    float baseHeight(glm::vec2 p) const;      ///< the generator alone (no edits)
    float editHeight(glm::vec2 p) const;      ///< the edits' offset (bilinear between samples)
    const TerrainEdits& edits() const { return m_edits; } ///< The brush edits in this snapshot.
    /// Grid sample (i, j) -> edit coordinates (relative to the centre sample).
    glm::ivec2 editCoord(int i, int j) const { return {i - m_half, j - m_half}; }
    /// @param weights gets biomeNames.size() of them
    /// @param roads   false: as if the roads (TerrainSplineShape::biome) painted nothing
    void generateBiomes(glm::vec2 p, float height, float slope, float* weights, bool roads = true) const;
    // The ground's layers: the biomes, then the sub-biomes that have their own ground.
    /// How many there are (255 at most are drawn with textures).
    size_t groundLayers() const { return biomeNames.size() + m_groundSubBiomes.size(); }
    /// How layer `layer` (0 .. groundLayers() - 1) looks.
    const TerrainGround& ground(size_t layer) const
    {
        if (layer < m_biomes.size()) return m_biomes[layer];
        return m_subBiomes[size_t(m_groundSubBiomes[layer - biomeNames.size()])];
    }
    /// How much of each layer shows at p (they add up to what the biomes do).
    /// @param biomes generateBiomes()'s weights for this height and slope
    /// @param weights gets groundLayers() of them; may be `biomes`
    void groundWeights(glm::vec2 p, float height, float slope, const float* biomes, float* weights) const;
    /// The colour (linear RGB) the land has from far away at p: of its biomes and the
    /// sub-biomes with their own ground, without what roads paint, mud and rock.
    glm::vec3 landColor(glm::vec2 p) const;
    /// Vertex colour of the ground (its layers' colours, mud, rock) for groundWeights()'s weights,
    /// and how much of it is rock and mud.
    glm::vec3 groundColor(const TerrainLook& look, glm::vec2 p, float height, glm::vec3 normal, const float* weights,
                          float* rock = nullptr, float* mud = nullptr) const;
    /// The terrain's centre (its object's position).
    glm::vec3 centre() const { return m_centre; }

    // ---- Water (rivers, lakes, the sea: docs/11-rivers.md) ----
    /// The water at world x, z: surface, depth, flow, distance to the shore.
    WaterSample water(float x, float z) const;
    /// A river's water surface `distance` metres from its source (m, world),
    /// or NaN when `index` is out of range. Rivers are in TerrainOverlays order.
    float riverSurface(size_t index, float distance) const;
    /// The sea level (Terrain::waterLevel when it was made; -1e30 = no sea).
    float seaLevel() const { return m_seaLevel; }
    /// Number of rivers / lakes in this snapshot.
    size_t riverCount() const { return m_rivers.size(); }
    size_t lakeCount() const { return m_lakes.size(); } ///< See riverCount.
    /// A river's solved water surface, one height every riverProfileStep()
    /// metres from the source, the last at its mouth (never rising
    /// downstream); empty when out of range.
    const std::vector<float>& riverProfile(size_t index) const;
    /// Metres between riverProfile() entries (about 2; 0 when out of range).
    float riverProfileStep(size_t index) const { return index < m_rivers.size() ? m_rivers[index].step : 0.0f; }
    /// The River object id of river `index` (0 when out of range).
    uint64_t riverId(size_t index) const { return index < m_rivers.size() ? m_rivers[index].r.id : 0; }
    /// The water at p for a ground height of `ground` (water() with the ground
    /// already known: the maps pass its own heights).
    WaterSample waterAt(glm::vec2 p, float ground) const;
    /// River `index`'s path (null when out of range).
    const SplinePath* riverPath(size_t index) const { return index < m_rivers.size() ? m_rivers[index].r.path.get() : nullptr; }
    /// River `index`'s shape (null when out of range).
    const TerrainRiverShape* riverShape(size_t index) const { return index < m_rivers.size() ? &m_rivers[index].r.shape : nullptr; }
    /// River `index`'s wet half width `distance` metres from its source, on
    /// one side (`side` < 0 left, > 0 right of the direction of flow), edge
    /// noise included (m; 0 when out of range).
    float riverHalfWidth(size_t index, float distance, float side) const;
    /// River `index`'s surface speed on its centre line `distance` metres from
    /// its source (m/s; 0 when out of range). Across the river it falls to 20 %
    /// at the water line: speed * (0.2 + 0.8 * (1 - u^2)), u = 0 centre .. 1 edge.
    float riverSpeed(size_t index, float distance) const;
    /// What a river's ends meet (indices into the rivers / lakes; -1 = nothing).
    struct RiverLinks {
        int mouthRiver = -1;  ///< the river its mouth ends in (a tributary)
        int mouthLake = -1;   ///< the lake its mouth ends in
        int sourceRiver = -1; ///< the river its source leaves (a branch)
        int sourceLake = -1;  ///< the lake its source leaves
    };
    /// River `index`'s links (all -1 when out of range).
    RiverLinks riverLinks(size_t index) const;
    /// Lake `index`'s shoreline, a closed path (null when out of range).
    const SplinePath* lakePath(size_t index) const { return index < m_lakes.size() ? m_lakes[index].l.path.get() : nullptr; }
    /// Lake `index`'s water level (m, world; 0 when out of range).
    float lakeLevel(size_t index) const { return index < m_lakes.size() ? m_lakes[index].l.level : 0.0f; }
    /// The Lake object id of lake `index` (0 when out of range).
    uint64_t lakeId(size_t index) const { return index < m_lakes.size() ? m_lakes[index].l.id : 0; }
    /// Distance from p to lake `index`'s shoreline, edge noise included (m;
    /// > 0 inside, < 0 outside; -1e30 beyond its banks or out of range).
    float lakeShore(size_t index, glm::vec2 p) const;
    /// How much vegetation water leaves at p (0..1, 1 = none cleared): its
    /// bodies' clearFoliage (`grass` false) or clearGrass (`grass` true) out to their shoreMargin.
    float waterKeep(glm::vec2 p, bool grass) const;
    /// Whether anything other than biome rules changes vegetation density:
    /// sub-biomes that lie somewhere, or water bodies that clear vegetation.
    bool hasVegetationFactors() const { return m_waterClears || subBiomesLie(); }
    /// Ground height before roads: the generator, brush edits and water carving (no roads).
    float groundBeforeRoads(glm::vec2 p) const;
    /// Ground height before water and roads: the generator and brush edits
    /// only (what a river's profile is solved from; the editor's profile window).
    float groundBeforeWater(glm::vec2 p) const { return baseHeight(p) + editHeight(p); }
    /// The index of the river whose object id is `id` (-1 if none).
    int riverIndex(uint64_t id) const;
    /// Milliseconds the rivers' and lakes' set-up and profile solve took in this snapshot (F1 > Water).
    float waterSolveMs() const { return m_waterMs; }

    /// Sample tiles currently cached (memory use, stats).
    size_t cachedTiles() const;
    /// Where brush edits in `area` (x0, z0, x1, z1) change the ground: the area
    /// itself plus every road that follows the ground through it (its height
    /// profile is smoothed along its whole length).
    glm::vec4 editReach(glm::vec4 area) const;

    // ---- Cooked sectors (TerrainCook.hpp; docs/08-world-streaming.md) ----
    /// What sector stamps are made of; Terrain sets it right after making the snapshot.
    struct Cooking {
        std::shared_ptr<TerrainSectorCache> cache; ///< Where sector files are read / written (null = no cooking).
        /// The terrain's own inputs (fields, biome rules, centre). Not what is in its heightmap and biome map:
        /// a sector's stamp counts the part of them it reads.
        uint64_t shapeHash = 0;
        std::vector<TerrainSource> sources;        ///< Stamps, roads, rivers and lakes, with where they reach.
        bool read = true;                          ///< Read current sectors instead of generating their tiles.
        bool write = true;                         ///< Cooking may write files (development; false in a packaged game).
        /// Sub-biome masks (vegetation only: not in sector stamps, in areaStamp).
        std::vector<TerrainSource> maskSources;
        uint64_t subBiomeHash = 0; ///< The sub-biome definitions (vegetation only).
    };
    /// Sets the cooking inputs (before any query; the snapshot isn't shared yet).
    void setCooking(Cooking cooking);
    /// Whether this snapshot can be cooked (a cache is set and 256 m is a whole number of tiles).
    bool cookable() const;
    /// Sectors per side (x, z) covering the terrain; (0, 0) when not cookable.
    glm::ivec2 sectorCount() const;
    /// World-space rectangle (x0, z0, x1, z1) of sector (sx, sz).
    glm::vec4 sectorBounds(int sx, int sz) const;
    /// Hash of everything sector (sx, sz)'s samples depend on: the terrain's
    /// inputs, the heightmap and biome map under it, the sources reaching it
    /// (and the heightmap and brush edits along rivers and roads that follow
    /// the ground, and along the rivers those meet) and the brush edits near it.
    /// The same in every snapshot of the same scene.
    uint64_t sectorStamp(int sx, int sz) const;
    /// Whether sector (sx, sz) has a file with the current stamp.
    bool sectorCurrent(int sx, int sz) const;
    /// Hash of everything heights, biome weights and sub-biome factors in the
    /// world rectangle `area` (x0, z0, x1, z1) depend on, including whether
    /// this snapshot reads them cooked or generates them (vegetation cooking
    /// stamps its cells with it). 0 when the terrain isn't cookable.
    uint64_t areaStamp(glm::vec4 area) const;
    /// The folder this terrain's cooked files are in (empty when not cookable).
    std::filesystem::path cookFolder() const;
    /// Whether cooked files are read / may be written (the engine's cooking options).
    bool cookReads() const { return m_cooking.read; }
    bool cookWrites() const { return m_cooking.write; } ///< See cookReads.
    /// Generates sector (sx, sz)'s tiles and writes its file. False (and `error`) on failure.
    bool cookSector(int sx, int sz, std::string* error = nullptr) const;
    /// Sample tiles this snapshot read from cooked sectors / generated (stats, tests).
    uint32_t tilesFromCooked() const { return m_tilesCooked.load(); }
    uint32_t tilesGenerated() const { return m_tilesGenerated.load(); } ///< See tilesFromCooked.

private:
    struct Tile {
        std::vector<float> heights;              ///< 65 x 65
        std::vector<std::vector<float>> biomes;  ///< [biome][65 x 65]
    };
    struct Stamp {
        glm::vec3 pos;
        TerrainStampShape s;
        int biome; ///< -1 = none
    };
    struct RoadSpline {
        std::shared_ptr<const SplinePath> path;
        TerrainSplineShape s;
        int biome;                  ///< -1 = none
        std::vector<float> profile; ///< followGround: smoothed ground height every kProfileStep m along the path
        float reach = 0.0f;         ///< widest influence from the path (m)
        uint64_t groundHash = 0;    ///< followGround: the heightmap samples and edits `profile` comes from (0 = none)
    };
    static constexpr float kProfileStep = 2.0f;
    float roadHeight(const RoadSpline& r, const SplinePath::Closest& c) const;
    static glm::vec3 layerColor(const TerrainGround& ground, glm::vec2 p); ///< a layer's own colours at p, with their noise and patches
    /// What a road of height `road` at p comes to where it meets a river or lake: in the water its bed (`ground`:
    /// a road can't dam it, so it is a ford; a bridge is placed over the channel), and over the width of the bank
    /// from there back to its own height, never so low that the water could leave.
    float fordHeight(glm::vec2 p, float ground, float road) const;
    /// A river ready to carve and query (TerrainWater.cpp).
    struct RiverData {
        TerrainOverlays::River r;
        int depthCh = -1, bankCh = -1, noiseCh = -1, speedCh = -1, lockCh = -1; ///< path channel indices
        float step = kProfileStep;  ///< m between profile entries (the last is at the mouth)
        std::vector<float> surface; ///< water height every `step` m (never rising downstream)
        std::vector<float> speed;   ///< centre-line surface speed (m/s) at the same steps
        float reach = 0.0f;         ///< widest influence from the path (m)
        float maxHalf = 0.0f;       ///< widest wet half width incl. noise (m)
        glm::vec4 box{0.0f};        ///< x0, z0, x1, z1 of everything it touches
        uint64_t groundHash = 0;    ///< the heightmap samples and edits `surface` comes from, the rivers it meets included (0 = none)
        int joinsLake = -1, joinsRiver = -1, leavesLake = -1, leavesRiver = -1; ///< what its mouth / source meets
        int biome = -1, bedBiome = -1, subBiome = -1; ///< painted biome / bed biome / bank sub-biome indices (-1 none)
    };
    /// A lake ready to carve and query.
    struct LakeData {
        TerrainOverlays::Lake l;
        int bankCh = -1, noiseCh = -1;
        int biome = -1, bedBiome = -1, subBiome = -1; ///< painted biome / bed biome / bank sub-biome indices (-1 none)
        float reach = 0.0f;      ///< widest influence outside the shore (m)
        float inner = 0.0f;      ///< how far inside the shore the shelf / noise are looked for (m)
        float winding = 1.0f;    ///< +1: the inside is to the right of the path's direction, -1: to the left
        glm::vec4 box{0.0f};     ///< bounds incl. reach
        /// Inside / outside the shoreline on a coarse grid (for points far from the shore).
        std::vector<uint8_t> inside;
        glm::vec2 gridOrigin{0.0f};
        float gridCell = 4.0f;
        int gridW = 0, gridH = 0;
    };
    /// What one water body does at a point (internal to carving / water()).
    struct WaterHit {
        float shore = -1e30f;    ///< distance to the shoreline (m; > 0 in the water)
        float surface = 0.0f;    ///< water height
        float bed = 0.0f;        ///< the channel's bed height (where shore > 0)
        float bankWeight = 0.0f; ///< 0..1: how much the bank shape replaces the land (where shore <= 0)
        float bankFalloff = 0.0f;///< m
        float freeboard = 0.0f;  ///< m
        glm::vec2 flow{0.0f};    ///< m/s
        bool carves = true;      ///< false: a lake that only fills
    };
    void buildWater(TerrainOverlays& overlays);
    void solveRiver(RiverData& r);
    bool riverHit(const RiverData& r, glm::vec2 p, WaterHit& hit) const;
    bool lakeHit(const LakeData& l, glm::vec2 p, WaterHit& hit) const;
    bool lakeInside(const LakeData& l, glm::vec2 p) const;
    float profileAt(const std::vector<float>& v, float step, float distance) const;
    /// Carves rivers and lakes into ground height `h` at p.
    float carveWater(glm::vec2 p, float h) const;
    /// The highest water surface of the bodies whose banks reach p (or the sea level; -1e30 = none).
    float waterSurfaceNear(glm::vec2 p) const;
    /// Paints the water bodies' bank and bed biomes into biome weights `w` at
    /// p, times `scale` (1 - the road paint there: roads paint over water).
    void paintWaterBiomes(glm::vec2 p, float* w, float scale) const;
    /// How much of sub-biome `index` the water bodies' banks lay at p (0..1).
    float waterSubBiomeWeight(int index, glm::vec2 p) const;
    /// Resolves the water bodies' biome / sub-biome names (after m_subBiomes is set).
    void resolveWaterPaint();
    bool m_waterClears = false;     ///< some water body clears foliage or grass
    bool m_waterSubBiomes = false;  ///< some water body lays a bank sub-biome
    std::vector<RiverData> m_rivers;
    std::vector<LakeData> m_lakes;
    float m_seaLevel = -1e30f;
    float m_waterMs = 0.0f; ///< buildWater's time (waterSolveMs)
    std::shared_ptr<const Tile> tile(int tx, int tz) const;
    std::shared_ptr<const Tile> generateTile(int tx, int tz) const;
    /// Tile and local sample index holding grid sample (i, j) (clamped).
    std::shared_ptr<const Tile> tileFor(int& i, int& j) const;

    TerrainShape m_shape;
    glm::vec3 m_centre;
    std::vector<TerrainBiome> m_biomes;
    std::vector<int> m_biomeMapIndex; ///< biome map: pixel value (0..255) -> biome index, -1 = the biomes' rules; empty = no map
    /// Where the heightmap is read for the ground at p: 0..1 across the image inside the terrain.
    glm::vec2 heightmapUv(glm::vec2 p) const;
    /// Continues hash `h` with the heightmap samples and brush edits the ground at p reads (`h` itself when there are none).
    uint64_t groundHash(glm::vec2 p, uint64_t h) const;
    /// Hash of the heightmap and biome map samples that sector samples inside `area` depend on, continuing `h`.
    uint64_t imagesHash(glm::vec4 area, uint64_t h) const;
    /// How far from its place on the biome map (pixels) a point reads it.
    glm::vec2 biomeMapReach() const;
    /// Blends the biome map's regions at p over the weights `w` (which sum to 1).
    void mapBiomes(glm::vec2 p, float* w) const;
    std::vector<Stamp> m_stamps;
    std::vector<RoadSpline> m_roads;
    std::vector<TerrainSubBiome> m_subBiomes;
    /// A SubBiomePlant as the layers are asked for: by name ("*" = the others).
    struct PlantRule {
        std::string layer;
        bool times;
        float density, height;
    };
    /// What a sub-biome does to plants, for quick lookups.
    struct SubBiomeRules {
        int parent = -1; ///< biome index, -1 = any, -2 = one the terrain doesn't have
        std::vector<PlantRule> foliage, grass;
    };
    std::vector<SubBiomeRules> m_subBiomeRules; ///< one per sub-biome
    std::vector<int> m_groundSubBiomes;         ///< those with ownGround (indices)
    bool m_subBiomesPlaced = false;             ///< some sub-biome has placement rules
    bool subBiomesLie() const { return !m_masks.empty() || m_waterSubBiomes || m_subBiomesPlaced; }
    /// Sub-biome `index` at p where the biomes' weights, the height and the slope are known already.
    float subBiomeWeight(int index, glm::vec2 p, float height, float slope, const float* biomes) const;
    /// The most a TerrainMask or the water lays of it at p (0..1).
    float laidWeight(int index, glm::vec2 p) const;
    /// The rule for a layer: its own, else "*"'s, else null.
    static const PlantRule* ruleFor(const std::vector<PlantRule>& rules, const std::string& layer);
    struct MaskArea {
        TerrainOverlays::Mask m;
        int index;    ///< the sub-biome's (m_masks) or the biome's (m_biomeMasks)
        float reach;  ///< widest influence from the path / centre (m)
    };
    std::vector<MaskArea> m_masks;      ///< those that lay a sub-biome
    std::vector<MaskArea> m_biomeMasks; ///< those that lay a biome
    float maskWeight(const MaskArea& a, glm::vec2 p) const;
    TerrainEdits m_edits;
    int m_half = 0; ///< centre sample index (edit coordinates)
    uint64_t m_uid; ///< tells thread-local lookup caches apart

    mutable std::mutex m_mutex;
    struct Cached {
        std::shared_ptr<const Tile> tile;
        uint64_t lastUse;
    };
    mutable std::unordered_map<int64_t, Cached> m_tiles;
    mutable uint64_t m_clock = 0;
    size_t m_maxTiles;

    Cooking m_cooking;
    int m_tilesPerSector = 0;                                 ///< 0 = not cookable
    mutable std::unordered_map<int64_t, uint64_t> m_sectorStamps; ///< sectorStamp memo (under m_mutex)
    /// Per sector, decided on first use and kept for the snapshot's life: read
    /// from its file (true) or generated. (A sector cooked meanwhile doesn't
    /// switch mid-snapshot: everything sampled from one snapshot stays consistent.)
    mutable std::unordered_map<int64_t, bool> m_sectorReads;
    bool sectorReads(int sx, int sz) const;
    mutable std::atomic<uint32_t> m_tilesCooked{0}, m_tilesGenerated{0};
    /// The cooked copy of tile (tx, tz) if its sector is current, else null.
    std::shared_ptr<const Tile> cookedTile(int tx, int tz) const;
};

/// Shape fields (seed, size, cellSize, noise, border...) come from TerrainShape,
/// colours (rock, mud, waterLevel...) from TerrainLook.
/// A procedural landscape: generated heights (TerrainShape, stamps, brush
/// edits), biomes, streamed LOD meshes and physics tiles around the camera.
class Terrain : public GameObject, public TerrainShape, public TerrainLook, public Saveable {
public:
    /// Save games: runtime edits (brushes applied by the game).
    void saveState(Json& out) const override { out["edits"] = editsJson(); }
    /// Changes with every rebuild (brush edits included): see Saveable::saveRevision.
    uint64_t saveRevision() const override { return m_version + 1; }
    void loadState(const Json& in) override
    {
        if (in.contains("edits")) setEditsJson(in["edits"]);
    }
    Terrain();
    ~Terrain() override;
    void start() override;
    void update(float dt) override;
    /// F1 overlay: the World maps window (TerrainMaps, as pictures).
    void onGui() override;
    void onDestroy() override;

    // ---- Streaming / LOD ----
    int chunkCells = 32;        ///< cells per LOD node side (finest level)
    float lodFactor = 2.5f;     ///< a node splits within lodFactor x its size of the camera (higher = more detail)
    float colliderDistance = 256.0f; ///< physics tiles around the camera, characters and dynamic bodies
    float tileCacheMB = 96.0f;  ///< sample tiles kept in memory (regenerated on demand beyond that)

    // ---- Look (see TerrainLook for the colours) ----
    /// Greyscale noise that breaks up the ground colours (two scales below).
    /// Empty = none (a flat mid-grey stands in, leaving the colours as they are).
    std::string detailTexture;
    glm::vec2 detailScales{0.31f, 0.043f}; ///< Repeats per metre of the detail texture, at two scales.
    int wetnessSlot = 1; ///< frame.globalParams slot whose .x is wetness (effects' weather); -1 none

    /// Biome 0 covers whatever no other claims. A scene lists .biome files;
    /// without any there is one plain grey biome.
    std::vector<TerrainBiome> biomes{TerrainBiome{}};
    /// Variations laid over the biomes by TerrainMask areas (powerline
    /// corridors, clearings): see TerrainSubBiome. A scene lists .subbiome files.
    std::vector<TerrainSubBiome> subBiomes;

    // ---- What grows (TerrainPlants grows what the biomes list) ----
    float foliageMargin = 45.0f;        ///< Foliage keeps this far inside the terrain's edges (m).
    float foliageCellSize = 64.0f;      ///< Foliage streaming cell size (m); see Foliage::cellSize.
    /// Foliage colliders stream around the object with this name (empty: the camera). See Foliage::colliderFocus.
    std::string foliageFocus = "Player";
    bool foliagePreload = true;         ///< Places what's in view before the first picture.
    /// The foliage the terrain grows (states, queries), null when its biomes list none.
    Foliage* foliage() const;

    // ---- Queries (thread-safe) ----
    std::shared_ptr<const TerrainData> data() const; ///< builds on first use
    /// Ground height (m) at world x, z.
    float height(float x, float z) const { return data()->height(x, z); }
    /// Ground normal at world x, z.
    glm::vec3 normal(float x, float z) const { return data()->normal(x, z); }
    /// Slope at x, z: 1 - normal.y (0 = flat, 1 = vertical).
    float slope(float x, float z) const { return 1.0f - normal(x, z).y; }
    /// How much of the named biome is at x, z (0..1; 0 for an unknown name).
    float biomeWeight(const std::string& biome, float x, float z) const;
    /// The water at x, z: rivers, lakes (WaterBody.hpp) and the sea
    /// (waterLevel): depth, surface height, flow (docs/11-rivers.md).
    WaterSample water(float x, float z) const { return data()->water(x, z); }
    /// Whether x, z is on the terrain, at least `margin` metres inside its edges.
    bool inBounds(float x, float z, float margin = 0.0f) const { return data()->inBounds(x, z, margin); }
    /// The terrain's minimum world x, z.
    glm::vec2 boundsMin() const;
    /// The terrain's maximum world x, z.
    glm::vec2 boundsMax() const;
    uint64_t version() const { return m_version; } ///< bumps on every rebuild

    /// Rebuilds next frame (after changing fields from code).
    void markDirty() { m_dirty = true; }
    /// Makes the ground show its layers' settings as they are now (every
    /// TerrainMaterial field of the biomes and the rock, rockColor, the detail
    /// texture), at once and without rebuilding the ground. A changed field
    /// is otherwise picked up by update() within a quarter second, with a
    /// full rebuild; that rebuild still follows unless the field is back at
    /// its old value by then. Does nothing before the terrain has started.
    void refreshMaterials();

    // ---- Showing where things are (the editor's tools) ----
    /// What spread() tells the place of.
    enum class Spread { Biome, SubBiome, Foliage, Grass };
    /// How much of something is at a world x, z: a biome's or sub-biome's weight, how dense a plant is
    /// expected to grow by all its rules (0..1). The function keeps what it needs and may be called on
    /// any thread. Empty if there is none of that name.
    /// @param name the biome's, or the plant's (its file's)
    std::function<float(glm::vec2)> spread(Spread what, const std::string& name) const;
    /// Draws a picture over the ground's colour, by its alpha; null = none. Not saved.
    /// @param area the world rectangle it covers (x0, z0, x1, z1): its first row at z0
    void setOverlay(std::shared_ptr<Texture> picture, glm::vec4 area);

    // ---- Sculpting & painting (the editor's terrain tools; saved with the scene) ----
    /// A sculpt / paint brush.
    struct Brush {
        /// Raise / lower the ground, smooth it, flatten it to `height`, or paint `biome`.
        enum class Mode { Raise, Lower, Smooth, Flatten, Paint };
        Mode mode = Mode::Raise; ///< What the brush does.
        float radius = 6.0f;   ///< m (soft edge over the outer half)
        float strength = 0.5f; ///< 0..1
        float height = 0.0f;   ///< Flatten: target height (world)
        int biome = 0;         ///< Paint: biome index
    };
    /// One brush step of `dt` seconds centred on world (x, z). The terrain
    /// rebuilds just that area (throttled), foliage and grass follow.
    void applyBrush(const Brush& brush, glm::vec2 centre, float dt);
    /// Removes every brush edit (back to the generator's shape).
    void clearEdits();
    /// Number of edit tiles holding brush edits.
    size_t editedTiles() const { return m_edits.tiles.size(); }
    /// The brush edits as JSON (scene files, save games).
    Json editsJson() const;
    /// Replaces the brush edits with ones from editsJson().
    void setEditsJson(const Json& j);
    /// True if every rebuild after `version` only changed brush edits; `area`
    /// gets the world rectangle (x0, z0, x1, z1) they touched. Foliage and
    /// grass use it to refresh just that area instead of everything.
    bool changedOnlyIn(uint64_t version, glm::vec4& area) const;
    /// The scene's terrain (the first one), or null.
    static Terrain* find(const Scene& scene);

    /// The biomes' files as scenes store them: [{"asset": "biomes/x.biome"}, ...].
    /// One that is written out in full (scenes from before biomes were files)
    /// is not used, but kept as it is; tools/convert_biomes.py makes files of them.
    Json biomesJson() const;
    void setBiomesJson(const Json& j); ///< Replaces the biomes from biomesJson()'s format.
    Json subBiomesJson() const;        ///< The sub-biomes' files, like biomesJson().
    void setSubBiomesJson(const Json& j); ///< Replaces the sub-biomes from subBiomesJson()'s format.
    /// Re-reads the biomes and sub-biomes that come from files if any data asset changed
    /// (called from update(); the editor calls it after editing a biome file).
    void refreshBiomeAssets();
    static Json materialJson(const TerrainMaterial& m);       ///< A ground material as JSON.
    static TerrainMaterial materialFromJson(const Json& j);   ///< ...and back (missing keys: defaults).

    /// Streaming state (F1 overlay / tests).
    uint32_t drawnNodes() const;
    float loadProgress() const; ///< LOD meshes the view needs that exist (loading screens)
    size_t colliderTiles() const { return m_colliderTiles.size(); } ///< Physics tiles that exist now.

    // ---- Cooked sectors (docs/08-world-streaming.md, phase 1) ----
    /// How far the terrain's cooked sectors are (F1 overlay, editor, tests).
    struct CookStatus {
        int sectors = 0;   ///< Sectors covering the terrain (0 = not cookable: no cook cache, or cellSize doesn't divide 256 m into tiles).
        int current = 0;   ///< ...of which have a current file.
        bool cooking = false; ///< A background cook is running.
        uint32_t tilesFromCooked = 0; ///< Sample tiles the current snapshot read from sector files...
        uint32_t tilesGenerated = 0;  ///< ...and generated.
        std::filesystem::path folder; ///< Where the sector files are.
    };
    /// The cook state of the current snapshot (stamps every sector: not every frame).
    CookStatus cookStatus() const;
    /// Cooks the sectors now, on the calling thread (vecook --world, tests): the
    /// stale ones, or all with `force`. Returns how many were cooked; -1 (and
    /// `error`) if the terrain can't be cooked or a file can't be written.
    int cookSectors(bool force = false, std::string* error = nullptr);
    /// Cook stale sectors in the background while the editor runs (default:
    /// on when the engine cooks assets on demand).
    bool backgroundCook = true;

    // ---- Environmental maps (TerrainMaps.hpp; docs/06-world.md) ----
    /// The folder (under the assets) with the baked maps, what `environment`
    /// rules of plants read: "worlds/basin/baked/maps". Empty = none. The editor
    /// bakes them (World Builder, or Bake maps on the Terrain) and sets it.
    std::string mapsFolder;
    /// The baked maps, read again when they were baked anew; null when there are none.
    std::shared_ptr<const TerrainMaps> maps() const;

private:
    std::pair<std::filesystem::path, uint64_t> mapsIndex() const;
    /// Stamps, roads, water and the terrain's own inputs, hashed for the sector stamps of `snapshot`,
    /// which is made from them (it says which rivers meet).
    TerrainData::Cooking cookingInputs(const TerrainData& snapshot) const;
    void updateCooking(float dt); ///< background cook of stale sectors, nearest the camera first
    std::shared_ptr<TerrainData> generate(bool quiet = false) const;
    /// Compares the scene's stamps, road splines and sub-biome masks with the
    /// last look: true (and the area to update) if any was added, edited, moved
    /// or removed. (Each is local: only that area is rebuilt, like a brush stroke.)
    /// Which roads, masks, stamps and water bodies changed since the last
    /// call: `area` gets the land roads, masks and water re-shape (with their
    /// reach), `ground` the land stamps re-shape (the rebuild grows it by what
    /// follows the ground there). True if anything changed.
    bool roadsChanged(glm::vec4& area, glm::vec4& ground);
    /// Each River's id -> the water bodies (River / Lake ids) its surface
    /// depends on: what its mouth flows into and its source leaves (as
    /// `snapshot` found them, null = none yet, and the ones named in the scene,
    /// which may be newer).
    std::unordered_map<uint64_t, std::vector<uint64_t>> waterParents(const TerrainData* snapshot) const;
    Json editState() const; ///< own fields + position + stamps: rebuild when it changes
    void rebuild();         ///< new data snapshot; meshes and colliders follow
    void updateMaterials(); ///< one material per LOD level (morph range), sharing the look
    void updateNodes(bool preload);
    void updateColliders(bool force, const glm::vec4* area = nullptr);

    mutable std::mutex m_mutex;
    mutable std::shared_ptr<const TerrainData> m_data;
    std::unique_ptr<TerrainLod> m_lod;
    std::shared_ptr<Shader> m_shader;
    std::shared_ptr<Texture> m_flatDetail; ///< 1x1 mid-grey: no detailTexture
    /// Fills in `m.farColor` from its albedo texture (AssetManager::averageColor).
    void fillFarColor(TerrainMaterial& m) const;
    /// The heightmap file, loaded (and reloaded when it changes on disk).
    std::shared_ptr<const TerrainHeightmap> loadedHeightmap() const;
    mutable std::shared_ptr<const TerrainHeightmap> m_heightmap; ///< loadedHeightmap's cache
    mutable std::string m_heightmapKey;                          ///< path + file time it was loaded from
    /// The biome map file, loaded like the heightmap.
    std::shared_ptr<const TerrainHeightmap> loadedBiomeMap() const;
    mutable std::shared_ptr<const TerrainHeightmap> m_biomeMap; ///< loadedBiomeMap's cache
    mutable std::string m_biomeMapKey;                          ///< path + file time it was loaded from
    /// A stamp's shape with its image loaded (kept until the file changes) and its yaw.
    TerrainStampShape stampShape(TerrainStamp& stamp) const;
    /// What a stamp's shape comes from besides its fields: its image's contents and its yaw.
    uint64_t stampInputs(TerrainStamp& stamp) const;
    mutable std::unordered_map<std::string, std::pair<std::string, std::shared_ptr<const TerrainHeightmap>>> m_stampImages; ///< by path: path + file time, image
    std::shared_ptr<Texture> m_overlay;     ///< setOverlay()
    glm::vec4 m_overlayArea{0.0f};
    std::vector<std::shared_ptr<Material>> m_levelMaterials;
    std::shared_ptr<Texture> m_layerTable;                                     ///< splat layer parameters
    std::vector<float> m_layerTableData;
    std::unordered_map<std::string, std::shared_ptr<Texture>> m_layerTextures; ///< albedo / packed normal-roughness-AO
    ObjectRef<> m_nodeObject;                     ///< child holding one MeshRenderer per drawn node
    std::vector<MeshRenderer*> m_nodeRenderers;   ///< its components (valid while the child is: they die together)
    std::unordered_map<int64_t, Component*> m_colliderTiles; ///< tile key -> Rigidbody (heightfield)
    /// Tiles whose heights are being sampled on the job pool (replacing an
    /// edited tile, or one far enough that it can wait): the body is made
    /// when the job is done; an old body for the tile stays until then.
    struct PendingCollider {
        jobs::Handle job;
        std::shared_ptr<std::vector<float>> heights; ///< filled by the job (relative to `centreY`)
        std::shared_ptr<const TerrainData> data;     ///< the snapshot sampled (stale if the terrain changed since)
        float centreY = 0.0f;
    };
    std::unordered_map<int64_t, PendingCollider> m_pendingColliders;
    void requestCollider(int64_t key, const std::shared_ptr<const TerrainData>& d, float centreY);
    void addColliderTile(int64_t key, const TerrainData& d, const std::vector<float>& rel, const glm::vec3& centre);
    float m_sinceColliders = 1e9f;
    std::string m_editState;
    uint64_t m_version = 0;
    TerrainEdits m_edits;
    uint64_t m_editsVersion = 0;
    bool m_editsReplaced = false; ///< loaded / cleared / undone: rebuild everything
    glm::vec4 m_editArea{1e30f, 1e30f, -1e30f, -1e30f}; ///< brushed (or stamps moved) since the last rebuild: grown by editReach
    glm::vec4 m_shapeArea{1e30f, 1e30f, -1e30f, -1e30f}; ///< re-shaped by roads, masks, water since the last rebuild (reach included)
    /// Road splines and masks as last seen: object / component id -> (state, bounds).
    std::unordered_map<uint64_t, std::pair<std::string, glm::vec4>> m_roads;
    struct Change {
        uint64_t version;
        bool editsOnly;
        glm::vec4 area;
    };
    std::vector<Change> m_changes; ///< recent rebuilds (changedOnlyIn)
    bool m_dirty = false;
    bool m_started = false;
    bool m_loadTask = false; ///< registered a loading-screen task (first build)
    float m_sinceRebuild = 0.0f;
    float m_sinceCheck = 0.0f; ///< edit-state checks are throttled (they serialize the fields)
    std::unique_ptr<TerrainPlants> m_plants; ///< grows what the biomes list
    float m_sincePlants = 0.0f;              ///< since the last look at what grows
    Json m_oldBiomes = Json::array();        ///< written out in the scene file: kept, not used
    Json m_oldSubBiomes = Json::array();     ///< the same for sub-biomes
    uint64_t m_biomeAssetsGeneration = 0; ///< DataAssets::generation() the biome files were read at
    std::shared_ptr<TerrainSectorCache> m_sectors; ///< cooked sector files (null: no cook cache)
    jobs::Handle m_cookJob;                        ///< background sector cook
    float m_sinceCookCheck = 0.0f;
    uint64_t m_cookCheckedVersion = ~0ull;         ///< snapshot version the stale list is for
    std::vector<glm::ivec2> m_staleSectors;        ///< of that snapshot, not yet cooked
    std::set<std::pair<int, int>> m_cookDirty;     ///< sectors edits made stale (cooked whatever the cook scope)
    bool m_cookScoped = false;                     ///< the stale list was cut to a WorldCookScope
    mutable std::shared_ptr<const TerrainMaps> m_maps; ///< maps() (null: none)
    mutable std::string m_mapsKey;                     ///< folder + index file time they were read from
    // F1 > World maps
    int m_guiMap = int(TerrainMap::Moisture);
    bool m_guiWhole = false;
    float m_guiAge = 1e9f;
    std::shared_ptr<Texture> m_guiTexture;
    jobs::Handle m_guiJob;                  ///< making the next picture
    std::shared_ptr<ImagePixels> m_guiPixels; ///< its result
};

class TypeRegistry;
/// Reflection (scene files, editor): this file's components. The Engine calls it at startup.
void registerTerrainTypes(TypeRegistry& r);

} // namespace ve
