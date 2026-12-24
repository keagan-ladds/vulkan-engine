#pragma once

// =============================================================================
// FlockSim - how a shoal of fish or a flock of birds moves (boids).
//
// Every animal sees only its few nearest neighbours and follows simple rules:
// keep apart, head the same way, stay together, follow the route, stay off the
// bed / the ground, flee from what scares it. The shoal's shapes come from
// that. This class is the movement alone: no scene, no rendering, the same
// result for the same seed and steps. ve::Flock (Flock.hpp) is the scene
// object that feeds and draws one.
//
//   ve::FlockSim sim;
//   sim.settings.cruiseSpeed = 0.6f;
//   sim.route = path;                                // a SplinePath
//   sim.surroundings = [&](float x, float z) { ... return ve::FlockSurroundings{...}; };
//   sim.reset(60, seed);
//   sim.step(dt, threats);
//   for (const ve::Boid& b : sim.boids()) ...        // position, rotation, beat
// =============================================================================

#include "ve/scene/Spline.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace ve {

/// Where a flock lives, which decides how it moves.
enum class FlockHabitat {
    Water, ///< Fish: between the bed and the surface, holding against the current, tails beating.
    Air,   ///< Birds: above the ground, banking into turns, flapping and gliding.
};

/// How a flock moves (FlockSim::settings; the scene object Flock has the same as fields).
struct FlockSettings {
    FlockHabitat habitat = FlockHabitat::Water; ///< Fish or birds.
    // --- Together ---
    float spacing = 0.35f;     ///< Metres the animals keep from each other.
    float sight = 1.5f;        ///< How far one sees its neighbours (m; it minds the 7 nearest).
    float separation = 1.5f;   ///< How strongly they keep apart.
    float alignment = 1.0f;    ///< How strongly they head the same way.
    float cohesion = 0.7f;     ///< How strongly they close up.
    float wander = 0.3f;       ///< How much each one goes its own way.
    // --- Where ---
    float routeSpeed = 0.3f;   ///< How fast the point they follow moves along the route (m/s; 0 = they stay by it).
    float spread = 1.5f;       ///< How far from that point they roam before they turn back to it (m).
    /// Water: metres kept off the bed (x) and under the surface (y).
    /// Air: the lowest (x) and highest (y) they fly above the route (m).
    glm::vec2 height{0.15f, 0.2f};
    // --- Speed ---
    float cruiseSpeed = 0.6f;  ///< Normal speed (m/s, through the water or air).
    float burstSpeed = 3.0f;   ///< Speed when fleeing (m/s).
    float turnRate = 200.0f;   ///< Fastest turn at cruise speed (degrees per second).
    // --- Fear ---
    float fleeDistance = 2.0f; ///< A threat this near scares them (m, times FlockAlarm::size; 0 = nothing does).
    float calmTime = 3.0f;     ///< Seconds until a scare is forgotten.
    // --- Body ---
    float bodyLength = 0.4f;   ///< Length of an animal (m).
    float beatRate = 2.5f;     ///< Tail or wing beats per second at cruise speed.
    float glide = 0.4f;        ///< Birds: share of the time they glide in level flight (0..1).
};

/// The space at one place (FlockSim::surroundings).
struct FlockSurroundings {
    bool open = true;          ///< Whether the flock can be here at all (water: there is some).
    float low = -1e6f;         ///< The bed or the ground (m, world).
    float high = 1e6f;         ///< The water surface (m, world; air: no limit).
    glm::vec2 flow{0.0f};      ///< The current at the surface (m/s, world x, z).
};

/// Something frightening, this step (FlockSim::step).
struct FlockAlarm {
    glm::vec3 position{0.0f};  ///< Where it is (world).
    float size = 1.0f;         ///< Scales the distance it scares from (FlockSettings::fleeDistance).
};

