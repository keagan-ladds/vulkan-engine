#pragma once

// Procedural, tileable noise used by the effects (clouds, fog...).

#include <cstdint>
#include <vector>

namespace vfx {

/// size^3 RGBA8 volume, tileable in all axes:
///   R = Perlin-Worley (cloud base shape), G/B/A = inverted Worley FBM at
///   increasing frequencies (detail erosion). Generated on all CPU cores.
std::vector<uint8_t> generateCloudNoise(uint32_t size = 64);

/// The storm map's tower distances reach this far from a tower's outline, as a fraction of the map's tile.
inline constexpr float kStormTowerRange = 0.125f;
/// The storm map's anvil distances reach this far from an anvil's outline, as a fraction of the map's tile.
inline constexpr float kStormAnvilRange = 0.25f;
/// A cell with order o grows between the storms levels o * kStormOrderSpan and o * kStormOrderSpan +
/// (1 - kStormOrderSpan); its anvil spreads over the last third of that.
inline constexpr float kStormOrderSpan = 0.85f;
/// How fast an anvil's edge moves outwards, in tiles per unit of the storms level.
inline constexpr float kStormAnvilSpread = 10.0f / 3.0f;
/// The storm map's heights are stored over this (a tower may push through the top of the layer).
inline constexpr float kStormTopMax = 1.25f;
/// The storm map's arrival levels are stored over this (they pass 1 outside the last anvil).
inline constexpr float kStormArrivalMax = 1.25f;

/// The map of thunderstorm cells (cumulonimbus) the cloud shader reads: two layers of size^2 RGBA16 texels
/// (16-bit unsigned, normalised; size^2 x 2 x 8 bytes, the first layer first), tileable. First layer:
///   R = distance to the nearest tower's outline: 0.5 on it, above inside, below outside
///       (1 = kStormTowerRange of the tile inside, 0 = that far outside or more),
///   G = the same for the anvils, over kStormAnvilRange,
///   B = how high the cloud stands here when its cell is full-grown (fraction of the storm layer, over
///       kStormTopMax): every turret of a tower is a dome of its own,
///   A = the nearest tower's cell's order 0..1: the cells below AtmospherePass::storms are the ones in the sky. The first
///       are the furthest from the tile's corner, the last stand over it.
/// Second layer: R = the storms level (over kStormArrivalMax) at which an anvil's edge arrives here: at a level
///   s the anvils' outline is where max(G's distance, (R * kStormArrivalMax - s) * kStormAnvilSpread) is 0, so
///   every anvil spreads from its middle and two that overlap never end in a cut. G = distance to the nearest
///   tower that carries an anvil, as the first layer's R (an anvil comes down to meet it). B, A unused (0).
/// The distances let the shader's ray step over empty sky in a few samples.
std::vector<uint8_t> generateStormMap(uint32_t size = 512);

/// size^2 RGBA8 soft round sprite (white, alpha falloff) for particles.
std::vector<uint8_t> generateSoftSprite(uint32_t size = 64);
/// size^2 RGBA8 cloudy puff sprite (smoke, dust).
std::vector<uint8_t> generateSmokeSprite(uint32_t size = 128);

} // namespace vfx
