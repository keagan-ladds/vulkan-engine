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
// Debug draw channel "AI brains": goal, scores, health and ammunition over
// each NPC's head, and tracers.
// =============================================================================

#include "ai/Brain.hpp"
#include "ai/Mover.hpp"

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

class Health;
class Perception;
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

/// A route's waypoints (world positions) and how it repeats.
struct RouteView {
    std::vector<glm::vec3> points; ///< in order
    bool loop = true;              ///< after the last, back to the first (else back and forth)
    float pause = 3.0f;            ///< s at each waypoint
};

/// An NPC (see the top of this file).
class Npc : public ve::GameObject {
public:
    Npc();
    void start() override;
    void update(float dt) override;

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
    /// How it travels now: on foot, or at a vehicle's wheel once it drives.
    Mover& mover() const { return *m_mover; }
    /// Its legs (the navmesh agent's Mover).
    FootMover& feet() const { return *m_feet; }
    /// Its navmesh agent.
    ve::NavAgent& agent() const { return *m_agent; }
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
    /// Uses another Mover (the Npc keeps ownership of its FootMover; null = back on foot).
    void setMover(Mover* mover);

    // --- State -------------------------------------------------------------------------
    /// Dead (health 0): it lies where it fell and does nothing.
    bool dead() const;
    /// Where it started (it returns here without a route).
    glm::vec3 home() const { return m_home; }
    /// Its route's waypoints: its own `route`, else its squad's (empty without one).
    const RouteView& routeView();

    // --- Body language -------------------------------------------------------------------
    /// Turns to face `point` this frame (at its turning speed) and stops the agent turning it.
    void face(const glm::vec3& point, float dt);
    /// Raises the rifle at `point` (arm aim IK) and faces it.
    void aim(const glm::vec3& point, float dt);
    /// Lowers the rifle and lets walking turn it again.
    void relax();
    /// Looks around on the spot: sweeps its gaze left and right this frame.
    void lookAround(float dt);
    /// Logs "[ai] <name>: <line>" when SAVANNA_AI_LOG is set (goal changes, waypoints, shots).
    void log(const std::string& line) const;

private:
    void applyArchetype();
    void buildBody();
    void die();
    void drawDebug() const;

    std::string m_model = "models/villager.gltf";
    Perception* m_perception = nullptr;
    Health* m_health = nullptr;
    Weapon* m_weapon = nullptr;
    FootMover* m_feet = nullptr;
    Mover* m_mover = nullptr;
    ve::NavAgent* m_agent = nullptr;
    Brain m_brain;
    NpcTuning m_tuning;
    std::mt19937 m_rng;
    glm::vec3 m_home{0.0f};
    RouteView m_route;
    uint64_t m_routeVersion = ~0ull;
    bool m_dead = false, m_aiming = false, m_walking = false;
    float m_lookPhase = 0.0f;
    int m_loggedSwitches = 0;
    ve::ObjectRef<> m_body;
    ve::ComponentRef<ve::Animator> m_animator;
    ve::ComponentRef<ve::AimIK> m_aimIk;
    ve::ComponentRef<ve::LookAtIK> m_lookIk;
};

} // namespace savanna
