#include "ve/world/WorldStreamer.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/TerrainSpline.hpp"
#include "ve/world/WaterBody.hpp"

#include "ve/assets/AssetManager.hpp"
#include "ve/assets/DataAsset.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/FileSystem.hpp"
#include "ve/core/Log.hpp"
#include "ve/core/Profiler.hpp"
#include "ve/core/Strings.hpp"
#include "ve/physics/Physics.hpp"
#include "ve/render/Material.hpp"
#include "ve/render/Mesh.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/render/Texture.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/ui/Gui.hpp"
#include "ve/ui/UiLayer.hpp"
#include "ve/world/Noise.hpp"
#include "ve/world/TerrainLod.hpp"
#include "ve/world/TerrainPlants.hpp"
#include "ve/world/Vegetation.hpp"

#include <imgui.h>
#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <sstream>
#include <atomic>
#include <filesystem>
#include <chrono>
#include <cmath>
#include <functional>
#include <unordered_set>

namespace ve {

namespace {
float smooth(float e0, float e1, float x) { return glm::smoothstep(e0, e1, x); }
glm::vec3 vec3From(const Json& j, glm::vec3 fallback) { return detail::vecFromJson(j, fallback); }
} // namespace

// -----------------------------------------------------------------------------
// TerrainData
// -----------------------------------------------------------------------------

namespace {

std::atomic<uint64_t> g_terrainUid{1};

constexpr int kTileSamples = TerrainData::kTileCells + 1; // per tile side (neighbours share their border)

int floorDiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

// "Desert:1, Savannah:2" -> names with their pixel values (entries without a number are left out).
std::vector<std::pair<std::string, int>> parseBiomeMapNames(const std::string& text)
{
    std::vector<std::pair<std::string, int>> out;
    std::stringstream ss(text);
    for (std::string part; std::getline(ss, part, ',');) {
        const size_t colon = part.rfind(':');
        if (colon == std::string::npos) continue;
        const size_t a = part.find_first_not_of(" \t"), b = part.find_last_not_of(" \t", colon == 0 ? 0 : colon - 1);
        if (a == std::string::npos || b == std::string::npos || a >= colon) continue;
        try {
            out.push_back({part.substr(a, b - a + 1), std::stoi(part.substr(colon + 1))});
        } catch (const std::exception&) {
        }
    }
    return out;
}

} // namespace

// -----------------------------------------------------------------------------
// TerrainEdits
// -----------------------------------------------------------------------------

float TerrainEdits::height(int gi, int gj) const
{
    if (tiles.empty()) return 0.0f;
    const int tx = floorDiv(gi, kTile), tz = floorDiv(gj, kTile);
    const auto it = tiles.find(key(tx, tz));
    if (it == tiles.end()) return 0.0f;
    return it->second->height[size_t(gj - tz * kTile) * kSide + size_t(gi - tx * kTile)];
}

void TerrainEdits::paint(int gi, int gj, int& biome, float& strength) const
{
    biome = -1;
    strength = 0.0f;
    if (tiles.empty()) return;
    const int tx = floorDiv(gi, kTile), tz = floorDiv(gj, kTile);
    const auto it = tiles.find(key(tx, tz));
    if (it == tiles.end()) return;
    const size_t k = size_t(gj - tz * kTile) * kSide + size_t(gi - tx * kTile);
    if (it->second->biome[k] == 255 || it->second->paint[k] == 0) return;
    biome = it->second->biome[k];
    strength = float(it->second->paint[k]) / 255.0f;
}

TerrainData::TerrainData(const TerrainShape& shape, glm::vec3 centre, std::vector<TerrainBiome> biomes,
                         std::vector<std::pair<glm::vec3, TerrainStampShape>> stamps, size_t cacheBytes, TerrainEdits edits,
                         TerrainOverlays overlays)
    : m_shape(shape), m_centre(centre), m_biomes(std::move(biomes)), m_edits(std::move(edits)), m_uid(g_terrainUid++)
{
    cellSize = std::max(shape.cellSize, 0.1f);
    res = std::max(2, int(std::round(shape.size / cellSize)) + 1);
    m_half = (res - 1) / 2;
    origin = glm::vec2(centre.x, centre.z) - glm::vec2(float(res - 1) * cellSize * 0.5f);
    for (const auto& b : m_biomes) biomeNames.push_back(b.name);
    if (biomeNames.empty()) biomeNames.push_back("Default");
    if (shape.biomeMapData) {
        m_biomeMapIndex.assign(256, -1);
        for (const auto& [name, value] : parseBiomeMapNames(shape.biomeMapNames))
            if (value >= 0 && value < 256) m_biomeMapIndex[size_t(value)] = biomeIndex(name);
    }
    for (auto& [pos, st] : stamps) {
        const int biome = st.biome.empty() ? -1 : biomeIndex(st.biome);
        m_stamps.push_back({pos, std::move(st), biome});
    }
    // Rivers and lakes (TerrainWater.cpp): profiles solved over the generator
    // and edits; they carve before roads.
    buildWater(overlays);
    // Road splines, after the stamps, edits and water are in place (their
    // height profiles sample the ground without roads: a road across a river
    // dips into its bed, a ford).
    for (auto& [path, s] : overlays.roads) {
        if (!path || path->empty()) continue;
        RoadSpline r;
        r.path = std::move(path);
        r.s = std::move(s);
        r.biome = r.s.biome.empty() ? -1 : biomeIndex(r.s.biome);
        const float half = 0.5f * std::max(r.s.width, 0.0f) * r.path->maxWidth();
        r.reach = half + std::max({r.s.falloff, r.s.biome.empty() ? 0.0f : r.s.biomeFalloff, 0.01f}) + cellSize;
        if (r.s.flatten && r.s.followGround) {
            // The ground along the road, smoothed: two passes of a box filter
            // (about a triangle filter `smoothing` metres wide).
            const size_t n = size_t(std::ceil(r.path->length() / kProfileStep)) + 1;
            std::vector<float> g(n);
            std::vector<bool> met(m_rivers.size(), false); // rivers that may have shaped the ground along it
            for (size_t i = 0; i < n; ++i) {
                const glm::vec3 q = r.path->at(float(i) * kProfileStep).position;
                g[i] = groundBeforeRoads({q.x, q.z});
                r.groundHash = groundHash({q.x, q.z}, r.groundHash);
                for (size_t k = 0; k < m_rivers.size(); ++k) {
                    const glm::vec4& b = m_rivers[k].box;
                    if (q.x >= b.x && q.x <= b.z && q.z >= b.y && q.z <= b.w) met[k] = true;
                }
            }
            for (size_t k = 0; k < m_rivers.size(); ++k)
                if (met[k] && m_rivers[k].groundHash != 0) r.groundHash = terrain_cook::hashBytes(&m_rivers[k].groundHash, sizeof(uint64_t), r.groundHash);
            const int radius = std::max(0, int(r.s.smoothing * 0.25f / kProfileStep));
            for (int pass = 0; pass < 2 && radius > 0; ++pass) {
                std::vector<float> out(n);
                for (size_t i = 0; i < n; ++i) {
                    float sum = 0.0f;
                    int count = 0;
                    for (int k = -radius; k <= radius; ++k) {
                        long j = long(i) + k;
                        if (r.path->closed()) j = ((j % long(n - 1)) + long(n - 1)) % long(n - 1);
                        else j = std::clamp(j, 0L, long(n) - 1);
                        sum += g[size_t(j)];
                        ++count;
                    }
                    out[i] = sum / float(count);
                }
                g = std::move(out);
            }
            r.profile = std::move(g);
        }
        m_roads.push_back(std::move(r));
    }
    // Sub-biomes and the areas laying them.
    m_subBiomes = std::move(overlays.subBiomes);
    for (size_t i = 0; i < m_subBiomes.size(); ++i) {
        const TerrainSubBiome& sb = m_subBiomes[i];
        SubBiomeRules rules;
        if (!sb.parent.empty())
            if (rules.parent = biomeIndex(sb.parent); rules.parent < 0) rules.parent = -2;
        const auto take = [](const std::vector<SubBiomePlant>& from, std::vector<PlantRule>& to) {
            for (const SubBiomePlant& p : from)
                to.push_back({p.type == "*" ? p.type : std::filesystem::path(p.type).stem().string(), p.type == "*" || p.amount == SubBiomePlant::Amount::Times,
                              std::max(p.density, 0.0f), std::max(p.height, 0.0f)});
        };
        take(sb.foliage, rules.foliage);
        take(sb.grass, rules.grass);
        m_subBiomeRules.push_back(std::move(rules));
        if (sb.ownGround) m_groundSubBiomes.push_back(int(i));
        m_subBiomesPlaced |= sb.coverage > 0.0f;
    }
    resolveWaterPaint();
    for (TerrainOverlays::Mask& m : overlays.masks) {
        const int index = m.shape.subBiome.empty() ? -1 : subBiomeIndex(m.shape.subBiome);
        const int biome = m.shape.biome.empty() ? -1 : biomeIndex(m.shape.biome);
        if (m.path && m.path->empty()) continue;
        const float reach = (m.path ? 0.5f * std::max(m.shape.width, 0.0f) * m.path->maxWidth() : std::max(m.shape.radius, 0.0f)) +
                            std::max(m.shape.falloff, 0.01f);
        if (biome >= 0) m_biomeMasks.push_back({m, biome, reach});
        if (index >= 0) m_masks.push_back({std::move(m), index, reach}); // (-1, an unknown name: the Terrain logs it)
    }
    const size_t tileBytes = size_t(kTileSamples) * kTileSamples * sizeof(float) * (1 + biomeNames.size());
    m_maxTiles = std::max<size_t>(16, cacheBytes / tileBytes);
}

float TerrainStampShape::reach() const
{
    const float shape = mode == Mode::Image ? std::max(imageSize, 0.0f) * 0.70711f : radius + falloff; // (its corners, however it is turned)
    return std::max(shape, biome.empty() ? 0.0f : biomeRadius + biomeFalloff);
}

float TerrainStampShape::imageHeight(glm::vec2 offset) const
{
    if (!imageData || imageSize <= 0.0f) return 0.0f;
    // Into the object's own axes: R_y(yaw) takes its (x, z) to (c x + s z, -s x + c z).
    const float c = std::cos(yaw), s = std::sin(yaw);
    const glm::vec2 local(c * offset.x - s * offset.y, s * offset.x + c * offset.y);
    const float edge = 0.5f * imageSize - std::max(std::abs(local.x), std::abs(local.y)); // m inside the image
    if (edge <= 0.0f) return 0.0f;
    const float w = falloff > 0.0f ? smooth(0.0f, falloff, edge) : 1.0f;
    return w * height * imageData->sample(local.x / imageSize + 0.5f, local.y / imageSize + 0.5f);
}

float TerrainHeightmap::sample(float u, float v) const
{
    if (width <= 0 || height <= 0) return 0.0f;
    const float x = std::clamp(u, 0.0f, 1.0f) * float(width - 1), z = std::clamp(v, 0.0f, 1.0f) * float(height - 1);
    const int x0 = std::min(int(x), width - 1), z0 = std::min(int(z), height - 1);
    const int x1 = std::min(x0 + 1, width - 1), z1 = std::min(z0 + 1, height - 1);
    const float fx = x - float(x0), fz = z - float(z0);
    auto at = [&](int i, int j) { return float(samples[size_t(j) * size_t(width) + size_t(i)]) / 65535.0f; };
    return glm::mix(glm::mix(at(x0, z0), at(x1, z0), fx), glm::mix(at(x0, z1), at(x1, z1), fx), fz);
}

uint64_t TerrainHeightmap::areaHash(glm::ivec2 lo, glm::ivec2 hi) const
{
    if (width <= 0 || height <= 0) return 0;
    const glm::ivec2 last(width - 1, height - 1);
    lo = glm::clamp(lo, glm::ivec2(0), last);
    hi = glm::clamp(hi, lo, last);
    const std::array<int, 4> area{lo.x, lo.y, hi.x, hi.y};
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_areaHashes.find(area); it != m_areaHashes.end()) return it->second;
    }
    const int size[2] = {width, height};
    uint64_t h = terrain_cook::hashBytes(area.data(), sizeof(area), terrain_cook::hashBytes(size, sizeof(size)));
    for (int z = lo.y; z <= hi.y; ++z)
        h = terrain_cook::hashBytes(&samples[size_t(z) * size_t(width) + size_t(lo.x)], size_t(hi.x - lo.x + 1) * sizeof(uint16_t), h);
    std::lock_guard lock(m_mutex);
    m_areaHashes[area] = h;
    return h;
}

uint64_t TerrainHeightmap::sampleHash(float u, float v, uint64_t h) const
{
    if (width <= 0 || height <= 0) return h;
    // (the four samples of sample())
    const int x0 = std::min(int(std::clamp(u, 0.0f, 1.0f) * float(width - 1)), width - 1);
    const int z0 = std::min(int(std::clamp(v, 0.0f, 1.0f) * float(height - 1)), height - 1);
    const int x1 = std::min(x0 + 1, width - 1), z1 = std::min(z0 + 1, height - 1);
    auto at = [&](int i, int j) { return samples[size_t(j) * size_t(width) + size_t(i)]; };
    const uint16_t read[4] = {at(x0, z0), at(x1, z0), at(x0, z1), at(x1, z1)};
    return terrain_cook::hashBytes(read, sizeof(read), h);
}

std::shared_ptr<const TerrainHeightmap> TerrainHeightmap::load(const std::string& path)
{
    const std::filesystem::path file = Engine::get().assets().resolve(path);
    const auto bytes = vfs::read(file);
    if (!bytes || bytes->empty()) throw std::runtime_error("can't read " + path);
    auto hm = std::make_shared<TerrainHeightmap>();
    std::string ext = file.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (ext == ".r16" || ext == ".raw") {
        // Raw little-endian 16-bit, square (what Gaea / World Machine / Houdini export as "r16").
        const size_t count = bytes->size() / 2;
        const auto side = int(std::lround(std::sqrt(double(count))));
        if (side < 2 || size_t(side) * size_t(side) != count) throw std::runtime_error(path + ": not a square 16-bit raw heightmap");
        hm->width = hm->height = side;
        hm->samples.resize(count);
        for (size_t i = 0; i < count; ++i) hm->samples[i] = uint16_t((*bytes)[2 * i] | ((*bytes)[2 * i + 1] << 8));
    } else {
        int w = 0, h = 0, channels = 0;
        stbi_us* px = stbi_load_16_from_memory(bytes->data(), int(bytes->size()), &w, &h, &channels, 1); // (8-bit images are widened)
        if (!px) throw std::runtime_error(path + ": " + (stbi_failure_reason() ? stbi_failure_reason() : "can't decode"));
        hm->width = w;
        hm->height = h;
        hm->samples.assign(px, px + size_t(w) * size_t(h));
        stbi_image_free(px);
    }
    const int size[2] = {hm->width, hm->height};
    hm->hash = terrain_cook::hashBytes(hm->samples.data(), hm->samples.size() * sizeof(uint16_t), terrain_cook::hashBytes(size, sizeof(size)));
    return hm;
}

float TerrainData::generateHeight(glm::vec2 p) const
{
    const float ground = groundBeforeRoads(p);
    float h = ground;
    // Roads over everything (inside their width they win over brush edits too).
    for (const RoadSpline& r : m_roads) {
        if (!r.s.flatten) continue;
        const glm::vec3 lo = r.path->boundsMin(), hi = r.path->boundsMax();
        if (p.x < lo.x - r.reach || p.x > hi.x + r.reach || p.y < lo.z - r.reach || p.y > hi.z + r.reach) continue;
        const SplinePath::Closest c = r.path->closest({p.x, 0.0f, p.y}, r.reach, true);
        if (!std::isfinite(c.separation)) continue;
        const float half = 0.5f * std::max(r.s.width, 0.0f) * c.width;
        const float w = 1.0f - smooth(half, half + std::max(r.s.falloff, 0.01f), c.separation);
        if (w <= 0.0f) continue;
        h = glm::mix(h, fordHeight(p, ground, roadHeight(r, c)), w);
    }
    return h;
}

int TerrainData::subBiomeIndex(const std::string& name) const
{
    for (size_t i = 0; i < m_subBiomes.size(); ++i)
        if (m_subBiomes[i].name == name) return int(i);
    return -1;
}

float TerrainData::maskWeight(const MaskArea& a, glm::vec2 p) const
{
    const TerrainMaskShape& s = a.m.shape;
    const float falloff = std::max(s.falloff, 0.01f);
    float dist, inner;
    if (a.m.path) {
        const glm::vec3 lo = a.m.path->boundsMin(), hi = a.m.path->boundsMax();
        if (p.x < lo.x - a.reach || p.x > hi.x + a.reach || p.y < lo.z - a.reach || p.y > hi.z + a.reach) return 0.0f;
        const SplinePath::Closest c = a.m.path->closest({p.x, 0.0f, p.y}, a.reach, true);
        if (!std::isfinite(c.separation)) return 0.0f;
        dist = c.separation;
        inner = 0.5f * std::max(s.width, 0.0f) * c.width;
    } else {
        dist = glm::length(p - a.m.centre);
        inner = std::max(s.radius, 0.0f);
    }
    return std::clamp(s.strength, 0.0f, 1.0f) * (1.0f - smooth(inner, inner + falloff, dist));
}

float TerrainPlacement::weight(glm::vec2 p, float h, float slope) const
{
    if (coverage <= 0.0f) return 0.0f;
    float r = smooth(minHeight - 0.5f, minHeight + 0.5f, h) * (1.0f - smooth(maxHeight - 0.5f, maxHeight + 0.5f, h)) *
              (1.0f - smooth(maxSlope - 0.05f, maxSlope + 0.05f, slope));
    if (coverageFrequency > 0.0f && coverage < 1.0f) {
        const float nz = noise::fbm(p * coverageFrequency, 3, static_cast<uint32_t>(coverageSeed));
        r *= smooth(1.0f - coverage - 0.05f, 1.0f - coverage + 0.05f, nz);
    }
    return r;
}

float TerrainData::laidWeight(int index, glm::vec2 p) const
{
    float w = 0.0f;
    for (const MaskArea& a : m_masks)
        if (a.index == index) w = std::max(w, maskWeight(a, p));
    if (m_waterSubBiomes) w = std::max(w, waterSubBiomeWeight(index, p));
    return w;
}

float TerrainData::subBiomeWeight(int index, glm::vec2 p, float h, float slope, const float* biomes) const
{
    const int parent = m_subBiomeRules[size_t(index)].parent;
    const float in = parent == -1 ? 1.0f : parent < 0 ? 0.0f : biomes[parent];
    if (in <= 0.0f) return 0.0f;
    return in * std::max(laidWeight(index, p), m_subBiomes[size_t(index)].weight(p, h, slope));
}

float TerrainData::subBiomeWeight(int index, float x, float z) const
{
    if (index < 0 || size_t(index) >= m_subBiomes.size()) return 0.0f;
    const int parent = m_subBiomeRules[size_t(index)].parent;
    if (parent == -2) return 0.0f;
    float w = laidWeight(index, {x, z});
    const TerrainSubBiome& s = m_subBiomes[size_t(index)];
    if (s.coverage > 0.0f && w < 1.0f) w = std::max(w, s.weight({x, z}, height(x, z), 1.0f - normal(x, z).y));
    return w > 0.0f && parent >= 0 ? w * biomeWeight(parent, x, z) : w;
}

const TerrainData::PlantRule* TerrainData::ruleFor(const std::vector<PlantRule>& rules, const std::string& layer)
{
    const PlantRule* others = nullptr;
    for (const PlantRule& r : rules) {
        if (r.layer == layer) return &r;
        if (r.layer == "*") others = &r;
    }
    return others;
}

float TerrainData::foliageDensity(const std::string& layer, glm::vec2 p, float density) const
{
    const float keep = m_waterClears ? waterKeep(p, false) : 1.0f;
    if (keep <= 0.0f) return 0.0f;
    if (subBiomesLie())
        for (size_t i = 0; i < m_subBiomes.size(); ++i) {
            const PlantRule* r = ruleFor(m_subBiomeRules[i].foliage, layer);
            if (!r || (r->times && density <= 0.0f)) continue;
            const float w = subBiomeWeight(int(i), p.x, p.y);
            if (w > 0.0f) density = glm::mix(density, r->times ? density * r->density : r->density, w);
        }
    return density * keep;
}

glm::vec2 TerrainData::grassDensity(const std::string& layer, glm::vec2 p, float density, bool inWater) const
{
    const float keep = m_waterClears && !inWater ? waterKeep(p, true) : 1.0f;
    if (keep <= 0.0f) return {0.0f, 1.0f};
    float taller = 1.0f;
    if (subBiomesLie())
        for (size_t i = 0; i < m_subBiomes.size(); ++i) {
            const PlantRule* r = ruleFor(m_subBiomeRules[i].grass, layer);
            if (!r || (r->times && density <= 0.0f)) continue;
            const float w = subBiomeWeight(int(i), p.x, p.y);
            if (w <= 0.0f) continue;
            density = glm::mix(density, r->times ? density * r->density : r->density, w);
            taller *= glm::mix(1.0f, r->height, w);
        }
    return {density * keep, taller};
}

