#pragma once

// =============================================================================
// Noise for landforms: gradient noise in metres. Unlike the engine's value
// noise (ve/world/Noise.hpp, made for scattering and colour patches) it has no
// blocky look, its octaves are turned against each other so no direction
// stands out, and octaves too fine for the grid are left out, so a coarse
// preview and a full bake draw the same hills.
// =============================================================================

#include <glm/glm.hpp>

#include <cstdint>
#include <string_view>

namespace ve::worldgen {

/// How a fractal noise is built.
struct NoiseShape {
    float scale = 1000.0f; ///< Size of the largest shapes (m, crest to crest).
    int octaves = 6;       ///< Layers of detail, each half the size of the one before.
    float gain = 0.5f;     ///< Height of each octave relative to the one before (0..1; more = rougher).
    float warp = 0.0f;     ///< How far shapes are bent out of line (m); 0 = not at all.
};

/// A layer's own seed: the world's mixed with the layer's id, so that adding
/// or reordering layers doesn't reshuffle the others.
uint32_t layerSeed(uint32_t worldSeed, std::string_view id);

/// Smooth noise in -1..1 with one bump per unit of `p`.
float gradientNoise(glm::vec2 p, uint32_t seed);

/// Rolling fractal noise in about -1..1 at a world position (m).
/// @param cell the grid's sample distance (m): octaves finer than it can show fade out
float fractalNoise(glm::vec2 p, const NoiseShape& shape, uint32_t seed, float cell);

/// Fractal noise with sharp crests, in 0 (valley floors) to about 1 (crests).
/// @param cell see fractalNoise
float ridgedNoise(glm::vec2 p, const NoiseShape& shape, uint32_t seed, float cell);

/// A displacement (m, about -`amount`..`amount` each way) that bends straight painted borders into natural ones.
/// @param scale size of the bends (m)
/// @param cell see fractalNoise
glm::vec2 warpOffset(glm::vec2 p, float amount, float scale, uint32_t seed, float cell);

} // namespace ve::worldgen
