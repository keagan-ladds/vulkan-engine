#pragma once

// =============================================================================
// Perception - what an NPC sees, hears and remembers
// (docs/19-npc-architecture.md, "Perception and memory").
//
//   npc.addComponent<Faction>("ridge_volunteers");
//   auto& senses = npc.addComponent<Perception>();
//   ...
//   if (const Known* k = senses.bestThreat()) aimAt(k->position);
//   Perception::emitSound(scene(), {.position = muzzle, .range = 120.0f, .source = shooter.id()});
//
// Sight is gradual: each Perceivable in range and in view raises an awareness
// from 0 to 1 (1 = spotted) at a rate set by how visible it is, how far and
// how far off the line of sight; it is checked every `interval` s with one
// ray per candidate. Memory keeps what was perceived and fades it over
// `memorySeconds`. The brain acts on memory, never on the world.
//
// Debug draw channel "AI perception": view cones and what each NPC knows.
// =============================================================================

#include "ai/Faction.hpp"

#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ve {
class Rigidbody;
class Scene;
} // namespace ve

namespace savanna {

/// Something NPCs can notice (the player, NPCs, vehicles): where they look at
/// it and how easy it is to see.
class Perceivable : public ve::Component {
public:
    /// The point sight rays aim at, in the object's space (m; a person's chest).
    glm::vec3 center{0.0f, 1.0f, 0.0f};
    /// How big it is (m): a ray that stops this close to the centre still sees it.
    float radius = 0.4f;
    /// How easy it is to see: 1 standing in the open, lower crouching, in the dark
    /// or camouflaged, above 1 for lit or large things. 0 = invisible.
    float visibility = 1.0f;

    /// center in world space.
    glm::vec3 worldCenter() const;
};

/// How a memory entry was last perceived.
enum class Sense : uint8_t {
    Sight,   ///< seen
    Hearing, ///< heard (a sound with this source)
    Attack,  ///< it attacked this NPC
    Radio,   ///< a squad mate reported it (Perception::share)
};

/// A sense's name for logs and the debug overlay ("sight", "hearing", "attack").
const char* senseName(Sense s);

/// One thing an NPC knows about: a memory entry.
struct Known {
    uint64_t id = 0;              ///< the GameObject's id (Scene::findById; it may be gone)
    int faction = -1;             ///< its faction index (FactionTable) when last perceived
    bool combatant = true;        ///< its faction fights (FactionTable::combatant)
    Stance stance = Stance::Neutral; ///< this NPC's faction's stance towards it
    bool grudge = false;          ///< it attacked this NPC: hostile whatever the factions say
    glm::vec3 position{0.0f};     ///< where it was last perceived (its Perceivable centre)
    glm::vec3 velocity{0.0f};     ///< its velocity then (m/s, from successive sightings)
    float lastPerceived = 0.0f;   ///< Perception::clock() when it was last seen, heard or felt (s)
    float awareness = 0.0f;       ///< 0-1: how sure this NPC is that it is there; 1 = spotted
    float confidence = 1.0f;      ///< 1 when perceived now, fading to 0 over memorySeconds; then forgotten
    bool visible = false;         ///< in view at the last sight check
    Sense how = Sense::Sight;     ///< how it was last perceived