namespace {

Json plantsToJson(const std::vector<BiomePlant>& list)
{
    Json a = Json::array();
    for (const BiomePlant& p : list) a.push_back({{"type", p.type}, {"density", p.density}});
    return a;
}

std::vector<BiomePlant> plantsFromJson(const Json& a)
{
    std::vector<BiomePlant> out;
    if (!a.is_array()) return out;
    for (const Json& e : a) {
        BiomePlant p;
        if (e.is_string()) {
            p.type = e.get<std::string>();
        } else if (e.is_object()) {
            p.type = e.value("type", std::string());
            p.density = e.value("density", 1.0f);
        }
        if (!p.type.empty()) out.push_back(std::move(p));
    }
    return out;
}

} // namespace

Json subBiomeToJson(const TerrainSubBiome& s)
{
    Json j = Json::object();
    if (const TypeInfo* t = TypeRegistry::get().find("TerrainSubBiome")) j = SceneSerializer::serializeFields(*t, &s);
    if (s.material.textured()) j["material"] = Terrain::materialJson(s.material);
    const auto plants = [](const std::vector<SubBiomePlant>& list, bool grass) {
        Json a = Json::array();
        for (const SubBiomePlant& p : list) {
            Json e = {{"type", p.type}, {p.amount == SubBiomePlant::Amount::Times || p.type == "*" ? "times" : "density", p.density}};
            if (grass && p.height != 1.0f) e["height"] = p.height;
            a.push_back(std::move(e));
        }
        return a;
    };
    if (!s.foliage.empty()) j["foliage"] = plants(s.foliage, false);
    if (!s.grass.empty()) j["grass"] = plants(s.grass, true);
    return j;
}

TerrainSubBiome subBiomeFromJson(const Json& j, const std::string& fallbackName)
{
    using Amount = SubBiomePlant::Amount;
    TerrainSubBiome s;
    s.name = fallbackName;
    if (!j.is_object()) return s;
    if (const TypeInfo* t = TypeRegistry::get().find("TerrainSubBiome")) SceneSerializer::applyFields(*t, &s, j);
    if (!j.contains("color2")) s.color2 = s.color;
    s.material = Terrain::materialFromJson(j.value("material", Json()));
    const auto plants = [&](const char* key) {
        std::vector<SubBiomePlant> out;
        const auto list = j.find(key);
        if (list == j.end() || !list->is_array()) return out;
        for (const Json& e : *list) {
            if (!e.is_object()) continue;
            SubBiomePlant p;
            p.type = e.value("type", std::string());
            p.amount = e.contains("times") || p.type == "*" ? Amount::Times : Amount::Set;
            p.density = e.value(e.contains("times") ? "times" : "density", 1.0f);
            p.height = e.value("height", 1.0f);
            if (!p.type.empty()) out.push_back(std::move(p));
        }
        return out;
    };
    s.foliage = plants("foliage");
    s.grass = plants("grass");
    // Files from before plants had entries: a factor for all ("foliage", "grass", "grassHeight"),
    // factors by layer name ("layers"), and densities on top of the biome's ("extraFoliage", "extraGrass").
    const auto number = [&](const char* key) { const auto v = j.find(key); return v != j.end() && v->is_number() ? v->get<float>() : 1.0f; };
    const float height = number("grassHeight");
    const auto extra = [&](const char* key, std::vector<SubBiomePlant>& to, float taller) {
        for (const BiomePlant& p : plantsFromJson(j.value(key, Json()))) to.push_back({p.type, Amount::Set, std::max(p.density, 0.0f), taller});
    };
    extra("extraFoliage", s.foliage, 1.0f);
    extra("extraGrass", s.grass, height);
    if (const auto layers = j.find("layers"); layers != j.end() && layers->is_string())
        for (const auto& [name, k] : parseNameValues(layers->get<std::string>())) s.foliage.push_back({"foliage/" + name + ".foliage", Amount::Times, k, 1.0f});
    if (const float k = number("foliage"); k != 1.0f) s.foliage.push_back({"*", Amount::Times, k, 1.0f});
    if (const float k = number("grass"); k != 1.0f || height != 1.0f) s.grass.push_back({"*", Amount::Times, k, height});
    return s;
}

TerrainSubBiome loadSubBiomeAsset(const std::string& path)
{
    TerrainSubBiome s = subBiomeFromJson(*DataAssets::get(path), std::filesystem::path(path).stem().string());
    s.asset = path;
    return s;
}

float TerrainData::roadHeight(const RoadSpline& r, const SplinePath::Closest& c) const
{
    if (r.profile.empty()) return c.position.y + r.s.heightOffset;
    const float u = std::max(c.distance, 0.0f) / kProfileStep;
    const size_t i = std::min(size_t(u), r.profile.size() - 1), j = std::min(i + 1, r.profile.size() - 1);
    return glm::mix(r.profile[i], r.profile[j], u - float(size_t(u))) + r.s.heightOffset;
}

float TerrainData::editHeight(glm::vec2 p) const
{
    if (m_edits.empty()) return 0.0f;
    const glm::vec2 u = (p - origin) / cellSize;
    const int i = int(std::floor(u.x)), j = int(std::floor(u.y));
    const float fx = u.x - float(i), fz = u.y - float(j);
    const int gi = i - m_half, gj = j - m_half;
    const float h00 = m_edits.height(gi, gj), h10 = m_edits.height(gi + 1, gj);
    const float h01 = m_edits.height(gi, gj + 1), h11 = m_edits.height(gi + 1, gj + 1);
    return glm::mix(glm::mix(h00, h10, fx), glm::mix(h01, h11, fx), fz);
}

glm::vec4 TerrainData::editReach(glm::vec4 area) const
{
    glm::vec4 out = area;
    auto grow = [&](const glm::vec4& b) {
        out = glm::vec4(glm::min(glm::vec2(out), glm::vec2(b.x, b.y)), glm::max(glm::vec2(out.z, out.w), glm::vec2(b.z, b.w)));
    };
    // A river's water surface follows the ground along its whole length, and
    // rivers that meet it follow its surface: an edit under any river can
    // change every river.
    for (const RiverData& r : m_rivers)
        if (r.box.x <= area.z && r.box.z >= area.x && r.box.y <= area.w && r.box.w >= area.y) {
            for (const RiverData& o : m_rivers) grow(o.box);
            break;
        }
    for (const RoadSpline& r : m_roads) {
        if (!r.s.flatten || !r.s.followGround) continue;
        const glm::vec3 lo = r.path->boundsMin() - r.reach, hi = r.path->boundsMax() + r.reach;
        if (lo.x > area.z || hi.x < area.x || lo.z > area.w || hi.z < area.y) continue;
        out = glm::vec4(glm::min(glm::vec2(out), glm::vec2(lo.x, lo.z)), glm::max(glm::vec2(out.z, out.w), glm::vec2(hi.x, hi.z)));
    }
    return out;
}

void TerrainData::adoptTiles(const TerrainData& old, glm::vec4 changed)
{
    if (old.res != res || old.cellSize != cellSize || old.origin != origin || old.biomeNames != biomeNames) return;
    // Biome weights depend on the slope, which reaches one sample further.
    const float margin = 2.0f * cellSize, tileSize = float(kTileCells) * cellSize;
    std::scoped_lock lock(m_mutex, old.m_mutex);
    // With cooked sectors, whole sectors are kept or not: a sector reads its
    // file or generates (m_sectorReads), the same for all its tiles, and the
    // new snapshot may decide differently for a changed sector (its file may
    // have been cooked meanwhile), so none of a changed sector's tiles carry over.
    const bool bySector = cookable() && m_tilesPerSector == old.m_tilesPerSector;
    auto sectorTouched = [&](int sx, int sz) {
        const glm::vec4 b = sectorBounds(sx, sz);
        return b.x - margin <= changed.z && b.z + margin >= changed.x && b.y - margin <= changed.w && b.w + margin >= changed.y;
    };
    for (const auto& [key, cached] : old.m_tiles) {
        const glm::ivec2 t = terrainTileCoords(key);
        const glm::vec2 lo = origin + glm::vec2(t) * tileSize;
        bool touched = lo.x - margin <= changed.z && lo.x + tileSize + margin >= changed.x &&
                       lo.y - margin <= changed.w && lo.y + tileSize + margin >= changed.y;
        if (bySector) touched = touched || sectorTouched(t.x / m_tilesPerSector, t.y / m_tilesPerSector);
        if (!touched) m_tiles.emplace(key, Cached{cached.tile, cached.lastUse});
    }
    m_clock = old.m_clock;
    // The adopted tiles came from the old snapshot's sector modes: keep those
    // (outside the change the sector stamps are the same).
    if (bySector)
        for (const auto& [key, reads] : old.m_sectorReads) {
            const glm::ivec2 sc = terrainTileCoords(key);
            if (!sectorTouched(sc.x, sc.y)) m_sectorReads.emplace(key, reads);
        }
}

glm::vec2 TerrainData::heightmapUv(glm::vec2 p) const
{
    return (p - (glm::vec2(m_centre.x, m_centre.z) - 0.5f * m_shape.size)) / std::max(m_shape.size, 1e-3f);
}

uint64_t TerrainData::groundHash(glm::vec2 p, uint64_t h) const
{
    if (m_shape.heightmapData) {
        const glm::vec2 uv = heightmapUv(p);
        h = m_shape.heightmapData->sampleHash(uv.x, uv.y, h);
    }
    if (m_edits.empty()) return h;
    // The four samples editHeight() reads, where any is edited.
    const glm::ivec2 g = glm::ivec2(glm::floor((p - origin) / cellSize)) - m_half;
    const float edits[4] = {m_edits.height(g.x, g.y), m_edits.height(g.x + 1, g.y), m_edits.height(g.x, g.y + 1), m_edits.height(g.x + 1, g.y + 1)};
    if (edits[0] == 0.0f && edits[1] == 0.0f && edits[2] == 0.0f && edits[3] == 0.0f) return h;
    h = terrain_cook::hashBytes(&g, sizeof(g), h);
    return terrain_cook::hashBytes(edits, sizeof(edits), h);
}

glm::vec2 TerrainData::biomeMapReach() const
{
    const TerrainHeightmap& map = *m_shape.biomeMapData;
    const glm::vec2 last(float(map.width - 1), float(map.height - 1));
    return glm::clamp(0.5f * m_shape.biomeMapBlend * last / (float(res - 1) * cellSize), glm::vec2(1.0f), glm::vec2(16.0f));
}

uint64_t TerrainData::imagesHash(glm::vec4 area, uint64_t h) const
{
    // `lo` and `hi`: the area across the image, 0..1. The sample after `hi` counts too: reading interpolates.
    auto add = [&](const TerrainHeightmap& image, glm::vec2 lo, glm::vec2 hi, glm::vec2 reach) {
        const glm::vec2 last(float(image.width - 1), float(image.height - 1));
        const glm::ivec2 from(glm::floor(glm::clamp(lo, 0.0f, 1.0f) * last - reach)), to(glm::floor(glm::clamp(hi, 0.0f, 1.0f) * last + reach));
        const uint64_t part = image.areaHash(from, to + 1);
        h = terrain_cook::hashBytes(&part, sizeof(part), h);
    };
    const glm::vec2 lo(area.x, area.y), hi(area.z, area.w);
    if (m_shape.heightmapData) add(*m_shape.heightmapData, heightmapUv(lo), heightmapUv(hi), glm::vec2(0.0f));
    if (m_shape.biomeMapData) {
        const float extent = float(res - 1) * cellSize;
        add(*m_shape.biomeMapData, (lo - origin) / extent, (hi - origin) / extent, biomeMapReach());
    }
    return h;
}

float TerrainData::baseHeight(glm::vec2 p) const
{
    const TerrainShape& t = m_shape;
    const auto seedU = static_cast<uint32_t>(t.seed);
    const float hills = (noise::fbm(p * t.noiseFrequency, t.noiseOctaves, seedU) - 0.5f) * t.noiseAmplitude +
                        std::sin(p.x * t.waves.y) * std::cos(p.y * t.waves.z) * t.waves.x;
    float h = t.baseHeight + hills;
    if (t.heightmapData) {
        // Imported heights over the terrain's extent (+ optional procedural detail).
        const glm::vec2 uv = heightmapUv(p);
        h = glm::mix(t.heightRange.x, t.heightRange.y, t.heightmapData->sample(uv.x, uv.y)) + hills * t.proceduralOnHeightmap;
    }
    for (const Stamp& st : m_stamps) {
        const TerrainStampShape& s = st.s;
        if (s.mode == TerrainStampShape::Mode::Image) {
            h += s.imageHeight(p - glm::vec2(st.pos.x, st.pos.z));
            continue;
        }
        const float dist = glm::length(p - glm::vec2(st.pos.x, st.pos.z));
        const float w = 1.0f - smooth(s.radius, s.radius + std::max(s.falloff, 0.01f), dist);
        if (w <= 0.0f) continue;
        if (s.mode == TerrainStampShape::Mode::Flatten) {
            float target = st.pos.y;
            if (s.noiseAmplitude != 0.0f)
                target += noise::fbm(p * s.noiseFrequency, 3, static_cast<uint32_t>(s.noiseSeed)) * s.noiseAmplitude;
            h = glm::mix(h, target, w);
        } else {
            float add = std::pow(w, std::max(s.exponent, 0.01f)) * s.height;
            if (s.ridgeAmount != 0.0f) {
                const float ridges = 1.0f - std::abs(noise::fbm(p * s.ridgeFrequency, 3, static_cast<uint32_t>(s.ridgeSeed)) * 2.0f - 1.0f);
                add += w * ridges * s.ridgeAmount;
            }
            h += add;
        }
    }
    const float edgeDist = std::max(std::abs(p.x - m_centre.x), std::abs(p.y - m_centre.z));
    const float edge = smooth(t.borderStart, t.borderEnd, edgeDist);
    if (edge > 0.0f) h += edge * edge * (t.borderHeight + noise::fbm(p * t.borderNoiseFrequency, 3, seedU + 22u) * t.borderNoise);
    return h + m_centre.y;
}

void TerrainData::generateBiomes(glm::vec2 p, float h, float slope, float* w, bool roads) const
{
    const size_t nb = biomeNames.size();
    if (m_biomes.size() <= 1) {
        w[0] = 1.0f;
        return;
    }
    // Biome rules: height range, slope, noise coverage, then stamps paint over them.
    for (size_t b = 1; b < m_biomes.size(); ++b) {
        w[b] = m_biomes[b].weight(p, h, slope);
    }
    // Later biomes paint over earlier ones; biome 0 gets what's left.
    const auto settle = [nb](float* v) {
        float remaining = 1.0f;
        for (size_t b = nb - 1; b >= 1; --b) {
            v[b] = std::clamp(v[b], 0.0f, 1.0f) * remaining;
            remaining -= v[b];
        }
        v[0] = remaining;
    };
    // A biome map: its regions over the rules, then the areas laid by TerrainMasks, and what's painted below over all of it.
    thread_local std::vector<float> regions;
    const bool mapped = !m_biomeMapIndex.empty() || !m_biomeMasks.empty();
    if (mapped) {
        settle(w);
        if (!m_biomeMapIndex.empty()) mapBiomes(p, w);
        for (const MaskArea& a : m_biomeMasks) {
            const float k = maskWeight(a, p);
            if (k <= 0.0f) continue;
            for (size_t b = 0; b < nb; ++b) w[b] *= 1.0f - k;
            w[size_t(a.index)] += k;
        }
        regions.assign(w, w + nb);
        std::fill(w, w + nb, 0.0f);
    }
    for (const Stamp& st : m_stamps) {
        if (st.biome <= 0) continue;
        const float dist = glm::length(p - glm::vec2(st.pos.x, st.pos.z));
        const float k = st.s.biomeStrength * (1.0f - smooth(st.s.biomeRadius, st.s.biomeRadius + std::max(st.s.biomeFalloff, 0.01f), dist));
        w[size_t(st.biome)] = std::max(w[size_t(st.biome)], k);
    }
    float road = 0.0f; // the strongest road paint here: water paints under it
    for (const RoadSpline& r : m_roads) {
        if (r.biome <= 0 || !roads) continue;
        const glm::vec3 lo = r.path->boundsMin(), hi = r.path->boundsMax();
        if (p.x < lo.x - r.reach || p.x > hi.x + r.reach || p.y < lo.z - r.reach || p.y > hi.z + r.reach) continue;
        const SplinePath::Closest c = r.path->closest({p.x, 0.0f, p.y}, r.reach, true);
        if (!std::isfinite(c.separation)) continue;
        const float half = 0.5f * std::max(r.s.width, 0.0f) * c.width;
        const float k = r.s.biomeStrength * (1.0f - smooth(half, half + std::max(r.s.biomeFalloff, 0.01f), c.separation));
        w[size_t(r.biome)] = std::max(w[size_t(r.biome)], k);
        road = std::max(road, k);
    }
    if ((!m_rivers.empty() || !m_lakes.empty()) && road < 1.0f) paintWaterBiomes(p, w, 1.0f - road);
    settle(w);
    if (mapped) {
        const float unpainted = w[0];
        w[0] = 0.0f;
        for (size_t b = 0; b < nb; ++b) w[b] += unpainted * regions[b];
    }

    // Painted biomes (editor brush) blend over the rules.
    if (m_edits.empty()) return;
    const glm::vec2 u = (p - origin) / cellSize;
    const int i = int(std::floor(u.x)), j = int(std::floor(u.y));
    const float fx = u.x - float(i), fz = u.y - float(j);
    thread_local std::vector<float> painted;
    painted.assign(nb, 0.0f);
    float total = 0.0f;
    const float cw[4] = {(1 - fx) * (1 - fz), fx * (1 - fz), (1 - fx) * fz, fx * fz};
    for (int c = 0; c < 4; ++c) {
        int biome;
        float strength;
        m_edits.paint(i + (c & 1) - m_half, j + (c >> 1) - m_half, biome, strength);
        if (biome < 0 || size_t(biome) >= nb || cw[c] <= 0.0f) continue;
        painted[size_t(biome)] += strength * cw[c];
        total += strength * cw[c];
    }
    if (total <= 0.0f) return;
    const float keep = 1.0f - std::min(total, 1.0f);
    for (size_t b = 0; b < nb; ++b) w[b] = w[b] * keep + painted[b];
}

void TerrainData::mapBiomes(glm::vec2 p, float* w) const
{
    const TerrainHeightmap& map = *m_shape.biomeMapData;
    if (map.width < 2 || map.height < 2) return;
    const float extent = float(res - 1) * cellSize;
    const glm::vec2 last(float(map.width - 1), float(map.height - 1));
    const glm::vec2 c = glm::clamp((p - origin) / extent, glm::vec2(0.0f), glm::vec2(1.0f)) * last;
    // A tent over the pixels within the blend width; one pixel wide it is plain interpolation between them.
    const glm::vec2 r = biomeMapReach();
    const int x0 = std::max(0, int(std::ceil(c.x - r.x))), x1 = std::min(map.width - 1, int(std::floor(c.x + r.x)));
    const int z0 = std::max(0, int(std::ceil(c.y - r.y))), z1 = std::min(map.height - 1, int(std::floor(c.y + r.y)));
    const size_t nb = biomeNames.size();
    thread_local std::vector<float> share;
    share.assign(nb, 0.0f);
    float total = 0.0f, listed = 0.0f;
    for (int z = z0; z <= z1; ++z)
        for (int x = x0; x <= x1; ++x) {
            const float k = (1.0f - std::abs(float(x) - c.x) / r.x) * (1.0f - std::abs(float(z) - c.y) / r.y);
            total += k;
            const int biome = m_biomeMapIndex[map.samples[size_t(z) * size_t(map.width) + size_t(x)] / 257u]; // (8-bit pixels are widened to 16)
            if (biome < 0) continue;
            share[size_t(biome)] += k;
            listed += k;
        }
    if (total <= 0.0f) return;
    for (size_t b = 0; b < nb; ++b) w[b] = w[b] * (1.0f - listed / total) + share[b] / total;
}

void TerrainData::groundWeights(glm::vec2 p, float h, float slope, const float* biomes, float* weights) const
{
    const size_t nb = biomeNames.size(), own = m_groundSubBiomes.size();
    thread_local std::vector<float> lie; // (`weights` may be `biomes`, which the sub-biomes still read)
    lie.resize(own);
    for (size_t k = 0; k < own; ++k) lie[k] = std::clamp(subBiomeWeight(m_groundSubBiomes[k], p, h, slope, biomes), 0.0f, 1.0f);
    if (weights != biomes) std::copy(biomes, biomes + nb, weights);
    for (size_t k = 0; k < own; ++k) { // each over what is there, later ones over earlier ones
        for (size_t l = 0; l < nb + k; ++l) weights[l] *= 1.0f - lie[k];
        weights[nb + k] = lie[k];
    }
}

