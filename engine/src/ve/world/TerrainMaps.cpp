#include "ve/world/TerrainMaps.hpp"

#include "ve/assets/AssetManager.hpp"
#include "ve/core/BinaryIO.hpp"
#include "ve/core/Jobs.hpp"
#include "ve/core/Log.hpp"
#include "ve/world/Terrain.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <queue>
#include <sstream>

namespace ve {

using terrain_maps::kGlobalCell;
using terrain_maps::kMaps;
using terrain_maps::kSectorCell;
using terrain_maps::kSectorSamples;

namespace {

constexpr char kSectorMagic[9] = "VEMAPSEC";
constexpr char kGlobalMagic[9] = "VEMAPGLB";
constexpr float kSector = 256.0f;
constexpr float kMaxDistance = 1024.0f;
constexpr float kMaxDepth = 32.0f; // waterDepth's range (m)
constexpr int kMargin = 8; // sector pass: extra 4 m samples around the sector (32 m: near horizons, slopes)

uint64_t hashOf(const void* data, size_t size, uint64_t h) { return terrain_cook::hashBytes(data, size, h); }
template <class T>
uint64_t hashOf(const T& v, uint64_t h)
{
    return terrain_cook::hashBytes(&v, sizeof(T), h);
}

float smooth01(float a, float b, float x)
{
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// 1D squared distance transform (Felzenszwalb & Huttenlocher): f in, d out
// (doubles: "no water" is 1e20, which floats can't add a square to).
void distance1d(const std::vector<double>& f, std::vector<double>& d, std::vector<int>& v, std::vector<double>& z)
{
    const int n = int(f.size());
    int k = 0;
    v[0] = 0;
    z[0] = -1e300;
    z[1] = 1e300;
    auto intersect = [&](int q, int p) { return ((f[size_t(q)] + double(q) * q) - (f[size_t(p)] + double(p) * p)) / (2.0 * q - 2.0 * p); };
    for (int q = 1; q < n; ++q) {
        double s = intersect(q, v[size_t(k)]);
        while (s <= z[size_t(k)]) {
            --k;
            s = intersect(q, v[size_t(k)]);
        }
        ++k;
        v[size_t(k)] = q;
        z[size_t(k)] = s;
        z[size_t(k) + 1] = 1e300;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[size_t(k) + 1] < double(q)) ++k;
        const int p = v[size_t(k)];
        d[size_t(q)] = double(q - p) * double(q - p) + f[size_t(p)];
    }
}

uint64_t hashSettings(const TerrainMapSettings& s, float waterLevel, uint64_t h)
{
    const float v[5] = {s.riverArea, s.wetDistance, s.rainfall, s.shadeRadius, waterLevel};
    return hashOf(v, sizeof(v), h);
}

} // namespace

// -----------------------------------------------------------------------------
// Names and rules
// -----------------------------------------------------------------------------

const char* terrainMapName(TerrainMap map)
{
    switch (map) {
    case TerrainMap::Slope: return "slope";
    case TerrainMap::Shade: return "shade";
    case TerrainMap::Flow: return "flow";
    case TerrainMap::WaterDistance: return "waterDistance";
    case TerrainMap::Moisture: return "moisture";
    case TerrainMap::WaterDepth: return "waterDepth";
    default: return "";
    }
}

std::optional<TerrainMap> terrainMapByName(std::string_view name)
{
    for (int m = 0; m < kMaps; ++m) {
        const std::string_view n = terrainMapName(TerrainMap(m));
        if (n.size() == name.size() &&
            std::equal(n.begin(), n.end(), name.begin(), [](char a, char b) { return std::tolower(a) == std::tolower(b); }))
            return TerrainMap(m);
    }
    return std::nullopt;
}

float TerrainMapRule::factor(float v) const
{
    const float s = std::max(soft, 1e-4f);
    return smooth01(low - s, low, v) * (1.0f - smooth01(high, high + s, v));
}

std::vector<TerrainMapRule> TerrainMapRule::parse(const std::string& spec, std::string* error)
{
    std::vector<TerrainMapRule> out;
    std::stringstream ss(spec);
    for (std::string part; std::getline(ss, part, ',');) {
        part.erase(0, part.find_first_not_of(" \t"));
        part.erase(part.find_last_not_of(" \t") + 1);
        if (part.empty()) continue;
        const size_t colon = part.find(':'), dots = part.find("..");
        auto fail = [&](const std::string& why) {
            if (error) *error += (error->empty() ? "" : "; ") + ("'" + part + "': " + why);
        };
        if (colon == std::string::npos || dots == std::string::npos || dots < colon) {
            fail("expected name:low..high");
            continue;
        }
        const auto map = terrainMapByName(std::string_view(part).substr(0, colon));
        if (!map) {
            fail("no such map (slope, shade, flow, waterDistance, moisture)");
            continue;
        }
        TerrainMapRule r;
        r.map = *map;
        try {
            r.low = std::stof(part.substr(colon + 1, dots - colon - 1));
            const size_t tilde = part.find('~', dots);
            r.high = std::stof(part.substr(dots + 2, tilde == std::string::npos ? std::string::npos : tilde - dots - 2));
            const float range = std::abs(r.high - r.low);
            r.soft = tilde != std::string::npos ? std::stof(part.substr(tilde + 1))
                                                : std::max(0.1f * range, *map == TerrainMap::WaterDistance ? 5.0f : 0.02f);
        } catch (const std::exception&) {
            fail("bad number");
            continue;
        }
        if (r.high < r.low) std::swap(r.low, r.high);
        out.push_back(r);
    }
    return out;
}

// -----------------------------------------------------------------------------
// Files
// -----------------------------------------------------------------------------

namespace terrain_maps {

bool Sector::write(const std::filesystem::path& file, const Sector& s, std::string* error)
{
    BinaryWriter w;
    w.put<uint64_t>(s.stamp);
    w.putVector(s.values);
    return terrain_cook::writePacked(file, kSectorMagic, kVersion, w.data(), error);
}

std::optional<Sector> Sector::read(const std::filesystem::path& file)
{
    const auto bytes = terrain_cook::readPacked(file, kSectorMagic, kVersion);
    if (!bytes) return std::nullopt;
    BinaryReader r(*bytes);
    Sector s;
    s.stamp = r.get<uint64_t>();
    s.values = r.getVector<uint8_t>();
    if (!r.ok() || s.values.size() != size_t(kMaps) * kSectorSamples * kSectorSamples) return std::nullopt;
    return s;
}

} // namespace terrain_maps

// -----------------------------------------------------------------------------
// The global pass
// -----------------------------------------------------------------------------

struct TerrainMaps::Global {
    int n = 0;                 ///< samples per side
    glm::vec2 origin{0.0f};    ///< world x, z of sample (0, 0)
    std::vector<float> height; ///< generateHeight
    std::vector<float> flow;   ///< 0..1
    std::vector<float> distance; ///< m to water
    std::vector<float> moisture; ///< 0..1
    std::vector<uint8_t> water;  ///< 1 = lake or river
    bool cooked = false;
    float at(const std::vector<float>& v, glm::vec2 p) const
    {
        const glm::vec2 g = glm::clamp((p - origin) / kGlobalCell, glm::vec2(0.0f), glm::vec2(float(n - 1)));
        const int x = std::min(int(g.x), n - 2), z = std::min(int(g.y), n - 2);
        const float fx = g.x - float(x), fz = g.y - float(z);
        auto s = [&](int i, int j) { return v[size_t(j) * size_t(n) + size_t(i)]; };
        return glm::mix(glm::mix(s(x, z), s(x + 1, z), fx), glm::mix(s(x, z + 1), s(x + 1, z + 1), fx), fz);
    }
};

TerrainMaps::TerrainMaps(std::shared_ptr<const TerrainData> data, TerrainMapSettings settings, float waterLevel,
                         const std::filesystem::path& cookFolder, std::shared_ptr<const TerrainMaps> previous, glm::vec4 changed)
    : m_data(std::move(data)), m_settings(settings), m_waterLevel(waterLevel), m_previous(std::move(previous)), m_changed(changed)
{
    m_origin = m_data->origin;
    const float extent = float(m_data->res - 1) * m_data->cellSize;
    const int n = std::max(1, int(std::ceil(extent / kSector - 1e-4f)));
    m_sectors = {n, n};
    if (!cookFolder.empty()) {
        m_cache = std::make_shared<SectorFiles<terrain_maps::Sector>>(cookFolder);
        m_globalFile = cookFolder / "global.vemapg";
    }
}

TerrainMaps::~TerrainMaps() = default;

const TerrainMaps::Global& TerrainMaps::global() const
{
    std::call_once(m_globalOnce, [this] {
        const TerrainData& d = *m_data;
        auto g = std::make_unique<Global>();
        const float extent = float(d.res - 1) * d.cellSize;
        g->n = int(std::floor(extent / kGlobalCell)) + 1;
        g->origin = d.origin;
        const int n = g->n;
        const size_t count = size_t(n) * size_t(n);

        // The cooked copy, when everything it's made from is the same.
        uint64_t stamp = 0;
        if (!m_globalFile.empty() && d.cookable()) {
            stamp = hashOf(terrain_maps::kVersion, 0x61u);
            stamp = hashSettings(m_settings, m_waterLevel, hashOf(n, stamp));
            const glm::ivec2 ts = d.sectorCount();
            for (int z = 0; z < ts.y; ++z)
                for (int x = 0; x < ts.x; ++x) stamp = hashOf(d.sectorStamp(x, z), stamp);
            if (const auto bytes = terrain_cook::readPacked(m_globalFile, kGlobalMagic, terrain_maps::kVersion)) {
                BinaryReader r(*bytes);
                if (r.get<uint64_t>() == stamp && r.get<int32_t>() == n) {
                    g->height = r.getVector<float>();
                    g->flow = r.getVector<float>();
                    g->distance = r.getVector<float>();
                    g->moisture = r.getVector<float>();
                    g->water = r.getVector<uint8_t>();
                    if (r.ok() && g->height.size() == count && g->water.size() == count) {
                        g->cooked = true;
                        m_global = std::move(g);
                        m_previous.reset();
                        m_globalReady = true;
                        return;
                    }
                }
                g = std::make_unique<Global>();
                g->n = n;
                g->origin = d.origin;
            }
        }

        // 1. Heights every 16 m (only around the change when the previous snapshot's are known).
        g->height.resize(count);
        auto heightAt = [&](int i, int j) {
            const glm::vec2 p = glm::min(g->origin + glm::vec2(float(i), float(j)) * kGlobalCell, g->origin + glm::vec2(extent));
            return d.generateHeight(p);
        };
        const Global* old = m_previous && m_previous->m_globalReady.load() ? m_previous->m_global.get() : nullptr;
        const bool incremental = old && old->n == n && old->origin == g->origin && m_changed.x <= m_changed.z;
        if (incremental) stamp = 0; // (only a full pass is written to the cooked file)
        if (incremental) {
            g->height = old->height;
            const glm::vec4 a = m_changed + glm::vec4(-kGlobalCell, -kGlobalCell, kGlobalCell, kGlobalCell);
            const int i0 = std::max(0, int(std::floor((a.x - g->origin.x) / kGlobalCell))), i1 = std::min(n - 1, int(std::ceil((a.z - g->origin.x) / kGlobalCell)));
            const int j0 = std::max(0, int(std::floor((a.y - g->origin.y) / kGlobalCell))), j1 = std::min(n - 1, int(std::ceil((a.w - g->origin.y) / kGlobalCell)));
            for (int j = j0; j <= j1; ++j)
                for (int i = i0; i <= i1; ++i) g->height[size_t(j) * size_t(n) + size_t(i)] = heightAt(i, j);
        } else {
            jobs::parallelFor(size_t(n), [&](size_t j) {
                for (int i = 0; i < n; ++i) g->height[j * size_t(n) + size_t(i)] = heightAt(i, int(j));
            });
        }
        m_previous.reset();
        const std::vector<float>& H = g->height;

        // 2. Where water goes: flood from the edges and the lakes upwards
        // (priority flood): each cell drains to the one it was reached from,
        // so pits fill and every cell has a way out. Ties go by index (the
        // same result every run).
        std::vector<int> receiver(count, -1);
        std::vector<int> order;
        order.reserve(count);
        std::vector<uint8_t> done(count, 0);
        using Entry = std::pair<float, int>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i) {
                const size_t k = size_t(j) * size_t(n) + size_t(i);
                if (i == 0 || j == 0 || i == n - 1 || j == n - 1 || H[k] < m_waterLevel) {
                    done[k] = 1;
                    open.push({H[k], int(k)});
                }
            }
        // Cells inside a pit (no lower than what reached them) go through
        // their own queue first (Barnes' variant), ordered by how far they are
        // from where the flood entered the pit (Euclidean steps) plus a little
        // per-cell noise: water crosses a filled pit along meandering paths
        // from its outlet instead of straight lines (the same every run).
        std::vector<float> filled = H, depth(count, 0.0f);
        std::priority_queue<Entry, std::vector<Entry>, std::greater<>> pit;
        static const int dx[8] = {1, -1, 0, 0, 1, 1, -1, -1}, dz[8] = {0, 0, 1, -1, 1, -1, 1, -1};
        auto jitter = [](size_t k) {
            uint32_t x = uint32_t(k) * 0x9E3779B1u;
            x ^= x >> 15;
            x *= 0x2C1B3C6Du;
            x ^= x >> 12;
            return float(x & 0xFFFFu) / 65535.0f;
        };
        while (!pit.empty() || !open.empty()) {
            int k;
            if (!pit.empty()) {
                k = pit.top().second;
                pit.pop();
            } else {
                k = open.top().second;
                open.pop();
            }
            order.push_back(k);
            const float h = filled[size_t(k)];
            const int i = k % n, j = k / n;
            for (int e = 0; e < 8; ++e) {
                const int ni = i + dx[e], nj = j + dz[e];
                if (ni < 0 || nj < 0 || ni >= n || nj >= n) continue;
                const size_t nk = size_t(nj) * size_t(n) + size_t(ni);
                if (done[nk]) continue;
                done[nk] = 1;
                receiver[nk] = k;
                if (H[nk] <= h) {
                    filled[nk] = h;
                    depth[nk] = depth[size_t(k)] + (e < 4 ? 1.0f : 1.41421f);
                    pit.push({depth[nk] + 2.0f * jitter(nk), int(nk)});
                } else {
                    filled[nk] = H[nk];
                    open.push({filled[nk], int(nk)});
                }
            }
        }
        std::vector<double> acc(count, 1.0); // cells draining through each (itself included)
        for (auto it = order.rbegin(); it != order.rend(); ++it)
            if (receiver[size_t(*it)] >= 0) acc[size_t(receiver[size_t(*it)])] += acc[size_t(*it)];
        g->flow.resize(count);
        g->water.resize(count);
        const double riverCells = double(std::max(m_settings.riverArea, 0.0f)) * 1e6 / double(kGlobalCell * kGlobalCell);
        for (size_t k = 0; k < count; ++k) {
            g->flow[k] = std::clamp(float(std::log10(acc[k]) / 5.0), 0.0f, 1.0f); // 1e5 cells = 25.6 km^2
            g->water[k] = (H[k] < m_waterLevel || acc[k] >= riverCells) ? 1 : 0;
        }
        // Authored rivers and lakes (WaterBody.hpp): every cell whose centre is
        // in their water, and the cells along every river's course (narrower
        // than a cell, a stream would otherwise slip between the samples).
        if (d.riverCount() > 0 || d.lakeCount() > 0) {
            for (int j = 0; j < n; ++j)
                for (int i = 0; i < n; ++i) {
                    const size_t k = size_t(j) * size_t(n) + size_t(i);
                    if (!g->water[k] && d.waterAt(g->origin + glm::vec2(float(i), float(j)) * kGlobalCell, H[k]).wet) g->water[k] = 1;
                }
            for (size_t r = 0; r < d.riverCount(); ++r) {
                const SplinePath* path = d.riverPath(r);
                for (float dist = 0.0f; path && dist <= path->length(); dist += kGlobalCell * 0.5f) {
                    const glm::vec3 q = path->at(dist).position;
                    const int i = int(std::lround((q.x - g->origin.x) / kGlobalCell)), j = int(std::lround((q.z - g->origin.y) / kGlobalCell));
                    if (i >= 0 && j >= 0 && i < n && j < n) g->water[size_t(j) * size_t(n) + size_t(i)] = 1;
                }
            }
        }

        // 3. Distance to water (exact Euclidean transform, rows then columns).
        std::vector<double> f(count);
        for (size_t k = 0; k < count; ++k) f[k] = g->water[k] ? 0.0 : 1e20;
        {
            const size_t len = static_cast<size_t>(n);
            std::vector<double> line(len), out(len), z(len + 1);
            std::vector<int> v(len);
            for (int j = 0; j < n; ++j) {
                for (int i = 0; i < n; ++i) line[size_t(i)] = f[size_t(j) * size_t(n) + size_t(i)];
                distance1d(line, out, v, z);
                for (int i = 0; i < n; ++i) f[size_t(j) * size_t(n) + size_t(i)] = out[size_t(i)];
            }
            for (int i = 0; i < n; ++i) {
                for (int j = 0; j < n; ++j) line[size_t(j)] = f[size_t(j) * size_t(n) + size_t(i)];
                distance1d(line, out, v, z);
                for (int j = 0; j < n; ++j) f[size_t(j) * size_t(n) + size_t(i)] = out[size_t(j)];
            }
        }
        g->distance.resize(count);
        g->moisture.resize(count);
        const float rain = std::clamp(m_settings.rainfall, 0.0f, 1.0f), wet = std::max(m_settings.wetDistance, 1.0f);
        for (size_t k = 0; k < count; ++k) {
            const float dist = float(std::min(std::sqrt(f[k]) * double(kGlobalCell), double(kMaxDistance)));
            g->distance[k] = dist;
            // 4. Moisture: rain, then the nearness of water and the water flowing through.
            const float near = std::exp(-dist / wet), through = smooth01(0.35f, 0.85f, g->flow[k]) * 0.7f;
            g->moisture[k] = g->water[k] ? 1.0f : std::clamp(rain + (1.0f - rain) * std::max(near, through), 0.0f, 1.0f);
        }

        if (stamp) {
            BinaryWriter w;
            w.put<uint64_t>(stamp);
            w.put<int32_t>(n);
            w.putVector(g->height);
            w.putVector(g->flow);
            w.putVector(g->distance);
            w.putVector(g->moisture);
            w.putVector(g->water);
            std::string error;
            if (terrain_cook::writePacked(m_globalFile, kGlobalMagic, terrain_maps::kVersion, w.data(), &error)) g->cooked = true;
            else log::warnOnce("TerrainMaps: can't write the global maps: " + error);
        }
        m_global = std::move(g);
        m_globalReady = true;
    });
    return *m_global;
}

