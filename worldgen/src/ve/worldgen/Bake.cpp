#include "ve/worldgen/Bake.hpp"

#include "ve/core/Jobs.hpp"

#include <stb_image_write.h>

#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <stdexcept>

namespace ve::worldgen {

namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

double since(Clock::time_point start) { return std::chrono::duration<double>(Clock::now() - start).count(); }

uint64_t hashBytes(const void* data, size_t size, uint64_t h = 1469598103934665603ull)
{
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

template <class Fn>
void forEachSample(const Grid<float>& grid, const Fn& fn)
{
    jobs::parallelFor(size_t(grid.side()), [&](size_t z) {
        for (int x = 0; x < grid.side(); ++x) fn(x, int(z));
    });
}

// 1 between lo and hi, fading to 0 over `soft` beyond them.
float within(float v, glm::vec2 range, float soft)
{
    const float outside = std::max(range.x - v, v - range.y);
    if (outside <= 0.0f) return 1.0f;
    const float t = soft > 0.0f ? std::max(0.0f, 1.0f - outside / soft) : 0.0f;
    return t * t * (3.0f - 2.0f * t);
}

float slopeDegrees(const Grid<float>& g, int x, int z)
{
    const int last = g.side() - 1, x0 = std::max(x - 1, 0), x1 = std::min(x + 1, last), z0 = std::max(z - 1, 0), z1 = std::min(z + 1, last);
    const glm::vec2 d((g.at(x1, z) - g.at(x0, z)) / float(x1 - x0), (g.at(x, z1) - g.at(x, z0)) / float(z1 - z0));
    return glm::degrees(std::atan(glm::length(d) / g.cell()));
}

// Distance (m) from each sample to the nearest one below `level`: two passes over the grid, a few percent off at most.
Grid<float> distanceToWater(const Grid<float>& ground, float level)
{
    const int n = ground.side();
    const float straight = ground.cell(), diagonal = 1.41421356f * straight;
    Grid<float> d(n, ground.extent(), 1e9f);
    for (size_t i = 0; i < d.count(); ++i)
        if (ground[i] < level) d[i] = 0.0f;
    const auto relax = [&](int x, int z, int dx, int dz, float step) {
        if (x + dx >= 0 && x + dx < n && z + dz >= 0 && z + dz < n) d.at(x, z) = std::min(d.at(x, z), d.at(x + dx, z + dz) + step);
    };
    for (int z = 0; z < n; ++z)
        for (int x = 0; x < n; ++x) relax(x, z, -1, 0, straight), relax(x, z, 0, -1, straight), relax(x, z, -1, -1, diagonal), relax(x, z, 1, -1, diagonal);
    for (int z = n - 1; z >= 0; --z)
        for (int x = n - 1; x >= 0; --x) relax(x, z, 1, 0, straight), relax(x, z, 0, 1, straight), relax(x, z, 1, 1, diagonal), relax(x, z, -1, 1, diagonal);
    return d;
}

// @param current the biome map so far, for the mask's biomes; null = the layout's regions
Grid<float> maskGrid(const Mask& mask, const World& world, const Grid<float>& ground, uint32_t seed, const Grid<uint8_t>* current = nullptr)
{
    const Layout& layout = world.layout;
    Grid<float> out(ground.side(), ground.extent(), 1.0f);
    if (!mask.biomes.empty()) {
        std::fill(out.values().begin(), out.values().end(), 0.0f);
        for (const std::string& name : mask.biomes) {
            if (current) {
                for (const auto& [value, biome] : world.recipe.biomes)
                    if (biome == name)
                        for (size_t i = 0; i < out.count(); ++i)
                            if ((*current)[i] == value) out[i] = 1.0f;
                continue;
            }
            const Grid<float> biome = layout.biome(name, mask.blend, ground.side());
            for (size_t i = 0; i < out.count(); ++i) out[i] = std::min(out[i] + biome[i], 1.0f);
        }
    }
    if (!mask.features.empty()) {
        Grid<float> in(ground.side(), ground.extent(), 0.0f);
        for (const std::string& name : mask.features) {
            const Grid<float> one = layout.feature(name, mask.blend, ground.side());
            for (size_t i = 0; i < in.count(); ++i) in[i] = std::min(in[i] + one[i], 1.0f);
        }
        for (size_t i = 0; i < out.count(); ++i) out[i] *= in[i];
    }
    if (!mask.image.empty()) {
        const Grid<float> image = layout.image(mask.image, ground.side());
        for (size_t i = 0; i < out.count(); ++i) out[i] *= image[i];
    }
    const Grid<float> water = mask.waterWithin > 0.0f ? distanceToWater(ground, world.recipe.seaLevel) : Grid<float>();
    forEachSample(out, [&](int x, int z) {
        float& w = out.at(x, z);
        if (!water.empty() && water.at(x, z) > mask.waterWithin) w = 0.0f;
        if (mask.height) w *= within(ground.at(x, z), *mask.height, mask.heightBlend);
        if (mask.slope) w *= within(slopeDegrees(ground, x, z), *mask.slope, mask.slopeBlend);
        if (mask.noiseScale > 0.0f) {
            const NoiseShape patches{.scale = mask.noiseScale, .octaves = 4, .gain = 0.5f, .warp = 0.0f};
            const float v = 0.5f + 0.9f * fractalNoise(out.position(x, z), patches, seed ^ 0x1B873593u, out.cell());
            w *= glm::smoothstep(1.0f - mask.noiseCoverage - 0.08f, 1.0f - mask.noiseCoverage + 0.08f, v);
        }
        if (mask.invert) w = 1.0f - w;
    });
    return out;
}

void applyLayer(const World& world, const Layer& layer, Grid<float>& ground)
{
    const uint32_t seed = layerSeed(world.recipe.seed, layer.id);
    const Grid<float> mask = layer.mask.limits() ? maskGrid(layer.mask, world, ground, seed) : Grid<float>();
    const auto weight = [&](size_t i) { return mask.empty() ? 1.0f : mask[i]; };
    const auto blendTo = [&](const Grid<float>& result) {
        for (size_t i = 0; i < ground.count(); ++i) ground[i] = glm::mix(ground[i], result[i], weight(i));
    };

    if (std::holds_alternative<LayoutElevationLayer>(layer.op)) {
        forEachSample(ground, [&](int x, int z) {
            const size_t i = ground.index(x, z);
            ground[i] = glm::mix(ground[i], world.layout.elevation(ground.position(x, z), ground.cell()), weight(i));
        });
    } else if (const auto* noise = std::get_if<NoiseLayer>(&layer.op)) {
        forEachSample(ground, [&](int x, int z) {
            const size_t i = ground.index(x, z);
            const float w = weight(i);
            if (w <= 0.0f) return;
            const glm::vec2 p = ground.position(x, z);
            ground[i] += w * noise->height * (noise->ridged ? ridgedNoise(p, noise->shape, seed, ground.cell()) : fractalNoise(p, noise->shape, seed, ground.cell()));
        });
    } else if (const auto* erosion = std::get_if<StreamPowerLayer>(&layer.op)) {
        // The mask and the biomes scale the strength: blending two grounds afterwards would dam the valleys.
        StreamPowerSettings settings = erosion->settings;
        settings.seed = seed;
        settings.seaLevel = world.recipe.seaLevel;
        settings.lakes = world.recipe.lakes;
        Grid<float> strength = mask.empty() ? Grid<float>(ground.side(), ground.extent(), 1.0f) : mask;
        Grid<float> slope(ground.side(), ground.extent(), settings.maxSlopeDegrees);
        const auto vary = [&](Grid<float>& values, const std::map<std::string, float>& byBiome, float usual, bool multiply) {
            for (const auto& [biome, value] : byBiome) {
                const Grid<float> there = world.layout.biome(biome, erosion->biomeBlend, ground.side());
                for (size_t i = 0; i < values.count(); ++i) values[i] = multiply ? values[i] * glm::mix(usual, value, there[i]) : values[i] + (value - usual) * there[i];
            }
        };
        vary(strength, erosion->strengthByBiome, 1.0f, true);
        vary(slope, erosion->maxSlopeByBiome, settings.maxSlopeDegrees, false);
        ground = streamPower(ground, settings, {.strength = &strength, .maxSlopeDegrees = &slope});
    } else if (const auto* slide = std::get_if<ThermalLayer>(&layer.op)) {
        blendTo(thermal(ground, slide->settings));
    } else {
        const Amount amount = [&](glm::vec2 p) { return mask.empty() ? 1.0f : mask.sample(p); };
        if (const auto* dunes = std::get_if<DunesLayer>(&layer.op)) addDunes(ground, dunes->settings, amount, seed);
        else if (const auto* kopjes = std::get_if<KopjesLayer>(&layer.op)) addKopjes(ground, kopjes->settings, amount, seed);
        else if (const auto* delta = std::get_if<DeltaLayer>(&layer.op)) addDelta(ground, delta->settings, world.recipe.seaLevel, amount, seed);
    }
}

// The layout's regions with natural borders, then the recipe's rules on the finished ground.
Grid<uint8_t> biomeMap(const World& world, const Grid<float>& finished)
{
    const Recipe& recipe = world.recipe;
    const Grid<float> ground = resample(finished, recipe.side(kBiomeCell));
    Grid<uint8_t> map(ground.side(), ground.extent(), uint8_t(recipe.biomes.begin()->first));
    // Each place goes to the biome with the largest share there, after noise has pushed the shares about.
    Grid<float> best(ground.side(), ground.extent(), -1e9f);
    const float wander = recipe.biomeMap.wander;
    const NoiseShape shape{.scale = std::max(1.5f * wander, 10.0f), .octaves = 5, .gain = 0.55f, .warp = 0.0f};
    for (const auto& [value, name] : recipe.biomes) {
        const Grid<float> share = world.layout.biome(name, 2.0f * wander, ground.side());
        const uint32_t seed = layerSeed(recipe.seed, "biome map " + name);
        forEachSample(best, [&](int x, int z) {
            const size_t i = best.index(x, z);
            if (share[i] <= 0.0f) return;
            const float s = share[i] + (wander > 0.0f ? 0.45f * fractalNoise(best.position(x, z), shape, seed, best.cell()) : 0.0f);
            if (s > best[i]) best[i] = s, map[i] = uint8_t(value);
        });
    }
    for (size_t r = 0; r < recipe.biomeMap.rules.size(); ++r) {
        const BiomeRule& rule = recipe.biomeMap.rules[r];
        const Grid<float> where = maskGrid(rule.where, world, ground, layerSeed(recipe.seed, "biome rule " + std::to_string(r)), &map);
        for (const auto& [value, name] : recipe.biomes)
            if (name == rule.set)
                for (size_t i = 0; i < map.count(); ++i)
                    if (where[i] > 0.5f) map[i] = uint8_t(value);
    }
    return map;
}

// Where a value is one step from the one in `file` (the last bake), takes the file's. Erosion works on the whole map, so a
// hill moved in one corner shifts the rounding of heights everywhere; without this every cooked chunk would be out of date.
void keepRounding(const fs::path& file, std::vector<uint16_t>& values)
{
    std::error_code ec;
    if (fs::file_size(file, ec) != values.size() * 2 || ec) return; // (none yet, or a map of another size)
    std::vector<uint8_t> bytes(values.size() * 2);
    std::ifstream in(file, std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()))) return;
    for (size_t i = 0; i < values.size(); ++i) {
        const auto old = uint16_t(bytes[2 * i] | (bytes[2 * i + 1] << 8));
        if (std::abs(int(old) - int(values[i])) <= 1) values[i] = old;
    }
}