glm::vec3 TerrainData::layerColor(const TerrainGround& g, glm::vec2 p)
{
    glm::vec3 c = g.color;
    if (g.color2 != g.color && g.colorNoiseFrequency > 0.0f)
        c = glm::mix(g.color, g.color2, smooth(0.45f, 0.7f, noise::fbm(p * g.colorNoiseFrequency, 3, static_cast<uint32_t>(g.colorNoiseSeed))));
    if (g.patchFrequency > 0.0f) {
        const float n = noise::fbm(p * g.patchFrequency + 3.0f, 3, static_cast<uint32_t>(g.patchSeed));
        c = glm::mix(c, g.patchColor, smooth(1.0f - g.patchCoverage - 0.05f, 1.0f - g.patchCoverage + 0.05f, n) * g.patchStrength);
    }
    return c;
}

glm::vec3 TerrainData::landColor(glm::vec2 p) const
{
    if (m_biomes.empty()) return glm::vec3(0.5f);
    std::vector<float> w(groundLayers());
    const float h = height(p.x, p.y), slope = 1.0f - normal(p.x, p.y).y;
    generateBiomes(p, h, slope, w.data(), false);
    groundWeights(p, h, slope, w.data(), w.data());
    glm::vec3 c(0.0f);
    for (size_t k = 0; k < w.size(); ++k) {
        if (w[k] <= 0.0f) continue;
        const TerrainGround& g = ground(k);
        const glm::vec3 plain = layerColor(g, p);
        // (A textured layer as it looks from far away: terrain.frag, TerrainLod.cpp.)
        c += w[k] * (g.material.farColor.x < 0.0f ? plain : glm::mix(g.material.farColor, plain, std::clamp(g.material.biomeColor, 0.0f, 1.0f)) * g.material.tint);
    }
    return c;
}

glm::vec3 TerrainData::groundColor(const TerrainLook& look, glm::vec2 p, float h, glm::vec3 n, const float* weights,
                                   float* rockOut, float* mudOut) const
{
    glm::vec3 c(0.0f);
    for (size_t b = 0, count = m_biomes.empty() ? 0 : groundLayers(); b < count; ++b) {
        const float w = weights[b];
        if (w <= 0.0f) continue;
        c += layerColor(ground(b), p) * w;
    }
    if (m_biomes.empty()) c = glm::vec3(0.5f);
    c *= 1.0f - look.brightnessVariation * 0.5f + look.brightnessVariation * noise::fbm(p * 0.15f, 2, 51);
    float mud = smooth(look.waterLevel + 1.0f, look.waterLevel - 0.2f, h);
    if (!m_rivers.empty() || !m_lakes.empty()) {
        // River banks and lake shores: mud up to a metre above their water.
        const float surface = waterSurfaceNear(p);
        if (surface > -1e29f) mud = std::max(mud, smooth(surface + 1.0f, surface - 0.2f, h));
    }
    c = glm::mix(c, look.mudColor, mud);
    const float steep = smooth(look.steepStart, look.steepEnd, 1.0f - n.y);
    const float edge = smooth(look.borderRockStart, look.borderRockEnd, std::max(std::abs(p.x - m_centre.x), std::abs(p.y - m_centre.z)));
    const float rock = std::max(steep, edge * look.borderRock);
    if (rockOut) *rockOut = rock;
    if (mudOut) *mudOut = mud;
    return glm::mix(c, look.rockColor, rock);
}

std::shared_ptr<const TerrainData::Tile> TerrainData::generateTile(int tx, int tz) const
{
    // Heights with a one-sample apron (for the slopes at the tile's border).
    constexpr int N = kTileSamples, A = N + 2;
    const int i0 = tx * kTileCells, j0 = tz * kTileCells;
    auto clampIdx = [&](int v) { return std::clamp(v, 0, res - 1); };
    std::vector<float> apron(size_t(A) * A);
    for (int jj = 0; jj < A; ++jj)
        for (int ii = 0; ii < A; ++ii)
            apron[size_t(jj) * A + ii] = generateHeight(samplePosition(clampIdx(i0 + ii - 1), clampIdx(j0 + jj - 1)));
    auto ah = [&](int ii, int jj) { return apron[size_t(jj + 1) * A + size_t(ii + 1)]; }; // ii, jj in -1..N

    auto tile = std::make_shared<Tile>();
    tile->heights.resize(size_t(N) * N);
    const size_t nb = biomeNames.size();
    tile->biomes.assign(nb, std::vector<float>(size_t(N) * N, 0.0f));
    std::vector<float> w(nb);
    const float e = cellSize;
    for (int jj = 0; jj < N; ++jj) {
        for (int ii = 0; ii < N; ++ii) {
            const size_t idx = size_t(jj) * N + ii;
            const float h = ah(ii, jj);
            tile->heights[idx] = h;
            if (m_biomes.size() <= 1) {
                tile->biomes[0][idx] = 1.0f;
                continue;
            }
            const glm::vec2 p = samplePosition(clampIdx(i0 + ii), clampIdx(j0 + jj));
            const glm::vec3 n = glm::normalize(glm::vec3(ah(ii - 1, jj) - ah(ii + 1, jj), 2.0f * e, ah(ii, jj - 1) - ah(ii, jj + 1)));
            generateBiomes(p, h, 1.0f - n.y, w.data());
            for (size_t b = 0; b < nb; ++b) tile->biomes[b][idx] = w[b];
        }
    }
    return tile;
}

std::shared_ptr<const TerrainData::Tile> TerrainData::tile(int tx, int tz) const
{
    // Per-thread memo of the last few tiles: most queries hit the same one, without the lock.
    struct Memo {
        uint64_t uid = 0;
        int64_t key = 0;
        std::shared_ptr<const Tile> tile;
    };
    thread_local Memo memo[4];
    thread_local unsigned next = 0;
    const int64_t key = terrainTileKey(tx, tz);
    for (const Memo& m : memo)
        if (m.uid == m_uid && m.key == key) return m.tile;

    std::shared_ptr<const Tile> t;
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_tiles.find(key); it != m_tiles.end()) {
            it->second.lastUse = ++m_clock;
            t = it->second.tile;
        }
    }
    if (!t) {
        // Outside the lock: other threads keep querying.
        t = cookedTile(tx, tz);
        if (t) {
            ++m_tilesCooked;
        } else {
            t = generateTile(tx, tz);
            ++m_tilesGenerated;
        }
        std::lock_guard lock(m_mutex);
        auto [it, fresh] = m_tiles.try_emplace(key, Cached{t, ++m_clock});
        if (!fresh) t = it->second.tile; // another thread was faster
        if (m_tiles.size() > m_maxTiles) {
            // Evict the least recently used tile (holders keep theirs alive).
            auto oldest = m_tiles.begin();
            for (auto i = m_tiles.begin(); i != m_tiles.end(); ++i)
                if (i->second.lastUse < oldest->second.lastUse) oldest = i;
            if (oldest->first != key) m_tiles.erase(oldest);
        }
    }
    memo[next] = {m_uid, key, t};
    next = (next + 1) % 4;
    return t;
}

// ---- Cooked sectors ----

void TerrainData::setCooking(Cooking cooking)
{
    m_cooking = std::move(cooking);
    m_tilesPerSector = m_cooking.cache ? terrain_cook::tilesPerSector(cellSize) : 0;
}

bool TerrainData::cookable() const
{
    return m_tilesPerSector > 0;
}

glm::ivec2 TerrainData::sectorCount() const
{
    if (!cookable()) return {0, 0};
    const int tiles = (res - 2) / kTileCells + 1; // (tileFor's highest tile + 1)
    const int n = (tiles + m_tilesPerSector - 1) / m_tilesPerSector;
    return {n, n};
}

glm::vec4 TerrainData::sectorBounds(int sx, int sz) const
{
    const float side = float(kTileCells * std::max(m_tilesPerSector, 1)) * cellSize;
    const glm::vec2 lo = origin + glm::vec2(float(sx), float(sz)) * side;
    return {lo.x, lo.y, lo.x + side, lo.y + side};
}

uint64_t TerrainData::sectorStamp(int sx, int sz) const
{
    const int64_t key = terrainTileKey(sx, sz);
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_sectorStamps.find(key); it != m_sectorStamps.end()) return it->second;
    }
    using terrain_cook::hashBytes;
    uint64_t h = hashBytes(&m_cooking.shapeHash, sizeof(uint64_t));
    const uint32_t header[4] = {terrain_cook::kVersion, uint32_t(sx), uint32_t(sz), uint32_t(biomeNames.size())};
    h = hashBytes(header, sizeof(header), h);
    // The sector, plus the samples its border slopes read.
    const float margin = 2.0f * cellSize;
    glm::vec4 b = sectorBounds(sx, sz);
    b += glm::vec4(-margin, -margin, margin, margin);
    auto overlaps = [](const glm::vec4& a, const glm::vec4& c) { return a.x <= c.z && a.z >= c.x && a.y <= c.w && a.w >= c.y; };
    for (const TerrainSource& src : m_cooking.sources)
        if (overlaps(src.bounds, b)) h = hashBytes(&src.hash, sizeof(src.hash), h);
    // Brush edit tiles reaching it, in key order (the hash mustn't depend on map order).
    if (!m_edits.empty()) {
        const int g0 = int(std::floor((b.x - origin.x) / cellSize)) - m_half, g1 = int(std::ceil((b.z - origin.x) / cellSize)) - m_half;
        const int k0 = int(std::floor((b.y - origin.y) / cellSize)) - m_half, k1 = int(std::ceil((b.w - origin.y) / cellSize)) - m_half;
        std::vector<int64_t> keys;
        for (const auto& [k, tile] : m_edits.tiles) {
            const glm::ivec2 t = terrainTileCoords(k);
            const int lo = t.x * TerrainEdits::kTile, lz = t.y * TerrainEdits::kTile;
            if (lo <= g1 && lo + TerrainEdits::kTile >= g0 && lz <= k1 && lz + TerrainEdits::kTile >= k0) keys.push_back(k);
        }
        std::sort(keys.begin(), keys.end());
        for (int64_t k : keys) {
            const TerrainEdits::Tile& t = *m_edits.tiles.at(k);
            h = hashBytes(&k, sizeof(k), h);
            h = hashBytes(t.height.data(), t.height.size() * sizeof(float), h);
            h = hashBytes(t.biome.data(), t.biome.size(), h);
            h = hashBytes(t.paint.data(), t.paint.size(), h);
        }
    }
    // The imported images under it; and where a river or a road that follows the ground reaches it, the heightmap and
    // edits along all of that: its level here comes from the ground along its whole length.
    h = imagesHash(b, h);
    if (m_shape.heightmapData || !m_edits.empty()) {
        // (Whether the line itself comes near, not just its box: a long diagonal river has half the map in its box.)
        const glm::vec3 middle(0.5f * (b.x + b.z), 0.0f, 0.5f * (b.y + b.w));
        const float corner = 0.5f * glm::length(glm::vec2(b.z - b.x, b.w - b.y));
        auto reaches = [&](const SplinePath& path, float reach) { return std::isfinite(path.closest(middle, corner + reach, true).separation); };
        for (const RiverData& r : m_rivers)
            if (r.groundHash != 0 && overlaps(r.box, b) && reaches(*r.r.path, r.reach)) h = hashBytes(&r.groundHash, sizeof(r.groundHash), h);
        for (const RoadSpline& r : m_roads)
            if (r.groundHash != 0 && reaches(*r.path, r.reach)) h = hashBytes(&r.groundHash, sizeof(r.groundHash), h);
    }
    std::lock_guard lock(m_mutex);
    m_sectorStamps[key] = h;
    return h;
}

uint64_t TerrainData::areaStamp(glm::vec4 area) const
{
    if (!cookable()) return 0;
    const float side = float(kTileCells * m_tilesPerSector) * cellSize;
    const glm::ivec2 n = sectorCount();
    const int x0 = std::clamp(int(std::floor((area.x - origin.x) / side)), 0, n.x - 1);
    const int x1 = std::clamp(int(std::floor((area.z - origin.x) / side)), 0, n.x - 1);
    const int z0 = std::clamp(int(std::floor((area.y - origin.y) / side)), 0, n.y - 1);
    const int z1 = std::clamp(int(std::floor((area.w - origin.y) / side)), 0, n.y - 1);
    uint64_t h = terrain_cook::hashBytes(&m_cooking.subBiomeHash, sizeof(uint64_t));
    for (int z = z0; z <= z1; ++z)
        for (int x = x0; x <= x1; ++x) {
            const uint64_t st = sectorStamp(x, z) ^ (sectorReads(x, z) ? 0x5EC7u : 0u); // (quantized vs generated samples)
            h = terrain_cook::hashBytes(&st, sizeof(st), h);
        }
    for (const TerrainSource& m : m_cooking.maskSources)
        if (m.bounds.x <= area.z && m.bounds.z >= area.x && m.bounds.y <= area.w && m.bounds.w >= area.y)
            h = terrain_cook::hashBytes(&m.hash, sizeof(m.hash), h);
    return h == 0 ? 1 : h;
}

std::filesystem::path TerrainData::cookFolder() const
{
    return cookable() ? m_cooking.cache->folder() : std::filesystem::path();
}

bool TerrainData::sectorCurrent(int sx, int sz) const
{
    if (!cookable()) return false;
    const auto sector = m_cooking.cache->get(sx, sz);
    return sector && sector->stamp == sectorStamp(sx, sz) && sector->cellSize == cellSize && sector->samples == kTileSamples &&
           sector->biomeCount == int(biomeNames.size());
}

bool TerrainData::sectorReads(int sx, int sz) const
{
    if (!cookable() || !m_cooking.read) return false;
    const int64_t key = terrainTileKey(sx, sz);
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_sectorReads.find(key); it != m_sectorReads.end()) return it->second;
    }
    const bool reads = sectorCurrent(sx, sz);
    std::lock_guard lock(m_mutex);
    return m_sectorReads.try_emplace(key, reads).first->second;
}

std::shared_ptr<const TerrainData::Tile> TerrainData::cookedTile(int tx, int tz) const
{
    if (!cookable() || !m_cooking.read) return nullptr;
    const int sx = tx / m_tilesPerSector, sz = tz / m_tilesPerSector;
    if (!sectorReads(sx, sz)) return nullptr;
    const terrain_cook::Tile* stored = m_cooking.cache->get(sx, sz)->find(tx, tz);
    if (!stored) return nullptr;
    auto t = std::make_shared<Tile>();
    terrain_cook::unpack(*stored, kTileSamples, int(biomeNames.size()), t->heights, t->biomes);
    return t;
}

bool TerrainData::cookSector(int sx, int sz, std::string* error) const
{
    if (!cookable()) {
        if (error) *error = "not cookable (no cook cache, or 256 m isn't a whole number of tiles at this cell size)";
        return false;
    }
    terrain_cook::Sector sector;
    sector.stamp = sectorStamp(sx, sz);
    sector.cellSize = cellSize;
    sector.samples = kTileSamples;
    sector.biomeCount = int(biomeNames.size());
    const int tiles = (res - 2) / kTileCells + 1;
    for (int tz = sz * m_tilesPerSector; tz < std::min(tiles, (sz + 1) * m_tilesPerSector); ++tz)
        for (int tx = sx * m_tilesPerSector; tx < std::min(tiles, (sx + 1) * m_tilesPerSector); ++tx) {
            const auto t = generateTile(tx, tz);
            sector.tiles.push_back(terrain_cook::pack(tx, tz, kTileSamples, t->heights, t->biomes));
        }
    return m_cooking.cache->put(sx, sz, std::move(sector), error);
}

std::shared_ptr<const TerrainData::Tile> TerrainData::tileFor(int& i, int& j) const
{
    // The tile whose 65 x 65 samples contain (i, j) and (i + 1, j + 1) for i < res - 1.
    i = std::clamp(i, 0, res - 1);
    j = std::clamp(j, 0, res - 1);
    const int tx = std::min(i, res - 2) / kTileCells, tz = std::min(j, res - 2) / kTileCells;
    i -= tx * kTileCells;
    j -= tz * kTileCells;
    return tile(tx, tz);
}

size_t TerrainData::cachedTiles() const
{
    std::lock_guard lock(m_mutex);
    return m_tiles.size();
}

float TerrainData::sampleHeight(int i, int j) const
{
    const auto t = tileFor(i, j);
    return t->heights[size_t(j) * kTileSamples + size_t(i)];
}

float TerrainData::sampleBiome(int biome, int i, int j) const
{
    if (biome < 0 || biome >= int(biomeNames.size())) return 0.0f;
    const auto t = tileFor(i, j);
    return t->biomes[size_t(biome)][size_t(j) * kTileSamples + size_t(i)];
}

float TerrainData::height(float x, float z) const
{
    if (res < 2) return 0.0f;
    const float fx = std::clamp((x - origin.x) / cellSize, 0.0f, float(res - 1) - 0.001f);
    const float fz = std::clamp((z - origin.y) / cellSize, 0.0f, float(res - 1) - 0.001f);
    int ix = static_cast<int>(fx), iz = static_cast<int>(fz);
    const float tx = fx - float(ix), tz = fz - float(iz);
    const auto t = tileFor(ix, iz); // the cell's four samples are all in this tile
    auto at = [&](int i, int j) { return t->heights[size_t(j) * kTileSamples + size_t(i)]; };
    // Same triangles as the render mesh and Jolt's heightfield: each cell is
    // split along its (i, j) -> (i + 1, j + 1) diagonal.
    const float h00 = at(ix, iz), h11 = at(ix + 1, iz + 1);
    if (tx >= tz) return h00 + (at(ix + 1, iz) - h00) * tx + (h11 - at(ix + 1, iz)) * tz;
    return h00 + (at(ix, iz + 1) - h00) * tz + (h11 - at(ix, iz + 1)) * tx;
}

glm::vec3 TerrainData::normal(float x, float z) const
{
    const float e = cellSize;
    const float hl = height(x - e, z), hr = height(x + e, z);
    const float hd = height(x, z - e), hu = height(x, z + e);
    return glm::normalize(glm::vec3(hl - hr, 2.0f * e, hd - hu));
}

float TerrainData::biomeWeight(int biome, float x, float z) const
{
    if (biome < 0 || biome >= int(biomeNames.size()) || res < 2) return 0.0f;
    const float fx = std::clamp((x - origin.x) / cellSize, 0.0f, float(res - 1) - 0.001f);
    const float fz = std::clamp((z - origin.y) / cellSize, 0.0f, float(res - 1) - 0.001f);
    int ix = static_cast<int>(fx), iz = static_cast<int>(fz);
    const float tx = fx - float(ix), tz = fz - float(iz);
    const auto t = tileFor(ix, iz);
    const auto& w = t->biomes[size_t(biome)];
    auto at = [&](int i, int j) { return w[size_t(j) * kTileSamples + size_t(i)]; };
    return glm::mix(glm::mix(at(ix, iz), at(ix + 1, iz), tx), glm::mix(at(ix, iz + 1), at(ix + 1, iz + 1), tx), tz);
}

int TerrainData::biomeIndex(const std::string& name) const
{
    for (size_t i = 0; i < biomeNames.size(); ++i) {
        if (biomeNames[i] == name) return int(i);
    }
    return -1;
}

bool TerrainData::inBounds(float x, float z, float margin) const
{
    const float extent = float(res - 1) * cellSize;
    return x >= origin.x + margin && z >= origin.y + margin && x <= origin.x + extent - margin && z <= origin.y + extent - margin;
}

// -----------------------------------------------------------------------------
// Terrain
// -----------------------------------------------------------------------------

namespace {
// Live terrains, so find() (called every frame by ambience, foliage, the
// player...) doesn't scan every scene object with dynamic_cast. Main thread only.
std::vector<Terrain*>& liveTerrains()
{
    static std::vector<Terrain*> list;
    return list;
}
} // namespace

Terrain::Terrain() : GameObject("Terrain")
{
    runInEditor = true; // rebuilds while you edit stamps / fields
    liveTerrains().push_back(this);
}

Terrain::~Terrain()
{
    std::erase(liveTerrains(), this);
}

Terrain* Terrain::find(const Scene& scene)
{
    // The first one spawned wins, as when scanning the scene's objects.
    for (Terrain* t : liveTerrains()) {
        if (!t->isDestroyed() && t->inScene(scene)) return t;
    }
    return nullptr;
}

std::shared_ptr<const TerrainData> Terrain::data() const
{
    std::lock_guard lock(m_mutex);
    if (!m_data) {
        m_data = const_cast<Terrain*>(this)->generate(); // first use (main thread)
        const_cast<Terrain*>(this)->m_editState = editState().dump();
    }
    return m_data;
}

