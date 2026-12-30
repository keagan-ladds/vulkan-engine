#pragma once

// =============================================================================
// GrassCook - cooked grass masks (docs/08-world-streaming.md, phase 5).
//
// A GrassLayer's mask (density, colour mix, height scale, wheel tracks per texel: biome
// rules, slope, noise patches, exclusions, sub-biomes, environment maps) is
// what its window bake spends its time on. Cooking stores it per 256 m
// sector, on the same texel grid the bake samples (texel centres from the
// terrain's corner), as the bytes the bake would make; a sector's stamp
// hashes the layer's mask settings, the terrain under it (and the maps, if
// the layer reads them) and the exclusions reaching it. The bake reads a
// current sector instead of evaluating the rules; any other texel is
// evaluated live, as before. The result is the same bytes either way.
//
// Files: <terrain's cook folder>/grass-<hash of the layer's name>/<x>_<z>.vegrass.
// GrassLayer sets this up and cooks stale sectors in the background (nearest
// the camera first); `vecook --world` cooks them all (GrassLayer::cookSectors).
// =============================================================================

#include "ve/world/TerrainCook.hpp"

#include <glm/glm.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace ve {

class TerrainData;
class TerrainMaps;

namespace grass_cook {
/// Bump when the format or what the mask holds changes: every sector recooks.
constexpr uint32_t kVersion = 2;
/// One sector's mask: texels x texels, RGBA (density, colour mix, height scale, cleared by fine shapes).
struct Sector {
    uint64_t stamp = 0;        ///< What it was made from (GrassMaskCook::sectorStamp).
    int texels = 0;            ///< Texels per side.
    std::vector<uint8_t> rgba; ///< texels^2 x 4 bytes, rows along x, then z.
    /// Reads a sector file (nullopt if missing, unreadable or another version).
    static std::optional<Sector> read(const std::filesystem::path& file);
    /// Writes a sector file. False (and `error`) on failure.
    static bool write(const std::filesystem::path& file, const Sector& sector, std::string* error);
    static constexpr const char* kExtension = ".vegrass"; ///< File name extension.
};
} // namespace grass_cook

/// A grass layer's cooked sectors.
using GrassCellCache = SectorFiles<grass_cook::Sector>;

/// One grass layer's cooked mask over one terrain snapshot: stamps, lookups
/// and cooking. Thread-safe (window bakes and cook jobs run on workers).
class GrassMaskCook {
public:
    /// Everything a stamp is made of, and the live mask it caches.
    struct Inputs {
        std::shared_ptr<GrassCellCache> cache;          ///< Where the sector files are.
        std::shared_ptr<const TerrainData> terrain;     ///< The snapshot the mask samples.
        std::shared_ptr<const TerrainMaps> maps;        ///< Its maps, if the layer reads them (else null).
        uint64_t layerHash = 0;                         ///< The layer's mask settings, hashed.
        std::vector<std::pair<glm::vec4, uint64_t>> exclusions; ///< Grass exclusions: reach (x0 z0 x1 z1) and hash.
        glm::vec2 origin{0.0f};                         ///< World x, z of texel (0, 0)'s corner (the terrain's).
        float texel = 1.0f;                             ///< Metres per texel.
        std::function<glm::vec4(glm::vec2)> live;       ///< The layer's mask, evaluated.
        bool read = true;                               ///< Use current sectors (else only cook them).
    };
    /// Cooking over `inputs`; usable() is false if 256 m isn't a whole number of texels.
    explicit GrassMaskCook(Inputs inputs);

    /// Whether sectors can be cooked / read (a cache, a whole number of texels per sector).
    bool usable() const { return m_texels > 0 && m_in.cache != nullptr; }
    /// Texels per sector side.
    int texels() const { return m_texels; }
    /// The mask at a texel centre `p`: from its sector if current, else live.
    glm::vec4 mask(glm::vec2 p) const;
    /// The mask evaluated live (tests: compare with mask()).
    glm::vec4 liveMask(glm::vec2 p) const { return m_in.live(p); }
    /// World x, z of texel (0, 0)'s corner, and metres per texel (the grid mask() expects centres of).
    glm::vec2 origin() const { return m_in.origin; }
    float texel() const { return m_in.texel; } ///< See origin.
    /// Hash of what sector (sx, sz)'s mask comes from (0 = can't be cooked).
    uint64_t sectorStamp(int sx, int sz) const;
    /// Whether sector (sx, sz) has a current file.
    bool sectorCurrent(int sx, int sz) const;
    /// Evaluates sector (sx, sz) live and writes it. False (and `error`) on failure.
    bool cookSector(int sx, int sz, std::string* error = nullptr) const;
    /// Texels read from cooked sectors / evaluated live (stats, tests).
    uint64_t texelsCooked() const { return m_cookedTexels.load(); }
    uint64_t texelsLive() const { return m_liveTexels.load(); } ///< See texelsCooked.

private:
    std::shared_ptr<const grass_cook::Sector> current(int sx, int sz) const; ///< memoized: null = not current

    Inputs m_in;
    int m_texels = 0;
    uint64_t m_uid; ///< tells current()'s thread-local memo apart
    mutable std::mutex m_mutex;
    mutable std::unordered_map<int64_t, std::shared_ptr<const grass_cook::Sector>> m_current;
    mutable std::unordered_map<int64_t, uint64_t> m_stamps;
    mutable std::atomic<uint64_t> m_cookedTexels{0}, m_liveTexels{0};
};

} // namespace ve