    /// Awareness reached 1: the NPC knows it is there.
    bool spotted() const { return awareness >= 1.0f; }
    /// Hostile by the faction table or by a grudge.
    bool hostile() const { return grudge || stance == Stance::Hostile; }
    /// A spotted enemy worth fighting: hostile, and a combatant or holding a grudge.
    bool threat() const { return spotted() && hostile() && (combatant || grudge); }
};

/// A noise NPCs can hear (Perception::emitSound).
struct Stimulus {
    glm::vec3 position{0.0f}; ///< where it was made
    float range = 30.0f;      ///< how far it carries (m): 120 a gunshot, 40 an engine, 8 running steps
    uint64_t source = 0;      ///< the GameObject that made it (0: unknown, e.g. a falling tree)
    bool gunshot = false;     ///< a shot fired: civilians run from it (FleeGoal)
};

/// A noise with no known source, to investigate.
struct Disturbance {
    glm::vec3 position{0.0f}; ///< where it came from
    float time = 0.0f;        ///< Perception::clock() when it was heard (s)
    float strength = 0.0f;    ///< 0-1: 1 at the source, 0 at the edge of its range
};

/// The physics body `object` is part of: its own Rigidbody or, sitting in a
/// vehicle, the nearest parent's (its rays skip that body). Null if none.
const ve::Rigidbody* carrierBody(const ve::GameObject& object);

/// An NPC's senses and memory. Put it on the NPC with a Faction (on it or a
/// parent); it looks along the object's forward (-Z) from eyeOffset.
class Perception : public ve::Component {
public:
    glm::vec3 eyeOffset{0.0f, 1.6f, 0.0f}; ///< the eyes, in the object's space (m)
    float sightRange = 60.0f;      ///< how far it sees (m)
    float fov = 110.0f;            ///< the view cone's full angle (degrees): full-rate detection
    float peripheralFov = 200.0f;  ///< the wider cone it notices at a third of the rate (degrees)
    float detectTime = 1.0f;       ///< seconds to spot a fully visible target close by, dead ahead
    float memorySeconds = 30.0f;   ///< how long an entry lasts after it was last perceived (s); dead or removed things are forgotten at once
    float interval = 0.2f;         ///< seconds between sight checks (each NPC at its own phase)

    void start() override;
    void update(float dt) override;

    /// Everything it knows about, in no particular order.
    const std::vector<Known>& known() const { return m_known; }
    /// The entry for object `id`, or null.
    const Known* find(uint64_t id) const;
    /// The threat (Known::threat) to deal with first: the most recently perceived,
    /// then the closest; null if there is none.
    const Known* bestThreat() const;
    /// The latest noise with no known source still in memory, if any.
    std::optional<Disturbance> disturbance() const { return m_disturbance; }
    /// The latest gunshot it heard (Stimulus::gunshot), someone else's, if any: where it was
    /// fired from and when (Perception::clock()). Kept until clear().
    std::optional<Disturbance> gunshot() const { return m_gunshot; }

    /// Hears `s` if it is within its range (emitSound calls this).
    void hear(const Stimulus& s);
    /// `attacker` (0: unknown) hurt this NPC from `from`: it becomes known, spotted
    /// and hostile (a grudge; not for one of its own faction: that was an accident),
    /// or a disturbance if unknown.
    void onAttacked(uint64_t attacker, const glm::vec3& from);
    /// A squad mate's report of `k` (Squad's radio): merged into memory unless this NPC
    /// perceived it itself since; it counts as perceived now, a grudge carries over.
    void share(const Known& k);
    /// Runs a sight check now, then waits a whole interval for the next one.
    void senseNow();
    /// Forgets everything (entries and the disturbance).
    void clear();

    /// Its own time: seconds of update() since it started (what Known times count in).
    float clock() const { return m_clock; }
    /// The eyes in world space.
    glm::vec3 eye() const;
    /// Its faction's index (Faction::of its object), -1 if none.
    int faction() const;

    /// Lets every Perception within the stimulus's range hear it.
    static void emitSound(const ve::Scene& scene, const Stimulus& s);
    /// The name of its debug draw channel.
    static constexpr const char* kDebugChannel = "AI perception";

private:
    void sight(float elapsed);
    void fade(float elapsed);
    void drawDebug() const;
    Known& entry(uint64_t id, const ve::GameObject* object);
    void classify(Known& k, const ve::GameObject* object) const;

    std::vector<Known> m_known;
    std::optional<Disturbance> m_disturbance;
    std::optional<Disturbance> m_gunshot;
    float m_clock = 0.0f;
    float m_untilSight = 0.0f;  ///< seconds to the next sight check
    float m_sinceSight = 0.0f;  ///< seconds since the last one
};

} // namespace savanna