float Terrain::biomeWeight(const std::string& biome, float x, float z) const
{
    auto d = data();
    return d->biomeWeight(d->biomeIndex(biome), x, z);
}

glm::vec2 Terrain::boundsMin() const
{
    auto d = data();
    return d->origin;
}

glm::vec2 Terrain::boundsMax() const
{
    auto d = data();
    return d->origin + glm::vec2(float(d->res - 1) * d->cellSize);
}

Json Terrain::editState() const
{
    // Everything that affects the terrain (to notice edits): its own fields and the stamps.
    Json j = Json::array();
    if (const TypeInfo* self = TypeRegistry::get().find("Terrain")) {
        Json fields = SceneSerializer::serializeFields(*self, this);
        if (fields.is_object()) // brush edits are tracked separately (m_editsVersion); what grows changes no ground
            for (const char* k : {"edits", "foliageMargin", "foliageCellSize", "foliageFocus", "foliagePreload"}) fields.erase(k);
        j.push_back(std::move(fields));
    }
    // (Biomes made by code aren't among the fields: a scene stores files only.)
    for (const TerrainBiome& b : biomes)
        if (b.asset.empty()) j.push_back(biomeToJson(b));
    for (const TerrainSubBiome& s : subBiomes)
        if (s.asset.empty()) j.push_back(subBiomeToJson(s));
    const glm::vec3 c = transform().position();
    j.push_back({c.x, c.y, c.z});
    // The heightmap file itself: a re-export (same path) rebuilds too.
    if (!heightmap.empty()) {
        std::error_code ec;
        std::filesystem::path file;
        try {
            file = engine().assets().resolve(heightmap);
        } catch (const std::exception&) {
        }
        const auto t = file.empty() ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(file, ec);
        j.push_back(uint64_t(t.time_since_epoch().count()));
    }
    if (!biomeMap.empty()) { // (so does the biome map)
        std::error_code ec;
        std::filesystem::path file;
        try {
            file = engine().assets().resolve(biomeMap);
        } catch (const std::exception&) {
        }
        const auto t = file.empty() ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(file, ec);
        j.push_back(uint64_t(t.time_since_epoch().count()));
    }
    j.push_back(mapsIndex().second); // (maps baked anew: what grows by them follows)
    // (Stamps, roads and masks are tracked one by one: roadsChanged().)
    return j;
}

std::shared_ptr<const TerrainHeightmap> Terrain::loadedHeightmap() const
{
    if (heightmap.empty()) {
        m_heightmap.reset();
        m_heightmapKey.clear();
        return nullptr;
    }
    // Loaded again when the path or the file changes (a re-export from a terrain tool).
    std::string key = heightmap;
    try {
        std::error_code ec;
        key += "|" + std::to_string(std::filesystem::last_write_time(engine().assets().resolve(heightmap), ec).time_since_epoch().count());
    } catch (const std::exception&) {
    }
    if (key != m_heightmapKey) {
        m_heightmapKey = key;
        try {
            m_heightmap = TerrainHeightmap::load(heightmap);
            log::info("Terrain: heightmap {} ({}x{})", heightmap, m_heightmap->width, m_heightmap->height);
        } catch (const std::exception& e) {
            m_heightmap.reset();
            log::warn("Terrain: heightmap {}", e.what());
        }
    }
    return m_heightmap;
}

std::shared_ptr<const TerrainHeightmap> Terrain::loadedBiomeMap() const
{
    if (biomeMap.empty()) {
        m_biomeMap.reset();
        m_biomeMapKey.clear();
        return nullptr;
    }
    std::string key = biomeMap;
    try {
        std::error_code ec;
        key += "|" + std::to_string(std::filesystem::last_write_time(engine().assets().resolve(biomeMap), ec).time_since_epoch().count());
    } catch (const std::exception&) {
    }
    if (key != m_biomeMapKey) {
        m_biomeMapKey = key;
        try {
            m_biomeMap = TerrainHeightmap::load(biomeMap);
            log::info("Terrain: biome map {} ({}x{})", biomeMap, m_biomeMap->width, m_biomeMap->height);
        } catch (const std::exception& e) {
            m_biomeMap.reset();
            log::warn("Terrain: biome map {}", e.what());
        }
    }
    return m_biomeMap;
}

TerrainStampShape Terrain::stampShape(TerrainStamp& stamp) const
{
    TerrainStampShape shape = stamp;
    if (shape.mode != TerrainStampShape::Mode::Image) return shape;
    const glm::vec3 x = stamp.transform().rotation() * glm::vec3(1.0f, 0.0f, 0.0f);
    shape.yaw = std::atan2(-x.z, x.x);
    shape.imageData = nullptr;
    if (shape.image.empty()) return shape;
    std::string key = shape.image;
    try {
        std::error_code ec;
        key += "|" + std::to_string(std::filesystem::last_write_time(engine().assets().resolve(shape.image), ec).time_since_epoch().count());
    } catch (const std::exception&) {
    }
    auto& [loadedKey, image] = m_stampImages[shape.image];
    if (key != loadedKey) {
        loadedKey = key;
        image = nullptr;
        try {
            image = TerrainHeightmap::load(shape.image);
        } catch (const std::exception& e) {
            log::warn("Terrain: stamp '{}': image {}", stamp.gameObject().name(), e.what());
        }
    }
    shape.imageData = image;
    return shape;
}

uint64_t Terrain::stampInputs(TerrainStamp& stamp) const
{
    if (stamp.mode != TerrainStampShape::Mode::Image) return 0;
    const TerrainStampShape shape = stampShape(stamp);
    const uint64_t contents = shape.imageData ? shape.imageData->hash : 0;
    return terrain_cook::hashBytes(&shape.yaw, sizeof(shape.yaw), contents);
}

std::shared_ptr<TerrainData> Terrain::generate(bool quiet) const
{
    // A snapshot of the inputs: samples are generated lazily, tile by tile.
    std::vector<std::pair<glm::vec3, TerrainStampShape>> stamps;
    scene().forEach<TerrainStamp>([&](TerrainStamp& s) {
        if (s.isActive()) stamps.push_back({s.transform().position(), stampShape(s)});
    });
    const size_t stampCount = stamps.size();
    TerrainOverlays overlays;
    // (Including roads spawned this frame: the cook's sector stamps count them too.)
    scene().forEachActive<TerrainSpline>([&](TerrainSpline& road) {
        if (Spline* s = road.getComponent<Spline>()) overlays.roads.push_back({s->path(), road});
    });
    // Rivers and lakes (WaterBody.hpp), and the sea.
    scene().forEachActive<River>([&](River& river) {
        if (Spline* s = river.spline()) overlays.rivers.push_back({s->path(), river, river.id(), river.joinsInto.id(), river.branchesFrom.id()});
    });
    scene().forEachActive<Lake>([&](Lake& lake) {
        if (Spline* s = lake.spline()) overlays.lakes.push_back({s->path(), lake, lake.level(), lake.id()});
    });
    overlays.seaLevel = waterLevel;
    overlays.subBiomes = subBiomes;
    for (TerrainSubBiome& s : overlays.subBiomes) fillFarColor(s.material);
    const std::string self = "Terrain '" + name() + "'";
    for (const TerrainSubBiome& s : subBiomes)
        if (!s.parent.empty() && std::none_of(biomes.begin(), biomes.end(), [&](const TerrainBiome& b) { return b.name == s.parent; }))
            log::warnOnce(self + ": sub-biome '" + s.name + "' is part of biome '" + s.parent + "', which isn't one of its biomes: it lies nowhere");
    scene().forEach<TerrainMask>([&](TerrainMask& m) {
        if (!m.isActive()) return;
        const std::string who = self + ": a TerrainMask on '" + m.gameObject().name() + "' lays ";
        if (!m.subBiome.empty() && std::none_of(subBiomes.begin(), subBiomes.end(), [&](const TerrainSubBiome& s) { return s.name == m.subBiome; }))
            log::warnOnce(who + "sub-biome '" + m.subBiome + "', which isn't one of its sub-biomes");
        if (!m.biome.empty() && std::none_of(biomes.begin(), biomes.end(), [&](const TerrainBiome& b) { return b.name == m.biome; }))
            log::warnOnce(who + "biome '" + m.biome + "', which isn't one of its biomes");
        TerrainOverlays::Mask mask;
        if (Spline* s = m.gameObject().getComponent<Spline>()) mask.path = s->path();
        const glm::vec3 c = m.transform().position();
        mask.centre = {c.x, c.z};
        mask.shape = m;
        overlays.masks.push_back(std::move(mask));
    });
    TerrainShape shape = *this;
    shape.heightmapData = loadedHeightmap();
    shape.biomeMapData = loadedBiomeMap();
    if (shape.biomeMapData)
        for (const auto& [mapped, value] : parseBiomeMapNames(biomeMapNames))
            if (std::none_of(biomes.begin(), biomes.end(), [&](const TerrainBiome& b) { return b.name == mapped; }))
                log::warnOnce(self + ": biomeMapNames has '" + mapped + "', which isn't one of its biomes");
    std::vector<TerrainBiome> withFar = biomes;
    for (TerrainBiome& b : withFar) fillFarColor(b.material);
    auto d = std::make_shared<TerrainData>(shape, transform().position(), std::move(withFar), std::move(stamps),
                                           size_t(std::max(tileCacheMB, 1.0f) * 1024.0f * 1024.0f), m_edits, std::move(overlays));
    d->setCooking(cookingInputs(*d));
    if (!quiet)
        log::info("Terrain: {:.0f} m, {}x{} samples in tiles of {} cells (generated on demand), {} biomes, {} stamps",
              float(d->res - 1) * d->cellSize, d->res, d->res, TerrainData::kTileCells, d->biomeNames.size(), stampCount);
    return d;
}

void Terrain::fillFarColor(TerrainMaterial& m) const
{
    m.farColor = glm::vec3(-1.0f);
    if (m.albedo.empty()) return;
    m.farColor = engine().assets().averageColor(m.albedo);
}

TerrainData::Cooking Terrain::cookingInputs(const TerrainData& snapshot) const
{
    TerrainData::Cooking c;
    const auto& opt = engine().assets().cooking();
    if (opt.cacheDir.empty()) return c;
    char name[24];
    std::snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(id()));
    const std::filesystem::path folder = opt.cacheDir / "world" / name;
    if (!m_sectors || m_sectors->folder() != folder) const_cast<Terrain*>(this)->m_sectors = std::make_shared<TerrainSectorCache>(folder);
    c.cache = m_sectors;
    c.read = opt.useCooked;
    c.write = opt.cookOnDemand;
    auto hashJson = [](const Json& j, uint64_t h) {
        const std::string text = j.dump();
        return terrain_cook::hashBytes(text.data(), text.size(), h);
    };
    // The terrain's own shape: its fields minus the look, streaming and edits
    // (edits are hashed per sector), and the biome rules (not their colours).
    Json own = Json::object();
    if (const TypeInfo* self = TypeRegistry::get().find("Terrain")) own = SceneSerializer::serializeFields(*self, this);
    if (own.is_object())
        for (const char* k : {"edits", "biomes", "subBiomes", "waterLevel", "rockColor", "mudColor", "steepStart", "steepEnd", "borderRockStart",
                              "borderRockEnd", "borderRock", "brightnessVariation", "rockMaterial", "detailTexture", "detailScales",
                              "wetnessSlot", "chunkCells", "tileCacheMB", "lodFactor", "colliderDistance", "backgroundCook",
                              "mapsFolder", "foliageMargin", "foliageCellSize", "foliageFocus", "foliagePreload"})
            own.erase(k);
    if (own.is_object() && biomeMap.empty()) // (without a map its settings change nothing)
        for (const char* k : {"biomeMap", "biomeMapNames", "biomeMapBlend"}) own.erase(k);
    Json rules = Json::array();
    for (const TerrainBiome& b : biomes)
        rules.push_back({b.name, b.minHeight, b.maxHeight, b.maxSlope, b.coverage, b.coverageFrequency, b.coverageSeed});
    const glm::vec3 centre = transform().position();
    uint64_t h = hashJson(own, terrain_cook::hashBytes(&centre, sizeof(centre)));
    c.shapeHash = hashJson(rules, h); // (the heightmap and biome map: per sector, TerrainData::sectorStamp)

    // Stamps: position and fields.
    const TypeInfo* stampType = TypeRegistry::get().find("TerrainStamp");
    scene().forEach<TerrainStamp>([&](TerrainStamp& s) {
        if (!s.isActive()) return;
        const glm::vec3 p = s.transform().position();
        const float r = s.reach() + 4.0f;
        TerrainSource src;
        src.bounds = {p.x - r, p.z - r, p.x + r, p.z + r};
        src.hash = hashJson(stampType ? SceneSerializer::serializeFields(*stampType, &s) : Json(), terrain_cook::hashBytes(&p, sizeof(p), stampInputs(s)));
        c.sources.push_back(src);
    });
    // Roads: their terrain fields, spline points and placement (not the
    // spline's edit counter, which restarts every run).
    const TypeInfo* roadType = TypeRegistry::get().find("TerrainSpline");
    const TypeInfo* splineType = TypeRegistry::get().find("Spline");
    scene().forEachActive<TerrainSpline>([&](TerrainSpline& r) {
        TerrainSpline* road = &r;
        Spline* spline = road->getComponent<Spline>();
        if (!spline) return;
        Json fields = roadType ? SceneSerializer::serializeFields(*roadType, road) : Json();
        eraseRoadSurfaceFields(fields);
        const glm::mat4 world = road->transform().worldMatrix();
        uint64_t rh = hashJson(fields, terrain_cook::hashBytes(&world, sizeof(world)));
        rh = hashJson(splineType ? SceneSerializer::serializeFields(*splineType, spline) : Json(), rh);
        TerrainSource src;
        src.bounds = road->bounds();
        src.hash = rh;
        c.sources.push_back(src);
    });
    // Rivers and lakes: their shape fields (not the look), spline points and
    // placement, and the sea level. A river's surface depends on the water it
    // flows into and leaves (and theirs), so its hash covers those too; a
    // change elsewhere leaves its sectors alone.
    {
        const TypeInfo* riverType = TypeRegistry::get().find("River");
        const TypeInfo* lakeType = TypeRegistry::get().find("Lake");
        const uint64_t sea = terrain_cook::hashBytes(&waterLevel, sizeof(waterLevel), 0x3A7E5u);
        std::unordered_map<uint64_t, uint64_t> bodyHash; // body id -> its own hash
        std::vector<std::pair<uint64_t, glm::vec4>> bodies; // id, bounds
        auto body = [&](GameObject& o, const TypeInfo* type, Spline* sp, glm::vec4 bounds) {
            Json fields = type ? SceneSerializer::serializeFields(*type, &o) : Json();
            eraseWaterLookFields(fields);
            const glm::mat4 world = o.transform().worldMatrix();
            uint64_t fh = hashJson(fields, terrain_cook::hashBytes(&world, sizeof(world), sea));
            bodyHash[o.id()] = hashJson(splineType ? SceneSerializer::serializeFields(*splineType, sp) : Json(), fh);
            bodies.push_back({o.id(), bounds});
        };
        scene().forEachActive<River>([&](River& river) {
            if (Spline* sp = river.spline()) body(river, riverType, sp, river.bounds());
        });
        scene().forEachActive<Lake>([&](Lake& lake) {
            if (Spline* sp = lake.spline()) body(lake, lakeType, sp, lake.bounds());
        });
        const auto parents = waterParents(&snapshot); // (its own joins: the same scene gives the same stamps in every snapshot)
        std::unordered_map<uint64_t, uint64_t> full;
        std::function<uint64_t(uint64_t, int)> hashOf = [&](uint64_t id, int depth) -> uint64_t {
            if (auto f = full.find(id); f != full.end()) return f->second;
            auto o = bodyHash.find(id);
            uint64_t wh = o != bodyHash.end() ? o->second : 0;
            if (auto p = parents.find(id); p != parents.end() && depth < 32) // (depth: cycles)
                for (uint64_t parent : p->second) {
                    const uint64_t ph = hashOf(parent, depth + 1);
                    wh = terrain_cook::hashBytes(&ph, sizeof(ph), wh);
                }
            if (depth == 0) full[id] = wh;
            return wh;
        };
        for (const auto& [id, b] : bodies) {
            if (b.x > b.z) continue;
            TerrainSource src;
            src.bounds = b;
            src.hash = hashOf(id, 0);
            c.sources.push_back(src);
        }
    }
    // Sub-biome masks and definitions: only vegetation reads them (areaStamp).
    {
        Json defs = Json::array();
        for (TerrainSubBiome sb : subBiomes) {
            static_cast<TerrainGround&>(sb) = {}; // (how the ground looks: no plant reads it)
            sb.ownGround = false;
            defs.push_back(subBiomeToJson(sb));
        }
        c.subBiomeHash = hashJson(defs, 77);
    }
    const TypeInfo* maskType = TypeRegistry::get().find("TerrainMask");
    scene().forEach<TerrainMask>([&](TerrainMask& m) {
        if (!m.isActive()) return;
        Json fields = maskType ? SceneSerializer::serializeFields(*maskType, &m) : Json();
        if (fields.is_object() && m.biome.empty()) fields.erase("biome"); // (the same stamp as before there was one)
        TerrainSource src;
        if (Spline* sp = m.gameObject().getComponent<Spline>()) {
            const auto path = sp->path();
            if (path->empty()) return;
            const float r = 0.5f * m.width * path->maxWidth() + m.falloff + 4.0f;
            src.bounds = {path->boundsMin().x - r, path->boundsMin().z - r, path->boundsMax().x + r, path->boundsMax().z + r};
            const glm::mat4 world = m.transform().worldMatrix();
            src.hash = hashJson(splineType ? SceneSerializer::serializeFields(*splineType, sp) : Json(),
                                hashJson(fields, terrain_cook::hashBytes(&world, sizeof(world))));
        } else {
            const glm::vec3 p = m.transform().position();
            const float r = m.radius + m.falloff + 4.0f;
            src.bounds = {p.x - r, p.z - r, p.x + r, p.z + r};
            src.hash = hashJson(fields, terrain_cook::hashBytes(&p, sizeof(p)));
        }
        c.maskSources.push_back(src);
        if (!m.biome.empty()) c.sources.push_back(src); // (the land's own biomes change: its sectors hold them)
    });
    return c;
}

// The baked maps' index file and its time; empty and 0 when there are none.
std::pair<std::filesystem::path, uint64_t> Terrain::mapsIndex() const
{
    if (mapsFolder.empty()) return {};
    try {
        const std::filesystem::path file = engine().assets().resolve(TerrainMaps::indexFile(mapsFolder).generic_string());
        std::error_code ec;
        const auto t = std::filesystem::last_write_time(file, ec);
        return {file, ec ? 0 : uint64_t(t.time_since_epoch().count())};
    } catch (const std::exception&) {
        return {};
    }
}

std::shared_ptr<const TerrainMaps> Terrain::maps() const
{
    const auto [file, time] = mapsIndex();
    const std::string key = file.empty() ? std::string() : file.string() + "|" + std::to_string(time);
    std::lock_guard lock(m_mutex);
    if (key != m_mapsKey) {
        m_mapsKey = key;
        m_maps = key.empty() ? nullptr : TerrainMaps::open(file.parent_path());
    }
    return m_maps;
}

Terrain::CookStatus Terrain::cookStatus() const
{
    CookStatus st;
    const auto d = data();
    const glm::ivec2 n = d->sectorCount();
    st.sectors = n.x * n.y;
    for (int z = 0; z < n.y; ++z)
        for (int x = 0; x < n.x; ++x)
            if (d->sectorCurrent(x, z)) ++st.current;
    st.cooking = m_cookJob.valid() && !m_cookJob.done();
    st.tilesFromCooked = d->tilesFromCooked();
    st.tilesGenerated = d->tilesGenerated();
    if (m_sectors) st.folder = m_sectors->folder();
    return st;
}

int Terrain::cookSectors(bool force, std::string* error)
{
    if (m_cookJob.valid()) m_cookJob.wait();
    const auto d = data();
    if (!d->cookable()) {
        if (error) *error = engine().assets().cooking().cacheDir.empty() ? "no cook cache" : "cellSize doesn't divide a 256 m sector into whole tiles";
        return -1;
    }
    const glm::ivec2 n = d->sectorCount();
    std::vector<glm::ivec2> todo;
    for (int z = 0; z < n.y; ++z)
        for (int x = 0; x < n.x; ++x)
            if (force || !d->sectorCurrent(x, z)) todo.push_back({x, z});
    std::atomic<bool> failed{false};
    std::mutex errorLock;
    jobs::parallelFor(todo.size(), [&](size_t i) {
        std::string e;
        if (!d->cookSector(todo[i].x, todo[i].y, &e)) {
            failed = true;
            std::lock_guard lock(errorLock);
            if (error) *error = e;
        }
    });
    m_cookCheckedVersion = ~0ull;
    // A fresh snapshot reads what was just cooked (and what grows on it is then
    // placed, and cooked, from those same samples).
    if (!todo.empty() && !failed) rebuild();
    return failed ? -1 : int(todo.size());
}

