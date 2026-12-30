#pragma once

// =============================================================================
// Features - rivers, roads and sites (docs/28-world-builder.md, sections 8, 9).
//
// Optional (Recipe::network): rivers and roads are normally drawn in the editor;
// this makes a first draft of them. People sketch them in
// <world>/layout/network.json, in metres from the middle of the map (x to the
// east, z to the south):
//
//   {"version": 1,
//    "rivers": [{"name": "Heron river", "points": [[2850, -1350], [1900, -850], [0, 150]]}],
//    "sites":  [{"name": "Mill", "at": [420, -310], "radius": 35}],
//    "roads":  [{"name": "Mill road", "through": ["Mill", [900, 200], "Quarry"]}]}
//
// makeFeatures() fits them to the finished ground: a drawn river moves onto the
// valley floor, streams nobody drew are added where enough water gathers, and
// roads find their own way between the sites, sharing stretches where they can.
//
//   Features f = makeFeatures(plan, recipe, ground, area, biomes);
//   nlohmann::json prefab = featuresPrefab(f, recipe);   // network.prefab: River, TerrainSpline and TerrainStamp objects
//
// The engine cuts the channels and road beds itself; nothing of them is in the
// heightmap. Every feature has an id that stays the same from bake to bake
// (Known), so hand edits in a scene find their object again.
// =============================================================================

#include "ve/worldgen/Grid.hpp"
#include "ve/worldgen/Recipe.hpp"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace ve::worldgen {

/// A river someone drew, from source to mouth.
struct RiverPlan {
    std::string name;              ///< Unique among the rivers; its id comes from it.
    std::vector<glm::vec2> points; ///< Its rough course (m).
};

/// Ground to be made level for an outpost, a village...
struct SitePlan {
    std::string name;            ///< Unique among the sites; its id comes from it.
    glm::vec2 at{0.0f};          ///< Its middle (m).
    float radius = 30.0f;        ///< Level this far out (m).
    float falloff = 35.0f;       ///< Blends into the land over this distance (m).
    std::optional<float> height; ///< Its height (m); empty = the average ground there.
};

/// A place a road goes through.
struct RoadStop {
    std::string site;   ///< A site's name; empty = the place `at`.
    glm::vec2 at{0.0f}; ///< The place (m); for a site, its middle.
};

/// A road someone wants.
struct RoadPlan {
    std::string name;              ///< Unique among the roads; its ids come from it.
    std::vector<RoadStop> through; ///< Two or more, in order.
};

/// network.json: what people drew.
struct FeaturePlan {
    std::vector<RiverPlan> rivers; ///< Main rivers, the important ones first (later ones may flow into earlier ones).
    std::vector<SitePlan> sites;   ///< Level places.
    std::vector<RoadPlan> roads;   ///< Roads, the important ones first (later ones use stretches of earlier ones).

    /// Whether nothing was drawn.
    bool empty() const { return rivers.empty() && sites.empty() && roads.empty(); }
    /// Reads a plan; throws std::runtime_error saying what is wrong and where.
    static FeaturePlan parse(const nlohmann::json& json, const Recipe& recipe);
    /// Reads network.json; throws like parse().
    static FeaturePlan load(const std::filesystem::path& file, const Recipe& recipe);
};

/// A feature of an earlier bake (from its manifest). Streams and stretches of
/// road have no name of their own: the ones that run where an earlier one did
/// take over its number, and with it its id.
struct KnownFeature {
    std::string kind;              ///< "river", "stream", "road" or "site".
    std::string group;             ///< The drawn feature's name; for a stream empty.
    int number = 0;                ///< Which stretch of the group (1..); 0 = the group has only one.
    std::string name;              ///< What it was called.
    uint64_t id = 0;               ///< Its part id in network.prefab.
    std::vector<glm::vec2> points; ///< Its course (m).
};

/// What earlier bakes made.
struct Known {
    std::vector<KnownFeature> features; ///< Of the last bake.
    std::map<std::string, int> last;    ///< Highest number ever used, by kind + "/" + group: numbers aren't used twice.

    /// Reads a manifest.json written by writeBake(); empty if there is none, or it has no features.
    static Known load(const std::filesystem::path& manifest);
};