bool TerrainMaps::globalCooked() const
{
    return global().cooked;
}

// -----------------------------------------------------------------------------
// Sectors
// -----------------------------------------------------------------------------

uint64_t TerrainMaps::sectorStamp(int sx, int sz) const
{
    const int64_t key = terrainTileKey(sx, sz);
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_stamps.find(key); it != m_stamps.end()) return it->second;
    }
    const Global& g = global();
    const TerrainData& d = *m_data;
    uint64_t h = hashOf(terrain_maps::kVersion, 0x5EC70u);
    h = hashSettings(m_settings, m_waterLevel, hashOf(sx, hashOf(sz, h)));
    // The terrain under and next to the sector (its own fine heights: slope, near shade).
    if (d.cookable()) {
        const glm::ivec2 ts = d.sectorCount();
        for (int z = std::max(sz - 1, 0); z <= std::min(sz + 1, ts.y - 1); ++z)
            for (int x = std::max(sx - 1, 0); x <= std::min(sx + 1, ts.x - 1); ++x) h = hashOf(d.sectorStamp(x, z), h);
    }
    // The global maps around it: heights as far as shade looks, the water maps nearby.
    const glm::vec2 lo = m_origin + glm::vec2(float(sx), float(sz)) * kSector, hi = lo + kSector;
    auto crop = [&](const std::vector<float>& v, float margin) {
        const int i0 = std::clamp(int(std::floor((lo.x - margin - g.origin.x) / kGlobalCell)), 0, g.n - 1);
        const int i1 = std::clamp(int(std::ceil((hi.x + margin - g.origin.x) / kGlobalCell)), 0, g.n - 1);
        const int j0 = std::clamp(int(std::floor((lo.y - margin - g.origin.y) / kGlobalCell)), 0, g.n - 1);
        const int j1 = std::clamp(int(std::ceil((hi.y + margin - g.origin.y) / kGlobalCell)), 0, g.n - 1);
        for (int j = j0; j <= j1; ++j) h = hashOf(&v[size_t(j) * size_t(g.n) + size_t(i0)], size_t(i1 - i0 + 1) * sizeof(float), h);
    };
    crop(g.height, std::max(m_settings.shadeRadius, 0.0f) + 2.0f * kGlobalCell);
    crop(g.flow, 2.0f * kGlobalCell);
    crop(g.distance, 2.0f * kGlobalCell);
    crop(g.moisture, 2.0f * kGlobalCell);
    std::lock_guard lock(m_mutex);
    m_stamps[key] = h;
    return h;
}