void Terrain::updateCooking(float dt)
{
    m_sinceCookCheck += dt;
    const auto& opt = engine().assets().cooking();
    if (!backgroundCook || !opt.cookOnDemand || opt.cacheDir.empty() || engine().worldEditsHeld() || m_dirty) return;
    if (m_cookJob.valid() && !m_cookJob.done()) return;
    if (m_sinceCookCheck < 1.0f) return;
    m_sinceCookCheck = 0.0f;
    const auto d = data();
    if (!d->cookable()) return;
    // A big world being edited (sector files): only around the camera, plus
    // what edits made stale (docs/08-world-streaming.md, phase 8).
    const WorldCookScope scope = WorldStreamer::cookScope(scene());
    if (m_cookCheckedVersion != m_version || scope.limited || m_cookScoped) {
        // Which sectors this snapshot doesn't have current files for, nearest the camera first.
        const glm::ivec2 n = d->sectorCount();
        if (glm::vec4 area; m_cookCheckedVersion != ~0ull && m_cookCheckedVersion != m_version && changedOnlyIn(m_cookCheckedVersion, area))
            for (int z = 0; z < n.y; ++z)
                for (int x = 0; x < n.x; ++x) {
                    const glm::vec4 b = d->sectorBounds(x, z);
                    if (b.x <= area.z + 32.0f && b.z >= area.x - 32.0f && b.y <= area.w + 32.0f && b.w >= area.y - 32.0f) m_cookDirty.insert({x, z});
                }
        m_cookCheckedVersion = m_version;
        m_cookScoped = scope.limited;
        m_staleSectors.clear();
        for (int z = 0; z < n.y; ++z)
            for (int x = 0; x < n.x; ++x) {
                const bool dirty = m_cookDirty.count({x, z}) != 0;
                if (!dirty && !scope.contains(d->sectorBounds(x, z))) continue;
                if (!d->sectorCurrent(x, z)) m_staleSectors.push_back({x, z});
                else if (dirty) m_cookDirty.erase({x, z});
            }
        glm::vec3 eye = transform().position();
        if (Camera* cam = scene().mainCamera()) eye = cam->transform().position();
        const glm::vec2 e(eye.x, eye.z);
        auto dist = [&](glm::ivec2 s) {
            const glm::vec4 b = d->sectorBounds(s.x, s.y);
            return glm::length(glm::vec2(b.x + b.z, b.y + b.w) * 0.5f - e);
        };
        std::sort(m_staleSectors.begin(), m_staleSectors.end(), [&](glm::ivec2 a, glm::ivec2 b) { return dist(a) > dist(b); });
        if (!m_staleSectors.empty() && !scope.limited) log::info("Terrain: cooking {} of {} sectors in the background", m_staleSectors.size(), n.x * n.y);
    }
    if (m_staleSectors.empty()) return;
    // A few sectors per job (the snapshot stays alive in the job; a newer one
    // recomputes what's stale).
    std::vector<glm::ivec2> batch;
    while (!m_staleSectors.empty() && batch.size() < 4) {
        batch.push_back(m_staleSectors.back());
        m_staleSectors.pop_back();
    }
    m_cookJob = jobs::submit(
        [d, batch](const std::atomic<bool>& cancelled) {
            for (glm::ivec2 s : batch) {
                if (cancelled) return;
                std::string error;
                if (!d->cookSector(s.x, s.y, &error)) log::warnOnce("Terrain: can't write a cooked sector: " + error);
            }
        },
        jobs::Lane::Background);
}

std::unordered_map<uint64_t, std::vector<uint64_t>> Terrain::waterParents(const TerrainData* snapshot) const
{
    std::unordered_map<uint64_t, std::vector<uint64_t>> out;
    if (snapshot)
        for (size_t i = 0; i < snapshot->riverCount(); ++i) {
            const TerrainData::RiverLinks l = snapshot->riverLinks(i);
            auto& ps = out[snapshot->riverId(i)];
            for (int r : {l.mouthRiver, l.sourceRiver})
                if (r >= 0) ps.push_back(snapshot->riverId(size_t(r)));
            for (int k : {l.mouthLake, l.sourceLake})
                if (k >= 0) ps.push_back(snapshot->lakeId(size_t(k)));
        }
    // Named joins (they may be newer than the snapshot).
    scene().forEachActive<River>([&](River& r) {
        for (uint64_t p : {r.joinsInto.id(), r.branchesFrom.id()})
            if (p) out[r.id()].push_back(p);
    });
    return out;
}

bool Terrain::roadsChanged(glm::vec4& area, glm::vec4& ground)
{
    area = glm::vec4(1e30f, 1e30f, -1e30f, -1e30f);
    ground = area;
    auto growGround = [&](const glm::vec4& b) {
        if (b.x > b.z) return;
        ground = glm::vec4(glm::min(glm::vec2(ground), glm::vec2(b)), glm::max(glm::vec2(ground.z, ground.w), glm::vec2(b.z, b.w)));
    };
    auto grow = [&](const glm::vec4& b) {
        if (b.x > b.z) return;
        area = glm::vec4(glm::min(glm::vec2(area), glm::vec2(b)), glm::max(glm::vec2(area.z, area.w), glm::vec2(b.z, b.w)));
    };
    std::unordered_map<uint64_t, std::pair<std::string, glm::vec4>> now;
    for (const auto& o : scene().objects()) {
        auto* road = dynamic_cast<TerrainSpline*>(o.get());
        if (!road || road->isDestroyed() || !road->activeInHierarchy()) continue;
        auto& entry = now[road->id()];
        entry = {road->terrainState(), road->bounds()};
        auto old = m_roads.find(road->id());
        if (old == m_roads.end()) {
            grow(entry.second);
        } else if (old->second.first != entry.first) {
            grow(old->second.second); // where it was...
            grow(entry.second);       // ...and where it is now
        }
    }
    // Stamps: a moved or edited stamp re-shapes only the land it covered and
    // covers. That is ground under the water and roads, like a brush stroke
    // (`ground`: the rebuild grows it by what follows the ground there).
    const TypeInfo* stampType = TypeRegistry::get().find("TerrainStamp");
    scene().forEach<TerrainStamp>([&](TerrainStamp& s) {
        if (!s.isActive()) return;
        const glm::vec3 p = s.transform().position();
        const std::string state = std::to_string(p.x) + "," + std::to_string(p.y) + "," + std::to_string(p.z) + "," +
                                  std::to_string(stampInputs(s)) + (stampType ? SceneSerializer::serializeFields(*stampType, &s).dump() : std::string());
        const float r = s.reach() + 4.0f;
        const glm::vec4 b(p.x - r, p.z - r, p.x + r, p.z + r);
        const uint64_t key = (s.gameObject().id() * 31u) ^ (uint64_t(reinterpret_cast<uintptr_t>(&s)) << 1) ^ 0x4000000000000000ull;
        auto& entry = now[key];
        entry = {state, b};
        auto old = m_roads.find(key);
        if (old == m_roads.end()) {
            growGround(b);
        } else if (old->second.first != entry.first) {
            growGround(old->second.second);
            growGround(b);
        }
    });
    // Sub-biome masks: what grows changes, and the ground's look; the same local refresh does both.
    const TypeInfo* maskType = TypeRegistry::get().find("TerrainMask");
    scene().forEach<TerrainMask>([&](TerrainMask& m) {
        if (!m.isActive()) return;
        std::string state = maskType ? SceneSerializer::serializeFields(*maskType, &m).dump() : std::string();
        glm::vec4 b;
        if (Spline* s = m.gameObject().getComponent<Spline>()) {
            const auto path = s->path();
            state += "s" + std::to_string(s->version());
            const float r = 0.5f * m.width * path->maxWidth() + m.falloff + 4.0f;
            b = path->empty() ? glm::vec4(1e30f, 1e30f, -1e30f, -1e30f)
                              : glm::vec4(path->boundsMin().x - r, path->boundsMin().z - r, path->boundsMax().x + r, path->boundsMax().z + r);
        } else {
            const glm::vec3 c = m.transform().position();
            state += std::to_string(c.x) + "," + std::to_string(c.z);
            const float r = m.radius + m.falloff + 4.0f;
            b = {c.x - r, c.z - r, c.x + r, c.z + r};
        }
        // (Keyed apart from objects: components have no id of their own.)
        const uint64_t key = (m.gameObject().id() * 31u) ^ (uint64_t(reinterpret_cast<uintptr_t>(&m)) << 1) ^ 0x8000000000000000ull;
        auto& entry = now[key];
        entry = {std::move(state), b};
        auto old = m_roads.find(key);
        if (old == m_roads.end()) {
            grow(b);
        } else if (old->second.first != entry.first) {
            grow(old->second.second);
            grow(b);
        }
    });
    // Rivers and lakes: a changed body re-shapes the land where it was and
    // where it is, and that of the rivers whose surface depends on it (those
    // flowing into it or leaving it, and theirs in turn), and of the roads
    // that follow the ground across those. Other water stays as it is.
    constexpr uint64_t kRiverKey = 0x2000000000000000ull, kLakeKey = 0x1000000000000000ull;
    std::unordered_map<uint64_t, glm::vec4> bodyBounds;
    std::vector<uint64_t> changedWater;
    glm::vec4 water(1e30f, 1e30f, -1e30f, -1e30f);
    auto growWater = [&](const glm::vec4& b) {
        if (b.x > b.z) return;
        water = glm::vec4(glm::min(glm::vec2(water), glm::vec2(b)), glm::max(glm::vec2(water.z, water.w), glm::vec2(b.z, b.w)));
    };
    auto trackWater = [&](uint64_t id, uint64_t key, std::string state, glm::vec4 b) {
        bodyBounds[id] = b;
        auto& entry = now[key];
        entry = {std::move(state), b};
        auto old = m_roads.find(key);
        if (old == m_roads.end() || old->second.first != entry.first) {
            changedWater.push_back(id);
            growWater(b);
            if (old != m_roads.end()) growWater(old->second.second);
        }
    };
    scene().forEachActive<River>([&](River& r) { trackWater(r.id(), r.id() ^ kRiverKey, "river" + r.terrainState(), r.bounds()); });
    scene().forEachActive<Lake>([&](Lake& l) { trackWater(l.id(), l.id() ^ kLakeKey, "lake" + l.terrainState(), l.bounds()); });
    for (const auto& [key, entry] : m_roads)
        if (!now.count(key)) {
            grow(entry.second); // removed
            if ((key & 0x4000000000000000ull) && entry.first.rfind("river", 0) != 0 && entry.first.rfind("lake", 0) != 0)
                growGround(entry.second); // (a stamp, maybe: under the water)
            const bool river = entry.first.rfind("river", 0) == 0, lake = entry.first.rfind("lake", 0) == 0;
            if (river || lake) {
                changedWater.push_back(key ^ (river ? kRiverKey : kLakeKey));
                growWater(entry.second);
            }
        }
    if (!changedWater.empty()) {
        // The rivers depending on a changed body, transitively.
        std::unordered_map<uint64_t, std::vector<uint64_t>> dependents;
        // (Joins as the last snapshot found them; m_data without the lock: only the main thread writes it.)
        for (const auto& [child, ps] : waterParents(m_data.get()))
            for (uint64_t p : ps) dependents[p].push_back(child);
        std::unordered_set<uint64_t> seen(changedWater.begin(), changedWater.end());
        for (size_t k = 0; k < changedWater.size(); ++k)
            if (auto d = dependents.find(changedWater[k]); d != dependents.end())
                for (uint64_t child : d->second)
                    if (seen.insert(child).second) {
                        changedWater.push_back(child);
                        if (auto b = bodyBounds.find(child); b != bodyBounds.end()) growWater(b->second);
                    }
    }
    if (water.x <= water.z) {
        grow(water);
        for (const auto& o : scene().objects())
            if (auto* road = dynamic_cast<TerrainSpline*>(o.get()); road && !road->isDestroyed() && road->activeInHierarchy() && road->followGround) {
                const glm::vec4 b = road->bounds();
                if (b.x <= water.z && b.z >= water.x && b.y <= water.w && b.w >= water.y) grow(b);
            }
    }
    m_roads = std::move(now);
    return area.x <= area.z || ground.x <= ground.z;
}

void Terrain::start()
{
    glm::vec4 shapes, ground;
    roadsChanged(shapes, ground); // (the roads the first build includes: no change yet)
    m_editArea = m_shapeArea = glm::vec4(1e30f, 1e30f, -1e30f, -1e30f);
    m_started = true;
    data();
    m_lod = std::make_unique<TerrainLod>(renderer());
    rebuild(); // materials, LOD data, colliders; preloads the view
    m_plants = std::make_unique<TerrainPlants>(*this);
    m_plants->update();
}

void Terrain::update(float dt)
{
    VE_PROFILE("Terrain");
    m_sinceRebuild += dt;
    m_sinceCheck += dt;
    m_sinceColliders += dt;
    // Serializing every field (stamps, biomes) is too costly for every frame;
    // edits are picked up within a quarter second (code can call markDirty()).
    // While the editor drags something (and briefly after), changes wait: one
    // rebuild when it's let go, not one every quarter second of the drag.
    const bool held = engine().worldEditsHeld();
    if (m_sinceCheck >= 0.25f && !held) {
        m_sinceCheck = 0.0f;
        refreshBiomeAssets(); // a .biome file was edited (editor or on disk)
        if (editState().dump() != m_editState) m_dirty = true;
        // Road splines: like a brush stroke, only the land around them changes.
        glm::vec4 roads, ground;
        if (roadsChanged(roads, ground)) {
            auto merge = [](glm::vec4& into, const glm::vec4& b) {
                if (b.x > b.z) return;
                into = glm::vec4(glm::min(glm::vec2(into), glm::vec2(b)), glm::max(glm::vec2(into.z, into.w), glm::vec2(b.z, b.w)));
            };
            merge(m_shapeArea, roads); // (roads, masks, water: already their whole reach)
            merge(m_editArea, ground); // (stamps: like brush strokes)
            m_dirty = true;
        }
    }
    if (m_dirty && m_sinceRebuild > 0.25f && !held) rebuild();
    m_sincePlants += dt;
    if (m_sincePlants >= 0.25f && !held) {
        m_sincePlants = 0.0f;
        m_plants->update();
    }
    updateCooking(dt);
    updateNodes(false);
    if (m_sinceColliders >= 0.1f) updateColliders(false);
}

void Terrain::rebuild()
{
    m_dirty = false;
    m_sinceRebuild = 0.0f;
    // Only brush edits since the last rebuild: everything outside the brushed
    // area (sample tiles, LOD meshes, colliders, foliage, grass) stays.
    std::string state = editState().dump();
    const bool editsOnly = m_data && state == m_editState && !m_editsReplaced && (m_editArea.x <= m_editArea.z || m_shapeArea.x <= m_shapeArea.z);
    std::shared_ptr<const TerrainData> old = m_data;
    auto fresh = generate(editsOnly);
    // Ground edits (brushes, stamps) reach the rivers and roads that follow
    // the ground there along their whole length; road, mask and water changes
    // came with their reach.
    glm::vec4 area = m_shapeArea;
    if (m_editArea.x <= m_editArea.z) {
        const glm::vec4 g = editsOnly ? fresh->editReach(m_editArea) : m_editArea;
        area = area.x <= area.z ? glm::vec4(glm::min(glm::vec2(area), glm::vec2(g)), glm::max(glm::vec2(area.z, area.w), glm::vec2(g.z, g.w))) : g;
    }
    if (editsOnly) fresh->adoptTiles(*old, area);
    {
        std::lock_guard lock(m_mutex);
        m_data = fresh;
    }
    m_editState = std::move(state);
    ++m_version;
    m_changes.push_back({m_version, editsOnly, area});
    if (m_changes.size() > 64) m_changes.erase(m_changes.begin());
    m_editArea = m_shapeArea = glm::vec4(1e30f, 1e30f, -1e30f, -1e30f);
    m_editsReplaced = false;
    if (!m_started) return;
    fillFarColor(rockMaterial); // (the LOD meshes read the look, rock included)
    TerrainLod::Settings ls;
    ls.nodeCells = chunkCells;
    ls.lodFactor = std::max(lodFactor, 1.1f);
    m_lod->setData(fresh, *this, ls, editsOnly ? &area : nullptr);
    updateMaterials();
    if (engine().loading() && !m_loadTask) {
        // Behind a loading screen: meshes come from the worker over the next
        // frames (colliders follow in update()) instead of blocking here.
        m_loadTask = true;
        updateNodes(false);
        const uint64_t id = this->id();
        Scene* s = &scene();
        engine().addLoadTask("Shaping the land", [s, id] {
            auto* t = dynamic_cast<Terrain*>(s->findById(id));
            return t ? t->loadProgress() : 1.0f;
        });
        return;
    }
    updateColliders(!editsOnly, editsOnly ? &area : nullptr);
    updateNodes(!editsOnly);
}

float Terrain::loadProgress() const
{
    if (!m_lod) return 0.0f;
    const TerrainLod::Stats& s = m_lod->stats();
    if (s.missing == 0 && s.pending == 0) return 1.0f;
    return std::min(0.99f, float(s.drawn) / float(s.drawn + s.missing + s.pending));
}

bool Terrain::changedOnlyIn(uint64_t version, glm::vec4& area) const
{
    area = glm::vec4(1e30f, 1e30f, -1e30f, -1e30f);
    if (m_changes.empty() || m_changes.front().version > version + 1) return false; // history doesn't reach back
    for (const Change& c : m_changes) {
        if (c.version <= version) continue;
        if (!c.editsOnly) return false;
        area = glm::vec4(glm::min(glm::vec2(area), glm::vec2(c.area)), glm::max(glm::vec2(area.z, area.w), glm::vec2(c.area.z, c.area.w)));
    }
    return area.x <= area.z;
}

// -----------------------------------------------------------------------------
// Sculpting & painting
// -----------------------------------------------------------------------------

void Terrain::applyBrush(const Brush& brush, glm::vec2 centre, float dt)
{
    const auto d = data();
    const float cs = d->cellSize, r = std::max(brush.radius, cs);
    const glm::vec2 u = (centre - d->origin) / cs;
    const int i0 = std::max(0, int(std::floor(u.x - r / cs)) - 1), i1 = std::min(d->res - 1, int(std::ceil(u.x + r / cs)) + 1);
    const int j0 = std::max(0, int(std::floor(u.y - r / cs)) - 1), j1 = std::min(d->res - 1, int(std::ceil(u.y + r / cs)) + 1);
    if (i0 > i1 || j0 > j1 || dt <= 0.0f) return;
    const int w = i1 - i0 + 1, h = j1 - j0 + 1;
    constexpr int T = TerrainEdits::kTile, S = TerrainEdits::kSide;

    // Current heights (generator + edits so far): smoothing and flattening work on them.
    std::vector<float> cur(size_t(w) * h);
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            const glm::ivec2 g = d->editCoord(i, j);
            cur[size_t(j - j0) * w + size_t(i - i0)] = d->baseHeight(d->samplePosition(i, j)) + m_edits.height(g.x, g.y);
        }
    auto at = [&](int i, int j) { return cur[size_t(std::clamp(j, j0, j1) - j0) * w + size_t(std::clamp(i, i0, i1) - i0)]; };

    // Tiles touched by this step are copied once (snapshots may share the old ones).
    std::unordered_map<int64_t, std::shared_ptr<TerrainEdits::Tile>> work;
    auto writable = [&](int tx, int tz) -> TerrainEdits::Tile& {
        const int64_t k = TerrainEdits::key(tx, tz);
        if (auto it = work.find(k); it != work.end()) return *it->second;
        const auto old = m_edits.tiles.find(k);
        auto t = old != m_edits.tiles.end() ? std::make_shared<TerrainEdits::Tile>(*old->second) : std::make_shared<TerrainEdits::Tile>();
        return *work.emplace(k, std::move(t)).first->second;
    };
    // A sample on a tile border belongs to both tiles (and a corner to four).
    auto forTiles = [&](glm::ivec2 g, auto&& fn) {
        const int tx = floorDiv(g.x, T), tz = floorDiv(g.y, T);
        const int lx = g.x - tx * T, lz = g.y - tz * T;
        for (int dz = 0; dz <= (lz == 0 ? 1 : 0); ++dz)
            for (int dx = 0; dx <= (lx == 0 ? 1 : 0); ++dx) fn(writable(tx - dx, tz - dz), size_t(lz + dz * T) * S + size_t(lx + dx * T));
    };

    const float rate = std::clamp(brush.strength, 0.0f, 1.0f);
    const float approach = std::min(1.0f, rate * 12.0f * dt); // smooth / flatten: fraction of the way per step
    for (int j = j0; j <= j1; ++j) {
        for (int i = i0; i <= i1; ++i) {
            const float dist = glm::length(d->samplePosition(i, j) - centre);
            if (dist >= r) continue;
            const float f = 1.0f - glm::smoothstep(r * 0.5f, r, dist);
            const glm::ivec2 g = d->editCoord(i, j);
            const float hNow = at(i, j);
            float delta = 0.0f;
            switch (brush.mode) {
            case Brush::Mode::Raise: delta = rate * 8.0f * dt * f; break;
            case Brush::Mode::Lower: delta = -rate * 8.0f * dt * f; break;
            case Brush::Mode::Smooth: {
                float sum = 0.0f;
                for (int b = -1; b <= 1; ++b)
                    for (int a = -1; a <= 1; ++a) sum += at(i + a, j + b);
                delta = (sum / 9.0f - hNow) * approach * f;
                break;
            }
            case Brush::Mode::Flatten: delta = (brush.height - hNow) * approach * f; break;
            case Brush::Mode::Paint: {
                const float amount = rate * 4.0f * dt * f * 255.0f;
                const auto biome = uint8_t(std::clamp(brush.biome, 0, 254));
                forTiles(g, [&](TerrainEdits::Tile& t, size_t k) {
                    // Painting over another biome first fades it out.
                    float p = t.paint[k];
                    if (t.biome[k] == biome || p <= 0.0f) {
                        t.biome[k] = biome;
                        p = std::min(255.0f, p + amount);
                    } else if (p <= amount) {
                        t.biome[k] = biome;
                        p = amount - p;
                    } else {
                        p -= amount;
                    }
                    t.paint[k] = uint8_t(std::lround(p));
                });
                break;
            }
            }
            if (delta != 0.0f)
                forTiles(g, [&](TerrainEdits::Tile& t, size_t k) { t.height[k] = std::clamp(t.height[k] + delta, -300.0f, 300.0f); });
        }
    }
    for (auto& [k, t] : work) m_edits.tiles[k] = std::move(t);
    const glm::vec2 lo = d->samplePosition(i0, j0), hi = d->samplePosition(i1, j1);
    m_editArea = glm::vec4(glm::min(glm::vec2(m_editArea), lo), glm::max(glm::vec2(m_editArea.z, m_editArea.w), hi));
    ++m_editsVersion;
    m_dirty = true;
}