std::vector<uint8_t> littleEndian(const std::vector<uint16_t>& values)
{
    std::vector<uint8_t> bytes(values.size() * 2);
    for (size_t i = 0; i < values.size(); ++i) {
        bytes[2 * i] = uint8_t(values[i] & 0xFF);
        bytes[2 * i + 1] = uint8_t(values[i] >> 8);
    }
    return bytes;
}

void replaceFile(const fs::path& file, const char* data, size_t size)
{
    fs::path part = file;
    part += ".part";
    {
        std::ofstream out(part, std::ios::binary);
        out.write(data, std::streamsize(size));
        if (!out.flush()) throw std::runtime_error("can't write " + part.string());
    }
    std::error_code ec;
    fs::rename(part, file, ec);
    if (ec) throw std::runtime_error("can't write " + file.string() + ": " + ec.message());
}

glm::vec3 landColour(float t)
{
    static constexpr std::pair<float, glm::vec3> kStops[] = {{0.0f, {0.42f, 0.50f, 0.30f}}, {0.12f, {0.58f, 0.60f, 0.36f}}, {0.35f, {0.70f, 0.60f, 0.40f}},
                                                             {0.65f, {0.56f, 0.44f, 0.33f}}, {0.88f, {0.66f, 0.62f, 0.58f}}, {1.0f, {0.92f, 0.91f, 0.90f}}};
    for (size_t i = 1; i < std::size(kStops); ++i)
        if (t <= kStops[i].first)
            return glm::mix(kStops[i - 1].second, kStops[i].second, (t - kStops[i - 1].first) / (kStops[i].first - kStops[i - 1].first));
    return std::end(kStops)[-1].second;
}

} // namespace

