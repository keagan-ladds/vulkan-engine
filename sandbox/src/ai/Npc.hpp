#pragma once

// =============================================================================
// Npc - a person with a side, senses, a rifle and a brain
// (docs/19-npc-architecture.md).
//
// What kind of NPC it is comes from data: `archetype` names an entry of
// ai/archetypes.json (faction, model, uniform colours, health, senses, rifle,
// skill). The body is a skinned model (the villager's, as a stand-in) walking
// on the navmesh; the brain (Brain.hpp) picks what to do from what it
// perceives. Placed in scenes like a Villager:
//   {"type": "Npc", "fields": {"archetype": "militia_rifleman", "route": "Gate patrol"}}
//
// Vehicles: its Mover is a Traveller (Driving.hpp), which walks or, for long
// trips and vehicle routes, takes a vehicle; enterVehicle / exitVehicle seat
// it (it leaves the navmesh and sits) and put it back on its feet.
//
// Debug draw channel "AI brains": goal, scores, health and ammunition over
// each NPC's head, and tracers.
// =============================================================================

#include "ai/Brain.hpp"
#include "ai/Mover.hpp"
#include "ai/Route.hpp"

#include <ve/scene/GameObject.hpp>
#include <ve/scene/ObjectRef.hpp>

#include <glm/glm.hpp>

#include <memory>
#include <random>
#include <string>
#include <vector>

namespace ve {
class AimIK;
class Animator;
class LookAtIK;
class NavAgent;
} // namespace ve

namespace savanna {

class DriverMover;
class Health;
class Knockdown;
class Perception;
class Traveller;
class Squad;
class Weapon;

/// An archetype's skill and pace (ai/archetypes.json "brain").
struct NpcTuning {
    float accuracy = 2.0f;      ///< aim error at close range (degrees, cone half-angle); + 1 per 40 m, + 1.5 per m/s of target speed
    float reactionTime = 0.6f;  ///< s from seeing a new target to the first shot
    float engageRange = 60.0f;  ///< m: it closes in on targets further than this
    float investigateTime = 4.0f; ///< s looking around where it investigates
    float searchRadius = 12.0f; ///< m around the last known position it searches
    int searchPoints = 3;       ///< places it checks when searching
    bool canDrive = false;      ///< may take a vehicle (step 4)
};

/// An NPC (see the top of this file).
class Npc : public ve::GameObject {
public:
    Npc();
    void start() override;
    void update(float dt) override;
    void lateUpdate(float dt) override;

    /// Its archetype: an entry of ai/archetypes.json.
    std::string archetype = "militia_rifleman";
    /// The name of an object with a Spline (and maybe a Route) to patrol; "" = stay near home.
    std::string route;
    /// The name of its Squad object ("" = on its own).
    std::string squad;
    /// Seeds its random choices (aim, search points).
    int seed = 1;

    /// Path to the archetypes file.
    static constexpr const char* kArchetypes = "ai/archetypes.json";
    /// The debug draw channel.
    static constexpr const char* kDebugChannel = "AI brains";

    // --- Parts -------------------------------------------------------------------------
    /// Its senses and memory.
    Perception& perception() const { return *m_perception; }
    /// Its hit points.
    Health& health() const { return *m_health; }
    /// Its rifle (null for an unarmed archetype).
    Weapon* weapon() const { return m_weapon; }
    /// How it travels: normally its Traveller (on foot, or by vehicle when that's better).
    Mover& mover() const { return *m_mover; }
    /// Its trip planner (walk or drive), the usual mover().
    Traveller& traveller() const { return *m_traveller; }
    /// Its hands on a steering wheel (used while it drives).
    DriverMover& driver() const { return *m_driver; }
    /// Its legs (the navmesh agent's Mover).
    FootMover& feet() const { return *m_feet; }
    /// Its navmesh agent (null while it sits in a vehicle, or dead).
    ve::NavAgent* agent() const { return m_agent; }
    /// Its brain.
    Brain& brain() { return m_brain; }
    /// Its brain (read only).
    const Brain& brain() const { return m_brain; }
    /// Its archetype's skill and pace.
    const NpcTuning& tuning() const { return m_tuning; }
    /// Its random numbers.
    std::mt19937& rng() { return m_rng; }
    /// Its Squad (by the `squad` name), or null if it has none.
    Squad* squadObject() const;
    /// Uses another Mover (the Npc keeps its own; null = back to its Traveller).
    void setMover(Mover* mover);

