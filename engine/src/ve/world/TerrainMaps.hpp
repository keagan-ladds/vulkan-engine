#pragma once

// =============================================================================
// TerrainMaps - environmental maps of a terrain (docs/08-world-streaming.md,
// phase 3): what placement rules can read besides height, slope and biome.
//
//   slope          1 - normal.y (0 flat .. 1 vertical)
//   shade          how much of the sky the terrain around hides (0 open .. 1 a gorge)
//   flow           where water collects: upstream area, log scale (0 a ridge .. 1 a big river)
//   waterDistance  metres to the nearest water (lakes below the water level, rivers)
//   moisture       0 dry .. 1 wet: rainfall, nearness to water, flow
//   waterDepth     metres of water over the ground (rivers, lakes, the sea; 0 on land)
//
// They are baked, never worked out in a game: the editor (World Builder, or
// Bake maps on the Terrain) and `vecook --world` call bakeTerrainMaps(), which
// writes a folder of files, one per 256 m chunk, so that a big world reads only
// what is near and a new bake replaces only the chunks that changed. A game
// reads them through TerrainMaps (Terrain::mapsFolder, Terrain::maps()).
//
// The bake has two passes:
//   - global, every 16 m over the whole terrain: heights, then pits filled
//     (priority flood) so water always finds a way out, flow accumulation,
//     water (lakes, upstream area >= riverArea, and the authored rivers and
//     lakes: TerrainData::waterAt), the distance to it
//     (exact Euclidean transform), moisture;
//   - per 256 m chunk, every 4 m: slope and shade from the heights there
//     (shade: horizon angles in 8 directions, near ones from the chunk's own
//     samples, far ones from the global heights), the global maps refined.
//
// Rules use them through FoliageType::environment / GrassLayer::environment
// ("moisture:0.5..1, !slope:0.3..1": see TerrainMapRule).
// =============================================================================

#include "ve/world/TerrainCook.hpp"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ve {

class TerrainData;
struct ImagePixels;

/// One environmental map.
enum class TerrainMap : uint8_t {
    Slope,         ///< 1 - normal.y (0..1).
    Shade,         ///< Sky hidden by the terrain around (0 open .. 1 enclosed).
    Flow,          ///< Upstream area, log scale (0..1; 1 = 25 km^2 or more drain through here).
    WaterDistance, ///< Metres to the nearest water (0..1024; more is 1024).
    Moisture,      ///< 0 dry .. 1 wet.
    WaterDepth,    ///< Depth of the water over the ground (m, 0..32; 0 on land): rivers, lakes, the sea.
    Count          ///< (number of maps)
};
/// A map's name as rules write it ("slope", "shade", "flow", "waterDistance", "moisture", "waterDepth").
const char* terrainMapName(TerrainMap map);
/// The map with that name (case-insensitive), or nullopt.
std::optional<TerrainMap> terrainMapByName(std::string_view name);

/// How the maps are made: "maps" in a world's world.json, or settings.json in the maps' folder.
struct TerrainMapSettings {
    float riverArea = 0.5f;     ///< Upstream area (km^2) from which a water course counts as water (for waterDistance / moisture).
    float wetDistance = 120.0f; ///< Moisture falls to 37% this far (m) from water.
    float rainfall = 0.25f;     ///< Moisture everywhere, before water (0..1).
    float shadeRadius = 400.0f; ///< How far (m) shade looks for the horizon.
    bool operator==(const TerrainMapSettings&) const = default; ///< Same settings.

    /// From JSON with these members' names; missing ones keep their defaults, others are ignored.
    static TerrainMapSettings fromJson(const nlohmann::json& json);
    nlohmann::ordered_json toJson() const; ///< See fromJson().
    /// The file with the settings of the maps in `folder`: the world.json of the
    /// world whose baked/maps it is, else settings.json in the folder.
    static std::filesystem::path file(const std::filesystem::path& folder);
    /// The settings for the maps in `folder` (defaults when there is no file, or none in it).
    static TerrainMapSettings load(const std::filesystem::path& folder);
    /// Writes them; the rest of a world.json stays as it is. False (and `error`) on failure.
    bool save(const std::filesystem::path& folder, std::string* error = nullptr) const;
};

/// A rule on maps: keep a candidate where `map` is within [low, high], fading
/// out over `soft` beyond either end; or, turned round, only where it isn't.
/// Parsed from "[!]name:low..high[~soft]", comma-separated: "moisture:0.5..1,
/// !waterDistance:0..80~20" grows in the wet, but not within 80 m of water.
struct TerrainMapRule {
    TerrainMap map = TerrainMap::Slope; ///< Which map.
    float low = 0.0f;  ///< Lowest value at full strength (map units: metres for waterDistance).
    float high = 1.0f; ///< Highest value at full strength.
    float soft = 0.05f; ///< Fade-out width beyond low / high (same units).
    bool outside = false; ///< Turned round ("!"): nothing within [low, high], everything beyond the fade.
    /// The factor (0..1) for value `v`.
    float factor(float v) const;
    /// The fade a rule that doesn't say one gets: a tenth of its range, and at least 0.02 (5 m for WaterDistance).
    static float usualSoft(TerrainMap map, float low, float high);
    /// Parses a rule list; unknown names / bad syntax are reported in `error` (and skipped).
    static std::vector<TerrainMapRule> parse(const std::string& spec, std::string* error = nullptr);
};