bool TerrainMaps::sectorCurrent(int sx, int sz) const
{
    if (!m_cache) return false;
    const auto s = m_cache->get(sx, sz);
    return s && s->stamp == sectorStamp(sx, sz);
}

uint64_t TerrainMaps::areaStamp(glm::vec4 area) const
{
    if (!m_cache) return 0;
    const int x0 = std::clamp(int(std::floor((area.x - m_origin.x) / kSector)), 0, m_sectors.x - 1);
    const int x1 = std::clamp(int(std::floor((area.z - m_origin.x) / kSector)), 0, m_sectors.x - 1);
    const int z0 = std::clamp(int(std::floor((area.y - m_origin.y) / kSector)), 0, m_sectors.y - 1);
    const int z1 = std::clamp(int(std::floor((area.w - m_origin.y) / kSector)), 0, m_sectors.y - 1);
    uint64_t h = 0x3A95u;
    for (int z = z0; z <= z1; ++z)
        for (int x = x0; x <= x1; ++x) h = hashOf(sectorStamp(x, z), h);
    return h == 0 ? 1 : h;
}

float TerrainMaps::decode(TerrainMap map, uint8_t v) const
{
    const float t = float(v) / 255.0f;
    return map == TerrainMap::WaterDistance ? t * kMaxDistance : map == TerrainMap::WaterDepth ? t * kMaxDepth : t;
}

