#pragma once

// =============================================================================
// Driving - NPCs at the wheel, and deciding when to take a vehicle
// (docs/19-npc-architecture.md, "Movement").
//
// DriverMover drives the ve::Vehicle the NPC sits in to a point: a path over
// the navmesh (along a road when one runs from near the start to near the
// end: onto it, down its centre line, off it), followed by pure pursuit (steer towards a point a little way
// along the path, further the faster it goes), slowing for bends and the end,
// backing up when stuck.
//
// Traveller is the Mover the brain talks to. For each moveTo() it picks how to
// get there: on foot (FootMover) for short trips, or, for long ones (or a
// vehicle patrol route), the squad's vehicle or a free one nearby (not one
// another squad has claimed): walk to its door, get in, wait for the squad to
// board, drive, get out near the target and walk the rest. A driver whose
// vehicle has stopped gets out to walk a short trip. A trip it set out on foot
// for want of a vehicle (or in a fight) takes one when it can. In contact (a threat in sight) nobody gets in, and a
// driver stops and everyone gets out to fight on foot.
// =============================================================================

#include "ai/Mover.hpp"

#include <ve/scene/GameObject.hpp>
#include <ve/scene/ObjectRef.hpp>

#include <glm/glm.hpp>

#include <optional>
#include <string>
#include <vector>

namespace ve {
class Vehicle;
}

namespace savanna {

class Npc;

/// Drives the vehicle its NPC sits in (Npc::enterVehicle sets it up).
class DriverMover : public ve::Component, public Mover {
public:
    float cruiseSpeed = 8.0f;   ///< m/s at Urgency::Walk (on straights)
    float fastSpeed = 14.0f;    ///< m/s at Urgency::Run
    float arriveRadius = 4.0f;  ///< m (along the path) from the destination that counts as there
    float lookAhead = 5.0f;     ///< m: the pursuit point's distance at rest (+ 0.5 s of travel)
    float stuckTime = 2.5f;     ///< s crawling (< 0.5 m/s) with the throttle on before it backs up
    float cornerGrip = 4.0f;    ///< m/s² of sideways acceleration it allows in bends (sets bend speeds)
    float roadWidth = 3.0f;     ///< m: TerrainSplines at least this wide are roads it keeps to (narrower are footpaths)
    float roadReach = 25.0f;    ///< m: it takes a road passing this close to both ends of the trip (if the road part is 20 m or more)

    /// The vehicle to drive (null: none; moves then Fail).
    void setVehicle(ve::GameObject* vehicle);
    /// The vehicle it drives (null if none).
    ve::Vehicle* vehicle() const;

    void update(float dt) override;
    void moveTo(const glm::vec3& target, Urgency urgency) override;
    void stop() override;
    MoveState state() const override { return m_state; }
    glm::vec3 destination() const override { return m_target; }
    glm::vec3 velocity() const override;
    const char* kind() const override { return "driver"; }

    /// The path it follows (world positions, from where it started; empty when idle).
    const std::vector<glm::vec3>& path() const { return m_path; }
    int reverses = 0; ///< times it backed up to get unstuck (tests)
    /// The road the current path follows ("" when it drives across country).
    const std::string& road() const { return m_road; }

private:
    void plan();
    void release(float brake, float handBrake);
    bool roadPath(const glm::vec3& from, const glm::vec3& to);

    ve::ObjectRef<> m_vehicle;
    std::vector<glm::vec3> m_path;
    std::string m_road;
    size_t m_segment = 0;
    MoveState m_state = MoveState::Idle;
    Urgency m_urgency = Urgency::Walk;
    glm::vec3 m_target{0.0f};
    float m_crawl = 0.0f, m_reverse = 0.0f, m_reverseSteer = 0.0f, m_sinceReplan = 0.0f, m_bestRemaining = 1e9f, m_noProgress = 0.0f;
    int m_attempts = 0;
};

/// The Npc's Mover: walks, or takes a vehicle when the trip is long (see the top of this file).
class Traveller : public ve::Component, public Mover {
public:
    /// The legs of a trip.
    enum class Leg {
        None,      ///< idle
        Foot,      ///< walking there
        ToVehicle, ///< walking to a vehicle's door
        Boarding,  ///< at the wheel, waiting for the squad to get in
        Driving,   ///< driving there
        LastLeg,   ///< out of the vehicle, walking the rest
        Riding,    ///< a passenger: the driver decides
    };

    float driveDistance = 40.0f; ///< m: trips longer than this take a vehicle (if the NPC can drive and one is free)
    float vehicleSearch = 35.0f; ///< m: how far it looks for a free vehicle
    float boardWait = 15.0f;     ///< s a driver waits for squad members (within 40 m) to get in
    bool preferVehicle = false;  ///< drive even short trips if a vehicle is at hand (vehicle patrol routes)
    bool stayAboard = false;     ///< stay at the wheel on arrival (vehicle patrols) instead of getting out

    void update(float dt) override;
    void moveTo(const glm::vec3& target, Urgency urgency) override;
    void stop() override;
    MoveState state() const override;
    glm::vec3 destination() const override { return m_target; }
    glm::vec3 velocity() const override;
    const char* kind() const override;

    /// The leg it is on.
    Leg leg() const { return m_leg; }
    /// The vehicle it is heading for or driving (null if none).
    ve::GameObject* vehicleObject() const;
    int drives = 0; ///< trips it drove to the end (tests)

private:
    Npc& npc() const;
    void plan();
    bool inContact() const;
    ve::GameObject* chooseVehicle() const;
    void walk(const glm::vec3& to);

    Leg m_leg = Leg::None;
    glm::vec3 m_target{0.0f};
    Urgency m_urgency = Urgency::Walk;
    ve::ObjectRef<> m_vehicle;
    float m_wait = 0.0f;
};

/// Where an NPC gets in to `seat` of a vehicle (0 = the driver's): beside it, on the ground.
glm::vec3 doorOf(const ve::GameObject& vehicle, int seat);

/// A trip planned along a road (planRoadPath).
struct RoadPath {
    std::vector<glm::vec3> points; ///< world positions from the start to the end
    std::string road;              ///< the road's object name
};
/// A path from `from` to `to` along the road (a ve::TerrainSpline at least `roadWidth`
/// m wide) passing closest to both, if both are within `roadReach` m of it and its part
/// of the trip is 20 m or more: the navmesh onto it (merging at an angle), its centre
/// line (round anything on it), the navmesh off it. Where there is no navmesh, straight
/// on and off. nullopt if no road fits. (DriverMover's road plan; off-screen tokens too.)
std::optional<RoadPath> planRoadPath(ve::Scene& scene, const glm::vec3& from, const glm::vec3& to, float roadWidth, float roadReach);

} // namespace savanna