void Terrain::clearEdits()
{
    if (m_edits.empty()) return;
    m_edits.tiles.clear();
    m_editsReplaced = true;
    ++m_editsVersion;
    m_dirty = true;
}

Json Terrain::editsJson() const
{
    // Per edited tile: heights in cm (int16), painted biome and strength (bytes), base64.
    Json tiles = Json::array();
    std::vector<int64_t> keys;
    for (const auto& [k, t] : m_edits.tiles) keys.push_back(k);
    std::sort(keys.begin(), keys.end()); // stable files
    for (int64_t k : keys) {
        const TerrainEdits::Tile& t = *m_edits.tiles.at(k);
        std::vector<int16_t> cm(t.height.size());
        for (size_t i = 0; i < cm.size(); ++i) cm[i] = int16_t(std::clamp(std::lround(t.height[i] * 100.0f), -32767l, 32767l));
        const glm::ivec2 c = terrainTileCoords(k);
        tiles.push_back({{"x", c.x}, {"z", c.y},
                         {"height", str::base64Encode(cm.data(), cm.size() * sizeof(int16_t))},
                         {"biome", str::base64Encode(t.biome.data(), t.biome.size())},
                         {"paint", str::base64Encode(t.paint.data(), t.paint.size())}});
    }
    return Json{{"tileCells", TerrainEdits::kTile}, {"tiles", tiles}};
}

void Terrain::setEditsJson(const Json& j)
{
    TerrainEdits edits;
    if (j.is_object() && j.value("tileCells", 0) == TerrainEdits::kTile && j.contains("tiles")) {
        constexpr size_t n = size_t(TerrainEdits::kSide) * TerrainEdits::kSide;
        for (const Json& e : j["tiles"]) {
            auto t = std::make_shared<TerrainEdits::Tile>();
            const auto cm = str::base64Decode(e.value("height", std::string()));
            const auto biome = str::base64Decode(e.value("biome", std::string()));
            const auto paint = str::base64Decode(e.value("paint", std::string()));
            if (cm.size() != n * 2 || biome.size() != n || paint.size() != n) {
                log::warn("Terrain: ignoring a malformed edit tile");
                continue;
            }
            for (size_t i = 0; i < n; ++i) t->height[i] = float(int16_t(uint16_t(cm[2 * i] | cm[2 * i + 1] << 8))) / 100.0f;
            t->biome = biome;
            t->paint = paint;
            edits.tiles[TerrainEdits::key(e.value("x", 0), e.value("z", 0))] = std::move(t);
        }
    }
    if (edits.empty() && m_edits.empty()) return;
    // (Undoing something else on this object brings the same ones back: no reason to make the ground anew.)
    if (edits.tiles.size() == m_edits.tiles.size() && editsJson() == j) return;
    m_edits = std::move(edits);
    m_editsReplaced = true;
    ++m_editsVersion;
    m_dirty = true;
}

void Terrain::onDestroy()
{
    if (GameObject* nodes = m_nodeObject.get(scene())) nodes->destroy();
    m_nodeObject.reset();
    m_nodeRenderers.clear();
    m_colliderTiles.clear(); // components die with this object
    m_lod.reset();
    m_plants.reset(); // (what it grew are children: they go with this object)
}

uint32_t Terrain::drawnNodes() const
{
    return m_lod ? m_lod->stats().drawn : 0;
}

namespace {

// Normal x/y, roughness and AO in one linear RGBA texture (two fetches per
// layer instead of four). Maps of different sizes are resampled to the largest.
std::shared_ptr<Texture> packSurfaceMap(Renderer& r, const AssetManager& assets, const TerrainMaterial& m)
{
    ImagePixels maps[3];
    const std::string* paths[3] = {&m.normal, &m.roughness, &m.ao};
    int w = 1, h = 1;
    for (int k = 0; k < 3; ++k) {
        if (paths[k]->empty()) continue;
        maps[k] = assets.loadPixels(*paths[k]); // (also from a packaged game's cooked copy)
        w = std::max(w, maps[k].width);
        h = std::max(h, maps[k].height);
    }
    std::vector<uint8_t> px(size_t(w) * h * 4);
    const uint8_t defaults[4] = {128, 128, uint8_t(std::clamp(m.roughnessValue, 0.0f, 1.0f) * 255.0f + 0.5f), 255};
    auto at = [&](const ImagePixels& img, int x, int y, int c) {
        return img.rgba[(size_t(y * img.height / h) * img.width + size_t(x * img.width / w)) * 4 + c];
    };
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t* o = &px[(size_t(y) * w + x) * 4];
            o[0] = maps[0].width ? at(maps[0], x, y, 0) : defaults[0];
            o[1] = maps[0].width ? at(maps[0], x, y, 1) : defaults[1];
            o[2] = maps[1].width ? at(maps[1], x, y, 0) : defaults[2];
            o[3] = maps[2].width ? at(maps[2], x, y, 0) : defaults[3];
        }
    }
    return Texture::create2D(r, uint32_t(w), uint32_t(h), VK_FORMAT_R8G8B8A8_UNORM, px.data(), px.size(), true,
                             SamplerType::LinearRepeat, "TerrainSurface:" + m.normal);
}

// The albedo with the height map in its alpha (sRGB colour, linear alpha), the
// height resampled to the albedo's size.
std::shared_ptr<Texture> packAlbedoHeight(Renderer& r, const AssetManager& assets, const TerrainMaterial& m)
{
    const ImagePixels colour = assets.loadPixels(m.albedo);
    const ImagePixels height = assets.loadPixels(m.height);
    const int w = colour.width, h = colour.height;
    std::vector<uint8_t> px(colour.rgba.begin(), colour.rgba.begin() + ptrdiff_t(size_t(w) * h * 4));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            px[(size_t(y) * w + x) * 4 + 3] = height.rgba[(size_t(y * height.height / h) * height.width + size_t(x * height.width / w)) * 4];
    return Texture::create2D(r, uint32_t(w), uint32_t(h), VK_FORMAT_R8G8B8A8_SRGB, px.data(), px.size(), true,
                             SamplerType::LinearRepeat, "TerrainAlbedoHeight:" + m.albedo);
}

} // namespace

void Terrain::refreshMaterials()
{
    if (m_lod) updateMaterials();
}

void Terrain::setOverlay(std::shared_ptr<Texture> picture, glm::vec4 area)
{
    if (!picture && !m_overlay) return;
    m_overlay = std::move(picture);
    m_overlayArea = area;
    refreshMaterials();
}

std::function<float(glm::vec2)> Terrain::spread(Spread what, const std::string& name) const
{
    const auto d = data();
    switch (what) {
    case Spread::Biome:
        if (const int b = d->biomeIndex(name); b >= 0) return [d, b](glm::vec2 p) { return d->biomeWeight(b, p.x, p.y); };
        return {};
    case Spread::SubBiome:
        if (const int s = d->subBiomeIndex(name); s >= 0) return [d, s](glm::vec2 p) { return d->subBiomeWeight(s, p.x, p.y); };
        return {};
    case Spread::Foliage: {
        const Foliage* f = foliage();
        const int layer = f && f->system() ? f->layerIndex(name) : -1;
        return layer >= 0 ? f->system()->expected(uint32_t(layer)) : nullptr;
    }
    case Spread::Grass:
        for (const Transform* c : transform().children())
            if (const auto* g = dynamic_cast<const GrassLayer*>(&c->gameObject()); g && g->name() == name) {
                const auto mask = g->maskFunction();
                if (!mask) return {};
                return [mask](glm::vec2 p) {
                    const glm::vec4 m = mask(p);
                    return m.x * (1.0f - m.w);
                };
            }
        return {};
    }
    return {};
}

void Terrain::updateMaterials()
{
    Renderer& r = renderer();
    if (!m_shader) {
        ShaderDesc desc;
        desc.name = "Terrain";
        desc.vertex = "terrain.vert";
        desc.fragment = "terrain.frag";
        desc.depthFragment = "terrain_prepass.frag";
        desc.shadowVertex = "terrain_shadow.vert"; // same geomorph as the colour pass
        desc.probeCapture = true; // (reflection probes see the ground)
        desc.rayTracing = RayTracedSurface::Terrain; // ray hits (reflections, GI bounce off screen) see the splat layers' colours
        m_shader = r.createShader(desc);
    }
    std::shared_ptr<Texture> detail;
    if (!detailTexture.empty()) {
        try {
            detail = assets().loadTexture(detailTexture); // (data: its TextureSettings, e.g. *_detail)
        } catch (const std::exception& e) {
            log::warn("Terrain: {}", e.what());
        }
    }
    if (!detail) {
        // The shader always samples slot 0: mid-grey (0.5) is its neutral value.
        if (!m_flatDetail) {
            const uint8_t grey[4] = {128, 128, 128, 255};
            m_flatDetail = Texture::create2D(r, 1, 1, VK_FORMAT_R8G8B8A8_UNORM, grey, sizeof(grey), false,
                                             SamplerType::LinearRepeat, "terrain flat detail");
        }
        detail = m_flatDetail;
    }
    // Splat layers (TerrainData::ground()'s, then rock): a row of parameters each in a small
    // float texture. Textures are loaded once and kept while in use.
    std::vector<const TerrainMaterial*> layers;
    for (const auto& b : biomes) layers.push_back(&b.material);
    for (const auto& s : subBiomes)
        if (s.ownGround) layers.push_back(&s.material);
    layers.push_back(&rockMaterial);
    std::unordered_map<std::string, std::shared_ptr<Texture>> keep;
    auto layerTexture = [&](const std::string& key, auto make) -> float {
        auto it = keep.find(key);
        if (it == keep.end()) {
            auto old = m_layerTextures.find(key);
            std::shared_ptr<Texture> tex;
            try {
                tex = old != m_layerTextures.end() ? old->second : make();
            } catch (const std::exception& e) {
                log::warn("Terrain: {}", e.what());
            }
            it = keep.emplace(key, tex).first;
        }
        return it->second ? float(it->second->index()) : -1.0f;
    };
    std::vector<float> table;
    bool anyTextured = false;
    for (const TerrainMaterial* lm : layers) {
        float albedo = -1.0f, surface = -1.0f;
        if (lm->textured()) {
            anyTextured = true;
            if (!lm->albedo.empty() && !lm->height.empty())
                albedo = layerTexture("albedo:" + lm->albedo + "|" + lm->height, [&] { return packAlbedoHeight(r, assets(), *lm); });
            else if (!lm->albedo.empty())
                albedo = layerTexture("albedo:" + lm->albedo, [&] { return assets().loadTexture(lm->albedo); });
            if (!lm->normal.empty() || !lm->roughness.empty() || !lm->ao.empty())
                surface = layerTexture("surface:" + lm->normal + "|" + lm->roughness + "|" + lm->ao + "|" + std::to_string(lm->roughnessValue),
                                       [&] { return packSurfaceMap(r, assets(), *lm); });
        }
        table.insert(table.end(), {albedo, surface, 1.0f / std::max(lm->size, 0.01f), lm->normalStrength,
                                   lm->tint.x, lm->tint.y, lm->tint.z, lm->roughnessValue,
                                   std::clamp(lm->biomeColor, 0.0f, 1.0f), lm->albedo.empty() ? 0.0f : std::max(lm->heightScale, 0.0f),
                                   std::clamp(lm->microShadow, 0.0f, 1.0f), 0.0f});
    }
    m_layerTextures = std::move(keep);
    if (!anyTextured) {
        m_layerTable.reset();
        m_layerTableData.clear();
    } else if (table != m_layerTableData) {
        m_layerTable = Texture::create2D(r, 3, uint32_t(layers.size()), VK_FORMAT_R32G32B32A32_SFLOAT, table.data(),
                                         table.size() * sizeof(float), false, SamplerType::NearestClamp, "TerrainLayers");
        m_layerTableData = std::move(table);
    }

    m_levelMaterials.resize(size_t(m_lod->levels()));
    for (int level = 0; level < m_lod->levels(); ++level) {
        auto& m = m_levelMaterials[size_t(level)];
        if (!m) m = r.createMaterial(m_shader);
        m->setTexture(0, detail);
        m->setTexture(1, m_layerTable);
        m->setVector(0, {detailScales, 0.0f, 0.0f});
        m->setVector(1, {rockColor, float(wetnessSlot)});
        m->setVector(2, {waterLevel, float(layers.size() - 1), 0.0f, 0.0f});
        const glm::vec2 morph = m_lod->morphRange(level);
        m->setVector(3, {morph, 0.0f, 0.0f});
        m->setTexture(2, m_overlay);
        m->setVector(4, {m_overlayArea.x, m_overlayArea.y, 1.0f / std::max(m_overlayArea.z - m_overlayArea.x, 0.01f), 1.0f / std::max(m_overlayArea.w - m_overlayArea.y, 0.01f)});
    }
}

void Terrain::updateNodes(bool preload)
{
    if (!m_lod) return;
    glm::vec3 eye = transform().position();
    if (Camera* cam = scene().mainCamera()) eye = cam->transform().position();
    m_lod->update(eye, preload, engine().loading()); // behind a loading screen: no upload budget

    // The drawn nodes go to pooled MeshRenderers on a child object. Node
    // vertices are in world space, so the child keeps an identity transform.
    GameObject* nodes = m_nodeObject.get(scene());
    if (!nodes) { // first time, or something deleted the child (and its renderers with it)
        nodes = &scene().spawn("TerrainNodes");
        nodes->hideInHierarchy = true;
        nodes->setParent(this, false);
        m_nodeObject = nodes;
        m_nodeRenderers.clear();
    }
    const glm::mat4& world = nodes->transform().worldMatrix();
    if (world != glm::mat4(1.0f)) {
        nodes->setParent(nullptr, false); // the terrain moved: back to the origin
        nodes->transform().setLocalPosition(glm::vec3(0.0f));
        nodes->transform().setLocalRotation(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
        nodes->transform().setLocalScale(glm::vec3(1.0f));
        nodes->setParent(this, true);
    }
    const auto& drawn = m_lod->drawn();
    while (m_nodeRenderers.size() < drawn.size()) m_nodeRenderers.push_back(&nodes->addComponent<MeshRenderer>());
    for (size_t i = 0; i < m_nodeRenderers.size(); ++i) {
        MeshRenderer& mr = *m_nodeRenderers[i];
        if (i < drawn.size()) {
            mr.mesh = drawn[i].mesh;
            mr.materials = {m_levelMaterials[size_t(std::min<int>(drawn[i].level, int(m_levelMaterials.size()) - 1))]};
        } else {
            mr.mesh = nullptr;
            mr.materials.clear();
        }
    }
}

void Terrain::updateColliders(bool force, const glm::vec4* area)
{
    m_sinceColliders = 0.0f;
    const auto d = data();
    const glm::vec3 centre = transform().position();
    if (force) {
        for (auto& [key, rb] : m_colliderTiles) removeComponent(rb);
        m_colliderTiles.clear();
    }
    if (force) {
        for (auto& [key, p] : m_pendingColliders) p.job.cancel();
        m_pendingColliders.clear();
    }
    if (area) {
        // Local edits (brush, a moved stamp / road / mask): the tiles under the
        // area are re-sampled on the job pool; their old bodies stay until the
        // new ones are ready (nothing falls through meanwhile).
        const float ts = float(TerrainData::kTileCells) * d->cellSize;
        for (const auto& [key, body] : m_colliderTiles) {
            const glm::vec2 lo = d->origin + glm::vec2(terrainTileCoords(key)) * ts;
            if (lo.x <= area->z && lo.x + ts >= area->x && lo.y <= area->w && lo.y + ts >= area->y) requestCollider(key, d, centre.y);
        }
    }
    // Finished jobs: their bodies replace the old ones (a few per call: making
    // a heightfield body isn't free). Results of an older terrain are redone.
    {
        int made = 0;
        for (auto it = m_pendingColliders.begin(); it != m_pendingColliders.end() && made < 4;) {
            PendingCollider& p = it->second;
            if (!p.job.done()) {
                ++it;
                continue;
            }
            const int64_t key = it->first;
            if (p.data != d || p.job.cancelled() || p.heights->empty()) {
                requestCollider(key, d, centre.y); // (replaces this entry)
                ++it;
                continue;
            }
            if (auto old = m_colliderTiles.find(key); old != m_colliderTiles.end()) {
                removeComponent(old->second);
                m_colliderTiles.erase(old);
            }
            addColliderTile(key, *d, *p.heights, centre);
            it = m_pendingColliders.erase(it);
            ++made;
        }
    }
    const int cells = TerrainData::kTileCells;
    const float tileSize = float(cells) * d->cellSize;
    const int tiles = (d->res - 2) / cells + 1;
    auto tileOf = [&](glm::vec2 p) { return glm::ivec2(glm::floor((p - d->origin) / tileSize)); };

    // Ground is needed under the camera, every character and every dynamic body.
    // A pile of crates is hundreds of points: merge them per tile into a box
    // (its distance to a tile is <= each point's, so nothing needed is missed).
    struct Focus {
        glm::vec2 lo, hi;
    };
    std::unordered_map<int64_t, Focus> focusByTile;
    auto addFocus = [&](const glm::vec3& p3) {
        const glm::vec2 p(p3.x, p3.z);
        const glm::ivec2 t = tileOf(p);
        auto [it, fresh] = focusByTile.try_emplace(terrainTileKey(t.x, t.y), Focus{p, p});
        if (!fresh) it->second = {glm::min(it->second.lo, p), glm::max(it->second.hi, p)};
    };
    if (Camera* cam = scene().mainCamera()) addFocus(cam->transform().position());
    scene().forEach<CharacterController>([&](CharacterController& c) {
        if (c.isActive()) addFocus(c.transform().position());
    });
    scene().forEach<Rigidbody>([&](Rigidbody& rb) {
        if (rb.isActive() && rb.type == BodyType::Dynamic) addFocus(rb.transform().position());
    });
    std::vector<Focus> focus;
    focus.reserve(focusByTile.size());
    for (const auto& [key, f] : focusByTile) focus.push_back(f);

    auto distToTile = [&](const Focus& f, int tx, int tz) {
        const glm::vec2 lo = d->origin + glm::vec2(float(tx), float(tz)) * tileSize;
        const glm::vec2 q = glm::max(glm::max(lo - f.hi, f.lo - (lo + tileSize)), glm::vec2(0.0f));
        return glm::length(q);
    };
    const float keep = colliderDistance * 1.25f; // hysteresis
    // Drop tiles nothing is near any more (and their pending replacements).
    for (auto it = m_colliderTiles.begin(); it != m_colliderTiles.end();) {
        const glm::ivec2 t = terrainTileCoords(it->first);
        bool needed = false;
        for (const Focus& f : focus) needed = needed || distToTile(f, t.x, t.y) < keep;
        if (needed) {
            ++it;
        } else {
            if (auto p = m_pendingColliders.find(it->first); p != m_pendingColliders.end()) {
                p->second.job.cancel();
                m_pendingColliders.erase(p);
            }
            removeComponent(it->second);
            it = m_colliderTiles.erase(it);
        }
    }
    // Missing tiles within range, nearest first.
    const int reach = int(std::ceil(colliderDistance / tileSize)) + 1;
    std::vector<std::pair<float, int64_t>> wanted;
    for (const Focus& f : focus) {
        const glm::ivec2 c0 = tileOf(f.lo), c1 = tileOf(f.hi);
        for (int tz = std::max(0, c0.y - reach); tz <= std::min(tiles - 1, c1.y + reach); ++tz) {
            for (int tx = std::max(0, c0.x - reach); tx <= std::min(tiles - 1, c1.x + reach); ++tx) {
                const int64_t key = terrainTileKey(tx, tz);
                const float dist = distToTile(f, tx, tz);
                if (m_colliderTiles.count(key) || m_pendingColliders.count(key) || dist >= colliderDistance) continue;
                wanted.push_back({dist, key});
            }
        }
    }
    std::sort(wanted.begin(), wanted.end());
    // Tiles something stands on can't wait: sampled here. The rest are
    // sampled on the job pool and become bodies on a later call.
    for (const auto& [dist, key] : wanted) {
        if (m_colliderTiles.count(key)) continue; // (wanted by two focus boxes)
        if (auto p = m_pendingColliders.find(key); p != m_pendingColliders.end()) {
            // Something stands on a tile whose heights are still being sampled
            // and has no body yet: finish that job now.
            if (dist > 0.0f) continue;
            p->second.job.wait();
            if (p->second.data == d && !p->second.heights->empty()) {
                addColliderTile(key, *d, *p->second.heights, centre);
                m_pendingColliders.erase(p);
                continue;
            }
            m_pendingColliders.erase(p); // (stale: sampled again below)
        }
        if (dist > 0.0f) {
            requestCollider(key, d, centre.y);
            continue;
        }
        const glm::ivec2 t = terrainTileCoords(key);
        const int n = cells + 1;
        std::vector<float> rel(size_t(n) * n);
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i) rel[size_t(j) * n + i] = d->sampleHeight(t.x * cells + i, t.y * cells + j) - centre.y;
        addColliderTile(key, *d, rel, centre);
    }
}

