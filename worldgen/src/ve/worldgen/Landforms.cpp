#include "ve/worldgen/Landforms.hpp"

#include "ve/core/Jobs.hpp"
#include "ve/worldgen/Noise.hpp"

#include <algorithm>
#include <cmath>

namespace ve::worldgen {

namespace {

template <class Fn>
void forEachSample(Grid<float>& ground, const Fn& fn)
{
    jobs::parallelFor(size_t(ground.side()), [&](size_t z) {
        for (int x = 0; x < ground.side(); ++x) fn(ground.position(x, int(z)), ground.at(x, int(z)));
    });
}

// A random number in 0..1 that belongs to a cell of the plane.
float cellRandom(int x, int z, uint32_t seed, uint32_t which)
{
    uint32_t h = seed ^ (uint32_t(x) * 0x8DA6B343u) ^ (uint32_t(z) * 0xD8163841u) ^ (which * 0xCB1AB31Fu);
    h = (h ^ (h >> 16)) * 0x7FEB352Du;
    h = (h ^ (h >> 15)) * 0x846CA68Bu;
    return float((h ^ (h >> 16)) >> 8) / float(1u << 24);
}

} // namespace

void addDunes(Grid<float>& ground, const DuneSettings& s, const Amount& amount, uint32_t seed)
{
    const float angle = glm::radians(s.windDegrees);
    const glm::vec2 wind(std::sin(angle), -std::cos(angle));
    // The share of a dune that is slip face, for the tallest ones to have the wanted slope.
    const float slip = std::clamp(s.height / (std::tan(glm::radians(s.slipDegrees)) * s.spacing), 0.05f, 0.5f);
    const NoiseShape bends{.scale = 3.5f * s.spacing, .octaves = 3, .gain = 0.4f, .warp = 0.0f};
    const NoiseShape sizes{.scale = 2.5f * s.spacing, .octaves = 2, .gain = 0.5f, .warp = 0.0f};
    forEachSample(ground, [&](glm::vec2 p, float& h) {
        const float there = amount(p);
        if (there <= 0.0f) return;
        const float along = glm::dot(p, wind) / s.spacing + 0.55f * fractalNoise(p, bends, seed, ground.cell());
        const float t = along - std::floor(along);
        const float rise = t < 1.0f - slip ? std::pow(t / (1.0f - slip), 1.4f) : (1.0f - t) / slip;
        const float size = glm::smoothstep(-0.55f, 0.45f, fractalNoise(p, sizes, seed ^ 0x51ED270Bu, ground.cell()));
        h += there * s.height * (0.15f + 0.85f * size) * rise;
    });
}

void addKopjes(Grid<float>& ground, const KopjeSettings& s, const Amount& amount, uint32_t seed)
{
    if (s.perKm2 <= 0.0f) return;
    const float cell = 1000.0f / std::sqrt(s.perKm2);
    const NoiseShape cracks{.scale = 14.0f, .octaves = 3, .gain = 0.5f, .warp = 0.0f};
    forEachSample(ground, [&](glm::vec2 p, float& h) {
        const glm::ivec2 home(glm::floor(p / cell));
        float rock = 0.0f, foot = 0.0f;
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                const int cx = home.x + dx, cz = home.y + dz;
                const auto random = [&](uint32_t which) { return cellRandom(cx, cz, seed, which); };
                const glm::vec2 middle = (glm::vec2(float(cx), float(cz)) + 0.2f + 0.6f * glm::vec2(random(0), random(1))) * cell;
                const float tall = glm::mix(s.height.x, s.height.y, random(2) * random(2));
                const float reach = 3.2f * tall;
                const float away = glm::length(p - middle);
                if (away > reach || amount(middle) <= 0.5f) continue;
                // Rubble and soil gather around the rocks.
                foot = std::max(foot, 0.16f * tall * (1.0f - glm::smoothstep(0.2f, 1.0f, away / reach)));
                const int rocks = 4 + int(4.0f * random(3));
                for (int k = 0; k < rocks; ++k) {
                    const uint32_t n = 10u + 6u * uint32_t(k);
                    const float turn = 6.2831853f * random(n), out = k == 0 ? 0.0f : (0.45f + 0.75f * random(n + 1)) * tall;
                    const float high = tall * (k == 0 ? 1.0f : 0.35f + 0.5f * random(n + 2)), wide = high * (0.75f + 0.5f * random(n + 3));
                    const float squash = 0.7f + 0.3f * random(n + 4), lean = 6.2831853f * random(n + 5);
                    glm::vec2 d = p - middle - out * glm::vec2(std::cos(turn), std::sin(turn));
                    d = {(std::cos(lean) * d.x + std::sin(lean) * d.y) / wide, (std::cos(lean) * d.y - std::sin(lean) * d.x) / (wide * squash)};
                    const float r2 = glm::dot(d, d);
                    if (r2 < 1.0f) rock = std::max(rock, high * std::pow(1.0f - r2 * r2, 0.6f));
                }
            }
        if (rock > 0.0f) rock *= 0.93f + 0.12f * fractalNoise(p, cracks, seed ^ 0x2545F491u, ground.cell());
        h += std::max(rock, foot);
    });
}

void addDelta(Grid<float>& ground, const DeltaSettings& s, float waterLevel, const Amount& amount, uint32_t seed)
{
    const NoiseShape land{.scale = s.scale, .octaves = 5, .gain = 0.5f, .warp = 0.25f * s.scale};
    const NoiseShape bends{.scale = 1.6f * s.scale, .octaves = 3, .gain = 0.45f, .warp = 0.3f * s.scale};
    forEachSample(ground, [&](glm::vec2 p, float& h) {
        const float above = h - waterLevel;
        float there = (1.0f - glm::smoothstep(0.5f * s.reach, s.reach, above)) * glm::smoothstep(-2.5f * s.depth, -s.depth, above);
        if (there <= 0.0f) return;
        there *= amount(p);
        if (there <= 0.0f) return;
        // Channels wind along the noise's zero lines; pools lie where the other noise is low.
        const float channel = std::abs(fractalNoise(p, bends, seed ^ 0x9E3779B9u, ground.cell()));
        const float island = glm::smoothstep(-0.32f, 0.10f, fractalNoise(p, land, seed, ground.cell())) * glm::smoothstep(0.02f, 0.10f, channel);
        h = glm::mix(h, waterLevel + glm::mix(-s.depth, s.height, island), there);
    });
}

} // namespace ve::worldgen
