#pragma once

// =============================================================================
// Layout - a world's rough heights and biome regions (docs/28-world-builder.md,
// section 5): either described in <world>/layout/land.json (Land.hpp), or
// painted. Small images anyone can paint:
//
//   <world>/layout/elevation.png   grey, black..white = the recipe's heightRange (16-bit is best)
//   <world>/layout/biomes.png      8-bit grey, one value per biome (the recipe's "biomes"); optional
//
// Both cover the whole map, the top row at the lowest z (north), at any size;
// 513 x 513 is 16 m per pixel on an 8 km world.
// =============================================================================

#include "ve/worldgen/Land.hpp"
#include "ve/worldgen/Recipe.hpp"

#include <filesystem>
#include <map>
#include <string>

namespace ve::worldgen {

/// The painted images or the described land, ready to be sampled anywhere in the world.
class Layout {
public:
    /// A layout without images: ground at the bottom of the height range and no biomes.
    explicit Layout(const Recipe& recipe);
    /// Loads layout/land.json of the world in `folder`, or its images; throws
    /// std::runtime_error for a missing or unusable one, for both at once, or a
    /// biome value the recipe doesn't name.
    static Layout load(const std::filesystem::path& folder, const Recipe& recipe);

    /// The layout of a world whose land isn't (only) in its file.
    /// @param folder the world's folder, for mask images
    static Layout described(const std::filesystem::path& folder, const Land& land, const Recipe& recipe);

    /// Takes over a described land: heights, biomes and the places of its features.
    void setLand(const Land& land, const Recipe& recipe);
    /// Sets the painted heights (m).
    void setElevation(Grid<float> metres) { m_elevation = std::move(metres); }
    /// Sets the painted regions: a pixel value of Recipe::biomes for each sample.
    void setBiomes(const Grid<float>& values);

    /// The painted height (m) at a world position, smoothed over the painting's
    /// pixels and bent by the layout layer's warp.
    /// @param cell sample distance of the grid being made (m)
    float elevation(glm::vec2 p, float cell) const;
    /// How much of a biome is at each sample of a grid (0..1), its borders
    /// bent like the elevation and faded over `blend` metres.
    Grid<float> biome(const std::string& name, float blend, int side) const;
    /// How much of a terrain feature is at each sample of a grid, like biome(); throws if the land has none of that name.
    Grid<float> feature(const std::string& name, float blend, int side) const;
    /// A painted mask image of the world, 0..1 at each sample of a grid; throws if it can't be read.
    Grid<float> image(const std::string& path, int side) const;

private:
    glm::vec2 bent(glm::vec2 p, float cell) const;
    Grid<float> faded(const Grid<float>& region, float blend, int side) const;

    std::filesystem::path m_folder;
    float m_size = 0.0f;
    std::map<int, std::string> m_names;
    Grid<float> m_elevation;
    std::map<std::string, Grid<float>> m_regions; // 1 in the biome, 0 outside
    std::map<std::string, Grid<float>> m_areas;   // the same for terrain features
    float m_warp = 0.0f, m_warpScale = 1.0f;
    uint32_t m_warpSeed = 0;
};

} // namespace ve::worldgen
