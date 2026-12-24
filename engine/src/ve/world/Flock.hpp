#pragma once

// =============================================================================
// Flock - a shoal of fish or a flock of birds in a scene.
//
//   auto& shoal = scene.spawn<ve::Flock>();
//   shoal.model = "models/wildlife/tigerfish.gltf";
//   shoal.count = 60;
//   shoal.route = "River";                    // a Spline: any object's, by name
//   shoal.routeFrom = 40.0f; shoal.routeTo = 120.0f;
//   player.addComponent<ve::FlockThreat>();   // they scatter from it
//
// The animals steer themselves (FlockSim: boids that follow a route). Fish
// find the water themselves (Terrain::water): they keep off the bed, the
// banks and the surface, and hold their place against the current. Birds fly
// over the route, bank into turns, flap and glide.
//
// They are drawn as GPU instances of one model with its LODs, so a flock
// costs a few draw calls. The tails and wings move in the vertex shader
// (creature.vert, ve_creature.glsl): the model needs no skeleton. It looks
// down -Z, +Y up, at rest: a fish straight, a bird with its wings spread level.
//
// Far flocks think less often, and beyond viewDistance they stop. A flock is
// scenery: not networked, saved only as its settings, no collision. For one
// animal that must do something special (land, be caught), hide it here and
// put a real character in its place.
// =============================================================================

#include "ve/render/Instancing.hpp"
#include "ve/scene/GameObject.hpp"
#include "ve/world/FlockSim.hpp"

#include <glm/glm.hpp>

#include <memory>
#include <string>
#include <vector>

namespace ve {

class Terrain;
class Material;

/// Something flocks flee from, on an object (a player, a crocodile, a car).
/// How near is up to each flock (Flock::fleeDistance).
class FlockThreat : public Component {
public:
    float size = 1.0f;            ///< Scales the distance it scares from (2 = twice as far).
    glm::vec3 offset{0.0f};       ///< Where on the object (m, local space).
};

/// A shoal or flock (see the top of this file).
class Flock : public GameObject {
public:
    Flock();
    ~Flock() override;
    void update(float dt) override;
    void onDestroy() override;

    // ---- What ----
    std::string model;             ///< glTF model of one animal at rest (LOD chain *_LOD0..; several variants mix).
    FlockHabitat habitat = FlockHabitat::Water; ///< Fish or birds.
    int count = 40;                ///< How many animals.
    glm::vec2 scaleRange{0.8f, 1.15f}; ///< Their sizes, random in [x, y] times the model's.
    int seed = 1;                  ///< Of their sizes, places and habits.
    float viewDistance = 120.0f;   ///< Not drawn beyond this (m); the flock stops moving a little further out.
    float shadowDistance = 40.0f;  ///< ...and no shadows beyond this (m; 0 = none).

    // ---- Where ----
    /// Name of the object whose Spline they follow (a River works). Empty:
    /// this object's own Spline, or without one a circle of `radius` around it.
    std::string route;
    float routeFrom = 0.0f;        ///< Uses the route from here (m along it; open routes).
    float routeTo = 0.0f;          ///< ...to here, back and forth (m along it; 0 = its end).
    float radius = 10.0f;          ///< Of the circle flown or swum without a route (m).

    // ---- How they move (FlockSettings) ----
    float routeSpeed = 0.3f;       ///< Speed of the point they follow along the route (m/s; 0 = they stay by it).
    float spread = 1.5f;           ///< How far from that point they roam (m).
    glm::vec2 height{0.15f, 0.2f}; ///< Fish: m kept off the bed and under the surface. Birds: lowest and highest over the route (m).
    float spacing = 0.35f;         ///< Metres they keep from each other.
    float sight = 1.5f;            ///< How far they see their neighbours (m).
    float separation = 1.5f;       ///< How strongly they keep apart.
    float alignment = 1.0f;        ///< How strongly they head the same way.
    float cohesion = 0.7f;         ///< How strongly they close up.
    float wander = 0.3f;           ///< How much each goes its own way.
    float cruiseSpeed = 0.6f;      ///< Normal speed (m/s).
    float burstSpeed = 3.0f;       ///< Speed when fleeing (m/s).
    float turnRate = 200.0f;       ///< Fastest turn (degrees per second).
    float fleeDistance = 2.0f;     ///< A FlockThreat this near scares them (m; 0 = nothing does).
    float calmTime = 3.0f;         ///< Seconds until a scare is forgotten.

    // ---- The body's motion ----
    float beatRate = 2.5f;         ///< Tail or wing beats per second at cruise speed.
    float beatSize = 0.1f;         ///< Fish: how far the tail tip swings to a side (of the length). Birds: how far the wings swing up and down (radians).
    float glide = 0.4f;            ///< Birds: share of the time they glide (0..1).
    float wingRaise = 0.12f;       ///< Birds: how far the wings are raised in a glide (radians).
    glm::vec2 wing{0.12f, 0.5f};   ///< Birds: where the wing leaves the body, and its wrist, from the middle to the tip (0..1).

    // ---- For code ----
    /// Scares every animal within `radius` metres of `from` (a splash, a shot).
    void startle(const glm::vec3& from, float radius) { m_sim.startle(from, radius); }
    /// Scares the animals of every flock in `scene` within `radius` metres of `from`.
    static void startleAll(const Scene& scene, const glm::vec3& from, float radius);
    /// Starts over with the current fields (the inspector does it after an edit).
    void markDirty() { m_dirty = m_modelDirty = true; }
    /// The animals now (empty until the first update with a place to be).
    const std::vector<Boid>& animals() const { return m_sim.boids(); }
    /// The simulation (its settings are overwritten from the fields every update).
    const FlockSim& simulation() const { return m_sim; }
    /// Whether it is near enough to the camera to move.
    bool awake() const { return m_awake; }

private:
    void buildModel();
    bool findRoute(const Terrain* terrain);
    void applySettings();
    void draw(float ahead);

    FlockSim m_sim;
    std::vector<std::shared_ptr<InstanceGroup>> m_groups; ///< one per model variant
    std::vector<InstanceGroup::Handle> m_handles;         ///< per animal (in group: index % variants)
    std::vector<FlockAlarm> m_alarms;
    uint64_t m_routeVersion = 0;
    uint64_t m_terrainVersion = 0;
    glm::vec3 m_circleAt{0.0f};
    float m_circleRadius = -1.0f;
    float m_bodyLength = 0.4f;     ///< The model's.
    float m_bodyRadius = 0.3f;     ///< ...bounding sphere
    float m_wait = 0.0f;           ///< Time not simulated yet (far flocks step less often).
    bool m_dirty = true, m_modelDirty = true, m_awake = false;
};

class TypeRegistry;
/// Registers Flock and FlockThreat with reflection (the Engine does at startup).
void registerFlockTypes(TypeRegistry& r);

} // namespace ve