void Terrain::requestCollider(int64_t key, const std::shared_ptr<const TerrainData>& d, float centreY)
{
    if (auto old = m_pendingColliders.find(key); old != m_pendingColliders.end()) old->second.job.cancel();
    PendingCollider p;
    p.heights = std::make_shared<std::vector<float>>();
    p.data = d;
    p.centreY = centreY;
    // (The job holds only shared data: the terrain may be gone when it runs.)
    p.job = jobs::submit([heights = p.heights, d, centreY, t = terrainTileCoords(key)](const std::atomic<bool>& cancelled) {
        const int cells = TerrainData::kTileCells, n = cells + 1;
        std::vector<float> rel(size_t(n) * n);
        for (int j = 0; j < n; ++j) {
            if (cancelled) return; // (no longer wanted: heights stay empty)
            for (int i = 0; i < n; ++i) rel[size_t(j) * n + i] = d->sampleHeight(t.x * cells + i, t.y * cells + j) - centreY;
        }
        *heights = std::move(rel);
    });
    m_pendingColliders[key] = std::move(p);
}

void Terrain::addColliderTile(int64_t key, const TerrainData& d, const std::vector<float>& rel, const glm::vec3& centre)
{
    // 65 x 65 samples, heights relative to this object (the body follows it).
    const int cells = TerrainData::kTileCells, n = cells + 1;
    const glm::ivec2 t = terrainTileCoords(key);
    const glm::vec2 lo = d.samplePosition(t.x * cells, t.y * cells);
    auto& rb = addComponent<Rigidbody>(Collider::heightfield(rel, uint32_t(n), d.cellSize, {lo.x - centre.x, 0.0f, lo.y - centre.z}),
                                       BodyType::Static);
    rb.surface = "Terrain"; // (games look up the biome at the point for grass / sand / mud)
    m_colliderTiles[key] = &rb;
}

namespace {

// Biomes or sub-biomes as a scene stores them: what it had written out in full (kept, not used), then the files.
template <class T>
Json filesJson(const Json& old, const std::vector<T>& list)
{
    Json a = old;
    for (const T& b : list)
        if (!b.asset.empty()) a.push_back({{"asset", b.asset}});
    return a;
}

// The other way: the files, and what is written out in full into `old`.
template <class T>
std::vector<T> fromFilesJson(const Json& j, Json& old, T (*load)(const std::string&), const std::string& terrain)
{
    std::vector<T> out;
    old = Json::array();
    if (!j.is_array()) return out;
    for (const Json& e : j) {
        if (e.is_object() && e.contains("asset") && e["asset"].is_string()) out.push_back(load(e["asset"].get<std::string>()));
        else old.push_back(e);
    }
    if (!old.empty())
        log::warnOnce("Terrain '" + terrain + "': this scene has its biomes written out. They are files now, and these are not used: "
                      "run tools/convert_biomes.py on the project's assets");
    return out;
}

} // namespace

Json Terrain::biomesJson() const
{
    return filesJson(m_oldBiomes, biomes);
}

Json biomeToJson(const TerrainBiome& b)
{
    Json j = Json::object();
    if (const TypeInfo* t = TypeRegistry::get().find("TerrainBiome")) j = SceneSerializer::serializeFields(*t, &b);
    if (b.material.textured()) j["material"] = Terrain::materialJson(b.material);
    if (!b.foliage.empty()) j["foliage"] = plantsToJson(b.foliage);
    if (!b.grass.empty()) j["grass"] = plantsToJson(b.grass);
    return j;
}

TerrainBiome biomeFromJson(const Json& j, const std::string& fallbackName)
{
    TerrainBiome b;
    b.name = fallbackName;
    if (!j.is_object()) return b;
    if (const TypeInfo* t = TypeRegistry::get().find("TerrainBiome")) SceneSerializer::applyFields(*t, &b, j);
    if (!j.contains("color2")) b.color2 = b.color; // one colour: no colour noise
    b.material = Terrain::materialFromJson(j.value("material", Json()));
    b.foliage = plantsFromJson(j.value("foliage", Json()));
    b.grass = plantsFromJson(j.value("grass", Json()));
    return b;
}

TerrainBiome loadBiomeAsset(const std::string& path)
{
    TerrainBiome b = biomeFromJson(*DataAssets::get(path), std::filesystem::path(path).stem().string());
    b.asset = path;
    return b;
}

void Terrain::setBiomesJson(const Json& j)
{
    biomes = fromFilesJson(j, m_oldBiomes, loadBiomeAsset, name());
    if (biomes.empty()) biomes.push_back(TerrainBiome{});
    m_biomeAssetsGeneration = DataAssets::generation();
}

Json Terrain::subBiomesJson() const
{
    return filesJson(m_oldSubBiomes, subBiomes);
}

void Terrain::setSubBiomesJson(const Json& j)
{
    subBiomes = fromFilesJson(j, m_oldSubBiomes, loadSubBiomeAsset, name());
}

Foliage* Terrain::foliage() const
{
    return m_plants ? m_plants->foliage() : nullptr;
}

void Terrain::onGui()
{
    // F1 > World maps: what placement rules read, as a picture (north up).
    if (!engine().ui().debugOverlay) return;
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - 430.0f, 90.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowCollapsed(true, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("World maps")) {
        ImGui::End();
        return;
    }
    bool changed = false;
    for (int m = 0; m < int(TerrainMap::Count); ++m) {
        if (m) ImGui::SameLine();
        changed |= ImGui::RadioButton(terrainMapName(TerrainMap(m)), &m_guiMap, m);
    }
    changed |= ImGui::Checkbox("Whole terrain (else 2 km around the camera)", &m_guiWhole);
    m_guiAge += time().unscaledDeltaTime;
    // The picture is made on a worker (it may read many chunks), shown when ready.
    if (m_guiJob.valid() && m_guiJob.done() && m_guiPixels) {
        const ImagePixels& img = *m_guiPixels;
        m_guiTexture = Texture::create2D(renderer(), uint32_t(img.width), uint32_t(img.height), VK_FORMAT_R8G8B8A8_SRGB, img.rgba.data(),
                                         img.rgba.size(), false, SamplerType::LinearClamp, "World maps view");
        m_guiJob = {};
        m_guiPixels.reset();
    }
    const auto maps = this->maps();
    if (!maps) {
        ImGui::TextUnformatted("None are baked: Bake maps on the Terrain, in the editor");
        ImGui::End();
        return;
    }
    if ((changed || m_guiAge > 2.0f) && !m_guiJob.valid()) {
        m_guiAge = 0.0f;
        glm::vec4 area;
        if (m_guiWhole) {
            const auto d = data();
            area = glm::vec4(d->origin, d->boundsMax());
        } else {
            glm::vec3 eye = transform().position();
            if (Camera* cam = scene().mainCamera()) eye = cam->transform().position();
            area = glm::vec4(eye.x - 1024.0f, eye.z - 1024.0f, eye.x + 1024.0f, eye.z + 1024.0f);
        }
        auto out = std::make_shared<ImagePixels>();
        m_guiPixels = out;
        m_guiJob = jobs::submit([maps, out, map = TerrainMap(m_guiMap), area](const std::atomic<bool>&) { *out = maps->image(map, area, 256); },
                                jobs::Lane::Background);
    }
    if (m_guiTexture)
        if (void* id = ui::System::get().textureId(m_guiTexture)) ImGui::Image(ImTextureID(id), ImVec2(384.0f, 384.0f));
    ImGui::Text("chunks read: %zu of %d", maps->sectorsRead(), maps->sectorCount().x * maps->sectorCount().y);
    ImGui::End();
}

void Terrain::refreshBiomeAssets()
{
    const uint64_t gen = DataAssets::generation();
    if (gen == m_biomeAssetsGeneration) return;
    m_biomeAssetsGeneration = gen;
    for (TerrainBiome& b : biomes) {
        if (b.asset.empty()) continue;
        TerrainBiome fresh = loadBiomeAsset(b.asset);
        // What grows there changes no ground: TerrainPlants looks at it itself.
        b.foliage = fresh.foliage;
        b.grass = fresh.grass;
        if (biomeToJson(fresh) != biomeToJson(b)) {
            b = std::move(fresh);
            m_dirty = true; // (the scene-file state only holds the path: rebuild explicitly)
        }
    }
    for (TerrainSubBiome& s : subBiomes) {
        if (s.asset.empty()) continue;
        TerrainSubBiome fresh = loadSubBiomeAsset(s.asset);
        if (subBiomeToJson(fresh) != subBiomeToJson(s)) {
            s = std::move(fresh);
            m_dirty = true;
        }
    }
}

Json Terrain::materialJson(const TerrainMaterial& m)
{
    Json j = Json::object();
    if (!m.textured()) return j;
    for (auto [key, path] : {std::pair{"albedo", &m.albedo}, {"normal", &m.normal}, {"roughness", &m.roughness}, {"ao", &m.ao}, {"height", &m.height}})
        if (!path->empty()) j[key] = *path;
    j["size"] = m.size;
    j["tint"] = Json{m.tint.x, m.tint.y, m.tint.z};
    j["normalStrength"] = m.normalStrength;
    j["roughnessValue"] = m.roughnessValue;
    j["biomeColor"] = m.biomeColor;
    if (m.heightScale > 0.0f) j["heightScale"] = m.heightScale;
    if (m.microShadow > 0.0f) j["microShadow"] = m.microShadow;
    return j;
}

TerrainMaterial Terrain::materialFromJson(const Json& j)
{
    TerrainMaterial m;
    if (!j.is_object()) return m;
    m.albedo = j.value("albedo", m.albedo);
    m.normal = j.value("normal", m.normal);
    m.roughness = j.value("roughness", m.roughness);
    m.ao = j.value("ao", m.ao);
    m.size = j.value("size", m.size);
    m.tint = vec3From(j.value("tint", Json()), m.tint);
    m.normalStrength = j.value("normalStrength", m.normalStrength);
    m.roughnessValue = j.value("roughnessValue", m.roughnessValue);
    m.height = j.value("height", m.height);
    m.heightScale = j.value("heightScale", m.heightScale);
    m.microShadow = j.value("microShadow", m.microShadow);
    m.biomeColor = j.value("biomeColor", m.biomeColor);
    return m;
}

// -----------------------------------------------------------------------------
// Reflection
// -----------------------------------------------------------------------------

namespace {

// The project's .biome and .subbiome files: which there are is read again every few seconds at most (a panel may ask often).
const std::vector<std::string>& biomeFiles()
{
    static std::vector<std::string> files;
    static std::chrono::steady_clock::time_point read;
    const auto now = std::chrono::steady_clock::now();
    if (read == std::chrono::steady_clock::time_point{} || now - read > std::chrono::seconds(5)) {
        files.clear();
        for (const std::filesystem::path& root : Engine::get().assets().searchPaths())
            for (const std::filesystem::path& f : vfs::list(root, true))
                if (f.extension() == ".biome" || f.extension() == ".subbiome") files.push_back(f.lexically_relative(root).generic_string());
        read = now;
    }
    return files;
}

} // namespace

std::vector<FieldChoice> biomeChoices()
{
    std::vector<FieldChoice> out;
    const auto add = [&](const std::string& name, const char* note, const std::string& file) {
        if (std::none_of(out.begin(), out.end(), [&](const FieldChoice& c) { return c.value == name; })) out.push_back({.value = name, .note = note, .asset = file});
    };
    const Terrain* terrain = Terrain::find(Engine::get().scene());
    if (terrain)
        for (const TerrainBiome& b : terrain->biomes) add(b.name, "", b.asset);
    for (const std::string& f : biomeFiles())
        if (std::filesystem::path(f).extension() == ".biome") add(loadBiomeAsset(f).name, terrain ? "not on this terrain" : "", f);
    return out;
}

std::vector<FieldChoice> subBiomeChoices()
{
    std::vector<FieldChoice> out;
    const Terrain* terrain = Terrain::find(Engine::get().scene());
    if (terrain)
        for (const TerrainSubBiome& s : terrain->subBiomes) out.push_back({.value = s.name, .note = "sub-biome", .asset = s.asset});
    for (const std::string& f : biomeFiles()) {
        if (std::filesystem::path(f).extension() != ".subbiome") continue;
        const std::string name = loadSubBiomeAsset(f).name;
        if (std::none_of(out.begin(), out.end(), [&](const FieldChoice& c) { return c.value == name; }))
            out.push_back({.value = name, .note = terrain ? "sub-biome, not on this terrain" : "sub-biome", .asset = f});
    }
    return out;
}

std::vector<FieldChoice> biomeWeightChoices()
{
    std::vector<FieldChoice> out = biomeChoices();
    for (FieldChoice& c : subBiomeChoices()) out.push_back(std::move(c));
    out.push_back({"*", "everywhere, added to the others"});
    return out;
}

namespace {

template <class T>
bool hasPatches(const T& x) { return x.patchFrequency > 0.0f; }

// What biomes and sub-biomes have in common.
template <class T>
void groundFields(TypeBuilder<T>& t, const char* header)
{
    t.field("color", &TerrainGround::color).color().header(header).tooltip("Main color of the ground.");
    t.field("color2", &TerrainGround::color2).color().label("Second color").tooltip("Color mixed into the main one in soft patches.");
    t.field("colorNoiseFrequency", &TerrainGround::colorNoiseFrequency).range(0.0f, 1.0f).speed(0.0005f).label("Color patch size").asSize().zero("Off")
        .tooltip("Size of the areas in which each color shows. Off shows only the main color.");
    t.field("patchFrequency", &TerrainGround::patchFrequency).range(0.0f, 1.0f).speed(0.0005f).header("Patches").label("Size").asSize().zero("Off")
        .tooltip("Average distance from one patch to the next. Off shows no patches.");
    t.field("patchColor", &TerrainGround::patchColor).template usableIf<T>(hasPatches<T>).label("Color").color().tooltip("Color of worn, dry or wet spots.");
    t.field("patchCoverage", &TerrainGround::patchCoverage).template usableIf<T>(hasPatches<T>).label("Coverage").range(0.0f, 1.0f).speed(0.01f).tooltip("Share of the ground that patches cover, from 0 to 1.");
    t.field("patchStrength", &TerrainGround::patchStrength).template usableIf<T>(hasPatches<T>).label("Strength").range(0.0f, 1.0f).speed(0.01f)
        .tooltip("How much the patch color replaces the ground's. 1 hides it fully.");
}

/// @param coverage the tooltip of `coverage`
template <class T>
void placementFields(TypeBuilder<T>& t, const char* coverage)
{
    t.field("minHeight", &TerrainPlacement::minHeight).speed(0.1f).header("Placement").label("Lowest ground").unit("m")
        .tooltip("Lowest ground it occurs on by itself.");
    t.field("maxHeight", &TerrainPlacement::maxHeight).speed(0.1f).label("Highest ground").unit("m").tooltip("Highest ground it occurs on by itself.");
    t.field("maxSlope", &TerrainPlacement::maxSlope).range(0.0f, 1.0f).speed(0.005f).label("Steepest slope").asSlope()
        .tooltip("Steepest ground it occurs on. 0° is flat, 90° is vertical.");
    t.field("coverage", &TerrainPlacement::coverage).range(0.0f, 1.0f).speed(0.005f).tooltip(coverage);
    t.field("coverageFrequency", &TerrainPlacement::coverageFrequency).template usableIf<T>([](const T& x) { return x.coverage > 0.0f; }).range(0.0f, 1.0f).speed(0.0001f).label("Region size").asSize().zero("Everywhere")
        .tooltip("Size of the regions it covers. Everywhere fills all the ground that the other rules allow.");
}

/// The seeds of both, last and closed.
template <class T>
void seedFields(TypeBuilder<T>& t)
{
    t.field("colorNoiseSeed", &TerrainGround::colorNoiseSeed).header("Advanced", true).label("Color mix seed")
        .tooltip("Change this for a different pattern of the two colors.");
    t.field("patchSeed", &TerrainGround::patchSeed).template usableIf<T>(hasPatches<T>).tooltip("Change this to move the patches.");
    t.field("coverageSeed", &TerrainPlacement::coverageSeed).template usableIf<T>([](const T& x) { return x.coverage > 0.0f; }).tooltip("Change this to move the covered regions.");
}

} // namespace

