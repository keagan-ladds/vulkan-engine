#pragma once

// =============================================================================
// Landforms - the shapes that make one biome's ground different from another's
// (docs/28-world-builder.md, section 7): dunes, kopjes and a flooded delta.
// Recipe layers run them after the large erosion, which would wear them away.
// =============================================================================

#include "ve/worldgen/Grid.hpp"

#include <cstdint>
#include <functional>

namespace ve::worldgen {

/// How much of a landform is at a world position (m): 0 none, 1 all of it.
using Amount = std::function<float(glm::vec2)>;

/// Rows of sand dunes across the wind, each with a long slope up and a steep slip face down.
struct DuneSettings {
    float height = 14.0f;      ///< Height of the tallest crests (m).
    float spacing = 180.0f;    ///< Distance from one crest to the next (m).
    float windDegrees = 90.0f; ///< Where the wind blows to: 0 = north (lower z), 90 = east (higher x).
    float slipDegrees = 30.0f; ///< Slope of the slip faces (degrees; dry sand settles near 34).
};

/// Adds dunes to the ground.
/// @param amount where they stand, and how high (times DuneSettings::height)
void addDunes(Grid<float>& ground, const DuneSettings& settings, const Amount& amount, uint32_t seed);

/// Kopjes: lone hills of huge, rounded rocks standing out of a plain.
struct KopjeSettings {
    float perKm2 = 2.0f;              ///< How many there are to a square kilometre (at most).
    glm::vec2 height{12.0f, 35.0f};   ///< Height of the lowest and the tallest (m).
};

/// Adds kopjes to the ground. Each stands whole or not at all: where its middle has an `amount` over 0.5.
void addKopjes(Grid<float>& ground, const KopjeSettings& settings, const Amount& amount, uint32_t seed);

/// A flooded delta: low islands between winding channels and pools.
struct DeltaSettings {
    float height = 1.2f;  ///< The islands stand this far above the water (m).
    float depth = 1.4f;   ///< Channels and pools reach this far below it (m).
    float scale = 220.0f; ///< Size of an island with its channels (m).
    float reach = 6.0f;   ///< Ground up to this far above the water becomes delta, fading out over the upper half (m).
};

/// Turns low ground near the water level into a delta. Deep water and higher ground stay as they are.
/// @param waterLevel height of the water (m)
void addDelta(Grid<float>& ground, const DeltaSettings& settings, float waterLevel, const Amount& amount, uint32_t seed);

} // namespace ve::worldgen