uint8_t TerrainMaps::encode(TerrainMap map, float v) const
{
    const float t = map == TerrainMap::WaterDistance ? v / kMaxDistance : map == TerrainMap::WaterDepth ? v / kMaxDepth : v;
    return uint8_t(std::lround(std::clamp(t, 0.0f, 1.0f) * 255.0f));
}

std::shared_ptr<const TerrainMaps::SectorData> TerrainMaps::computeSector(int sx, int sz) const
{
    const Global& g = global();
    const TerrainData& d = *m_data;
    const float extent = float(d.res - 1) * d.cellSize;
    const glm::vec2 base = m_origin + glm::vec2(float(sx), float(sz)) * kSector;
    // Heights every 4 m over the sector and a 32 m margin.
    constexpr int S = kSectorSamples + 2 * kMargin;
    std::vector<float> L(size_t(S) * S);
    for (int j = 0; j < S; ++j)
        for (int i = 0; i < S; ++i) {
            const glm::vec2 p = glm::clamp(base + glm::vec2(float(i - kMargin), float(j - kMargin)) * kSectorCell, m_origin, m_origin + extent);
            L[size_t(j) * S + size_t(i)] = d.generateHeight(p);
        }
    auto local = [&](float fi, float fj) { // bilinear in local sample units
        fi = std::clamp(fi, 0.0f, float(S - 1));
        fj = std::clamp(fj, 0.0f, float(S - 1));
        const int i = std::min(int(fi), S - 2), j = std::min(int(fj), S - 2);
        const float x = fi - float(i), z = fj - float(j);
        auto s = [&](int a, int b) { return L[size_t(b) * S + size_t(a)]; };
        return glm::mix(glm::mix(s(i, j), s(i + 1, j), x), glm::mix(s(i, j + 1), s(i + 1, j + 1), x), z);
    };
    static const float kNear[] = {4.0f, 8.0f, 12.0f, 16.0f, 24.0f, 32.0f};
    static const float kFar[] = {48.0f, 64.0f, 96.0f, 128.0f, 192.0f, 256.0f, 384.0f, 512.0f, 768.0f, 1024.0f};
    const float shadeRadius = std::max(m_settings.shadeRadius, 0.0f);

    auto out = std::make_shared<SectorData>();
    for (auto& m : out->maps) m.resize(size_t(kSectorSamples) * kSectorSamples);
    for (int j = 0; j < kSectorSamples; ++j) {
        for (int i = 0; i < kSectorSamples; ++i) {
            const size_t k = size_t(j) * kSectorSamples + size_t(i);
            const int li = i + kMargin, lj = j + kMargin;
            const glm::vec2 p = base + glm::vec2(float(i), float(j)) * kSectorCell;
            auto at = [&](int a, int b) { return L[size_t(b) * S + size_t(a)]; };
            const float h0 = at(li, lj);
            const glm::vec3 n = glm::normalize(glm::vec3(at(li - 1, lj) - at(li + 1, lj), 2.0f * kSectorCell, at(li, lj - 1) - at(li, lj + 1)));
            // Shade: the highest horizon in 8 directions; a direction hidden up to
            // angle a lets cos^2(a) of its sky through.
            float sky = 0.0f;
            for (int e = 0; e < 8; ++e) {
                const float ang = float(e) * 0.785398163f;
                const glm::vec2 dir(std::cos(ang), std::sin(ang));
                float maxTan = 0.0f;
                for (float r : kNear)
                    if (r <= shadeRadius) maxTan = std::max(maxTan, (local(float(li) + dir.x * r / kSectorCell, float(lj) + dir.y * r / kSectorCell) - h0) / r);
                for (float r : kFar)
                    if (r <= shadeRadius) maxTan = std::max(maxTan, (g.at(g.height, p + dir * r) - h0) / r);
                sky += 1.0f / (1.0f + maxTan * maxTan);
            }
            out->maps[size_t(TerrainMap::Slope)][k] = encode(TerrainMap::Slope, 1.0f - n.y);
            out->maps[size_t(TerrainMap::Shade)][k] = encode(TerrainMap::Shade, 1.0f - sky / 8.0f);
            out->maps[size_t(TerrainMap::Flow)][k] = encode(TerrainMap::Flow, g.at(g.flow, p));
            out->maps[size_t(TerrainMap::WaterDistance)][k] = encode(TerrainMap::WaterDistance, g.at(g.distance, p));
            out->maps[size_t(TerrainMap::Moisture)][k] = encode(TerrainMap::Moisture, g.at(g.moisture, p));
            out->maps[size_t(TerrainMap::WaterDepth)][k] = encode(TerrainMap::WaterDepth, d.waterAt(p, h0).depth);
        }
    }
    return out;
}