/// A point of a finished river.
struct RiverNode {
    glm::vec2 at{0.0f};  ///< Where (m).
    float ground = 0.0f; ///< The ground there (m), before the engine cuts the channel.
    float width = 0.0f;  ///< Width of the water (m).
    float depth = 0.0f;  ///< Depth of the water in the middle (m).
};

/// A finished river, from source to mouth.
struct River {
    KnownFeature key;             ///< Its kind ("river" or "stream"), name and id.
    std::vector<RiverNode> nodes; ///< Its course.
    float cut = 0.0f;             ///< Deepest the river has to cut through ground that rises along its way (m).
    glm::vec2 cutAt{0.0f};        ///< Where.
};

/// A finished site.
struct Site {
    KnownFeature key;       ///< Its name and id.
    glm::vec2 at{0.0f};     ///< Its middle (m).
    float height = 0.0f;    ///< The level ground's height (m).
    float radius = 0.0f;    ///< Level this far out (m).
    float falloff = 0.0f;   ///< Blends out over this distance (m).
    float earthwork = 0.0f; ///< Most ground cut away or piled up within the radius (m).
    float natural = 0.0f;   ///< The ground in its middle as it was (m).
};

/// A finished stretch of road: from one end, or a junction, to the next.
struct Road {
    KnownFeature key;              ///< Its road's name (group) and its id.
    std::vector<glm::vec2> points; ///< Its course (m).
};

/// A road's way from one stop to the next, over stretches of its own and of other roads.
struct Route {
    std::string road;       ///< The road's name.
    std::string from, to;   ///< The sites (empty = a place without a name).
    bool found = false;     ///< Whether there is a way at all.
    float length = 0.0f;    ///< Its length (m).
    float grade = 0.0f;     ///< Its steepest stretch (degrees), over 24 m.
    glm::vec2 gradeAt{0.0f}; ///< Where.
};

/// A road through water.
struct Crossing {
    std::string road;    ///< The road's name.
    std::string river;   ///< The river's name; empty = a lake or the sea.
    glm::vec2 at{0.0f};  ///< Where (m).
    float width = 0.0f;  ///< Water to cross (m).
    float depth = 0.0f;  ///< Its depth (m), after the ford was made.
    bool bridge = false; ///< Too deep to drive through: someone has to build a bridge.
};

/// What makeFeatures() makes.
struct Features {
    std::vector<River> rivers;       ///< Drawn ones, then streams from the longest to the shortest.
    std::vector<Site> sites;         ///< In the plan's order.
    std::vector<Road> roads;         ///< Every stretch of road once.
    std::vector<Route> routes;       ///< Every stop to the next, in the plan's order.
    std::vector<Crossing> crossings; ///< Fords and places for bridges.
    std::vector<KnownFeature> gone;  ///< Features of the last bake that this one doesn't have: hand edits of them are lost.
    std::map<std::string, int> last; ///< Known::last, brought up to date.

    /// Every feature's key, rivers first.
    std::vector<const KnownFeature*> keys() const;
};

/// Lowers the ground along the drawn rivers so that it runs downhill all the
/// way: done before the large erosion, which makes them its main valleys.
void carveValleys(Grid<float>& ground, const FeaturePlan& plan, const Recipe& recipe);

/// Fits the plan to the finished ground (see the top of this file).
/// @param ground the finished ground at kErosionCell
/// @param area upstream area (km²) of each of its samples (drainageArea())
/// @param biomes the baked biome map, for RiverSettings::notFrom; empty = none
/// @param known the last bake's features, whose ids are kept
Features makeFeatures(const FeaturePlan& plan, const Recipe& recipe, const Grid<float>& ground, const Grid<float>& area, const Grid<uint8_t>& biomes, const Known& known = {});

/// The features as a prefab file: one object with every river (River), road
/// (TerrainSpline) and site (an empty object with a TerrainStamp) below it.
nlohmann::json featuresPrefab(const Features& features, const Recipe& recipe);

/// The features for the manifest, as Known::load() reads them.
nlohmann::json featuresManifest(const Features& features);

/// Distance (m) from p to a line through points; infinite when it has none.
/// @param nearest if given, the point of the line nearest to p
float distanceTo(const std::vector<glm::vec2>& line, glm::vec2 p, glm::vec2* nearest = nullptr);

} // namespace ve::worldgen
