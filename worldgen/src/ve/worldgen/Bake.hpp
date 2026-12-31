#pragma once

// =============================================================================
// Bake - runs a recipe over its layout and writes what the engine loads
// (docs/28-world-builder.md, sections 5 and 6).
//
//   World world = World::load("sandbox/assets/worlds/erosion_example");
//   BakeResult result = bake(world, {.quality = Quality::Full});
//   writeBake(world, result, world.folder / "baked");   // height.r16, biomes.png, network.prefab, manifest.json
//   savePreview(world, result, "map.png");
//
// Layers up to the last streamPower run on the 8 m grid whatever the quality,
// so the valleys of a preview are the ones of the full bake. The layers after
// it add detail: at 2 m in a full bake, at 8 m in a preview.
// =============================================================================

#include "ve/worldgen/Features.hpp"
#include "ve/worldgen/Layout.hpp"
#include "ve/worldgen/Recipe.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace ve::worldgen {

constexpr float kErosionCell = 8.0f; ///< Sample distance (m) of the landforms and the large erosion.
constexpr float kExportCell = 2.0f;  ///< Sample distance (m) of a full bake's heightmap.
constexpr float kBiomeCell = 4.0f;   ///< Sample distance (m) of the biome map.
constexpr int kToolVersion = 1;      ///< Goes into the manifest; raised when the same recipe gives another result.

/// A world's source files: the recipe and the layout.
struct World {
    std::filesystem::path folder; ///< Where it was loaded from; empty = made in code.
    Recipe recipe;                ///< world.json.
    Layout layout;                ///< The images in layout/.
    FeaturePlan plan;             ///< layout/network.json: drawn rivers, roads and sites; empty without the file, unused unless Recipe::network.

    /// A world made in code, with an empty layout to paint on.
    explicit World(Recipe r) : recipe(std::move(r)), layout(recipe) {}
    /// Loads `folder`/world.json and its layout; throws std::runtime_error saying what is wrong.
    static World load(const std::filesystem::path& folder);
};

/// How finely to bake.
enum class Quality {
    Preview, ///< Everything at 8 m: quick, the same large shapes.
    Full,    ///< Detail at 2 m: what the game loads.
};

/// Options of bake().
struct BakeOptions {
    Quality quality = Quality::Full; ///< How finely.
    Known known;                     ///< The last bake's features (Known::load of its manifest): they keep their ids.
    /// Called when a layer is done, with its id (or a stage's name) and how long it took (s). May be empty.
    std::function<void(const std::string& name, double seconds)> onLayer;
    /// Checked between layers; true makes bake() stop with a std::runtime_error. May be empty.
    std::function<bool()> stop;
};

/// What a bake makes, and what there is to know about it.
struct BakeResult {
    Grid<float> height;      ///< The ground (m), at 2 m (full) or 8 m (preview).
    Grid<uint8_t> biomes;    ///< Each place's biome, a pixel value of Recipe::biomes, at 4 m; empty when the recipe has none.
    Grid<float> area;        ///< Upstream area (km²) of the finished ground, at 8 m.
    Features features;       ///< Rivers, roads and sites.
    size_t clippedLow = 0;   ///< Samples below the recipe's heightRange: flat in the exported file.
    size_t clippedHigh = 0;  ///< Samples above it: flat-topped in the exported file.
    float lowest = 0.0f;     ///< Lowest ground (m).
    float highest = 0.0f;    ///< Highest ground (m).
    double seconds = 0.0;    ///< Time the bake took.
};

/// Runs the recipe. Throws std::runtime_error if a layer can't run (a mask image that is missing...).
BakeResult bake(const World& world, const BakeOptions& options = {});

/// Writes the files a scene uses into `folder` (made if needed): height.r16
/// (Terrain::heightmap; its Terrain::heightRange must be the recipe's; a
/// height one 16-bit step from the one already in the file keeps that one, so
/// ground that only rounds differently doesn't have to be cooked again),
/// biomes.png (Terrain::biomeMap; only when the recipe has biomes),
/// network.prefab (a scene holds one instance of it, at the origin; only when
/// there are features) and manifest.json (bake id, recipe hash, tool version,
/// the features' ids: keep it, the next bake needs it). Each file is replaced
/// only once it is complete. Throws std::runtime_error if it can't.
/// @return the bake id: the same for the same heights, biomes and features
std::string writeBake(const World& world, const BakeResult& result, const std::filesystem::path& folder);

/// The pixels of a shaded map: 3 bytes (RGB, sRGB) each, row by row, the first
/// row the north (lowest z). See savePreview(). `result` needs its height,
/// lowest and highest; biomes, area and features may be empty.
/// @param pixels along each side: a size its heights can be resampled to (2^k + 1)
std::vector<uint8_t> previewPixels(const Recipe& recipe, const BakeResult& result, int pixels, bool biomes);

/// Writes a shaded map as a PNG: height colours, light from the north-west,
/// the sea, rivers, roads and sites; without rivers, streams from 0.5 km² upstream. Throws std::runtime_error if it can't.
/// @param pixels its size (one of the bake's grids, 2^k + 1; 0 = 8 m per pixel)
/// @param biomes colour the land by the baked biome map instead of by height (biomeColour())
void savePreview(const World& world, const BakeResult& result, const std::filesystem::path& file, int pixels = 0, bool biomes = false);

/// The colour (linear 0..1) a preview gives the recipe's `index`th biome, in order of pixel value; repeats after eight.
glm::vec3 biomeColour(int index);

} // namespace ve::worldgen
