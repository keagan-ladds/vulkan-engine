#pragma once

// =============================================================================
// ProbePlacement - reflection probes placed by the engine
// (docs/24-reflection-probes.md, "Automatic placement").
//
//   // In a scene: an object with a ReflectionProbeGrid over the village, then
//   // "Place probes" in the inspector. Or from code, once the place is built:
//   auto& grid = village.addComponent<ve::ReflectionProbeGrid>();
//   grid.size = {60.0f, 12.0f, 60.0f};
//   grid.place();
//
// The grid looks at a column every `spacing` metres: on each floor it finds
// (a storey, a yard, a street) it stands a capture point at eye height, moved
// into open air if something is there, and keeps it if enough stands around
// it: a room, an alley, a porch. In the open the camera probe does better. The
// box is fitted to the walls, floor and ceiling around the point by rays.
// Points that would repeat a box already placed, or that lie in a
// ReflectionProbe placed by hand, are dropped, so a small room gets one probe.
//
// The result is ordinary child objects, saved with the scene: move them, fit
// them, delete some. It reads the physics colliders, so what has none is not
// seen.
// =============================================================================

#include "ve/scene/GameObject.hpp"

#include <glm/glm.hpp>

#include <vector>

namespace ve {

class TypeRegistry;

/// Places ReflectionProbes over an area (see the top of this file).
class ReflectionProbeGrid : public Component {
public:
    glm::vec3 size{30.0f, 10.0f, 30.0f}; ///< The area, centred on the object (m, in its axes): only what is inside gets probes.
    float spacing = 5.0f;    ///< Metres between the columns looked at; also the most a box reaches from its capture point.
    float height = 1.6f;     ///< Capture points stand this far above the floor (m).
    /// How much must stand around a point for it to get a probe: the share of
    /// the directions around and above it that hit something within `spacing`
    /// (0 = everywhere, 1 = sealed rooms only).
    float enclosure = 0.5f;

    /// A probe the grid would place.
    struct Placement {
        glm::vec3 capture{0.0f}; ///< Capture point (the grid object's axes, metres from it).
        glm::vec3 center{0.0f};  ///< The box's centre (as `capture`).
        glm::vec3 size{1.0f};    ///< The box's full extents (m, the grid object's axes).
    };
    /// Where probes would go now. Main thread; about 60 rays per column and floor.
    std::vector<Placement> plan() const;
    /// Removes the probes it placed before and places new ones: child objects
    /// with a ReflectionProbe, saved if this object is.
    /// @return how many
    int place();
    /// Removes the probes place() made (children named kProbeName).
    /// @return how many
    int clear();
    static constexpr const char* kProbeName = "Reflection probe (placed)"; ///< Name of the child objects place() makes.
};

/// Registers ReflectionProbeGrid for scene files and the editor (the engine calls it).
void registerProbePlacementTypes(TypeRegistry& registry);

} // namespace ve