World World::load(const fs::path& folder)
{
    World world(Recipe::load(folder / "world.json"));
    world.folder = folder;
    world.layout = Layout::load(folder, world.recipe);
    if (const fs::path drawn = folder / "layout" / "network.json"; world.recipe.network && fs::exists(drawn)) world.plan = FeaturePlan::load(drawn, world.recipe);
    return world;
}

BakeResult bake(const World& world, const BakeOptions& options)
{
    const Recipe& recipe = world.recipe;
    const auto start = Clock::now();
    const auto timed = [&](const std::string& name, const auto& work) {
        if (options.stop && options.stop()) throw std::runtime_error("stopped");
        const auto began = Clock::now();
        work();
        if (options.onLayer) options.onLayer(name, since(began));
    };

    Grid<float> ground(recipe.side(kErosionCell), recipe.size, recipe.heightRange.x);
    const size_t detail = recipe.firstDetailLayer();
    bool carved = !recipe.network || world.plan.rivers.empty();
    for (size_t i = 0; i < detail; ++i) {
        if (!recipe.layers[i].enabled) continue;
        if (!carved && std::holds_alternative<StreamPowerLayer>(recipe.layers[i].op)) timed("(river valleys)", [&] { carveValleys(ground, world.plan, recipe); }), carved = true;
        timed(recipe.layers[i].id, [&] { applyLayer(world, recipe.layers[i], ground); });
    }
    if (options.quality == Quality::Full) timed("(to 2 m)", [&] { ground = resample(ground, recipe.side(kExportCell)); });
    for (size_t i = detail; i < recipe.layers.size(); ++i)
        if (recipe.layers[i].enabled) timed(recipe.layers[i].id, [&] { applyLayer(world, recipe.layers[i], ground); });

    BakeResult result;
    if (!recipe.biomes.empty()) timed("(biome map)", [&] { result.biomes = biomeMap(world, ground); });
    Grid<float> coarse;
    timed("(report)", [&] {
        result.lowest = result.highest = ground[0];
        for (const float h : ground.values()) {
            result.lowest = std::min(result.lowest, h);
            result.highest = std::max(result.highest, h);
            result.clippedLow += h < recipe.heightRange.x;
            result.clippedHigh += h > recipe.heightRange.y;
        }
        coarse = resample(ground, recipe.side(kErosionCell));
        result.area = drainageArea(coarse, recipe.seaLevel, recipe.lakes);
    });
    if (recipe.network)
        timed("(rivers, roads)", [&] { result.features = makeFeatures(world.plan, recipe, coarse, result.area, result.biomes, options.known); });
    result.height = std::move(ground);
    result.seconds = since(start);
    return result;
}

