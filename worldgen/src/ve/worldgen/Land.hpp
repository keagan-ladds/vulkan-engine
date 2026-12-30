#pragma once

// =============================================================================
// Land - a world's terrain features and biome regions, described in
// <world>/layout/land.json (docs/28-world-builder.md, section 5) instead of
// painted. Rough shapes with names; erosion and noise make them natural.
//
//   {"version": 1,
//    "ground":  {"height": 12, "biome": "Savannah"},
//    "regions": [{"biome": "Jungle", "outline": [[-600, -900], [400, -1000], [300, 200]]}],
//    "features": [
//      {"name": "Heron valley", "type": "valley", "line": [[2900, -1330, 30], [560, -430, 8]], "width": 150},
//      {"name": "Table hill", "type": "plateau", "at": [300, 900], "radius": [450, 300], "height": 60},
//      {"name": "Rim", "type": "mountains", "border": [0, 1000], "height": 235, "peaks": 250, "biome": "Mountains"},
//      {"name": "Lagoon", "type": "lake", "at": [1450, 2200], "radius": 300, "depth": 5}]}
//
// Places are metres from the middle of the map: x to the east, z to the south.
// The order in the file doesn't matter: valleys give the ground its height,
// then come plains, hills and plateaus (the highest wins), mountains, lakes.
// =============================================================================

#include "ve/worldgen/Grid.hpp"
#include "ve/worldgen/Recipe.hpp"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace ve::worldgen {

/// Where something is. Exactly one kind of shape is given.
struct LandShape {
    /// How the shape is given.
    enum class Kind {
        Outline, ///< "outline": the corners of an area.
        Line,    ///< "line" (or "along", another feature's line) with "width".
        Round,   ///< "at" with "radius": a circle, or an ellipse.
        Border,  ///< "border": a band along the map's edge, with round corners.
    };
    Kind kind = Kind::Round;       ///< Which of the members below count.
    std::vector<glm::vec2> points; ///< Outline: its corners; Line: its course; Round: the middle (m).
    std::string along;             ///< Line: the feature whose line it follows (Land::follow); empty = its own line.
    float width = 100.0f;          ///< Line: how wide (m).
    glm::vec2 radius{0.0f};        ///< Round: half its size to the east and to the south (m).
    glm::vec2 border{0.0f};        ///< Border: from this far to this far from the map's edge (m).

    /// Distance (m) from p to the shape's border: negative inside.
    /// @param size length of the map's sides (m)
    float distance(glm::vec2 p, float size) const;
    /// Every member the same.
    bool operator==(const LandShape&) const = default;
};

/// Something the terrain has: a valley, a hill, a lake...
struct LandFeature {
    /// What it is, in the order they are applied.
    enum class Type {
        Valley,    ///< Its floor has the heights given with its line; the ground around rises from there.
        Plain,     ///< Level ground at `height`.
        Hill,      ///< Rises `height` above the ground around, round on top.
        Plateau,   ///< Rises `height` above the ground around, flat on top.
        Mountains, ///< Rise `height` above the ground around, with peaks and foothills.
        Lake,      ///< Ground `depth` below the sea level.
        Area,      ///< Nothing: a place with a name, for layers' masks and for its biome.
    };
    std::string name;             ///< Unique; masks use it, and its random pattern comes from it.
    Type type = Type::Hill;       ///< What it is.
    LandShape shape;              ///< Where.
    std::vector<float> floor;     ///< Valley: its height at each point of the line (m).
    float height = 40.0f;         ///< See Type (m).
    float depth = 5.0f;           ///< Lake: how deep (m).
    float edge = 90.0f;           ///< Width of its slope, half of it outside the shape (m): less = steeper.
    float ragged = 50.0f;         ///< How far its border strays from the shape (m).
    float uneven = 0.2f;          ///< How much its height differs from place to place, as a share of it (0..1).
    float peaks = 0.0f;           ///< Mountains: how much higher the peaks are (m).
    float foothills = 0.0f;       ///< Mountains: height of the hills at their foot (m).
    std::string biome;            ///< The biome it brings; empty = leaves the regions' biome.
    float biomeReach = 0.0f;      ///< That biome reaches this far beyond its shape (m).
    std::string comment;          ///< A note; does nothing.
    /// Every member the same.
    bool operator==(const LandFeature&) const = default;
};

/// A part of the map with a biome of its own.
struct LandRegion {
    std::string biome;     ///< Its biome.
    LandShape shape;       ///< Where.
    float ragged = 60.0f;  ///< How far its border strays from the shape (m).
    std::string comment;   ///< A note; does nothing.
    /// Every member the same.
    bool operator==(const LandRegion&) const = default;
};

/// land.json: the whole map's land.
struct Land {
    float height = 10.0f;              ///< The ground's height where no valley gives it (m).
    float rise = 12.0f;                ///< The ground rises this much from a valley's floor (m)...
    float reach = 1500.0f;             ///< ...over this distance (m).
    std::string biome;                 ///< The biome where nothing else says one; empty = the recipe's first.
    std::vector<LandRegion> regions;   ///< Biomes; later ones over earlier ones, features' own biomes over all of them.
    std::vector<LandFeature> features; ///< Terrain features.
    std::string comment;               ///< A note; does nothing.

    /// Reads a land; throws std::runtime_error saying what is wrong and in which feature.
    static Land parse(const nlohmann::json& json, const Recipe& recipe);
    /// Reads land.json; throws like parse().
    static Land load(const std::filesystem::path& file, const Recipe& recipe);
    /// The text of its land.json: a line for each feature and region, only the
    /// settings that aren't the usual ones, lengths to the centimetre.
    std::string text() const;
    /// Writes land.json, replacing the file once it is complete; throws std::runtime_error if it can't.
    void save(const std::filesystem::path& file) const;
    /// Gives the shapes that follow another feature's line (LandShape::along) that line as it is now.
    void follow();
    /// Every member the same.
    bool operator==(const Land&) const = default;
};

/// A type as land.json calls it ("valley").
const char* landTypeName(LandFeature::Type type);

/// A land drawn on grids, as someone would have painted it.
struct DrawnLand {
    Grid<float> elevation;                    ///< Rough heights (m).
    Grid<float> biomes;                       ///< Pixel values of Recipe::biomes; empty when the recipe has none.
    std::map<std::string, Grid<float>> areas; ///< Every feature's own place by name: 1 inside, 0 outside.
};

/// Draws the land.
/// @param side samples along each side of the grids
DrawnLand drawLand(const Land& land, const Recipe& recipe, int side);

} // namespace ve::worldgen