/// One animal of a flock.
struct Boid {
    glm::vec3 position{0.0f};  ///< Its middle (world).
    glm::vec3 velocity{0.0f};  ///< Its speed through the water or air (m/s): it looks this way.
    glm::vec3 drift{0.0f};     ///< What the current adds (m/s): it moves by velocity + drift.
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f}; ///< Looking along velocity (-Z forward), banked.
    float phase = 0.0f;        ///< Of its tail or wing beat, in turns (0..1).
    float effort = 0.0f;       ///< 0 drifting or gliding .. 1 full beats.
    float bend = 0.0f;         ///< Of a fish's body in a turn: its tail is this far to the right (of its length).
    float bank = 0.0f;         ///< Roll (radians, positive = right side down).
    float fear = 0.0f;         ///< 0 calm .. 1 just scared.
    float scale = 1.0f;        ///< Its size (FlockSim::reset).

    // --- Its own ways (fixed) and state of the simulation ---
    float level = 0.5f;        ///< Where between the lowest and highest it likes to be (0..1).
    float temper = 0.5f;       ///< 0..1: what is random about it (pace, when it glides or flashes).
    float yawRate = 0.0f;      ///< How fast it is turning (radians per second, positive = left).
    float timer = 0.0f;        ///< Seconds until it next changes between beating and gliding, or flashes.
    bool gliding = false;      ///< A bird between bouts of flapping.
    glm::vec3 escape{0.0f};    ///< The way it flees (unit; meaningful while fear > 0).
};

/// Moves the animals of one flock (see the top of this file).
class FlockSim {
public:
    FlockSettings settings;    ///< Change them at any time.
    /// What the flock follows, back and forth (closed: round and round). None: they stay where they start.
    std::shared_ptr<const SplinePath> route;
    float routeFrom = 0.0f;    ///< The part of the route used starts here (m along it; closed routes use all of it).
    float routeTo = 0.0f;      ///< ...and ends here (m along it; 0 = its end).
    /// Asked for the space at world x, z (several times per animal and step).
    /// Null: open space everywhere.
    std::function<FlockSurroundings(float x, float z)> surroundings;

    /// Starts over with `count` animals around the route's start (the middle of the part used, if it doesn't move).
    /// @param scaleRange their sizes, random in [x, y] (1 = FlockSettings::bodyLength)
    void reset(uint32_t count, uint32_t seed, glm::vec2 scaleRange = glm::vec2(1.0f));
    /// Moves every animal on by `dt` seconds (long steps are split, at most 0.2 s is caught up).
    void step(float dt, std::span<const FlockAlarm> alarms = {});
    /// Scares everything within `radius` metres of `from` at once (a shot, a splash).
    void startle(const glm::vec3& from, float radius);

    /// The animals.
    const std::vector<Boid>& boids() const { return m_boids; }
    /// The point they follow now (world).
    glm::vec3 goal() const { return m_goal; }
    /// Metres along the route of goal().
    float along() const { return m_along; }
    /// The middle of the flock (world; goal() without animals).
    glm::vec3 centre() const;

private:
    void substep(float dt, std::span<const FlockAlarm> alarms);
    void moveGoal(float dt);
    void sortIntoCells();
    /// The animals' plans for this step, made from where all of them were before it.
    struct Plan {
        glm::vec3 velocity{0.0f};
        float fear = 0.0f;
        glm::vec3 escape{0.0f};
        glm::vec3 heading{0.0f};  ///< Where to turn to (any length).
        float idle = 0.0f;        ///< Fish: 1 = hardly swimming, 0 = at cruising speed or faster.
    };
    Plan plan(size_t index, std::span<const FlockAlarm> alarms) const;
    void move(Boid& b, const Plan& plan, float dt) const;
    FlockSurroundings around(const glm::vec3& p) const { return surroundings ? surroundings(p.x, p.z) : FlockSurroundings{}; }
    /// The lowest and highest an animal may be at a place.
    glm::vec2 limits(const FlockSurroundings& s) const;

    std::vector<Boid> m_boids;
    std::vector<Plan> m_plans;
    glm::vec3 m_goal{0.0f}, m_goalVelocity{0.0f};
    float m_along = 0.0f, m_direction = 1.0f;
    float m_time = 0.0f;
    // Neighbour search: animals sorted by the hash of their cell (`sight` wide).
    std::vector<uint32_t> m_cellStart, m_order, m_cellOf;
};

} // namespace ve
