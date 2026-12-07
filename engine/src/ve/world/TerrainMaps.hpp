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
// Two passes, as in the proposal:
//   - global, every 16 m over the whole terrain: heights, then pits filled
//     (priority flood) so water always finds a way out, flow accumulation,
//     water (lakes, upstream area >= riverArea, and the authored rivers and
//     lakes: TerrainData::waterAt), the distance to it
//     (exact Euclidean transform), moisture;
//   - per 256 m sector, every 4 m: slope and shade from the heights there
//     (shade: horizon angles in 8 directions, near ones from the sector's own
//     samples, far ones from the global heights), the global maps refined.
// Both come from TerrainData::generateHeight, so they don't depend on whether
// the snapshot reads cooked tiles.
//
// Everything is computed when first asked for (thread-safe: foliage and grass
// workers ask). With a cook folder, the global maps and the sector maps are
// cooked (`<terrain cook folder>/maps/`): a sector's stamp hashes what it's
// made from (the terrain sectors under it, the global maps around it), so an
// edit far away that doesn't change the water around a sector leaves it
// current. Terrain cooks them with its sectors (background, vecook --world).
//
// Rules use them through FoliageType::environment / GrassLayer::environment
// ("moisture:0.5..1, slope:0..0.3": see TerrainMapRule).
// =============================================================================

#include "ve/world/TerrainCook.hpp"

#include <glm/glm.hpp>

#include <array>
#include <atomic>
#include <cstdint>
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

/// How the maps are made (Terrain fields, map* in the inspector).
struct TerrainMapSettings {
    float riverArea = 0.5f;     ///< Upstream area (km^2) from which a water course counts as water (for waterDistance / moisture).
    float wetDistance = 120.0f; ///< Moisture falls to 37% this far (m) from water.
    float rainfall = 0.25f;     ///< Moisture everywhere, before water (0..1).
    float shadeRadius = 400.0f; ///< How far (m) shade looks for the horizon.
    bool operator==(const TerrainMapSettings&) const = default; ///< Same settings.
};

/// A rule on maps: keep a candidate where `map` is within [low, high], fading
/// out over `soft` beyond either end. Parsed from "name:low..high[~soft]",
/// comma-separated (e.g. "moisture:0.5..1, waterDistance:0..80~20").
struct TerrainMapRule {
    TerrainMap map = TerrainMap::Slope; ///< Which map.
    float low = 0.0f;  ///< Lowest value at full strength (map units: metres for waterDistance).
    float high = 1.0f; ///< Highest value at full strength.
    float soft = 0.05f; ///< Fade-out width beyond low / high (same units).
    /// The factor (0..1) for value `v`.
    float factor(float v) const;
    /// Parses a rule list; unknown names / bad syntax are reported in `error` (and skipped).
    static std::vector<TerrainMapRule> parse(const std::string& spec, std::string* error = nullptr);
};

namespace terrain_maps {
/// Bump when what the maps compute changes: every map recooks.
constexpr uint32_t kVersion = 4;
constexpr float kGlobalCell = 16.0f; ///< Global pass spacing (m).
constexpr float kSectorCell = 4.0f;  ///< Sector pass spacing (m).
constexpr int kSectorSamples = 65;   ///< Samples per sector side (256 m / 4 m + 1).
constexpr int kMaps = int(TerrainMap::Count); ///< Maps per sample.

/// One cooked sector: every map, 8 bits per sample.
struct Sector {
    uint64_t stamp = 0;          ///< What it was computed from (TerrainMaps::sectorStamp).
    std::vector<uint8_t> values; ///< [map][kSectorSamples^2].
    /// Reads a sector file (nullopt if missing, unreadable or another version).
    static std::optional<Sector> read(const std::filesystem::path& file);
    /// Writes a sector file. False (and `error`) on failure.
    static bool write(const std::filesystem::path& file, const Sector& sector, std::string* error);
    static constexpr const char* kExtension = ".vemaps"; ///< File name extension.
};
} // namespace terrain_maps