    // --- State -------------------------------------------------------------------------
    /// Dead (health 0): it lies where it fell and does nothing.
    bool dead() const;
    /// Where it started (it returns here without a route).
    glm::vec3 home() const { return m_home; }
    /// Its route's waypoints: its own `route`, else its squad's (empty without one).
    const RouteView& routeView();

    // --- Vehicles ------------------------------------------------------------------------
    /// Gets in `vehicle` (an object with a DriveSeat and a ve::Vehicle): at the
    /// wheel if `driver` (the seat must be free), else in a free passenger seat.
    /// It leaves the navmesh and sits. Returns false if there's no place (or it's
    /// already in one, or dead).
    bool enterVehicle(ve::GameObject& vehicle, bool driver);
    /// Gets out beside its seat onto the navmesh and is on foot again. Returns
    /// false if it isn't in a vehicle.
    bool exitVehicle();
    /// The vehicle it sits in (null on foot).
    ve::GameObject* vehicleObject() const;
    /// Sitting in a vehicle.
    bool mounted() const { return m_seat >= 0; }
    /// At the wheel of a vehicle.
    bool driving() const { return m_seat == 0; }
    /// Its seat in the vehicle it sits in: 0 at the wheel, 1.. a passenger seat, -1 on foot.
    int seat() const { return m_seat; }
    /// The velocity of the vehicle it sits in (m/s; 0 on foot).
    glm::vec3 vehicleVelocity() const;

    // --- Knocked about (Knockdown.hpp) -----------------------------------------------------
    /// Knocks it over: it falls as a ragdoll, lies a moment, gets up where it ended up and carries on. It isn't hurt.
    /// @param velocity what it is thrown with (m/s, world)
    /// @param lies how long it lies still before it gets up (s)
    /// @return false if it is in a vehicle, asleep or dead
    bool knockDown(const glm::vec3& velocity, float lies = 1.2f);
    /// Stuns it: on its feet, bent over and doing nothing for `seconds`. Not in a vehicle, nor while it is down.
    void stun(float seconds);
    /// Stunned now.
    bool stunned() const { return m_stun > 0.0f; }
    /// The middle of its body, also while it lies somewhere (world).
    glm::vec3 middle() const;
    /// Knocked over, or still getting up.
    bool down() const;

    // --- Off-screen (Director.hpp) -------------------------------------------------------
    /// Puts it to sleep: hidden and not simulated (no updates, senses, navmesh agent or
    /// physics body; others can't see or hear it). In a vehicle it stays in its seat
    /// (its squad hides the vehicle). Does nothing if dead or already asleep.
    void sleep();
    /// Wakes it: shown again with a fresh brain and an empty memory. On foot it stands
    /// at `at` (snapped to the navmesh) facing `yaw` (radians about +Y, 0 = facing -Z);
    /// in a vehicle it stays in its seat. Does nothing unless asleep.
    void wake(const glm::vec3& at, float yaw);
    /// Asleep (see sleep()).
    bool asleep() const { return m_asleep; }
    /// For an NPC just spawned again from a record (Squad::load), before it has
    /// started: makes it asleep (hidden, no navmesh agent or physics body) with
    /// `health` of `maxHealth` hit points, kept when it starts (when it wakes).
    void restoreAsleep(float health, float maxHealth);
    /// Killed in a fight settled off-screen (Director::settle): woken at `at` facing `yaw`
    /// (as wake()) and killed by `killer` (an object id), now or, if it hasn't started
    /// yet, as it starts.
    void killOffScreen(const glm::vec3& at, float yaw, uint64_t killer);

