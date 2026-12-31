#pragma once

// =============================================================================
// NewWorld - makes the folder of a new world: a world.json with the usual
// layers (rough shapes, erosion, small hills) and a layout/land.json with level
// ground to draw on (docs/28-world-builder.md, section 11).
//
//   createWorld("assets/worlds", {.name = "highlands", .size = 4096, .biomes = {"Savannah", "Jungle"}});
// =============================================================================

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ve::worldgen {

/// What a new world starts with.
struct NewWorld {
    std::string name;                     ///< Its folder's name: letters, digits, spaces, "_" and "-".
    float size = 4096.0f;                 ///< Length of its sides (m): a multiple of 256, 512 to 16384.
    float highest = 600.0f;               ///< The highest its ground can get (m), 50 to 5000.
    uint32_t seed = 1;                    ///< Another seed: other hills on the same layout.
    std::vector<std::string> biomes;      ///< Its biomes' names, at most 255; the first covers the ground at the start. Empty = no biome map.
};

/// What is wrong with a new world's settings, or with its name because there is such a folder already; "" = nothing.
/// @param worlds the folder the world's own is made in
std::string whatIsWrong(const std::filesystem::path& worlds, const NewWorld& world);

/// Writes world.json and layout/land.json. Throws std::runtime_error saying what is wrong; existing folders are never touched.
/// @param worlds the folder the world's own is made in, usually assets/worlds
/// @return the world's folder
std::filesystem::path createWorld(const std::filesystem::path& worlds, const NewWorld& world);

} // namespace ve::worldgen