void registerTerrainTypes(TypeRegistry& r)
{
    // Plain data (biome files and the editor's biome panel). The JSON keys are
    // the scene files' biome keys (see biomeToJson / biomeFromJson).
    r.add<TerrainBiome>("TerrainBiome", [](TypeBuilder<TerrainBiome>& t) {
        t.category("World").asset({.extension = ".biome", .title = "Biome", .about = "A kind of land, with its ground and what grows on it. Changes affect every scene that uses it."});
        t.title("Biome");
        t.about("A kind of land, such as savanna or swamp: how its ground looks, where it lies and what grows there.");
        t.field("name", &TerrainBiome::name).tooltip("What plants, stamps and roads call it. Each biome of a terrain needs its own name.");
        groundFields(t, "Ground");
        placementFields(t, "Share of the allowed ground it covers. 0 leaves it to stamps, masks and the brush. Ignored for the terrain's first biome, which fills the rest.");
        seedFields(t);
    });
    r.add<TerrainSubBiome>("TerrainSubBiome", [](TypeBuilder<TerrainSubBiome>& t) {
        t.category("World").asset({.extension = ".subbiome", .title = "Sub-biome", .folder = "biomes", .about = "A variation inside a biome, such as a clearing or a river bank. Changes affect every scene that uses it."});
        t.title("Sub-biome");
        t.about("A variation within a biome, such as a clearing or a riverbank. It changes only what it sets.");
        t.field("name", &TerrainSubBiome::name).tooltip("What terrain masks, rivers and lakes call it. Each sub-biome of a terrain needs its own name.");
        t.field("parent", &TerrainSubBiome::parent).choices(biomeChoices).label("Parent biome")
            .tooltip("Biome it belongs to. It appears only there. Empty allows every biome.");
        t.field("ownGround", &TerrainSubBiome::ownGround).header("Ground").label("Override ground").tooltip("Uses the ground colors below. Off keeps the biome's own ground.");
        groundFields(t, "");
        placementFields(t, "Share of the allowed ground it covers. 0 leaves it to terrain masks, rivers and lakes.");
        seedFields(t);
    });
    r.add<TerrainMaterial>("TerrainMaterial", [](TypeBuilder<TerrainMaterial>& t) {
        t.category("World");
        t.title("Ground material");
        t.about("Textures for the ground of a biome. Every texture is optional.");
        t.field("albedo", &TerrainMaterial::albedo).assets(".png .jpg .jpeg .tga").label("Color texture")
            .tooltip("Color of the ground. Empty keeps the biome's colors.");
        t.field("normal", &TerrainMaterial::normal).assets(".png .jpg .jpeg .tga").label("Normal map")
            .tooltip("Small bumps that catch the light. Uses the OpenGL convention, where green points up.");
        t.field("roughness", &TerrainMaterial::roughness).assets(".png .jpg .jpeg .tga").label("Roughness map")
            .tooltip("Grayscale: white is rough, black is smooth. Empty uses the Roughness value.");
        t.field("ao", &TerrainMaterial::ao).assets(".png .jpg .jpeg .tga").label("Occlusion map")
            .tooltip("Grayscale: dark where little light reaches, such as between stones.");
        t.field("height", &TerrainMaterial::height).assets(".png .jpg .jpeg .tga").label("Height map")
            .tooltip("Grayscale, white is high. It sharpens the borders with other ground. Empty uses the alpha of the color texture.");
        t.field("size", &TerrainMaterial::size).range(0.05f, 1000.0f).speed(0.05f).header("Appearance").label("Texture size").unit("m")
            .tooltip("Ground that one repeat of the textures covers.");
        t.field("tint", &TerrainMaterial::tint).color().tooltip("Color that multiplies the color texture. White leaves it as it is.");
        t.field("biomeColor", &TerrainMaterial::biomeColor).range(0.0f, 1.0f).speed(0.01f).label("Biome color amount")
            .tooltip("0 shows the texture's own colors, 1 the biome's colors with the detail of the texture.");
        t.field("normalStrength", &TerrainMaterial::normalStrength).range(0.0f, 4.0f).speed(0.01f)
            .tooltip("How strong the bumps of the normal map look. 0 is flat.");
        t.field("roughnessValue", &TerrainMaterial::roughnessValue).range(0.0f, 1.0f).speed(0.01f).label("Roughness")
            .tooltip("Used without a roughness map: 0 is a mirror, 1 is fully matte.");
        t.field("heightScale", &TerrainMaterial::heightScale).range(0.0f, 0.5f).speed(0.002f).label("Relief depth").unit("m")
            .tooltip("How deep the height map looks close to the camera. Stony ground suits 0.03 to 0.08. 0 is flat.");
        t.field("microShadow", &TerrainMaterial::microShadow).range(0.0f, 1.0f).speed(0.01f).label("Small shadows")
            .tooltip("How much the occlusion map also darkens direct light when the sun is low. 0 darkens ambient light only.");
    });
    r.add<Terrain>("Terrain", [](TypeBuilder<Terrain>& t) {
        t.category("World");
        t.about("The landscape: hills, biomes, stamps and brush edits, with what grows on it. Use one in a scene.");
        t.field("size", &Terrain::size).range(16.0f, 16384.0f).speed(1.0f).unit("m")
            .tooltip("Length of each side of the square terrain, centered on the object.");
        t.field("cellSize", &Terrain::cellSize).range(0.25f, 16.0f).speed(0.05f).label("Height sample spacing").unit("m")
            .tooltip("Distance between height samples. Lower shows finer shapes and takes more memory and time.");
        t.field("baseHeight", &Terrain::baseHeight).unit("m").tooltip("Average height of the ground, above the object.");
        t.field("waterLevel", &Terrain::waterLevel).unit("m").tooltip("Height of the sea. Ground below it turns to mud and counts as under water.");
        t.field("seed", &Terrain::seed).label("Random seed").tooltip("Change this for a different landscape.");
        t.field("noiseAmplitude", &Terrain::noiseAmplitude).range(0.0f, 500.0f).header("Hills").label("Hill height").unit("m")
            .tooltip("Difference between the lowest and highest hills. 0 makes none.");
        t.field("noiseFrequency", &Terrain::noiseFrequency).range(0.0f, 0.1f).speed(0.0001f).label("Hill size").asSize()
            .tooltip("Average distance from one hill to the next.");
        t.field("noiseOctaves", &Terrain::noiseOctaves).range(1.0f, 8.0f).label("Hill detail").tooltip("Higher adds smaller bumps to the hills.");
        t.field("waves", &Terrain::waves).hidden();
        t.property("waveHeight", FieldKind::Float, [](const Terrain& x) { return Json(x.waves.x); }, [](Terrain& x, const Json& j) { x.waves.x = j.get<float>(); })
            .notSaved().range(0.0f, 500.0f).label("Rolling wave height").unit("m").zero("Off").tooltip("Height of long, regular waves in the ground.");
        t.property("waveLengthX", FieldKind::Float, [](const Terrain& x) { return Json(x.waves.y > 0.0f ? std::round(glm::two_pi<float>() / x.waves.y * 100.0f) / 100.0f : 0.0f); },
                   [](Terrain& x, const Json& j) { x.waves.y = j.get<float>() > 0.0f ? glm::two_pi<float>() / j.get<float>() : 0.0f; })
            .notSaved().range(0.0f, 10000.0f).speed(1.0f).label("Wave length along X").unit("m").zero("Flat").tooltip("Distance from one wave to the next along the terrain's X axis.");
        t.property("waveLengthZ", FieldKind::Float, [](const Terrain& x) { return Json(x.waves.z > 0.0f ? std::round(glm::two_pi<float>() / x.waves.z * 100.0f) / 100.0f : 0.0f); },
                   [](Terrain& x, const Json& j) { x.waves.z = j.get<float>() > 0.0f ? glm::two_pi<float>() / j.get<float>() : 0.0f; })
            .notSaved().range(0.0f, 10000.0f).speed(1.0f).label("Wave length along Z").unit("m").zero("Flat").tooltip("Distance from one wave to the next along the terrain's Z axis.");
        t.field("heightmap", &Terrain::heightmap).assets(".png .r16 .raw").header("Heightmap")
            .tooltip("Imported heights that replace the base height and hills: a 16-bit grayscale PNG or a raw .r16. Empty generates the land.");
        t.field("heightRange", &Terrain::heightRange).usableIf<Terrain>([](const Terrain& x) { return !x.heightmap.empty(); }).fromTo().unit("m").tooltip("Heights of the heightmap's black and white, above the object.");
        t.field("proceduralOnHeightmap", &Terrain::proceduralOnHeightmap).usableIf<Terrain>([](const Terrain& x) { return !x.heightmap.empty(); }).range(0.0f, 1.0f).speed(0.01f).label("Added hills")
            .tooltip("How much of the hills and waves is added on top of the heightmap. 0 adds none, 1 all.");
        t.field("borderHeight", &Terrain::borderHeight).range(0.0f, 1000.0f).header("Border mountains").label("Mountain height").unit("m")
            .tooltip("Least height of the mountains around the edge of the terrain.");
        t.field("borderNoise", &Terrain::borderNoise).range(0.0f, 1000.0f).label("Height variation").unit("m")
            .tooltip("Random height added on top of the mountains.");
        t.field("borderNoiseFrequency", &Terrain::borderNoiseFrequency).range(0.0f, 0.1f).speed(0.0001f).label("Peak distance").asSize()
            .tooltip("Average distance from one peak to the next.");
        t.field("borderStart", &Terrain::borderStart).range(0.0f, 10000.0f).label("Start distance").unit("m")
            .tooltip("Distance from the center where the mountains begin to rise.");
        t.field("borderEnd", &Terrain::borderEnd).range(0.0f, 10000.0f).label("Full height distance").unit("m")
            .tooltip("Distance from the center where the mountains reach their full height.");
        t.field("biomeMap", &Terrain::biomeMap).assets(".png").header("Biome map")
            .tooltip("Painted regions over the whole terrain: an 8-bit grayscale PNG with one value for each biome. Empty uses the biomes' own rules.");
        t.field("biomeMapNames", &Terrain::biomeMapNames).weights("pixel value", 0.0f, 255.0f, 0.0f).choices(biomeChoices).label("Map values")
            .tooltip("Which gray value of the biome map, from 0 to 255, stands for which biome.");
        t.field("biomeMapBlend", &Terrain::biomeMapBlend).usableIf<Terrain>([](const Terrain& x) { return !x.biomeMap.empty(); }).range(0.0f, 200.0f).label("Blend distance").unit("m")
            .tooltip("Distance over which neighboring regions of the biome map fade into each other.");
        t.field("rockColor", &Terrain::rockColor).color().header("Rock").tooltip("Color of steep slopes and border mountains.");
        t.field("steepStart", &Terrain::steepStart).range(0.0f, 1.0f).speed(0.005f).label("Rock starts at slope").asSlope()
            .tooltip("Slope where rock begins to show. 0° is flat, 90° is vertical.");
        t.field("steepEnd", &Terrain::steepEnd).range(0.0f, 1.0f).speed(0.005f).label("Full rock at slope").asSlope()
            .tooltip("Slope where the ground is all rock. 0° is flat, 90° is vertical.");
        t.field("borderRock", &Terrain::borderRock).range(0.0f, 1.0f).speed(0.01f).label("Border rock amount")
            .tooltip("How much rock covers the border mountains, from 0 to 1.");
        t.field("borderRockStart", &Terrain::borderRockStart).label("Border rock start").unit("m")
            .tooltip("Distance from the center where the border mountains begin to turn to rock.");
        t.field("borderRockEnd", &Terrain::borderRockEnd).label("Border rock end").unit("m")
            .tooltip("Distance from the center where the border rock reaches its full amount.");
        t.property("rockMaterial", FieldKind::Json, [](const Terrain& x) { return Terrain::materialJson(x.rockMaterial); },
                   [](Terrain& x, const Json& j) { x.rockMaterial = Terrain::materialFromJson(j); })
            .structure("TerrainMaterial").label("Rock textures").tooltip("Textures of steep slopes and border mountains.");
        t.field("mudColor", &Terrain::mudColor).color().header("Appearance").tooltip("Color of ground under water and along shores.");
        t.field("brightnessVariation", &Terrain::brightnessVariation).range(0.0f, 1.0f).speed(0.01f)
            .tooltip("Random light and dark areas on the ground. 0 turns them off.");
        t.field("detailTexture", &Terrain::detailTexture).assets(".png .jpg .jpeg .tga")
            .tooltip("Grayscale texture that breaks up the ground colors. Empty uses none.");
        t.field("detailScales", &Terrain::detailScales).hidden();
        t.property("detailSize", FieldKind::Float, [](const Terrain& x) { return Json(x.detailScales.x); }, [](Terrain& x, const Json& j) { x.detailScales.x = j.get<float>(); })
            .notSaved().range(0.0f, 100.0f).speed(0.001f).label("Detail size").asSize().zero("Off").tooltip("Ground that one repeat of the detail texture covers.");
        t.property("detailSize2", FieldKind::Float, [](const Terrain& x) { return Json(x.detailScales.y); }, [](Terrain& x, const Json& j) { x.detailScales.y = j.get<float>(); })
            .notSaved().range(0.0f, 100.0f).speed(0.001f).label("Second detail size").asSize().zero("Off").tooltip("The detail texture is mixed with itself at this size, which hides its repeats.");
        t.field("foliageMargin", &Terrain::foliageMargin).range(0.0f, 10000.0f).header("Vegetation").label("Edge margin").unit("m")
            .tooltip("Keeps foliage this far inside the edges of the terrain.");
        t.field("foliageFocus", &Terrain::foliageFocus).choices(objectChoices<GameObject>, true).label("Collider focus")
            .tooltip("Object around which plants are solid, such as the player. Empty uses the camera.");
        t.field("foliagePreload", &Terrain::foliagePreload).label("Preload foliage")
            .tooltip("Places the foliage in view before the first picture, so that none pops in.");
        t.field("mapsFolder", &Terrain::mapsFolder).label("Baked maps folder")
            .tooltip("Folder of the baked maps (moisture, water, shade) that plant rules read. Baking the maps sets it.");
        t.field("lodFactor", &Terrain::lodFactor).range(1.1f, 8.0f).speed(0.01f).header("Distance").label("Ground detail")
            .tooltip("Higher keeps the ground detailed further away and costs more.");
        t.field("colliderDistance", &Terrain::colliderDistance).range(32.0f, 4096.0f).unit("m")
            .tooltip("The ground is solid within this distance of the camera, characters and moving bodies.");
        t.field("chunkCells", &Terrain::chunkCells).range(4.0f, 128.0f).header("Advanced", true).label("Cells per tile")
            .tooltip("Height samples along each side of the smallest ground tile.");
        t.field("tileCacheMB", &Terrain::tileCacheMB).range(1.0f, 4096.0f).label("Height cache").unit("MB")
            .tooltip("Memory for height samples. Beyond it they are generated again when needed.");
        t.field("foliageCellSize", &Terrain::foliageCellSize).range(4.0f, 1024.0f).unit("m").tooltip("Size of the squares in which foliage loads.");
        t.field("wetnessSlot", &Terrain::wetnessSlot).range(-1.0f, 7.0f).label("Wetness channel").tooltip("Which ground wetness channel the weather controls. -1 uses none.");
        t.property("edits", FieldKind::Json, [](const Terrain& x) { return x.editsJson(); },
                   [](Terrain& x, const Json& j) { x.setEditsJson(j); })
            .hidden();
        t.property("biomes", FieldKind::Json, [](const Terrain& x) { return x.biomesJson(); },
                   [](Terrain& x, const Json& j) { x.setBiomesJson(j); })
            .tooltip("[{asset: 'biomes/x.biome'}]. Biome 0 fills the rest, later biomes paint over earlier ones")
            .hidden(); // the editor has its own lists of both (the Tools panel)
        t.property("subBiomes", FieldKind::Json, [](const Terrain& x) { return x.subBiomesJson(); },
                   [](Terrain& x, const Json& j) { x.setSubBiomesJson(j); })
            .tooltip("Sub-biomes used by this terrain.")
            .hidden();
    });
    r.add<TerrainMask>("TerrainMask", [](TypeBuilder<TerrainMask>& t) {
        t.category("World");
        t.about("Lays a biome or sub-biome along the object's spline or, without one, in a circle around it.");
        t.field("biome", &TerrainMask::biome).choices(biomeChoices).tooltip("Biome painted here, from the terrain's list. Empty keeps the biome that is already there.");
        t.field("subBiome", &TerrainMask::subBiome).choices(subBiomeChoices).label("Sub-biome")
            .tooltip("Sub-biome painted here, from the terrain's list. It covers the biome if both are set.");
        t.field("strength", &TerrainMask::strength).range(0.0f, 1.0f).speed(0.01f).tooltip("How strongly the biome or sub-biome replaces the ground, from 0 to 1.");
        t.field("width", &TerrainMask::width).usableIf<TerrainMask>([](const TerrainMask& m) { return m.gameObject().getComponent<Spline>() != nullptr; }).range(0.0f, 10000.0f).speed(0.05f).header("Shape").label("Spline width").unit("m")
            .tooltip("With a spline: full width of the strip, multiplied by the width of each point.");
        t.field("radius", &TerrainMask::radius).usableIf<TerrainMask>([](const TerrainMask& m) { return !m.gameObject().getComponent<Spline>(); }).range(0.0f, 10000.0f).speed(0.05f).label("Circle radius").unit("m")
            .tooltip("Without a spline: size of the circle around the object.");
        t.field("falloff", &TerrainMask::falloff).range(0.0f, 1000.0f).speed(0.05f).unit("m").tooltip("Distance over which the edges fade out.");
    });
    r.add<TerrainStamp>("TerrainStamp", [](TypeBuilder<TerrainStamp>& t) {
        t.category("World");
        t.about("Shapes the terrain around the object: a flat place, a hill, a pit or an imported shape. It can paint a biome too.");
        t.enumField("mode", &TerrainStamp::mode, {"Flatten", "Raise", "Image"})
            .tooltip("Flatten levels the ground to the object's height, Raise makes a hill or pit, Image adds the heights of a picture.");
        t.field("height", &TerrainStamp::height).usableIf<TerrainStamp>([](const TerrainStamp& s) { return s.mode != TerrainStamp::Mode::Flatten; }).unit("m")
            .tooltip("Raise: height of the hill, below 0 for a pit. Image: height that white adds.");
        t.field("radius", &TerrainStamp::radius).usableIf<TerrainStamp>([](const TerrainStamp& s) { return s.mode != TerrainStamp::Mode::Image; }).range(0.0f, 10000.0f).unit("m")
            .tooltip("Full effect within this distance of the object.");
        t.field("falloff", &TerrainStamp::falloff).range(0.0f, 10000.0f).unit("m")
            .tooltip("Distance over which the effect fades into the land. For Image it reaches inwards from the edges.");
        t.field("exponent", &TerrainStamp::exponent).usableIf<TerrainStamp>([](const TerrainStamp& s) { return s.mode == TerrainStamp::Mode::Raise; }).range(0.1f, 8.0f).speed(0.01f).header("Raise").label("Peak sharpness")
            .tooltip("Shape of the slopes: 1 is even, higher gives a sharper peak, lower a rounder one.");
        t.field("ridgeAmount", &TerrainStamp::ridgeAmount).usableIf<TerrainStamp>([](const TerrainStamp& s) { return s.mode == TerrainStamp::Mode::Raise; }).label("Ridge height").unit("m").tooltip("Height of rocky ridges added to the hill. 0 adds none.");
        t.field("ridgeFrequency", &TerrainStamp::ridgeFrequency).usableIf<TerrainStamp>([](const TerrainStamp& s) { return s.mode == TerrainStamp::Mode::Raise && s.ridgeAmount != 0.0f; }).range(0.0f, 1.0f).speed(0.001f).label("Ridge distance").asSize().tooltip("Average distance from one ridge to the next.");
        t.field("noiseAmplitude", &TerrainStamp::noiseAmplitude).usableIf<TerrainStamp>([](const TerrainStamp& s) { return s.mode == TerrainStamp::Mode::Flatten; }).header("Flatten").label("Bump height").unit("m")
            .tooltip("Height of bumps added to the flat ground. 0 keeps it level.");
        t.field("noiseFrequency", &TerrainStamp::noiseFrequency).usableIf<TerrainStamp>([](const TerrainStamp& s) { return s.mode == TerrainStamp::Mode::Flatten && s.noiseAmplitude != 0.0f; }).range(0.0f, 1.0f).speed(0.001f).label("Bump size").asSize()
            .tooltip("Average distance from one bump to the next.");
        t.field("image", &TerrainStamp::image).usableIf<TerrainStamp>([](const TerrainStamp& s) { return s.mode == TerrainStamp::Mode::Image; }).assets(".png .r16 .raw").header("Image")
            .tooltip("Grayscale heights, a 16-bit PNG or a raw .r16. Black adds nothing. The image rotates with the object.");
        t.field("imageSize", &TerrainStamp::imageSize).usableIf<TerrainStamp>([](const TerrainStamp& s) { return s.mode == TerrainStamp::Mode::Image; }).range(1.0f, 100000.0f).unit("m").tooltip("Length of each side of the square that the image covers.");
        t.field("biome", &TerrainStamp::biome).choices(biomeChoices).header("Painted ground")
            .tooltip("Terrain biome painted around the object. Empty paints none.");
        t.field("biomeRadius", &TerrainStamp::biomeRadius).usableIf<TerrainStamp>([](const TerrainStamp& s) { return !s.biome.empty(); }).range(0.0f, 10000.0f).unit("m").tooltip("The biome is painted in full within this distance.");
        t.field("biomeFalloff", &TerrainStamp::biomeFalloff).usableIf<TerrainStamp>([](const TerrainStamp& s) { return !s.biome.empty(); }).range(0.0f, 10000.0f).unit("m")
            .tooltip("Distance beyond the biome radius over which it fades out.");
        t.field("biomeStrength", &TerrainStamp::biomeStrength).usableIf<TerrainStamp>([](const TerrainStamp& s) { return !s.biome.empty(); }).range(0.0f, 1.0f).speed(0.01f).tooltip("How much of the biome is painted, from 0 to 1.");
        t.field("ridgeSeed", &TerrainStamp::ridgeSeed).usableIf<TerrainStamp>([](const TerrainStamp& s) { return s.mode == TerrainStamp::Mode::Raise; }).header("Advanced", true).tooltip("Change this for different ridges.");
        t.field("noiseSeed", &TerrainStamp::noiseSeed).usableIf<TerrainStamp>([](const TerrainStamp& s) { return s.mode == TerrainStamp::Mode::Flatten; }).label("Bump seed").tooltip("Change this for different bumps.");
    });
}

} // namespace ve
