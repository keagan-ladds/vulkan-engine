#include "ve/worldgen/Noise.hpp"

#include <algorithm>
#include <cmath>

namespace ve::worldgen {

namespace {

uint32_t mix(uint32_t h)
{
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    return h ^ (h >> 16);
}

// Slope of the noise at a lattice corner: one of 16 directions.
glm::vec2 gradient(int x, int z, uint32_t seed)
{
    static constexpr float a = 0.92387953f, b = 0.70710678f, c = 0.38268343f;
    static constexpr glm::vec2 kDirections[16] = {{1, 0}, {a, c},   {b, b},   {c, a},   {0, 1},  {-c, a}, {-b, b}, {-a, c},
                                                  {-1, 0}, {-a, -c}, {-b, -b}, {-c, -a}, {0, -1}, {c, -a}, {b, -b}, {a, -c}};
    return kDirections[mix(uint32_t(x) * 0x9E3779B1u ^ mix(uint32_t(z) * 0x85EBCA77u ^ seed)) & 15u];
}

// Share of an octave the grid can show: all from 4 cells per bump, none below 2.
float octaveShare(float size, float cell)
{
    const float t = std::clamp((size / std::max(cell, 1e-6f) - 2.0f) * 0.5f, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// The next octave's position: half the size, turned by 37 degrees.
glm::vec2 nextOctave(glm::vec2 p) { return glm::vec2(1.6f * p.x - 1.2f * p.y, 1.2f * p.x + 1.6f * p.y) + glm::vec2(19.7f, -7.3f); }

glm::vec2 bent(glm::vec2 p, const NoiseShape& s, uint32_t seed, float cell)
{
    return s.warp > 0.0f ? p + warpOffset(p, s.warp, s.scale, seed ^ 0x5BD1E995u, cell) : p;
}

} // namespace

uint32_t layerSeed(uint32_t worldSeed, std::string_view id)
{
    uint32_t h = 2166136261u;
    for (const char c : id) h = (h ^ uint8_t(c)) * 16777619u;
    return mix(h ^ mix(worldSeed + 0x9E3779B9u));
}

float gradientNoise(glm::vec2 p, uint32_t seed)
{
    const glm::vec2 cell = glm::floor(p), f = p - cell;
    const int x = int(cell.x), z = int(cell.y);
    const glm::vec2 u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    const float a = glm::dot(gradient(x, z, seed), f), b = glm::dot(gradient(x + 1, z, seed), f - glm::vec2(1.0f, 0.0f));
    const float c = glm::dot(gradient(x, z + 1, seed), f - glm::vec2(0.0f, 1.0f)), d = glm::dot(gradient(x + 1, z + 1, seed), f - glm::vec2(1.0f, 1.0f));
    return std::clamp(1.41421356f * glm::mix(glm::mix(a, b, u.x), glm::mix(c, d, u.x), u.y), -1.0f, 1.0f);
}

glm::vec2 warpOffset(glm::vec2 p, float amount, float scale, uint32_t seed, float cell)
{
    const NoiseShape shape{.scale = scale, .octaves = 4, .gain = 0.5f, .warp = 0.0f};
    return amount * glm::vec2(fractalNoise(p, shape, seed, cell), fractalNoise(p, shape, seed ^ 0xA5A5A5A5u, cell));
}

float fractalNoise(glm::vec2 p, const NoiseShape& shape, uint32_t seed, float cell)
{
    glm::vec2 q = bent(p, shape, seed, cell) / shape.scale;
    float sum = 0.0f, amplitude = 1.0f, total = 0.0f, size = shape.scale;
    for (int o = 0; o < shape.octaves; ++o) {
        const float share = octaveShare(size, cell);
        if (share > 0.0f) sum += share * amplitude * gradientNoise(q, seed + uint32_t(o) * 7919u);
        total += amplitude;
        amplitude *= shape.gain;
        size *= 0.5f;
        q = nextOctave(q);
    }
    return total > 0.0f ? 1.6f * sum / total : 0.0f;
}

float ridgedNoise(glm::vec2 p, const NoiseShape& shape, uint32_t seed, float cell)
{
    glm::vec2 q = bent(p, shape, seed, cell) / shape.scale;
    float sum = 0.0f, amplitude = 1.0f, total = 0.0f, size = shape.scale, weight = 1.0f;
    for (int o = 0; o < shape.octaves; ++o) {
        const float share = octaveShare(size, cell);
        float ridge = 1.0f - std::abs(gradientNoise(q, seed + uint32_t(o) * 7919u));
        ridge *= ridge;
        // (Where an octave is too fine for the grid, its average stands in.)
        sum += amplitude * weight * glm::mix(0.5f, ridge, share);
        total += amplitude;
        weight = std::clamp(ridge * 1.4f, 0.0f, 1.0f); // detail gathers on the crests
        amplitude *= shape.gain;
        size *= 0.5f;
        q = nextOctave(q);
    }
    return total > 0.0f ? sum / total : 0.0f;
}

} // namespace ve::worldgen
