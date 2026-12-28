#include "vfx/Noise.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <thread>

namespace vfx {

namespace {

// Integer hash -> [0,1). Periodic inputs make the noise tile.
uint32_t hash3(int x, int y, int z, uint32_t seed)
{
    uint32_t h = static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(y) * 19349663u ^
                 static_cast<uint32_t>(z) * 83492791u ^ seed * 2654435761u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}

float hashf(int x, int y, int z, uint32_t seed)
{
    return static_cast<float>(hash3(x, y, z, seed) & 0xFFFFFFu) / 16777216.0f;
}

int wrap(int v, int period)
{
    return ((v % period) + period) % period;
}

glm::vec3 gradient(int x, int y, int z, int period)
{
    x = wrap(x, period);
    y = wrap(y, period);
    z = wrap(z, period);
    const float a = hashf(x, y, z, 1) * 6.2831853f;
    const float b = hashf(x, y, z, 2) * 2.0f - 1.0f;
    const float r = std::sqrt(1.0f - b * b);
    return {r * std::cos(a), b, r * std::sin(a)};
}

// Tileable gradient (Perlin) noise, roughly in [-1, 1].
float perlin(const glm::vec3& p, int period)
{
    const glm::ivec3 i = glm::ivec3(glm::floor(p));
    const glm::vec3 f = p - glm::floor(p);
    const glm::vec3 u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f); // quintic fade
    float n[8];
    int k = 0;
    for (int z = 0; z <= 1; ++z) {
        for (int y = 0; y <= 1; ++y) {
            for (int x = 0; x <= 1; ++x) {
                n[k++] = glm::dot(gradient(i.x + x, i.y + y, i.z + z, period), f - glm::vec3(x, y, z));
            }
        }
    }
    const float x00 = glm::mix(n[0], n[1], u.x), x10 = glm::mix(n[2], n[3], u.x);
    const float x01 = glm::mix(n[4], n[5], u.x), x11 = glm::mix(n[6], n[7], u.x);
    return glm::mix(glm::mix(x00, x10, u.y), glm::mix(x01, x11, u.y), u.z) * 1.6f;
}

// Tileable Worley noise: distance to the nearest feature point, inverted so
// cell centres are bright (puffy). `cells` = cells per tile.
float worley(const glm::vec3& p01, int cells, uint32_t seed)
{
    const glm::vec3 p = p01 * static_cast<float>(cells);
    const glm::ivec3 c = glm::ivec3(glm::floor(p));
    float best = 1e9f;
    for (int z = -1; z <= 1; ++z) {
        for (int y = -1; y <= 1; ++y) {
            for (int x = -1; x <= 1; ++x) {
                const glm::ivec3 n = c + glm::ivec3(x, y, z);
                const int hx = wrap(n.x, cells), hy = wrap(n.y, cells), hz = wrap(n.z, cells);
                const glm::vec3 feature = glm::vec3(n) + glm::vec3(hashf(hx, hy, hz, seed), hashf(hx, hy, hz, seed + 7),
                                                                   hashf(hx, hy, hz, seed + 13));
                const glm::vec3 d = feature - p;
                best = std::min(best, glm::dot(d, d));
            }
        }
    }
    return 1.0f - std::clamp(std::sqrt(best), 0.0f, 1.0f);
}

float worleyFbm(const glm::vec3& p, int cells, uint32_t seed)
{
    return worley(p, cells, seed) * 0.625f + worley(p, cells * 2, seed + 31) * 0.25f +
           worley(p, cells * 4, seed + 57) * 0.125f;
}

float remap(float v, float lo, float hi, float nlo, float nhi)
{
    return nlo + (v - lo) / std::max(hi - lo, 1e-5f) * (nhi - nlo);
}

uint8_t toByte(float v)
{
    return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

} // namespace

std::vector<uint8_t> generateCloudNoise(uint32_t size)
{
    std::vector<uint8_t> data(size_t(size) * size * size * 4);
    auto slice = [&](uint32_t z0, uint32_t z1) {
        for (uint32_t z = z0; z < z1; ++z) {
            for (uint32_t y = 0; y < size; ++y) {
                for (uint32_t x = 0; x < size; ++x) {
                    const glm::vec3 p = (glm::vec3(x, y, z) + 0.5f) / static_cast<float>(size);
                    // Perlin FBM, 4 octaves, base frequency 4 (tiles exactly).
                    float pn = 0.0f, amp = 1.0f, norm = 0.0f;
                    for (int o = 0; o < 4; ++o) {
                        const int freq = 4 << o;
                        pn += perlin(p * static_cast<float>(freq), freq) * amp;
                        norm += amp;
                        amp *= 0.5f;
                    }
                    pn = pn / norm * 0.5f + 0.5f;
                    const float w = worleyFbm(p, 4, 100);
                    const float perlinWorley = remap(pn, 0.0f, 1.0f, w, 1.0f);
                    uint8_t* px = &data[((size_t(z) * size + y) * size + x) * 4];
                    px[0] = toByte(remap(perlinWorley, 0.25f, 1.0f, 0.0f, 1.0f));
                    px[1] = toByte(worleyFbm(p, 4, 200));
                    px[2] = toByte(worleyFbm(p, 8, 300));
                    px[3] = toByte(worleyFbm(p, 16, 400));
                }
            }
        }
    };
    const uint32_t threads = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    const uint32_t per = (size + threads - 1) / threads;
    for (uint32_t t = 0; t < threads; ++t) {
        const uint32_t z0 = t * per, z1 = std::min(size, z0 + per);
        if (z0 < z1) pool.emplace_back(slice, z0, z1);
    }
    for (auto& th : pool) th.join();
    return data;
}

std::vector<uint8_t> generateStormMap(uint32_t size)
{
    // Everything is in tile units (the map covers 0..1 and repeats).
    struct Circle {
        glm::vec2 at;
        float r;
        float top = 1.0f; // a tower's height (fraction of the layer)
    };
    struct Cell {
        std::vector<Circle> towers, anvil;
        float top, order;
    };
    constexpr int kGrid = 4; // cells per tile side: about one storm per 24 km of a 96 km tile
    std::vector<Cell> cells;
    // The order the cells appear in as the storms build: the ones furthest from the tile's corner first.
    // The corner is the world's origin (until AtmospherePass::stormOffset moves the map), so a few storms
    // stand on the horizon of a level built there, and only the last ones come overhead.
    int kOrder[kGrid * kGrid];
    {
        std::pair<float, int> far[kGrid * kGrid];
        for (int i = 0; i < kGrid * kGrid; ++i) {
            glm::vec2 d = (glm::vec2(i % kGrid, i / kGrid) + 0.5f) / float(kGrid);
            d -= glm::round(d);
            far[i] = {-glm::length(d) - 0.03f * hashf(i, 0, 0, 901), i};
        }
        std::sort(std::begin(far), std::end(far));
        for (int k = 0; k < kGrid * kGrid; ++k) kOrder[far[k].second] = k;
    }
    for (int gy = 0; gy < kGrid; ++gy) {
        for (int gx = 0; gx < kGrid; ++gx) {
            const int i = gy * kGrid + gx;
            auto rnd = [&](uint32_t k) { return hashf(gx, gy, int(k), 900); };
            Cell c;
            c.order = (static_cast<float>(kOrder[i]) + 0.5f) / static_cast<float>(kGrid * kGrid);
            // Most of the first cells are full-grown (anvil at the top of the layer); later ones mix in
            // towering cumulus that stops lower, without an anvil.
            const bool grown = rnd(0) < (c.order < 0.35f ? 0.85f : 0.5f);
            c.top = grown ? 0.97f + 0.08f * rnd(1) : 0.42f + 0.3f * rnd(1);
            const glm::vec2 centre = (glm::vec2(gx, gy) + 0.5f + (glm::vec2(rnd(2), rnd(3)) - 0.5f) * 0.6f) / float(kGrid);
            // A cluster of towers: the main one and up to three smaller ones against its flanks.
            // (of a 96 km tile: a full-grown tower is 10 to 15 km across, as wide as it is tall)
            const float main = grown ? 0.05f + 0.03f * rnd(4) : 0.022f + 0.014f * rnd(4);
            c.towers.push_back({centre, main, c.top});
            // (The flank turrets stop lower, each at its own height: the shoulders the main tower rises from.)
            const int flank = (grown ? 2 : 0) + int(rnd(5) * 3.99f);
            for (int k = 0; k < flank; ++k) {
                const float a = 6.2831853f * rnd(10 + uint32_t(k)), r = main * (0.4f + 0.3f * rnd(20 + uint32_t(k)));
                const float top = c.top * (grown ? 0.4f + 0.38f * rnd(30 + uint32_t(k)) : 0.6f + 0.35f * rnd(30 + uint32_t(k)));
                c.towers.push_back({centre + glm::vec2(std::cos(a), std::sin(a)) * (main * 0.75f + r * 0.5f), r, top});
            }
            if (grown) {
                // The anvil: blown downwind of the tower, widening as it goes (a row of growing circles).
                const float a = 0.35f + (rnd(6) - 0.5f) * 0.7f, length = 0.08f + 0.11f * rnd(7);
                const glm::vec2 along(std::cos(a), std::sin(a));
                constexpr int kSpan = 8;
                for (int k = 0; k <= kSpan; ++k) {
                    const float t = static_cast<float>(k) / kSpan;
                    c.anvil.push_back({centre + along * (length * (t - 0.18f)), main * 1.25f + length * 0.3f * std::sqrt(t)});
                }
            }
            cells.push_back(std::move(c));
        }
    }
    // Distance to the nearest of `circles` (negative inside), wrapping around the tile. `top` gets how
    // high the cloud stands at p: every circle is a turret with a dome of its own, steep at its edge.
    auto distance = [](const std::vector<Circle>& circles, glm::vec2 p, float blend, float* top = nullptr) {
        float best = 1e9f;
        for (const Circle& c : circles) {
            glm::vec2 d = p - c.at;
            d -= glm::round(d);
            const float v = glm::length(d) - c.r;
            if (top) {
                const float u = glm::length(d) / c.r;
                const float dome = u < 1.0f ? 1.0f - 0.55f * u * u * u : std::max(0.45f - (u - 1.0f) * 0.75f, 0.15f);
                *top = std::max(*top, c.top * dome);
            }
            // Smooth union: neighbouring circles merge without a crease.
            const float h = std::clamp(0.5f + 0.5f * (best - v) / blend, 0.0f, 1.0f);
            best = glm::mix(best, v, h) - blend * h * (1.0f - h);
        }
        return best;
    };
    struct Texel {
        float tower, anvil, top, order, arrival, tall;
    };
    std::vector<Texel> field(size_t(size) * size);
    auto rows = [&](uint32_t y0, uint32_t y1) {
        for (uint32_t y = y0; y < y1; ++y) {
            for (uint32_t x = 0; x < size; ++x) {
                glm::vec2 p = (glm::vec2(x, y) + 0.5f) / static_cast<float>(size);
                // Ragged outlines: the towers a little, the anvils (thin ice, torn by the wind) more.
                const glm::vec2 warp(perlin(glm::vec3(p * 8.0f, 0.5f), 8) + 0.5f * perlin(glm::vec3(p * 16.0f, 3.5f), 16),
                                     perlin(glm::vec3(p * 8.0f, 7.5f), 8) + 0.5f * perlin(glm::vec3(p * 16.0f, 11.5f), 16));
                const glm::vec2 fray(perlin(glm::vec3(p * 32.0f, 1.5f), 32), perlin(glm::vec3(p * 32.0f, 5.5f), 32));
                Texel t{1e9f, 1e9f, 0.0f, 1.0f, 1e9f, 1e9f};
                // Height and order are those of the nearest tower's cell. An anvil spreads from its middle as
                // the storms pass its own cell's order: `arrival` is the level at which its edge gets here.
                // Towers of two cells that all but touch merge (no corridor of sky between them).
                float nearestTower = 1e9f;
                for (const Cell& c : cells) {
                    const float tower = distance(c.towers, p + warp * 0.009f + fray * 0.002f, 0.012f, &t.top);
                    const float anvil = c.anvil.empty() ? 1e9f : distance(c.anvil, p + warp * 0.022f + fray * 0.005f, 0.03f);
                    if (tower < nearestTower) {
                        nearestTower = tower;
                        t.order = c.order;
                    }
                    if (!c.anvil.empty()) {
                        // The tower that carries the anvil: the cell's main one.
                        glm::vec2 d = p + warp * 0.009f - c.towers[0].at;
                        d -= glm::round(d);
                        t.tall = std::min(t.tall, glm::length(d) - c.towers[0].r);
                        // (Outside its own outline an anvil all but never arrives: the steep rise only keeps
                        // the field continuous for the shader's filtering.)
                        t.arrival = std::min(t.arrival, c.order * kStormOrderSpan + (1.0f - kStormOrderSpan) +
                                                            (anvil < 0.0f ? anvil / kStormAnvilSpread : anvil * 30.0f));
                    }
                    constexpr float kMerge = 0.02f;
                    const float h = std::clamp(0.5f + 0.5f * (t.tower - tower) / kMerge, 0.0f, 1.0f);
                    t.tower = t.tower > 1e8f ? tower : glm::mix(t.tower, tower, h) - kMerge * h * (1.0f - h);
                    t.anvil = std::min(t.anvil, anvil);
                }
                // (Lumps a few kilometres across on the tops: no dome is a clean cap.)
                t.top *= 1.0f + 0.1f * perlin(glm::vec3(p * 24.0f, 9.5f), 24) + 0.05f * perlin(glm::vec3(p * 48.0f, 2.5f), 48);
                field[size_t(y) * size + x] = t;
            }
        }
    };
    const uint32_t threads = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    const uint32_t per = (size + threads - 1) / threads;
    for (uint32_t t = 0; t < threads; ++t) {
        const uint32_t y0 = t * per, y1 = std::min(size, y0 + per);
        if (y0 < y1) pool.emplace_back(rows, y0, y1);
    }
    for (auto& th : pool) th.join();

    // Two layers of RGBA16 (a byte's 256 steps of distance would show as terraces on a tower's side).
    std::vector<uint8_t> data(size_t(size) * size * 2 * 8);
    auto* texels = reinterpret_cast<uint16_t*>(data.data());
    auto toWord = [](float v) { return static_cast<uint16_t>(std::clamp(v, 0.0f, 1.0f) * 65535.0f + 0.5f); };
    for (uint32_t y = 0; y < size; ++y) {
        for (uint32_t x = 0; x < size; ++x) {
            // The order is per cell: soften the seam between two cells whose towers merged, where the
            // shader's filtering would otherwise put a cliff.
            float order = 0.0f;
            constexpr int kBlur = 3;
            for (int dy = -kBlur; dy <= kBlur; ++dy)
                for (int dx = -kBlur; dx <= kBlur; ++dx)
                    order += field[size_t(wrap(int(y) + dy, int(size))) * size + size_t(wrap(int(x) + dx, int(size)))].order;
            const float taps = static_cast<float>((2 * kBlur + 1) * (2 * kBlur + 1));
            const Texel& t = field[size_t(y) * size + x];
            uint16_t* px = texels + (size_t(y) * size + x) * 4;
            px[0] = toWord(0.5f - t.tower / (2.0f * kStormTowerRange));
            px[1] = toWord(0.5f - t.anvil / (2.0f * kStormAnvilRange));
            px[2] = toWord(t.top / kStormTopMax);
            px[3] = toWord(order / taps);
            uint16_t* second = px + size_t(size) * size * 4;
            second[0] = toWord(t.arrival / kStormArrivalMax);
            second[1] = toWord(0.5f - t.tall / (2.0f * kStormTowerRange));
            second[2] = second[3] = 0;
        }
    }
    return data;
}

std::vector<uint8_t> generateSoftSprite(uint32_t size)
{
    std::vector<uint8_t> data(size_t(size) * size * 4);
    for (uint32_t y = 0; y < size; ++y) {
        for (uint32_t x = 0; x < size; ++x) {
            const glm::vec2 d = (glm::vec2(x, y) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
            const float r = glm::length(d);
            const float a = std::pow(std::clamp(1.0f - r, 0.0f, 1.0f), 1.5f);
            uint8_t* px = &data[(size_t(y) * size + x) * 4];
            px[0] = px[1] = px[2] = 255;
            px[3] = toByte(a);
        }
    }
    return data;
}

std::vector<uint8_t> generateSmokeSprite(uint32_t size)
{
    std::vector<uint8_t> data(size_t(size) * size * 4);
    for (uint32_t y = 0; y < size; ++y) {
        for (uint32_t x = 0; x < size; ++x) {
            const glm::vec2 uv = (glm::vec2(x, y) + 0.5f) / static_cast<float>(size);
            const glm::vec2 d = uv * 2.0f - 1.0f;
            const float r = glm::length(d);
            float n = 0.0f, amp = 0.5f;
            for (int o = 0; o < 4; ++o) {
                const int f = 4 << o;
                n += perlin(glm::vec3(uv * static_cast<float>(f), 0.5f), f) * amp;
                amp *= 0.5f;
            }
            const float a = std::clamp((1.0f - r) * 1.4f + n * 0.6f - 0.2f, 0.0f, 1.0f) *
                            std::clamp(1.0f - r, 0.0f, 1.0f);
            uint8_t* px = &data[(size_t(y) * size + x) * 4];
            const uint8_t shade = toByte(0.85f + n * 0.3f);
            px[0] = px[1] = px[2] = shade;
            px[3] = toByte(a);
        }
    }
    return data;
}

} // namespace vfx
