#pragma once

// =============================================================================
// Route - a patrol route: put it next to a ve::Spline (the waypoints are the
// spline's control points). Npc::route / Squad::route name the object.
//
// Waypoint actions (`actions`): what the patrol does at a waypoint instead of
// looking round for `pause` seconds. Entries "<waypoint>: <action>", ';'
// between, waypoints counted from 0:
//   wait <s>             stays <s> seconds, looking round
//   look <deg> [<s>]     faces a compass heading (0 north = -Z, 90 east = +X)
//   dismount [<s>]       (vehicle routes) everyone gets out, looks round, gets back in
//   e.g. "1: look 90 10; 3: dismount 20; 4: wait 30"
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
    std::string actions;    ///< waypoint actions (see the top of this file); "" none
};

/// What a patrol does at one waypoint (Route::actions).
struct WaypointAction {
    /// The kinds of action.
    enum class Kind {
        None,     ///< looks round for the route's pause
        Wait,     ///< looks round for `seconds`
        Look,     ///< faces `heading`
        Dismount, ///< everyone out of the vehicle, then back in
    };
    Kind kind = Kind::None; ///< what it does
    float heading = 0.0f;   ///< degrees, compass (0 north = -Z, 90 east = +X): Look
    float seconds = -1.0f;  ///< how long; < 0: the route's pause
};

/// Parses Route::actions for a route of `count` waypoints: one entry per waypoint
/// (Kind::None where it names none). Malformed entries are skipped (logged once).
std::vector<WaypointAction> parseWaypointActions(const std::string& text, size_t count);

/// A route's waypoints (world positions) and how it repeats.
struct RouteView {
    std::vector<glm::vec3> points; ///< in order
    bool loop = true;              ///< after the last, back to the first (else back and forth)
    float pause = 3.0f;            ///< s at each waypoint
    bool vehicle = false;          ///< a vehicle route (Route::Mode::Vehicle): driven, not walked
    std::vector<WaypointAction> actions; ///< one per point (Route::actions)
    /// What it does at waypoint `i` (Kind::None past the end).
    WaypointAction action(size_t i) const { return i < actions.size() ? actions[i] : WaypointAction{}; }
    /// Seconds it stays at waypoint `i`: its action's, else the route's pause.
    float pauseAt(size_t i) const { return action(i).seconds >= 0.0f ? action(i).seconds : pause; }
};

/// Reads the route object called `name` (a Spline, maybe with a Route) into `out`,
/// unless `version` says `out` is up to date (pass the same `version` each time;
/// it's updated). No such object (or "" ): `out` has no points.
void readRoute(ve::Scene& scene, const std::string& name, RouteView& out, uint64_t& version);

} // namespace savanna
