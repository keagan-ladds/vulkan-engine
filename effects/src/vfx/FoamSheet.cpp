#include "vfx/FoamSheet.hpp"

#include <algorithm>
#include <cmath>

namespace vfx {
namespace {

uint32_t hash(uint32_t x, uint32_t y, uint32_t seed)
{
    uint32_t h = x * 0x9E3779B1u ^ (y * 0x85EBCA77u) ^ (seed * 0xC2B2AE3Du);
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return h;
}
float unit(uint32_t h) { return float(h >> 8) * (1.0f / 16777216.0f); }

/// Value noise that repeats every `period` cells; `u`, `v` in cells. 0..1.
float tileNoise(float u, float v, int period, uint32_t seed)
{
    const float fu = std::floor(u), fv = std::floor(v);
    const int x = int(fu), y = int(fv);
    float a = u - fu, b = v - fv;
    a = a * a * (3.0f - 2.0f * a);
    b = b * b * (3.0f - 2.0f * b);
    auto at = [&](int i, int j) {
        const int p = ((i % period) + period) % period, q = ((j % period) + period) % period;
        return unit(hash(uint32_t(p), uint32_t(q), seed));
    };
    const float top = at(x, y) + (at(x + 1, y) - at(x, y)) * a, bottom = at(x, y + 1) + (at(x + 1, y + 1) - at(x, y + 1)) * a;
    return top + (bottom - top) * b;
}

/// Octaves of tileNoise over the unit square (`u`, `v` 0..1), the first with `period` cells. 0..1.
float tileFbm(float u, float v, int period, int octaves, uint32_t seed)
{
    float sum = 0.0f, weight = 0.0f, amp = 1.0f;
    for (int o = 0; o < octaves; ++o, period *= 2, amp *= 0.5f) {
        sum += amp * tileNoise(u * float(period), v * float(period), period, seed + uint32_t(o) * 17u);
        weight += amp;
    }
    return sum / weight;
}

/// How much foam there has to be at a place before it shows there (before a
/// bubble's own size and luck are added): low in the patches and strands
/// that are left last, high in the open water between them.
float lasting(float u, float v)
{
    // Patches, and strands across them (thinning foam is drawn out into
    // streaks: a ridge of the noise), bent so they don't run straight.
    const float bendU = tileFbm(u, v, 4, 3, 71u) - 0.5f, bendV = tileFbm(u, v, 4, 3, 113u) - 0.5f;
    const float pu = u + 0.09f * bendU, pv = v + 0.09f * bendV;
    const float patches = tileFbm(pu, pv, 3, 4, 5u);
    const float ridge = 1.0f - std::abs(2.0f * tileFbm(pu, pv, 5, 3, 29u) - 1.0f); // 1 on a strand
    const float strands = std::pow(std::clamp(ridge, 0.0f, 1.0f), 5.0f);
    return 0.92f - 0.5f * std::clamp((patches - 0.3f) * 2.2f, 0.0f, 1.0f) - 0.42f * strands;
}

struct Bubble {
    float x, y, r;
    float needs; ///< how much foam before it shows
};

} // namespace

std::vector<uint8_t> foamSheet(int size)
{
    const float n = float(size);
    const float rMin = 1.2f * n / 1024.0f + 0.6f, rMax = 21.0f * n / 1024.0f;

    // Radii: many small, few big, until together they would cover the sheet.
    std::vector<float> radii;
    float area = 0.0f;
    for (uint32_t i = 0; area < 1.15f * n * n; ++i) {
        const float u = unit(hash(i, 7u, 1u));
        const float r = rMin * std::pow(rMax / rMin, std::pow(u, 2.6f));
        radii.push_back(r);
        area += 3.14159265f * r * r;
    }
    std::sort(radii.begin(), radii.end(), std::greater<>());

    // Packed, the biggest first (bubbles in a raft press into each other a
    // little: they may overlap by a tenth), on a grid so a place only looks
    // at its neighbours. Wraps: the sheet tiles.
    const int cells = std::max(1, int(n / (2.0f * rMax)));
    const float cell = n / float(cells);
    std::vector<std::vector<int>> grid(size_t(cells) * size_t(cells));
    std::vector<Bubble> bubbles;
    bubbles.reserve(radii.size());
    auto wrapped = [n](float d) { return d - n * std::round(d / n); };
    for (size_t i = 0; i < radii.size(); ++i) {
        const float r = radii[i];
        const int tries = r > 4.0f * rMin ? 40 : 12;
        for (int t = 0; t < tries; ++t) {
            const float x = unit(hash(uint32_t(i), uint32_t(t), 2u)) * n, y = unit(hash(uint32_t(i), uint32_t(t), 3u)) * n;
            // (big bubbles only where foam lasts: they are what a patch is made around)
            const float base = lasting(x / n, y / n);
            if (r > 0.4f * rMax && base > 0.62f) continue;
            const int cx = int(x / cell), cy = int(y / cell);
            bool free = true;
            for (int j = -1; j <= 1 && free; ++j)
                for (int k = -1; k <= 1 && free; ++k) {
                    const int gx = ((cx + k) % cells + cells) % cells, gy = ((cy + j) % cells + cells) % cells;
                    for (int other : grid[size_t(gy) * size_t(cells) + size_t(gx)]) {
                        const Bubble& o = bubbles[size_t(other)];
                        const float dx = wrapped(x - o.x), dy = wrapped(y - o.y), reach = 0.9f * (r + o.r);
                        if (dx * dx + dy * dy < reach * reach) {
                            free = false;
                            break;
                        }
                    }
                }
            if (!free) continue;
            // Big bubbles burst first; every one has its own luck.
            const float big = (r - rMin) / (rMax - rMin);
            const float luck = unit(hash(uint32_t(i), 11u, 4u)) - 0.5f;
            const float needs = std::clamp(base - 0.12f + 0.2f * big + 0.22f * luck, 0.03f, 0.97f);
            grid[size_t(std::min(cy, cells - 1)) * size_t(cells) + size_t(std::min(cx, cells - 1))].push_back(int(bubbles.size()));
            bubbles.push_back({x, y, r, needs});
            break;
        }
    }

    // Between the bubbles: froth too fine to see as bubbles, which is only
    // there when there is a lot of foam. A little grain for its normal.
    std::vector<float> nx(size_t(size) * size_t(size), 0.0f), ny = nx, needs = nx, white = nx;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const float u = (float(x) + 0.5f) / n, v = (float(y) + 0.5f) / n;
            const size_t i = size_t(y) * size_t(size) + size_t(x);
            const float grain = tileNoise(u * 256.0f, v * 256.0f, 256, 201u), grainX = tileNoise(u * 256.0f + 0.5f, v * 256.0f, 256, 201u),
                        grainY = tileNoise(u * 256.0f, v * 256.0f + 0.5f, 256, 201u);
            needs[i] = std::clamp(lasting(u, v) + 0.16f + 0.14f * (grain - 0.5f), 0.05f, 0.985f);
            nx[i] = (grain - grainX) * 0.9f;
            ny[i] = (grain - grainY) * 0.9f;
            white[i] = 0.86f + 0.1f * grain;
        }
    for (const Bubble& b : bubbles) {
        const int reach = int(std::ceil(b.r)) + 1;
        const float big = std::clamp((b.r - rMin) / (rMax - rMin), 0.0f, 1.0f);
        // (a big bubble's middle is a clear film: the water shows through it)
        const float middle = 0.97f - 0.62f * std::pow(big, 0.6f);
        for (int j = -reach; j <= reach; ++j)
            for (int k = -reach; k <= reach; ++k) {
                const int px = int(std::floor(b.x)) + k, py = int(std::floor(b.y)) + j;
                const float dx = float(px) + 0.5f - b.x, dy = float(py) + 0.5f - b.y;
                const float q = std::sqrt(dx * dx + dy * dy) / b.r;
                if (q >= 1.0f) continue;
                const size_t i = size_t((py % size + size) % size) * size_t(size) + size_t((px % size + size) % size);
                // A dome: level on top, steep at the rim.
                const float tilt = 0.85f * q / std::sqrt(std::max(1.0f - 0.8f * q * q, 0.05f));
                const float len = std::max(q * b.r, 1e-4f);
                nx[i] = dx / len * tilt * 0.62f;
                ny[i] = dy / len * tilt * 0.62f;
                needs[i] = b.needs;
                const float rim = std::clamp((q - 0.62f) / 0.3f, 0.0f, 1.0f);
                white[i] = middle + (1.0f - middle) * rim * rim * (3.0f - 2.0f * rim);
            }
    }

    std::vector<uint8_t> px(size_t(size) * size_t(size) * 4);
    auto byte = [](float v) { return uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    for (size_t i = 0; i < nx.size(); ++i) {
        px[i * 4 + 0] = byte(0.5f + 0.5f * nx[i]);
        px[i * 4 + 1] = byte(0.5f + 0.5f * ny[i]);
        px[i * 4 + 2] = byte(1.0f - needs[i]);
        px[i * 4 + 3] = byte(white[i]);
    }
    return px;
}

} // namespace vfx
