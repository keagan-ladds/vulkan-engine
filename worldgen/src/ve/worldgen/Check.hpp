#pragma once

// =============================================================================
// Check - does a baked world work as a map? (docs/28-world-builder.md, section
// 12): sites on dry, fairly level ground that a road reaches, roads a car can
// climb, rivers that run downhill, a ring nobody can climb out of...
//
//   for (const Finding& f : checkWorld(world, result))
//       std::printf("%s: %s\n", f.error ? "error" : "warning", f.text.c_str());
//
// What it accepts is in the recipe ("checks", "roads": CheckSettings).
// =============================================================================

#include "ve/worldgen/Bake.hpp"

#include <string>
#include <vector>

namespace ve::worldgen {

/// Something a check found.
struct Finding {
    bool error = false; ///< The map doesn't work like this; otherwise something to look at.
    std::string text;   ///< What, and where (metres from the middle of the map).
};

/// Everything wrong with a bake, errors first; empty = nothing. The ring
/// (CheckSettings::closedToDegrees) can only be judged on a full bake: a
/// preview's 8 m ground leaves it out.
std::vector<Finding> checkWorld(const World& world, const BakeResult& result);

/// What is wrong with land that water can't leave, like a closed ring of
/// mountains without a lake in it: the erosion fills it up to its lowest gap.
/// Empty when at most a twentieth of the map is filled by more than 5 m, or
/// nothing in the recipe erodes.
/// @param ground the land as described, before erosion (m); 32 m samples are enough
std::string trappedWater(const Recipe& recipe, const Grid<float>& ground);

/// Whether someone who climbs slopes up to `degrees` can walk from `from` (m)
/// to within 64 m of the map's edge.
bool canLeave(const Grid<float>& ground, glm::vec2 from, float degrees);

} // namespace ve::worldgen
