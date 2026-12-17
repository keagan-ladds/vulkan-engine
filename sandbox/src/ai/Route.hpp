#pragma once

// =============================================================================
// Route - a patrol route: put it next to a ve::Spline (the waypoints are the
// spline's control points). Npc::route / Squad::route name the object.
// =============================================================================

#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace savanna {

/// How a patrol route is travelled (the waypoints are the Spline's control points).
class Route : public ve::Component {
public:
    /// On foot or by vehicle.
    enum class Mode { Foot, Vehicle };
    Mode mode = Mode::Foot; ///< how the patrol travels it
    bool loop = true;       ///< after the last waypoint, back to the first (else back and forth)
    float pause = 3.0f;     ///< seconds at each waypoint (looking around)
};

/// A route's waypoints (world positions) and how it repeats.
struct RouteView {
    std::vector<glm::vec3> points; ///< in order
    bool loop = true;              ///< after the last, back to the first (else back and forth)
    float pause = 3.0f;            ///< s at each waypoint
    bool vehicle = false;          ///< a vehicle route (Route::Mode::Vehicle): driven, not walked
};

/// Reads the route object called `name` (a Spline, maybe with a Route) into `out`,
/// unless `version` says `out` is up to date (pass the same `version` each time;
/// it's updated). No such object (or "" ): `out` has no points.
void readRoute(ve::Scene& scene, const std::string& name, RouteView& out, uint64_t& version);

} // namespace savanna
