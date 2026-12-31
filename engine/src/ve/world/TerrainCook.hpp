#pragma once

// =============================================================================
// TerrainCook - cooked terrain sectors (docs/08-world-streaming.md, phase 1).
//
// The terrain is split into 256 m sectors. A sector's file holds the heights
// (16-bit, quantized per tile) and biome weights (8-bit) of the terrain's
// sample tiles inside it, with a stamp: a hash of everything those samples
// were made from (the terrain's fields, the heightmap and biome map under
// the sector, the stamps and roads reaching it, the brush edits in it). A
// TerrainData snapshot reads a tile from its sector's file when the stamp
// still matches, instead of generating it; otherwise it generates as before.
//
// Files: <cook cache>/world/<terrain id>/<x>_<z>.vesector. The editor cooks
// stale sectors in the background (Terrain, when cooking on demand), and
// `vecook --world <scene>` / `<game> --cook --world <scene>` cooks them all.
// Each file records its own cell size and sample count, so changing the
// terrain's resolution just means recooking. Files are zstd-compressed.
// =============================================================================

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ve {

/// Something that shapes the terrain locally (a stamp, a road): where it
/// reaches (world x0, z0, x1, z1) and a hash of what it is. A sector's stamp
/// includes the sources whose box reaches it.
struct TerrainSource {
    glm::vec4 bounds{0.0f}; ///< World-space box it can affect (x0, z0, x1, z1).
    uint64_t hash = 0;      ///< Its position and settings, hashed (stable across runs).
    /// It reads the ground around it (a road following the ground): brush
    /// edits anywhere in `bounds` change it, so they count for every sector it reaches.
    bool readsEdits = false;
};

namespace terrain_cook {

/// Side of a sector (metres): decision D39.
constexpr float kSectorSize = 256.0f;
/// Bump when the file format or what's cooked changes: every sector recooks.
constexpr uint32_t kVersion = 3;

/// Terrain sample tiles per sector side at this cell size (0: 256 m isn't a
/// whole number of tiles, and the terrain can't be cooked).
int tilesPerSector(float cellSize);

/// One sample tile, as stored: heights quantized over [low, high], biome weights in 8 bits.
struct Tile {
    int tx = 0;                    ///< Tile x in the terrain's grid.
    int tz = 0;                    ///< Tile z in the terrain's grid.
    float low = 0.0f;              ///< Lowest height in this tile (m): quantized 0.
    float high = 0.0f;             ///< Highest height in this tile (m): quantized 65535.
    std::vector<uint16_t> heights; ///< samples x samples.
    std::vector<uint8_t> biomes;   ///< [biome][samples x samples].
};

/// One sector file.
struct Sector {
    uint64_t stamp = 0;     ///< Hash of what it was cooked from (TerrainData::sectorStamp).
    float cellSize = 0.0f;  ///< Metres between samples.
    int samples = 0;        ///< Samples per tile side.
    int biomeCount = 0;     ///< Biome weights per sample.
    std::vector<Tile> tiles; ///< The tiles in the sector.
    /// The tile (tx, tz), or null.
    const Tile* find(int tx, int tz) const;
    /// Reads a sector file (nullopt if it's missing, unreadable or another version).
    static std::optional<Sector> read(const std::filesystem::path& file);
    /// Writes a sector file. False (and `error`) on failure.
    static bool write(const std::filesystem::path& file, const Sector& sector, std::string* error);
    static constexpr const char* kExtension = ".vesector"; ///< File name extension.
};

/// Writes a sector file (replacing it atomically). False (and `error`) on failure.
bool write(const std::filesystem::path& file, const Sector& sector, std::string* error = nullptr);
/// Reads a whole sector file (nullopt if it's missing, unreadable or another version).
std::optional<Sector> read(const std::filesystem::path& file);

/// Quantizes a tile's float heights / biome weights for a file.
Tile pack(int tx, int tz, int samples, const std::vector<float>& heights, const std::vector<std::vector<float>>& biomes);
/// The heights (and biome weights, [biome][sample]) of a stored tile, as floats.
void unpack(const Tile& tile, int samples, int biomeCount, std::vector<float>& heights, std::vector<std::vector<float>>& biomes);

/// Writes a cooked world file: an 8-character `magic`, `version`, then
/// `payload` compressed with zstd (replacing the file atomically). False (and `error`) on failure.
bool writePacked(const std::filesystem::path& file, const char (&magic)[9], uint32_t version, const std::vector<uint8_t>& payload,
                 std::string* error = nullptr);
/// The payload of a file writePacked() wrote with this magic and version (nullopt otherwise).
std::optional<std::vector<uint8_t>> readPacked(const std::filesystem::path& file, const char (&magic)[9], uint32_t version);

/// FNV-1a over bytes, continuing `h` (stamps).
uint64_t hashBytes(const void* data, size_t size, uint64_t h = 1469598103934665603ull);

} // namespace terrain_cook

/// One folder of cooked sector files (`<x>_<z><extension>`), shared by the
/// snapshots / systems that use it: files read once and kept, new cooks put
/// in. `S` has static read(path) / write(path, s, error) and kExtension. Thread-safe.
template <class S>
class SectorFiles {
public:
    /// Sectors under `folder` (created when the first one is written).
    explicit SectorFiles(std::filesystem::path folder) : m_folder(std::move(folder)) {}
    /// The sector's file name.
    std::filesystem::path file(int sx, int sz) const
    {
        return m_folder / (std::to_string(sx) + "_" + std::to_string(sz) + S::kExtension);
    }
    /// The sector, read on first use; null if there's no (readable) file.
    std::shared_ptr<const S> get(int sx, int sz)
    {
        const int64_t key = (int64_t(sz) << 32) | int64_t(uint32_t(sx));
        {
            std::lock_guard lock(m_mutex);
            if (auto it = m_sectors.find(key); it != m_sectors.end()) return it->second;
        }
        std::shared_ptr<const S> s;
        if (auto read = S::read(file(sx, sz))) s = std::make_shared<const S>(std::move(*read));
        std::lock_guard lock(m_mutex);
        return m_sectors.try_emplace(key, s).first->second;
    }
    /// Writes a freshly cooked sector and keeps it. False (and `error`) if the file can't be written.
    bool put(int sx, int sz, S sector, std::string* error = nullptr)
    {
        if (!S::write(file(sx, sz), sector, error)) return false;
        const int64_t key = (int64_t(sz) << 32) | int64_t(uint32_t(sx));
        std::lock_guard lock(m_mutex);
        m_sectors[key] = std::make_shared<const S>(std::move(sector));
        return true;
    }
    /// The folder the files are in.
    const std::filesystem::path& folder() const { return m_folder; }
    /// Sectors held in memory now.
    size_t loaded() const
    {
        std::lock_guard lock(m_mutex);
        return size_t(std::count_if(m_sectors.begin(), m_sectors.end(), [](const auto& s) { return s.second != nullptr; }));
    }

private:
    std::filesystem::path m_folder;
    mutable std::mutex m_mutex;
    std::unordered_map<int64_t, std::shared_ptr<const S>> m_sectors; ///< null entry = no file
};

/// A terrain's cooked sectors (heights and biome weights).
using TerrainSectorCache = SectorFiles<terrain_cook::Sector>;

} // namespace ve