namespace terrain_maps {
/// Bump when what the maps compute changes: old files don't load: bake again.
constexpr uint32_t kVersion = 5;
constexpr float kGlobalCell = 16.0f; ///< Global pass spacing (m).
constexpr float kSectorCell = 4.0f;  ///< Sector pass spacing (m).
constexpr int kSectorSamples = 65;   ///< Samples per sector side (256 m / 4 m + 1).
constexpr int kMaps = int(TerrainMap::Count); ///< Maps per sample.

/// One baked chunk: every map, 8 bits per sample.
struct Sector {
    uint64_t stamp = 0;          ///< Hash of `values`.
    std::vector<uint8_t> values; ///< [map][kSectorSamples^2].
    /// Reads a sector file (nullopt if missing, unreadable or another version).
    static std::optional<Sector> read(const std::filesystem::path& file);
    /// Writes a sector file. False (and `error`) on failure.
    static bool write(const std::filesystem::path& file, const Sector& sector, std::string* error);
    static constexpr const char* kExtension = ".vemaps"; ///< File name extension.
};
} // namespace terrain_maps

/// What bakeTerrainMaps() did.
struct TerrainMapBake {
    int chunks = 0;    ///< Chunks there are.
    int written = 0;   ///< Chunks written: the others were the same already.
    std::string error; ///< Why it failed; empty = it didn't.
};

/// Works out the maps of a terrain and writes them into `folder` (made if needed).
/// Uses every core: call it from a worker. A game never does.
/// @param waterLevel the Terrain's: ground below it is a lake (m)
/// @param stop asked now and then; true ends the bake, and the old maps stay in use
TerrainMapBake bakeTerrainMaps(const TerrainData& data, const TerrainMapSettings& settings, float waterLevel,
                               const std::filesystem::path& folder, const std::function<bool()>& stop = {});

/// Baked maps, read from their files as places are asked for. Thread-safe; keep
/// the shared_ptr while using it (Terrain::maps()).
class TerrainMaps {
public:
    /// The maps in `folder`; null when none are baked there (or by another version).
    static std::shared_ptr<const TerrainMaps> open(const std::filesystem::path& folder);
    ~TerrainMaps();
    TerrainMaps(const TerrainMaps&) = delete;
    TerrainMaps& operator=(const TerrainMaps&) = delete;

    /// A map's value at world x, z (bilinear between the 4 m samples; map units). 0 where a chunk's file is missing.
    float value(TerrainMap map, glm::vec2 p) const;
    /// The global pass's value (16 m, reads no chunk): coarse but cheap.
    float globalValue(TerrainMap map, glm::vec2 p) const;
    /// Hash of the maps in the world rectangle `area` (x0 z0 x1 z1), for what is cooked from them.
    uint64_t areaStamp(glm::vec4 area) const;
    /// Whether a bake now would find the same: the settings, the ground (within
    /// 0.25 m every 16 m) and the water drawn in the scene. Samples the whole terrain: for a worker, in tools.
    bool current(const TerrainData& data, const TerrainMapSettings& settings, float waterLevel) const;

    /// Chunks per side (x, z): 256 m, from the terrain's origin.
    glm::ivec2 sectorCount() const { return m_sectors; }
    /// A picture of a map over `area` (world x0 z0 x1 z1), `width` pixels wide
    /// (height by aspect), colour-ramped, water drawn blue: F1 > World maps, tests.
    ImagePixels image(TerrainMap map, glm::vec4 area, int width) const;
    /// Chunks read from their files so far (stats).
    size_t sectorsRead() const { return m_files->loaded(); }
    /// The file a bake writes last: its time changes with the maps.
    static std::filesystem::path indexFile(const std::filesystem::path& folder);

private:
    friend TerrainMapBake bakeTerrainMaps(const TerrainData&, const TerrainMapSettings&, float, const std::filesystem::path&, const std::function<bool()>&);
    struct Global;
    TerrainMaps() = default;
    const Global& global() const; ///< the 16 m maps (read on first use)

    TerrainMapSettings m_settings;
    float m_waterLevel = 0.0f;
    glm::vec2 m_origin{0.0f};
    float m_extent = 0.0f; ///< the terrain's side (m)
    glm::ivec2 m_sectors{0};
    std::vector<uint64_t> m_stamps; ///< each chunk's Sector::stamp, row by row
    std::filesystem::path m_folder;
    mutable std::unique_ptr<SectorFiles<terrain_maps::Sector>> m_files;
    mutable std::once_flag m_globalOnce;
    mutable std::unique_ptr<Global> m_global;
};

} // namespace ve