std::shared_ptr<const TerrainMaps::SectorData> TerrainMaps::sector(int sx, int sz) const
{
    const int64_t key = terrainTileKey(sx, sz);
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_sectorData.find(key); it != m_sectorData.end()) return it->second;
    }
    std::shared_ptr<const SectorData> s;
    if (m_cache)
        if (const auto cooked = m_cache->get(sx, sz); cooked && cooked->stamp == sectorStamp(sx, sz)) {
            auto data = std::make_shared<SectorData>();
            const size_t n = size_t(kSectorSamples) * kSectorSamples;
            for (int m = 0; m < kMaps; ++m) data->maps[size_t(m)].assign(cooked->values.begin() + ptrdiff_t(size_t(m) * n),
                                                                         cooked->values.begin() + ptrdiff_t(size_t(m + 1) * n));
            s = std::move(data);
            ++m_read;
        }
    if (!s) {
        s = computeSector(sx, sz);
        ++m_computed;
    }
    std::lock_guard lock(m_mutex);
    return m_sectorData.try_emplace(key, s).first->second;
}

bool TerrainMaps::cookSector(int sx, int sz, std::string* error) const
{
    if (!m_cache) {
        if (error) *error = "no cook folder";
        return false;
    }
    global(); // (writes the global maps' file if it was stale)
    const auto data = computeSector(sx, sz);
    terrain_maps::Sector s;
    s.stamp = sectorStamp(sx, sz);
    for (const auto& m : data->maps) s.values.insert(s.values.end(), m.begin(), m.end());
    return m_cache->put(sx, sz, std::move(s), error);
}