/// The environmental maps of one terrain snapshot. Thread-safe; keep the
/// shared_ptr while using it (Terrain::maps() makes them).
class TerrainMaps {
public:
    /// Maps over `data`. `cookFolder` empty = nothing cooked (computed when
    /// needed). `previous` (same terrain before an edit inside `changed`, x0
    /// z0 x1 z1) lets the global pass resample only that area.
    TerrainMaps(std::shared_ptr<const TerrainData> data, TerrainMapSettings settings, float waterLevel,
                const std::filesystem::path& cookFolder = {}, std::shared_ptr<const TerrainMaps> previous = nullptr,
                glm::vec4 changed = glm::vec4(1e30f, 1e30f, -1e30f, -1e30f));
    ~TerrainMaps();
    TerrainMaps(const TerrainMaps&) = delete;
    TerrainMaps& operator=(const TerrainMaps&) = delete;

    /// A map's value at world x, z (bilinear between the 4 m samples; map units).
    float value(TerrainMap map, glm::vec2 p) const;
    /// The global pass's value (16 m, no sector work): coarse but cheap.
    float globalValue(TerrainMap map, glm::vec2 p) const;
    /// Hash of what the maps in the world rectangle `area` come from
    /// (foliage / grass cooking stamps); 0 when nothing is cooked.
    uint64_t areaStamp(glm::vec4 area) const;

    /// Sectors per side (x, z): 256 m, from the terrain's origin.
    glm::ivec2 sectorCount() const { return m_sectors; }
    /// Hash of what sector (sx, sz)'s maps come from.
    uint64_t sectorStamp(int sx, int sz) const;
    /// Whether sector (sx, sz) has a current cooked file.
    bool sectorCurrent(int sx, int sz) const;
    /// Computes sector (sx, sz) and writes its file (and the global maps' file
    /// if missing). False (and `error`) without a cook folder or on failure.
    bool cookSector(int sx, int sz, std::string* error = nullptr) const;
    /// Whether the global maps came from (or were written to) their cooked file.
    bool globalCooked() const;

    /// A picture of a map over `area` (world x0 z0 x1 z1), `width` pixels wide
    /// (height by aspect), colour-ramped, water drawn blue: F1 > World maps, tests.
    ImagePixels image(TerrainMap map, glm::vec4 area, int width) const;

    /// Sectors computed live / read from cooked files so far (stats).
    uint32_t sectorsComputed() const { return m_computed.load(); }
    uint32_t sectorsRead() const { return m_read.load(); } ///< See sectorsComputed.
    const TerrainMapSettings& settings() const { return m_settings; } ///< As made.

private:
    struct Global;
    struct SectorData {
        std::array<std::vector<uint8_t>, terrain_maps::kMaps> maps; ///< kSectorSamples^2 each
    };
    const Global& global() const; ///< the global pass (computed / read on first use)
    std::shared_ptr<const SectorData> sector(int sx, int sz) const;
    std::shared_ptr<const SectorData> computeSector(int sx, int sz) const;
    float decode(TerrainMap map, uint8_t v) const;
    uint8_t encode(TerrainMap map, float v) const;

    std::shared_ptr<const TerrainData> m_data;
    TerrainMapSettings m_settings;
    float m_waterLevel = 0.0f;
    glm::vec2 m_origin{0.0f};
    glm::ivec2 m_sectors{0};
    std::shared_ptr<SectorFiles<terrain_maps::Sector>> m_cache;
    std::filesystem::path m_globalFile;
    mutable std::shared_ptr<const TerrainMaps> m_previous; ///< (released once the global pass ran)
    glm::vec4 m_changed;

    mutable std::once_flag m_globalOnce;
    mutable std::unique_ptr<Global> m_global;
    mutable std::atomic<bool> m_globalReady{false}; ///< m_global is set (other snapshots may read it)
    mutable std::mutex m_mutex;
    mutable std::unordered_map<int64_t, std::shared_ptr<const SectorData>> m_sectorData;
    mutable std::unordered_map<int64_t, uint64_t> m_stamps;
    mutable std::atomic<uint32_t> m_computed{0}, m_read{0};
};

} // namespace ve
