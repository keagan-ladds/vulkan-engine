#include "ve/world/TerrainCook.hpp"

#include "ve/assets/Cook.hpp"
#include "ve/core/BinaryIO.hpp"
#include "ve/core/FileSystem.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ve {

namespace terrain_cook {

namespace {
constexpr char kMagic[8] = {'V', 'E', 'S', 'E', 'C', 'T', 'O', 'R'};
} // namespace

int tilesPerSector(float cellSize)
{
    const float tile = 64.0f * cellSize; // (TerrainData::kTileCells)
    if (tile <= 0.0f) return 0;
    const float n = kSectorSize / tile;
    const int whole = int(std::lround(n));
    return whole >= 1 && std::abs(n - float(whole)) < 1e-4f ? whole : 0;
}

const Tile* Sector::find(int tx, int tz) const
{
    for (const Tile& t : tiles)
        if (t.tx == tx && t.tz == tz) return &t;
    return nullptr;
}

uint64_t hashBytes(const void* data, size_t size, uint64_t h)
{
    const auto* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

Tile pack(int tx, int tz, int samples, const std::vector<float>& heights, const std::vector<std::vector<float>>& biomes)
{
    Tile t;
    t.tx = tx;
    t.tz = tz;
    const size_t n = size_t(samples) * size_t(samples);
    const auto [lo, hi] = std::minmax_element(heights.begin(), heights.end());
    t.low = heights.empty() ? 0.0f : *lo;
    t.high = heights.empty() ? 0.0f : *hi;
    const float range = std::max(t.high - t.low, 1e-6f);
    t.heights.resize(n);
    for (size_t i = 0; i < n && i < heights.size(); ++i)
        t.heights[i] = uint16_t(std::lround(std::clamp((heights[i] - t.low) / range, 0.0f, 1.0f) * 65535.0f));
    t.biomes.resize(biomes.size() * n);
    for (size_t b = 0; b < biomes.size(); ++b)
        for (size_t i = 0; i < n && i < biomes[b].size(); ++i)
            t.biomes[b * n + i] = uint8_t(std::lround(std::clamp(biomes[b][i], 0.0f, 1.0f) * 255.0f));
    return t;
}

void unpack(const Tile& t, int samples, int biomeCount, std::vector<float>& heights, std::vector<std::vector<float>>& biomes)
{
    const size_t n = size_t(samples) * size_t(samples);
    heights.resize(n);
    const float range = t.high - t.low;
    for (size_t i = 0; i < n; ++i) heights[i] = t.low + float(t.heights[i]) / 65535.0f * range;
    biomes.assign(size_t(biomeCount), std::vector<float>(n, 0.0f));
    for (size_t b = 0; b < size_t(biomeCount); ++b)
        for (size_t i = 0; i < n; ++i) biomes[b][i] = float(t.biomes[b * n + i]) / 255.0f;
}

bool write(const std::filesystem::path& file, const Sector& s, std::string* error)
{
    BinaryWriter w;
    w.putBytes(kMagic, sizeof(kMagic));
    w.put<uint32_t>(kVersion);
    w.put<uint64_t>(s.stamp);
    w.put<float>(s.cellSize);
    w.put<int32_t>(s.samples);
    w.put<int32_t>(s.biomeCount);
    w.put<uint32_t>(uint32_t(s.tiles.size()));
    for (const Tile& t : s.tiles) {
        w.put<int32_t>(t.tx);
        w.put<int32_t>(t.tz);
        w.put<float>(t.low);
        w.put<float>(t.high);
        w.putVector(t.heights);
        w.putVector(t.biomes);
    }
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    return writeFileReplacing(file, w.data().data(), w.data().size(), error);
}

std::optional<Sector> read(const std::filesystem::path& file)
{
    const auto bytes = vfs::read(file);
    if (!bytes) return std::nullopt;
    BinaryReader r(*bytes);
    char magic[8] = {};
    for (char& c : magic) c = r.get<char>();
    if (std::memcmp(magic, kMagic, sizeof(kMagic)) != 0 || r.get<uint32_t>() != kVersion) return std::nullopt;
    Sector s;
    s.stamp = r.get<uint64_t>();
    s.cellSize = r.get<float>();
    s.samples = r.get<int32_t>();
    s.biomeCount = r.get<int32_t>();
    const uint32_t count = r.get<uint32_t>();
    if (!r.ok() || s.samples <= 0 || s.samples > 1025 || s.biomeCount < 0 || s.biomeCount > 255 || count > 4096) return std::nullopt;
    const size_t n = size_t(s.samples) * size_t(s.samples);
    for (uint32_t i = 0; i < count && r.ok(); ++i) {
        Tile t;
        t.tx = r.get<int32_t>();
        t.tz = r.get<int32_t>();
        t.low = r.get<float>();
        t.high = r.get<float>();
        t.heights = r.getVector<uint16_t>();
        t.biomes = r.getVector<uint8_t>();
        if (t.heights.size() != n || t.biomes.size() != n * size_t(s.biomeCount)) return std::nullopt;
        s.tiles.push_back(std::move(t));
    }
    if (!r.ok()) return std::nullopt;
    return s;
}

} // namespace terrain_cook

std::filesystem::path TerrainSectorCache::file(int sx, int sz) const
{
    return m_folder / (std::to_string(sx) + "_" + std::to_string(sz) + ".vesector");
}

std::shared_ptr<const terrain_cook::Sector> TerrainSectorCache::get(int sx, int sz)
{
    const int64_t key = (int64_t(sz) << 32) | int64_t(uint32_t(sx));
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_sectors.find(key); it != m_sectors.end()) return it->second;
    }
    std::shared_ptr<const terrain_cook::Sector> s;
    if (auto read = terrain_cook::read(file(sx, sz))) s = std::make_shared<const terrain_cook::Sector>(std::move(*read));
    std::lock_guard lock(m_mutex);
    return m_sectors.try_emplace(key, s).first->second;
}

bool TerrainSectorCache::put(int sx, int sz, terrain_cook::Sector sector, std::string* error)
{
    if (!terrain_cook::write(file(sx, sz), sector, error)) return false;
    const int64_t key = (int64_t(sz) << 32) | int64_t(uint32_t(sx));
    std::lock_guard lock(m_mutex);
    m_sectors[key] = std::make_shared<const terrain_cook::Sector>(std::move(sector));
    return true;
}

} // namespace ve
