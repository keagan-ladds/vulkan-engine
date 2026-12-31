#include "ve/world/TerrainMaps.hpp"

#include "ve/assets/AssetManager.hpp"
#include "ve/assets/Cook.hpp"
#include "ve/core/BinaryIO.hpp"
#include "ve/core/Jobs.hpp"
#include "ve/core/Log.hpp"
#include "ve/world/Terrain.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <queue>
#include <regex>
#include <sstream>

namespace ve {

using terrain_maps::kGlobalCell;
using terrain_maps::kMaps;
using terrain_maps::kSectorCell;
using terrain_maps::kSectorSamples;

namespace {

constexpr char kSectorMagic[9] = "VEMAPSEC";
constexpr char kGlobalMagic[9] = "VEMAPGLB";
constexpr char kIndexMagic[9] = "VEMAPIDX";
constexpr float kSector = 256.0f;
constexpr float kMaxDistance = 1024.0f;
constexpr float kMaxDepth = 32.0f; // waterDepth's range (m)
constexpr int kMargin = 8; // sector pass: extra 4 m samples around the chunk (32 m: near horizons, slopes)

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
// Settings
// -----------------------------------------------------------------------------

TerrainMapSettings TerrainMapSettings::fromJson(const nlohmann::json& json)
{
    TerrainMapSettings s;
    const auto number = [&](const char* name, float& value, float low, float high) {
        if (json.is_object() && json.contains(name) && json[name].is_number()) value = std::clamp(json[name].get<float>(), low, high);
    };
    number("riverArea", s.riverArea, 0.0f, 1000.0f);
    number("wetDistance", s.wetDistance, 1.0f, 5000.0f);
    number("rainfall", s.rainfall, 0.0f, 1.0f);
    number("shadeRadius", s.shadeRadius, 0.0f, 1024.0f);
    return s;
}

nlohmann::ordered_json TerrainMapSettings::toJson() const
{
    const auto round = [](float v) { return std::round(double(v) * 1e4) / 1e4; }; // (0.3, not 0.30000001192)
    return {{"riverArea", round(riverArea)}, {"wetDistance", round(wetDistance)}, {"rainfall", round(rainfall)}, {"shadeRadius", round(shadeRadius)}};
}

std::filesystem::path TerrainMapSettings::file(const std::filesystem::path& folder)
{
    const std::filesystem::path baked = folder.parent_path(), world = baked.parent_path() / "world.json";
    std::error_code ec;
    return baked.filename() == "baked" && std::filesystem::exists(world, ec) ? world : folder / "settings.json";
}

TerrainMapSettings TerrainMapSettings::load(const std::filesystem::path& folder)
{
    const std::filesystem::path from = file(folder);
    std::ifstream in(from, std::ios::binary);
    const auto json = nlohmann::json::parse(in, nullptr, false);
    if (!json.is_object()) return {};
    return fromJson(from.filename() == "world.json" ? json.value("maps", nlohmann::json::object()) : json);
}

bool TerrainMapSettings::save(const std::filesystem::path& folder, std::string* error) const
{
    const std::filesystem::path to = file(folder);
    std::string text = toJson().dump();
    if (to.filename() == "world.json") {
        // Only its "maps" changes: the file is written by hand, comments and line breaks included.
        std::ifstream in(to, std::ios::binary);
        std::string world((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        static const std::regex kMember("\"maps\"\\s*:\\s*\\{[^{}]*\\}");
        const std::string member = "\"maps\": " + text;
        if (std::smatch m; std::regex_search(world, m, kMember)) {
            world.replace(size_t(m.position()), size_t(m.length()), member);
        } else {
            const size_t end = world.rfind('}'), last = end == std::string::npos ? end : world.find_last_not_of(" \t\r\n", end - 1);
            if (last == std::string::npos) {
                if (error) *error = to.string() + " isn't a JSON object";
                return false;
            }
            world.insert(last + 1, (world[last] == '{' ? "\n  " : ",\n  ") + member);
        }
        if (!nlohmann::json::accept(world)) {
            if (error) *error = to.string() + ": can't put the settings in";
            return false;
        }
        text = std::move(world);
    } else {
        text += "\n";
        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
    }
    return writeFileReplacing(to, text.data(), text.size(), error);
}

// -----------------------------------------------------------------------------
// The 16 m maps
// -----------------------------------------------------------------------------

struct TerrainMaps::Global {
    int n = 0;                 ///< samples per side
    glm::vec2 origin{0.0f};    ///< world x, z of sample (0, 0)
    std::vector<float> height; ///< m
    std::vector<float> flow;   ///< 0..1
    std::vector<float> distance; ///< m to water
    std::vector<float> moisture; ///< 0..1
    std::vector<uint8_t> water;  ///< 1 = lake or river
    std::vector<uint8_t> drawn;  ///< 1 = in a river or lake of the scene
    float at(const std::vector<float>& v, glm::vec2 p) const
    {
        const glm::vec2 g = glm::clamp((p - origin) / kGlobalCell, glm::vec2(0.0f), glm::vec2(float(n - 1)));
        const int x = std::min(int(g.x), n - 2), z = std::min(int(g.y), n - 2);
        const float fx = g.x - float(x), fz = g.y - float(z);
        auto s = [&](int i, int j) { return v[size_t(j) * size_t(n) + size_t(i)]; };
        return glm::mix(glm::mix(s(x, z), s(x + 1, z), fx), glm::mix(s(x, z + 1), s(x + 1, z + 1), fx), fz);
    }
};

namespace {

constexpr size_t kChunkSize = size_t(kSectorSamples) * kSectorSamples; // samples of one map in a chunk

float decode(TerrainMap map, uint8_t v)
{
    const float t = float(v) / 255.0f;
    return map == TerrainMap::WaterDistance ? t * kMaxDistance : map == TerrainMap::WaterDepth ? t * kMaxDepth : t;
}

uint8_t encode(TerrainMap map, float v)
{
    const float t = map == TerrainMap::WaterDistance ? v / kMaxDistance : map == TerrainMap::WaterDepth ? v / kMaxDepth : v;
    return uint8_t(std::lround(std::clamp(t, 0.0f, 1.0f) * 255.0f));
}

float extentOf(const TerrainData& d) { return float(d.res - 1) * d.cellSize; }

// Heights every 16 m, and where the scene's rivers and lakes are.
template <class Global>
void sampleGround(const TerrainData& d, Global& g)
{
    const float extent = extentOf(d);
    const int n = g.n = int(std::floor(extent / kGlobalCell)) + 1;
    g.origin = d.origin;
    const size_t count = size_t(n) * size_t(n);
    g.height.resize(count);
    jobs::parallelFor(size_t(n), [&](size_t j) {
        for (int i = 0; i < n; ++i)
            g.height[j * size_t(n) + size_t(i)] = d.generateHeight(glm::min(g.origin + glm::vec2(float(i), float(j)) * kGlobalCell, g.origin + glm::vec2(extent)));
    });
    std::vector<uint8_t>& drawn = g.drawn;
    drawn.assign(count, 0);
    // Authored rivers and lakes (WaterBody.hpp): every cell whose centre is
    // in their water, and the cells along every river's course (narrower
    // than a cell, a stream would otherwise slip between the samples).
    if (d.riverCount() > 0 || d.lakeCount() > 0) {
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i) {
                const size_t k = size_t(j) * size_t(n) + size_t(i);
                if (d.waterAt(g.origin + glm::vec2(float(i), float(j)) * kGlobalCell, g.height[k]).wet) drawn[k] = 1;
            }
        for (size_t r = 0; r < d.riverCount(); ++r) {
            const SplinePath* path = d.riverPath(r);
            for (float dist = 0.0f; path && dist <= path->length(); dist += kGlobalCell * 0.5f) {
                const glm::vec3 q = path->at(dist).position;
                const int i = int(std::lround((q.x - g.origin.x) / kGlobalCell)), j = int(std::lround((q.z - g.origin.y) / kGlobalCell));
                if (i >= 0 && j >= 0 && i < n && j < n) drawn[size_t(j) * size_t(n) + size_t(i)] = 1;
            }
        }
    }
}

// Where water goes and stands, and how wet that makes the ground.
template <class Global>
void traceWater(Global& g, const TerrainMapSettings& settings, float waterLevel)
{
    const int n = g.n;
    const size_t count = size_t(n) * size_t(n);
    const std::vector<float>& H = g.height;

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
            if (i == 0 || j == 0 || i == n - 1 || j == n - 1 || H[k] < waterLevel) {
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
    g.flow.resize(count);
    g.water.resize(count);
    const double riverCells = double(std::max(settings.riverArea, 0.0f)) * 1e6 / double(kGlobalCell * kGlobalCell);
    for (size_t k = 0; k < count; ++k) {
        g.flow[k] = std::clamp(float(std::log10(acc[k]) / 5.0), 0.0f, 1.0f); // 1e5 cells = 25.6 km^2
        g.water[k] = (H[k] < waterLevel || acc[k] >= riverCells) ? 1 : 0;
    }
    for (size_t k = 0; k < count; ++k)
        if (g.drawn[k]) g.water[k] = 1;

    // 3. Distance to water (exact Euclidean transform, rows then columns).
    std::vector<double> f(count);
    for (size_t k = 0; k < count; ++k) f[k] = g.water[k] ? 0.0 : 1e20;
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
    g.distance.resize(count);
    g.moisture.resize(count);
    const float rain = std::clamp(settings.rainfall, 0.0f, 1.0f), wet = std::max(settings.wetDistance, 1.0f);
    for (size_t k = 0; k < count; ++k) {
        const float dist = float(std::min(std::sqrt(f[k]) * double(kGlobalCell), double(kMaxDistance)));
        g.distance[k] = dist;
        // 4. Moisture: rain, then the nearness of water and the water flowing through.
        const float near = std::exp(-dist / wet), through = smooth01(0.35f, 0.85f, g.flow[k]) * 0.7f;
        g.moisture[k] = g.water[k] ? 1.0f : std::clamp(rain + (1.0f - rain) * std::max(near, through), 0.0f, 1.0f);
    }
}

// One chunk's maps.
template <class Global>
terrain_maps::Sector bakeChunk(const TerrainData& d, const Global& g, const TerrainMapSettings& settings, int sx, int sz)
{
    const float extent = extentOf(d);
    const glm::vec2 origin = d.origin;
    const glm::vec2 base = origin + glm::vec2(float(sx), float(sz)) * kSector;
    // Heights every 4 m over the sector and a 32 m margin.
    constexpr int S = kSectorSamples + 2 * kMargin;
    std::vector<float> L(size_t(S) * S);
    for (int j = 0; j < S; ++j)
        for (int i = 0; i < S; ++i) {
            const glm::vec2 p = glm::clamp(base + glm::vec2(float(i - kMargin), float(j - kMargin)) * kSectorCell, origin, origin + extent);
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
    const float shadeRadius = std::max(settings.shadeRadius, 0.0f);

    terrain_maps::Sector out;
    out.values.resize(size_t(kMaps) * kChunkSize);
    const auto put = [&](TerrainMap map, size_t k, float v) { out.values[size_t(map) * kChunkSize + k] = encode(map, v); };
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
            put(TerrainMap::Slope, k, 1.0f - n.y);
            put(TerrainMap::Shade, k, 1.0f - sky / 8.0f);
            put(TerrainMap::Flow, k, g.at(g.flow, p));
            put(TerrainMap::WaterDistance, k, g.at(g.distance, p));
            put(TerrainMap::Moisture, k, g.at(g.moisture, p));
            put(TerrainMap::WaterDepth, k, d.waterAt(p, h0).depth);
        }
    }
    out.stamp = hashOf(out.values.data(), out.values.size(), 0x3A95u);
    return out;
}

} // namespace

// -----------------------------------------------------------------------------
// Baking
// -----------------------------------------------------------------------------

std::filesystem::path TerrainMaps::indexFile(const std::filesystem::path& folder) { return folder / "index.vemapi"; }

TerrainMapBake bakeTerrainMaps(const TerrainData& data, const TerrainMapSettings& settings, float waterLevel, const std::filesystem::path& folder,
                               const std::function<bool()>& stop)
{
    TerrainMapBake done;
    std::atomic<bool> stopped{false};
    const auto stopping = [&] {
        if (stop && stop()) stopped = true;
        return stopped.load();
    };
    TerrainMaps::Global g;
    sampleGround(data, g);
    if (!stopping()) traceWater(g, settings, waterLevel);
    const int side = std::max(1, int(std::ceil(extentOf(data) / kSector - 1e-4f)));
    std::vector<uint64_t> stamps(size_t(side) * size_t(side));
    done.chunks = side * side;
    const auto old = TerrainMaps::open(folder);
    const bool sameGrid = old && old->m_sectors.x == side;
    SectorFiles<terrain_maps::Sector> files(folder);
    std::atomic<int> written{0};
    std::mutex mutex;
    // Chunks are worked out first and written after: a bake that is stopped leaves the old files whole.
    std::vector<terrain_maps::Sector> chunks(stamps.size());
    jobs::parallelFor(chunks.size(), [&](size_t i) {
        if (stopping()) return;
        chunks[i] = bakeChunk(data, g, settings, int(i) % side, int(i) / side);
        stamps[i] = chunks[i].stamp;
    });
    if (stopped) {
        done.error = "stopped";
        return done;
    }
    jobs::parallelFor(chunks.size(), [&](size_t i) {
        const int sx = int(i) % side, sz = int(i) / side;
        std::error_code ec;
        if (sameGrid && old->m_stamps[i] == stamps[i] && std::filesystem::exists(files.file(sx, sz), ec)) return;
        std::string error;
        if (terrain_maps::Sector::write(files.file(sx, sz), chunks[i], &error)) {
            ++written;
        } else {
            const std::lock_guard lock(mutex);
            done.error = error;
        }
    });
    done.written = written;
    if (!done.error.empty()) return done;
    BinaryWriter w;
    w.put<int32_t>(g.n);
    w.put(g.origin);
    w.putVector(g.height);
    w.putVector(g.flow);
    w.putVector(g.distance);
    w.putVector(g.moisture);
    w.putVector(g.water);
    w.putVector(g.drawn);
    if (!terrain_cook::writePacked(folder / "global.vemapg", kGlobalMagic, terrain_maps::kVersion, w.data(), &done.error)) return done;
    BinaryWriter index;
    index.put(settings);
    index.put(waterLevel);
    index.put(data.origin);
    index.put(extentOf(data));
    index.put<int32_t>(side);
    index.putVector(stamps);
    terrain_cook::writePacked(TerrainMaps::indexFile(folder), kIndexMagic, terrain_maps::kVersion, index.data(), &done.error);
    return done;
}

// -----------------------------------------------------------------------------
// Reading
// -----------------------------------------------------------------------------

TerrainMaps::~TerrainMaps() = default;

std::shared_ptr<const TerrainMaps> TerrainMaps::open(const std::filesystem::path& folder)
{
    const auto bytes = terrain_cook::readPacked(indexFile(folder), kIndexMagic, terrain_maps::kVersion);
    if (!bytes) return nullptr;
    BinaryReader r(*bytes);
    std::shared_ptr<TerrainMaps> m(new TerrainMaps);
    m->m_settings = r.get<TerrainMapSettings>();
    m->m_waterLevel = r.get<float>();
    m->m_origin = r.get<glm::vec2>();
    m->m_extent = r.get<float>();
    const int side = r.get<int32_t>();
    m->m_stamps = r.getVector<uint64_t>();
    if (!r.ok() || side < 1 || m->m_stamps.size() != size_t(side) * size_t(side)) return nullptr;
    m->m_sectors = {side, side};
    m->m_folder = folder;
    m->m_files = std::make_unique<SectorFiles<terrain_maps::Sector>>(folder);
    return m;
}

const TerrainMaps::Global& TerrainMaps::global() const
{
    std::call_once(m_globalOnce, [this] {
        auto g = std::make_unique<Global>();
        if (const auto bytes = terrain_cook::readPacked(m_folder / "global.vemapg", kGlobalMagic, terrain_maps::kVersion)) {
            BinaryReader r(*bytes);
            g->n = r.get<int32_t>();
            g->origin = r.get<glm::vec2>();
            for (auto* v : {&g->height, &g->flow, &g->distance, &g->moisture}) *v = r.getVector<float>();
            g->water = r.getVector<uint8_t>();
            g->drawn = r.getVector<uint8_t>();
            const size_t count = size_t(std::max(g->n, 0)) * size_t(std::max(g->n, 0));
            bool whole = r.ok() && g->n >= 2 && g->water.size() == count && g->drawn.size() == count;
            for (const auto* v : {&g->height, &g->flow, &g->distance, &g->moisture}) whole = whole && v->size() == count;
            if (!whole) g->n = 0;
        }
        if (g->n == 0) { // (missing: dry, flat ground)
            log::warn("Terrain maps: {} can't be read; bake them again", (m_folder / "global.vemapg").string());
            *g = {};
            g->n = 2;
            g->origin = m_origin;
            g->height = g->flow = g->moisture = std::vector<float>(4, 0.0f);
            g->distance.assign(4, kMaxDistance);
            g->water = g->drawn = std::vector<uint8_t>(4, 0);
        }
        m_global = std::move(g);
    });
    return *m_global;
}

bool TerrainMaps::current(const TerrainData& data, const TerrainMapSettings& settings, float waterLevel) const
{
    if (!(settings == m_settings) || waterLevel != m_waterLevel || data.origin != m_origin || extentOf(data) != m_extent) return false;
    const Global& baked = global();
    Global now;
    sampleGround(data, now);
    if (now.n != baked.n || now.drawn != baked.drawn) return false;
    for (size_t i = 0; i < now.height.size(); ++i)
        if (std::abs(now.height[i] - baked.height[i]) > 0.25f) return false;
    return true;
}

uint64_t TerrainMaps::areaStamp(glm::vec4 area) const
{
    const auto chunk = [&](float v, float origin) { return std::clamp(int(std::floor((v - origin) / kSector)), 0, m_sectors.x - 1); };
    uint64_t h = 0x3A95u;
    for (int z = chunk(area.y, m_origin.y); z <= chunk(area.w, m_origin.y); ++z)
        for (int x = chunk(area.x, m_origin.x); x <= chunk(area.z, m_origin.x); ++x) h = hashOf(m_stamps[size_t(z) * size_t(m_sectors.x) + size_t(x)], h);
    return h == 0 ? 1 : h;
}

float TerrainMaps::value(TerrainMap map, glm::vec2 p) const
{
    const glm::vec2 u = (p - m_origin) / kSectorCell; // in 4 m samples
    const int per = kSectorSamples - 1;
    const int sx = std::clamp(int(std::floor(u.x / float(per))), 0, m_sectors.x - 1);
    const int sz = std::clamp(int(std::floor(u.y / float(per))), 0, m_sectors.y - 1);
    const auto s = m_files->get(sx, sz);
    if (!s) {
        log::warnOnce("Terrain maps: a chunk is missing in " + m_folder.string() + "; bake them again");
        return 0.0f;
    }
    const glm::vec2 l = glm::clamp(u - glm::vec2(float(sx * per), float(sz * per)), glm::vec2(0.0f), glm::vec2(float(per)));
    const int i = std::min(int(l.x), per - 1), j = std::min(int(l.y), per - 1);
    const float fx = l.x - float(i), fz = l.y - float(j);
    const uint8_t* v = &s->values[size_t(map) * kChunkSize];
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
