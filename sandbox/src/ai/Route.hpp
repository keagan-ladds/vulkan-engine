#pragma once

// =============================================================================
// Route - a patrol route: put it next to a ve::Spline (the waypoints are the
// spline's control points). Npc::route / Squad::route name the object.
// =============================================================================

#include <ve/scene/GameObject.hpp>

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

} // namespace savanna
