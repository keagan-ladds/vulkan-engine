#include "ve/world/TerrainCook.hpp"

#include "ve/assets/Cook.hpp"
#include "ve/core/BinaryIO.hpp"
#include "ve/core/FileSystem.hpp"

#include <zstd.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ve {

namespace terrain_cook {

namespace {
constexpr char kMagic[9] = "VESECTOR";
} // namespace

bool writePacked(const std::filesystem::path& file, const char (&magic)[9], uint32_t version, const std::vector<uint8_t>& payload,
                 std::string* error)
{
    std::vector<uint8_t> out(8 + 4 + 8 + ZSTD_compressBound(payload.size()));
    std::memcpy(out.data(), magic, 8);
    std::memcpy(out.data() + 8, &version, 4);
    const uint64_t size = payload.size();
    std::memcpy(out.data() + 12, &size, 8);
    const size_t n = ZSTD_compress(out.data() + 20, out.size() - 20, payload.data(), payload.size(), 3);
    if (ZSTD_isError(n)) {
        if (error) *error = ZSTD_getErrorName(n);
        return false;
    }
    out.resize(20 + n);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    return writeFileReplacing(file, out.data(), out.size(), error);
}

std::optional<std::vector<uint8_t>> readPacked(const std::filesystem::path& file, const char (&magic)[9], uint32_t version)
{
    const auto bytes = vfs::read(file);
    if (!bytes || bytes->size() < 20 || std::memcmp(bytes->data(), magic, 8) != 0) return std::nullopt;
    uint32_t v = 0;
    uint64_t size = 0;
    std::memcpy(&v, bytes->data() + 8, 4);
    std::memcpy(&size, bytes->data() + 12, 8);
    if (v != version || size > (uint64_t(1) << 32)) return std::nullopt;
    std::vector<uint8_t> out(static_cast<size_t>(size));
    const size_t n = ZSTD_decompress(out.data(), out.size(), bytes->data() + 20, bytes->size() - 20);
    if (ZSTD_isError(n) || n != out.size()) return std::nullopt;
    return out;
}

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
    return writePacked(file, kMagic, kVersion, w.data(), error);
}

std::optional<Sector> read(const std::filesystem::path& file)
{
    const auto bytes = readPacked(file, kMagic, kVersion);
    if (!bytes) return std::nullopt;
    BinaryReader r(*bytes);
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

std::optional<Sector> Sector::read(const std::filesystem::path& file)
{
    return terrain_cook::read(file);
}

bool Sector::write(const std::filesystem::path& file, const Sector& sector, std::string* error)
{
    return terrain_cook::write(file, sector, error);
}

} // namespace terrain_cook

} // namespace ve