    // --- Under fire ------------------------------------------------------------------------
    /// A round fired by object `shooter` from `from` just missed (or hit) it (suppressAlong): its
    /// suppression rises by kSuppressPerMiss (to at most 2), and it knows where the shot came from.
    void nearMiss(uint64_t shooter, const glm::vec3& from);
    /// How pinned down it is: 0 (calm) up; it falls by kSuppressDecay a second.
    float suppression() const { return m_suppression; }
    /// Pinned down (suppression() >= 1): it keeps to cover, or looks for some, and holds fire.
    bool suppressed() const { return m_suppression >= 1.0f; }
    static constexpr float kSuppressPerMiss = 0.2f; ///< suppression added by each near miss (one rifle, about 3 rounds a second, can't outrun kSuppressDecay: it takes two)
    static constexpr float kSuppressDecay = 0.6f;    ///< suppression lost per second
    int pinnedDown = 0; ///< times it became suppressed (tests)

    // --- Body language -------------------------------------------------------------------
    /// Turns to face `point` this frame (at its turning speed) and stops the agent turning it.
    void face(const glm::vec3& point, float dt);
    /// Raises the rifle at `point` (arm aim IK) and faces it.
    void aim(const glm::vec3& point, float dt);
    /// Lowers the rifle and lets walking turn it again.
    void relax();
    /// Looks around on the spot: sweeps its gaze left and right this frame.
    void lookAround(float dt);
    /// Logs "[ai] <seconds> s <name>: <line>" when SAVANNA_AI_LOG is set (goal changes, waypoints,
    /// getting in and out, deaths); the seconds are game time (Time::time).
    void log(const std::string& line) const;

private:
    void applyArchetype();
    void buildBody();
    void die();
    void drawDebug() const;
    void addAgent();
    void addBody();
    void sit(bool seated);
    void ride();
    void mindVehicles(float dt);

    std::string m_model = "models/villager.gltf";
    Perception* m_perception = nullptr;
    Health* m_health = nullptr;
    Weapon* m_weapon = nullptr;
    FootMover* m_feet = nullptr;
    DriverMover* m_driver = nullptr;
    Traveller* m_traveller = nullptr;
    Knockdown* m_knockdown = nullptr;
    float m_stun = 0.0f, m_stunTime = 0.0f; // s left, s so far
    ve::ObjectRef<> m_spine, m_head;
    float m_alarm = 0.0f; // s it has seen a vehicle coming at it
    Mover* m_mover = nullptr;
    ve::ObjectRef<> m_vehicle;
    int m_seat = -1; // -1 on foot, 0 at the wheel, 1.. a passenger
    ve::NavAgent* m_agent = nullptr;
    Brain m_brain;
    NpcTuning m_tuning;
    std::mt19937 m_rng;
    glm::vec3 m_home{0.0f};
    RouteView m_route;
    uint64_t m_routeVersion = ~0ull;
    bool m_dead = false, m_aiming = false, m_walking = false, m_asleep = false;
    float m_lookPhase = 0.0f;
    float m_restoreHealth = -1.0f; // >= 0: restoreAsleep() set the health; start() keeps it
    float m_suppression = 0.0f;    // see suppression()
    bool m_started = false;
    uint64_t m_killedBy = ~0ull;   // killOffScreen() before it started: its killer
    int m_loggedSwitches = 0;
    ve::ObjectRef<> m_body;
    ve::ObjectRef<> m_legs[4]; // thighs and shins, posed sitting
    ve::ComponentRef<ve::Animator> m_animator;
    ve::ComponentRef<ve::AimIK> m_aimIk;
    ve::ComponentRef<ve::LookAtIK> m_lookIk;
};

} // namespace savanna
