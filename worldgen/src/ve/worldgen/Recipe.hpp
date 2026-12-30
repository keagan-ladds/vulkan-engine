#pragma once

// =============================================================================
// Recipe - world.json, the settings a world is baked from: its size and a list
// of layers applied top to bottom (docs/28-world-builder.md, section 5).
//
// Everything is in metres, degrees and km², never in pixels. Mistakes (an
// unknown operation, a misspelt setting, a value out of range) throw
// std::runtime_error naming the layer, so a typo can't silently do nothing.
//
//   Recipe recipe = Recipe::load("sandbox/assets/worlds/erosion_example/world.json");
// =============================================================================

#include "ve/worldgen/Erosion.hpp"
#include "ve/worldgen/Landforms.hpp"
#include "ve/worldgen/Noise.hpp"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace ve::worldgen {

/// Where a layer applies, 0..1 at each place: the product of every condition
/// that is set. Without conditions: everywhere.
struct Mask {
    std::vector<std::string> biomes; ///< Only in these painted biomes; empty = in all.
    std::vector<std::string> features; ///< Only in these terrain features (by name, Land.hpp); empty = anywhere.
    float blend = 200.0f;            ///< Width (m) over which a biome's or feature's border fades.
    std::optional<glm::vec2> height; ///< Only where the ground so far is between these heights (m).
    float heightBlend = 40.0f;       ///< Fades out over this much beyond either height (m).
    std::optional<glm::vec2> slope;  ///< Only where the ground so far is this steep (degrees, from and to).
    float slopeBlend = 5.0f;         ///< Fades out over this much beyond either slope (degrees).
    float noiseScale = 0.0f;         ///< In patches about this size (m); 0 = no patches.
    float noiseCoverage = 0.5f;      ///< Share of the land the patches cover (0..1).
    float waterWithin = 0.0f;        ///< Only this close (m) to the sea or a lake (ground below Recipe::seaLevel); 0 = anywhere.
    std::string image;               ///< A painted image over the whole map, white = full effect (a path in the world's folder); empty = none.
    bool invert = false;             ///< Everywhere but there.

    /// Whether any condition is set.
    bool limits() const { return !biomes.empty() || !features.empty() || height || slope || noiseScale > 0.0f || waterWithin > 0.0f || !image.empty() || invert; }
};

/// Operation `layoutElevation`: the painted rough height, smoothed, replaces the ground.
struct LayoutElevationLayer {
    float warp = 0.0f;         ///< How far painted shapes, biome borders included, are bent by noise (m).
    float warpScale = 1500.0f; ///< Size of those bends (m).
};

/// Operation `noise`: adds hills.
struct NoiseLayer {
    bool ridged = false;   ///< Sharp crests over the ground (0..height) instead of rolling hills (-height..height).
    float height = 50.0f;  ///< Height of the hills (m).
    NoiseShape shape;      ///< Their size and roughness.
};

/// Operation `streamPower`: large erosion (streamPower()). Always runs on the 8 m grid.
struct StreamPowerLayer {
    StreamPowerSettings settings;                 ///< How it carves (seed and sea level come from the recipe).
    std::map<std::string, float> strengthByBiome; ///< Factor of the strength in a painted biome (0..; a biome not listed: 1).
    std::map<std::string, float> maxSlopeByBiome; ///< Steepest ground in a painted biome (degrees; a biome not listed: maxSlopeDegrees).
    float biomeBlend = 600.0f;                    ///< Width (m) over which those two change from one biome to the next.
};

/// Operation `thermal`: steep ground slides to its angle of repose (thermal()).
struct ThermalLayer {
    ThermalSettings settings; ///< The angle, and how long material slides.
};

/// Operation `dunes`: rows of sand dunes (addDunes()).
struct DunesLayer {
    DuneSettings settings; ///< Their size and the wind.
};

/// Operation `kopjes`: lone hills of rounded rock (addKopjes()).
struct KopjesLayer {
    KopjeSettings settings; ///< How many, and how high.
};

/// Operation `delta`: islands, channels and pools at the sea level (addDelta()). Needs Recipe::seaLevel.
struct DeltaLayer {
    DeltaSettings settings; ///< Their size.
};

/// One step of the recipe.
struct Layer {
    std::string id;       ///< Its name: unique, and where its random pattern comes from.
    int version = 1;      ///< Version of the operation it was written for ("v").
    bool enabled = true;  ///< Off: skipped.
    Mask mask;            ///< Where it applies.
    std::variant<LayoutElevationLayer, NoiseLayer, StreamPowerLayer, ThermalLayer, DunesLayer, KopjesLayer, DeltaLayer> op; ///< What it does.
};

/// Changes the painted biomes where the finished ground asks for it (swamp only near water...).
struct BiomeRule {
    std::string set; ///< The biome a place becomes...
    Mask where;      ///< ...where this is over 0.5. Its biomes are the map's so far, earlier rules included (`blend` doesn't count).
};

/// How the exported biome map is made from the layout's regions.
struct BiomeMapSettings {
    float wander = 120.0f;        ///< How far (m) borders stray from the painted ones, in patches and tongues; 0 = as painted.
    std::vector<BiomeRule> rules; ///< Applied in order.
};

