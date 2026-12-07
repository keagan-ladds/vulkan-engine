#pragma once

// =============================================================================
// River and Lake - bodies of water drawn with a spline (docs/11-rivers.md).
//
//   Create > Water > River / Stream / Lake / Pond / Swamp in the editor, or:
//   auto& river = scene.spawn<ve::River>();
//   auto& s = river.addComponent<ve::Spline>();       // source -> mouth
//   s.setPoints({...});
//   river.width = 12.0f;  river.depth = 2.0f;
//   s.setPointChannel(3, s.channelIndex("depth"), 0.2f); // a ford at point 3
//
// The Terrain applies them after its generator, stamps and brush edits and
// before roads: a river carves its channel below a water surface that
// follows the smoothed ground along it and never rises downstream; a lake
// digs its bed inside its closed shoreline (or only fills what's there). The
// banks blend back into the land. Moving a point re-shapes only the land
// around the water (and the rivers it meets), like a road.
//
// Per-point values are the spline's width factor and its channels (factors
// of the fields here): "depth", "bank" (falloff), "noise" (edge noise),
// "speed", and for rivers "lock" (1 = the water surface is this point's own
// height: a weir, a level to hold). Joins are found by position: a river whose
// last point is in another river's water, or inside a lake, ends at that
// water's height; one whose first point is, starts at it.
//
// Query the water anywhere with Terrain::water(x, z) (depth, surface, flow).
// The WaterSurface draws them (WaterLook: colour, foam, ripples).
// =============================================================================

#include "ve/scene/GameObject.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/WaterSurface.hpp"

#include <glm/glm.hpp>

#include <string>

namespace ve {

class Spline;
class TypeRegistry;

/// A river along the Spline on this object, drawn from source to mouth (see
/// the top of this file). The shape fields are TerrainRiverShape's, the
/// look WaterLook's.
class River : public GameObject, public TerrainRiverShape, public WaterLook {
public:
    River();
    void start() override;
    /// The spline with this river's channels ("depth", "bank", "noise", "speed", "lock") added; null if none.
    Spline* spline();
    /// Something the Terrain compares to notice edits: the spline's version and the shape fields (not the look).
    std::string terrainState();
    /// The world-space area the river affects (x0, z0, x1, z1), or an empty one (x0 > x1).
    glm::vec4 bounds();
};

/// A lake, pond or swamp: the closed Spline on this object is the shoreline,
/// the object's height the water level (see the top of this file). The shape
/// fields are TerrainLakeShape's, the look WaterLook's.
class Lake : public GameObject, public TerrainLakeShape, public WaterLook {
public:
    Lake();
    void start() override;
    /// The spline (closed, with the "bank" and "noise" channels added); null if none.
    Spline* spline();
    /// The water level (m, world): the object's height.
    float level() const;
    /// Something the Terrain compares to notice edits: the spline's version, the level and the shape fields (not the look).
    std::string terrainState();
    /// The world-space area the lake affects (x0, z0, x1, z1), or an empty one (x0 > x1).
    glm::vec4 bounds();
};

/// Registers River and Lake with reflection (the Engine does at startup).
void registerWaterBodyTypes(TypeRegistry& r);

} // namespace ve
