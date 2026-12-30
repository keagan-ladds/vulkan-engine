#pragma once

// =============================================================================
// Erosion on the CPU (docs/28-world-builder.md, section 8).
//
// streamPower() makes the large valleys: water runs downhill, gathers, and
// cuts the ground where much of it passes on a slope, while the land rises
// back towards the painted height. After some time valleys, side valleys and
// ridges stand in balance. thermal() lets ground steeper than its angle of
// repose slide down.
//
//   StreamPowerSettings s;
//   s.strength = 0.8f;
//   Grid<float> valleys = streamPower(painted, s);
//   Grid<float> area = drainageArea(valleys, s.seaLevel);   // km² upstream of each cell
//
// The same input gives the same result, whatever the number of threads.
// =============================================================================

#include "ve/worldgen/Grid.hpp"

#include <cstdint>

namespace ve::worldgen {

/// A sea level that means "no sea": water leaves only at the edges of the map.
constexpr float kNoSea = -1e30f;

/// How streamPower() carves.
struct StreamPowerSettings {
    /// How deep water cuts: valleys lie up to about 1000 m x strength x slope x
    /// sqrt(upstream km²) below the painted height. 0 = only the slopes settle.
    float strength = 1.0f;
    /// Upstream area (km²) from which running water cuts a valley. Smaller =
    /// more, closer side valleys; larger = broad, smooth hillsides.
    float minValleyArea = 0.01f;
    /// How hard land pushes back up: never harder than from this far (m) below
    /// the painted height. High ground cut far below it then stays cut into
    /// many small valleys instead of rising into a few bare, straight slopes.
    float maxUplift = 150.0f;
    float maxSlopeDegrees = 38.0f;    ///< No ground is left steeper than this (degrees)...
    float slopeVariation = 5.0f;      ///< ...give or take about this from place to place (degrees; never more than half): firmer and weaker rock.
    /// How much rock differs from place to place, 0 (all alike: straight, regular
    /// valleys) to 1: streams follow the weaker rock, so valleys wind and branch unevenly.
    float rockVariation = 0.6f;
    float ridgeRounding = 14.0f;      ///< Crests and hollows are rounded over about this distance (m).
    float valleyWidth = 45.0f;        ///< Width of the flat valley floor at 1 km² upstream (m); grows with the square root of the area.
    float maxValleyWidth = 260.0f;    ///< Valley floors get no wider than this (m).
    float seaLevel = kNoSea;          ///< Painted ground below this (m) that joins the map's edge is sea: water ends there, and nothing changes it.
    bool lakes = false;               ///< Painted ground below the sea level that doesn't join the edge is a lake, where water may end too (land closed in by mountains). Off: a river cuts its way out of it.
    uint32_t seed = 1;                ///< Which pattern of firm and weak rock.
};

/// What differs from place to place: grids of the ground's size, null = the same everywhere.
struct StreamPowerMaps {
    const Grid<float>* strength = nullptr;        ///< Factor of StreamPowerSettings::strength (hard rock below 1, dunes 0).
    const Grid<float>* maxSlopeDegrees = nullptr; ///< Instead of StreamPowerSettings::maxSlopeDegrees: low = wide, gentle valley sides.
};

/// Carves connected valleys into `target` (the painted heights, m), which the
/// land keeps rising back to. No hollows are left: from every sample water
/// finds a way down to the map's edge or the sea.
/// @throws std::invalid_argument for a grid smaller than 17 x 17, or a map of another size
Grid<float> streamPower(const Grid<float>& target, const StreamPowerSettings& settings, const StreamPowerMaps& maps = {});

/// Upstream area of each sample (km², its own included): how much land drains
/// through it. Hollows are passed as if filled with water.
/// @param seaLevel ground below it that joins the map's edge ends the water's way (kNoSea = only the edges do)
/// @param lakes so does ground below it anywhere else
Grid<float> drainageArea(const Grid<float>& ground, float seaLevel = kNoSea, bool lakes = false);

/// The ground with every hollow filled just enough that water runs out of it,
/// down to an edge of the map or the sea.
/// @param lakes ground below `seaLevel` that doesn't join the edge is left alone too
/// @param minSlope how much the filled ground falls towards the outlet (rise over run)
Grid<float> fillHollows(const Grid<float>& ground, float seaLevel = kNoSea, bool lakes = false, float minSlope = 1e-4f);

/// How thermal() lets slopes slide.
struct ThermalSettings {
    float maxSlopeDegrees = 38.0f; ///< Ground steeper than this slides (degrees, 1..89).
    /// Rounds of sliding. Material moves one sample per round and gathers at
    /// the foot; whatever is still too steep after the last round is cut away.
    int rounds = 40;
};

/// Settles slopes: afterwards no step between neighbouring samples is steeper than the limit.
Grid<float> thermal(const Grid<float>& ground, const ThermalSettings& settings);

/// The steepest step between a sample and its eight neighbours anywhere on the grid (degrees).
float steepestSlope(const Grid<float>& ground);

} // namespace ve::worldgen