/// How rivers are made (Features.hpp).
struct RiverSettings {
    /// Streams nobody drew start where this much land drains (km²); 0 = only the drawn rivers.
    float streamArea = 0.0f;
    float minLength = 400.0f;             ///< Such streams shorter than this are left out (m).
    std::vector<std::string> notFrom;     ///< Such streams don't start in these biomes (of the finished biome map).
    float widthAt1Km2 = 5.0f;             ///< Width (m) of a river that drains 1 km²; it grows with the root of the area.
    glm::vec2 width{3.0f, 18.0f};         ///< The narrowest and the widest a river gets (m).
    float depthPerWidth = 0.12f;          ///< Depth of the water, as a share of the width.
    glm::vec2 depth{0.4f, 2.2f};          ///< The shallowest and the deepest (m).
    /// Before the large erosion the ground this close (m) to a drawn river is
    /// lowered to run downhill along it, so that it becomes a main valley. 0 = left alone:
    /// then the ground is the same with and without Recipe::network.
    float valley = 0.0f;
    float stray = 150.0f;                 ///< How far (m) a drawn river may leave its line to stay on the valley floor.
    nlohmann::json fields = nlohmann::json::object(); ///< Set on every River object (its biome paint, bank falloff...).
};

/// How roads are made (Features.hpp).
struct RoadSettings {
    float width = 5.0f;            ///< Width (m).
    float maxGradeDegrees = 9.0f;  ///< Roads go a long way round rather than climb more steeply (degrees).
    float wander = 0.5f;           ///< How much roads bend on open ground: 0 = straight for as long as they can, 1 = a lot.
    float fordDepth = 0.4f;        ///< Where a road crosses a river, the river is made this shallow (m)...
    float bridgeDepth = 1.2f;      ///< ...unless it is deeper than this (m): then the crossing needs a bridge.
    nlohmann::json fields = nlohmann::json::object(); ///< Set on every TerrainSpline object (biome, material...).
};

/// How the ground of sites is made (Features.hpp).
struct SiteSettings {
    float radius = 30.0f;      ///< Level ground around a site's middle (m), unless the site says otherwise.
    float falloff = 35.0f;     ///< It blends into the land over this distance (m), unless the site says otherwise.
    float aboveWater = 1.0f;   ///< Lowest a site is put above the sea level (m).
    nlohmann::json fields = nlohmann::json::object(); ///< Set on every TerrainStamp component (biome...).
};

/// What checkWorld() (Check.hpp) accepts.
struct CheckSettings {
    float maxEarthwork = 5.0f;               ///< Most ground a site may cut away or pile up (m).
    float maxRiverCut = 6.0f;                ///< Deepest a river may have to cut through a rise (m).
    glm::vec2 driveMinutes{0.0f, 600.0f};    ///< Shortest and longest drive between two sites a road links (minutes).
    float driveSpeed = 11.0f;                ///< Average speed of such a drive (m/s).
    /// The player climbs ground up to this steep (degrees) and must not get to
    /// the map's edge; 0 = the map needn't be closed in.
    float closedToDegrees = 0.0f;
    std::map<std::string, float> minPercent; ///< Least share of the map (percent) a biome should have.
};

/// A world's settings.
struct Recipe {
    float size = 8192.0f;                   ///< Length of the world's sides (m).
    uint32_t seed = 1;                      ///< Another seed: other hills on the same layout.
    glm::vec2 heightRange{0.0f, 1000.0f};   ///< Heights (m) of the painted elevation's, and the exported heightmap's, black and white. The scene's Terrain needs the same.
    float seaLevel = kNoSea;                ///< Height of the sea (m); kNoSea = none.
    bool lakes = false;                     ///< Painted hollows below seaLevel are lakes where rivers may end, for land closed in by mountains (StreamPowerSettings::lakes).
    std::map<int, std::string> biomes;      ///< Pixel value in biomes.png -> biome name.
    std::vector<Layer> layers;              ///< Applied in order.
    BiomeMapSettings biomeMap;              ///< The exported biome map.
    /// Makes rivers, roads and level sites from layout/network.json (Features.hpp): a first
    /// draft of them. Off: they are drawn in the editor, and only land and biomes are made.
    bool network = false;
    RiverSettings rivers;                   ///< How rivers are made.
    RoadSettings roads;                     ///< How roads are made.
    SiteSettings sites;                     ///< How the ground of sites is made.
    CheckSettings checks;                   ///< What a check of the world accepts.

    /// Reads a recipe; throws std::runtime_error saying what is wrong and in which layer.
    static Recipe parse(const nlohmann::json& json);
    /// Reads world.json (or another recipe file); throws like parse().
    static Recipe load(const std::filesystem::path& file);

    /// Samples along a side at `cell` metres per cell.
    int side(float cell) const { return int(size / cell + 0.5f) + 1; }
    /// The first layer after the last streamPower: from there on layers add
    /// detail on the exported grid. Without a streamPower: layers.size().
    size_t firstDetailLayer() const;
};

} // namespace ve::worldgen