std::string writeBake(const World& world, const BakeResult& result, const fs::path& folder)
{
    const glm::vec2 range = world.recipe.heightRange;
    std::vector<uint16_t> heights(result.height.count());
    for (size_t i = 0; i < heights.size(); ++i)
        heights[i] = uint16_t(std::lround(65535.0f * std::clamp((result.height[i] - range.x) / (range.y - range.x), 0.0f, 1.0f)));
    std::vector<uint8_t> bytes = littleEndian(heights); // (the id is the recipe's result, whatever was baked before)
    uint64_t hash = hashBytes(bytes.data(), bytes.size());
    if (!result.biomes.empty()) hash = hashBytes(result.biomes.values().data(), result.biomes.count(), hash);
    const bool features = !result.features.keys().empty();
    const std::string prefab = features ? featuresPrefab(result.features, world.recipe).dump(1) + "\n" : std::string();
    if (features) hash = hashBytes(prefab.data(), prefab.size(), hash);
    const std::string id = std::format("{:016x}", hash);
    nlohmann::ordered_json manifest = {{"bake", id}, {"toolVersion", kToolVersion}};
    if (std::ifstream in(world.folder / "world.json", std::ios::binary); !world.folder.empty() && in) {
        const std::string recipe((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        manifest["recipeHash"] = std::format("{:016x}", hashBytes(recipe.data(), recipe.size()));
    }
    manifest["size"] = world.recipe.size;
    manifest["samples"] = result.height.side();
    manifest["heightRange"] = {range.x, range.y};
    for (const auto& [value, name] : world.recipe.biomes) manifest["biomes"][std::to_string(value)] = name;
    manifest["lowest"] = result.lowest;
    manifest["highest"] = result.highest;
    if (features || !result.features.last.empty()) manifest["features"] = featuresManifest(result.features);

    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) throw std::runtime_error("can't make " + folder.string() + ": " + ec.message());
    keepRounding(folder / "height.r16", heights);
    bytes = littleEndian(heights);
    replaceFile(folder / "height.r16", reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (!result.biomes.empty()) {
        std::vector<char> png;
        const auto collect = [](void* to, void* data, int size) {
            auto& all = *static_cast<std::vector<char>*>(to);
            all.insert(all.end(), static_cast<const char*>(data), static_cast<const char*>(data) + size);
        };
        const int n = result.biomes.side();
        if (!stbi_write_png_to_func(collect, &png, n, n, 1, result.biomes.values().data(), n)) throw std::runtime_error("can't encode biomes.png");
        replaceFile(folder / "biomes.png", png.data(), png.size());
    }
    if (features) replaceFile(folder / "network.prefab", prefab.data(), prefab.size());
    const std::string text = manifest.dump(1) + "\n";
    replaceFile(folder / "manifest.json", text.data(), text.size());
    return id;
}

glm::vec3 biomeColour(int index)
{
    static constexpr glm::vec3 kColours[] = {{0.90f, 0.78f, 0.52f}, {0.70f, 0.58f, 0.30f}, {0.27f, 0.50f, 0.22f}, {0.25f, 0.45f, 0.42f},
                                             {0.56f, 0.44f, 0.33f}, {0.66f, 0.64f, 0.62f}, {0.72f, 0.42f, 0.34f}, {0.50f, 0.44f, 0.62f}};
    return kColours[size_t(std::max(index, 0)) % std::size(kColours)];
}

std::vector<uint8_t> previewPixels(const Recipe& recipe, const BakeResult& result, int pixels, bool biomes)
{
    const Grid<float> g = resample(result.height, pixels);
    const int n = g.side();
    const float sea = recipe.seaLevel, low = std::max(result.lowest, sea), span = std::max(result.highest - low, 1.0f);
    std::vector<uint8_t> rgb(g.count() * 3);
    const bool drawRivers = !result.features.rivers.empty();
    const auto regionColour = [&](int x, int z) {
        const float scale = float(result.biomes.side() - 1) / float(n - 1);
        const int value = result.biomes.at(int(std::lround(float(x) * scale)), int(std::lround(float(z) * scale)));
        return biomeColour(int(std::distance(recipe.biomes.begin(), recipe.biomes.find(value))));
    };
    biomes = biomes && !result.biomes.empty();
    // Light from the north-west, and weaker from the other quarters so shaded sides keep their shape.
    static constexpr std::pair<glm::vec3, float> kLights[] = {{{-0.61f, 0.5f, -0.61f}, 0.80f}, {{0.7f, 0.7f, -0.14f}, 0.16f}, {{-0.14f, 0.7f, 0.7f}, 0.16f}, {{0.0f, 1.0f, 0.0f}, 0.22f}};
    forEachSample(g, [&](int x, int z) {
        const float h = g.at(x, z);
        const int x0 = std::max(x - 1, 0), x1 = std::min(x + 1, n - 1), z0 = std::max(z - 1, 0), z1 = std::min(z + 1, n - 1);
        const glm::vec3 normal = glm::normalize(glm::vec3(-1.6f * (g.at(x1, z) - g.at(x0, z)) / (float(x1 - x0) * g.cell()), 1.0f,
                                                          -1.6f * (g.at(x, z1) - g.at(x, z0)) / (float(z1 - z0) * g.cell())));
        float light = 0.0f;
        for (const auto& [direction, strength] : kLights) light += strength * std::max(0.0f, glm::dot(normal, glm::normalize(direction)));
        glm::vec3 c;
        if (h < sea) {
            c = glm::mix(glm::vec3(0.45f, 0.66f, 0.70f), glm::vec3(0.12f, 0.28f, 0.42f), std::min(1.0f, (sea - h) / 40.0f));
        } else {
            c = (biomes ? regionColour(x, z) : landColour((h - low) / span)) * (0.18f + light);
            const float stream = drawRivers || result.area.empty() ? 0.0f : glm::smoothstep(0.5f, 3.0f, result.area.sample(g.position(x, z)));
            c = glm::mix(c, glm::vec3(0.20f, 0.42f, 0.58f), 0.85f * stream);
        }
        for (int k = 0; k < 3; ++k) rgb[g.index(x, z) * 3 + size_t(k)] = uint8_t(std::lround(255.0f * std::clamp(c[k], 0.0f, 1.0f)));
    });
    // Rivers, roads and sites over it, at least a pixel and a half wide.
    const auto dab = [&](glm::vec2 p, float radius, glm::vec3 colour) {
        const glm::vec2 c = (p + 0.5f * g.extent()) / g.cell();
        const float r = std::max(radius / g.cell(), 0.75f);
        for (int z = std::max(0, int(c.y - r)); z <= std::min(n - 1, int(c.y + r + 1.0f)); ++z)
            for (int x = std::max(0, int(c.x - r)); x <= std::min(n - 1, int(c.x + r + 1.0f)); ++x)
                if (glm::distance(c, glm::vec2(float(x), float(z))) <= r)
                    for (int k = 0; k < 3; ++k) rgb[g.index(x, z) * 3 + size_t(k)] = uint8_t(std::lround(255.0f * colour[k]));
    };
    const auto line = [&](glm::vec2 a, glm::vec2 b, float width, glm::vec3 colour) {
        const int steps = std::max(1, int(glm::distance(a, b) / g.cell() * 2.0f));
        for (int i = 0; i <= steps; ++i) dab(glm::mix(a, b, float(i) / float(steps)), 0.5f * width, colour);
    };
    for (const River& r : result.features.rivers)
        for (size_t i = 1; i < r.nodes.size(); ++i) line(r.nodes[i - 1].at, r.nodes[i].at, r.nodes[i].width, {0.20f, 0.42f, 0.62f});
    for (const Site& s : result.features.sites) dab(s.at, s.radius, {0.80f, 0.30f, 0.20f});
    for (const Road& r : result.features.roads)
        for (size_t i = 1; i < r.points.size(); ++i) line(r.points[i - 1], r.points[i], recipe.roads.width, {0.98f, 0.93f, 0.80f});
    return rgb;
}

void savePreview(const World& world, const BakeResult& result, const fs::path& file, int pixels, bool biomes)
{
    const int n = pixels > 0 ? pixels : world.recipe.side(kErosionCell);
    const std::vector<uint8_t> rgb = previewPixels(world.recipe, result, n, biomes);
    if (file.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
    }
    if (!stbi_write_png(file.string().c_str(), n, n, 3, rgb.data(), n * 3)) throw std::runtime_error("can't write " + file.string());
}

} // namespace ve::worldgen