float TerrainMaps::value(TerrainMap map, glm::vec2 p) const
{
    const glm::vec2 u = (p - m_origin) / kSectorCell; // in 4 m samples
    const int per = kSectorSamples - 1;
    const int sx = std::clamp(int(std::floor(u.x / float(per))), 0, m_sectors.x - 1);
    const int sz = std::clamp(int(std::floor(u.y / float(per))), 0, m_sectors.y - 1);
    const auto s = sector(sx, sz);
    const glm::vec2 l = glm::clamp(u - glm::vec2(float(sx * per), float(sz * per)), glm::vec2(0.0f), glm::vec2(float(per)));
    const int i = std::min(int(l.x), per - 1), j = std::min(int(l.y), per - 1);
    const float fx = l.x - float(i), fz = l.y - float(j);
    const std::vector<uint8_t>& v = s->maps[size_t(map)];
    auto at = [&](int a, int b) { return decode(map, v[size_t(b) * kSectorSamples + size_t(a)]); };
    return glm::mix(glm::mix(at(i, j), at(i + 1, j), fx), glm::mix(at(i, j + 1), at(i + 1, j + 1), fx), fz);
}

float TerrainMaps::globalValue(TerrainMap map, glm::vec2 p) const
{
    const Global& g = global();
    switch (map) {
    case TerrainMap::Flow: return g.at(g.flow, p);
    case TerrainMap::WaterDistance: return g.at(g.distance, p);
    case TerrainMap::Moisture: return g.at(g.moisture, p);
    default: return value(map, p); // (slope and shade only exist per sector)
    }
}

ImagePixels TerrainMaps::image(TerrainMap map, glm::vec4 area, int width) const
{
    ImagePixels img;
    img.width = std::max(width, 1);
    img.height = std::max(1, int(std::lround(float(img.width) * (area.w - area.y) / std::max(area.z - area.x, 1e-3f))));
    img.rgba.resize(size_t(img.width) * size_t(img.height) * 4);
    const Global& g = global();
    // Coarse views (more than ~8 m per pixel) read the global pass: no sector work.
    const bool coarse = (area.z - area.x) / float(img.width) > 8.0f;
    for (int y = 0; y < img.height; ++y) {
        for (int x = 0; x < img.width; ++x) {
            // Rows top to bottom = far z to near z (north up, as seen from above).
            const glm::vec2 p(area.x + (float(x) + 0.5f) / float(img.width) * (area.z - area.x),
                              area.w - (float(y) + 0.5f) / float(img.height) * (area.w - area.y));
            float v = coarse ? globalValue(map, p) : value(map, p);
            if (map == TerrainMap::WaterDistance) v = 1.0f - std::sqrt(std::min(v, kMaxDistance) / kMaxDistance); // near = bright
            if (map == TerrainMap::WaterDepth) v = std::sqrt(std::min(v, 8.0f) / 8.0f); // (0..8 m shown)
            v = std::clamp(v, 0.0f, 1.0f);
            // Ramp: dark blue-black -> green -> yellow -> white.
            const glm::vec3 c = v < 0.5f ? glm::mix(glm::vec3(0.05f, 0.05f, 0.12f), glm::vec3(0.2f, 0.65f, 0.3f), v * 2.0f)
                                         : glm::mix(glm::vec3(0.2f, 0.65f, 0.3f), glm::vec3(1.0f, 0.95f, 0.6f), v * 2.0f - 1.0f);
            const bool water = g.at(g.distance, p) < kGlobalCell * 0.5f;
            const glm::vec3 col =
                water && map != TerrainMap::Slope && map != TerrainMap::Shade && map != TerrainMap::WaterDepth ? glm::vec3(0.15f, 0.35f, 0.9f) : c;
            uint8_t* px = &img.rgba[(size_t(y) * size_t(img.width) + size_t(x)) * 4];
            px[0] = uint8_t(col.r * 255.0f);
            px[1] = uint8_t(col.g * 255.0f);
            px[2] = uint8_t(col.b * 255.0f);
            px[3] = 255;
        }
    }
    return img;
}

} // namespace ve
