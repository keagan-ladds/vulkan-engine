#pragma once
// =============================================================================
// WaterInteraction - things in the water (docs/11-rivers.md section 9).
//
//   WaterDisturber  a source of ripples and foam on an object (a foot, a
//                   wheel, a hull). The scene's WaterSurface reads its motion
//                   from the transform and its depth from Terrain::water()
//                   each frame, feeds the ripple simulation while it is in
//                   the water and raises its events (enter, leave, depth past
//                   a mark). No game code needed beyond adding it.
//   Buoyancy        floats a dynamic Rigidbody: sample points pushed up by the
//                   depth they are under the surface, slowed by the water and
//                   carried by the flow (drifting barrels, boats).
//   WaterSurface::splash(pos, radius, strength)
//                   a one-off disturbance (a thrown rock, an explosion).
//
// The simulation itself is a rendering feature: the effects module's
// WaterSimPass reads WaterSurface::impulses() every frame
// (RendererSettings::waterSim sets its size and detail). Everything here also
// works without it: events and buoyancy only need the terrain.
//
//   auto& foot = player.addComponent<ve::WaterDisturber>();
//   foot.radius = 0.4f;
//   foot.depthMarks = {0.6f};   // knee deep
//   foot.onWater = [](ve::WaterDisturber&, const ve::WaterEvent& e) {
//       if (e.kind == ve::WaterEvent::Enter) playSplash(e.position, e.speed);
//   };
// =============================================================================
#include "ve/scene/GameObject.hpp"
#include "ve/world/Terrain.hpp"

#include <glm/glm.hpp>

#include <functional>
#include <optional>
#include <vector>

namespace ve {

class WaterDisturber;

/// Something that happened to a WaterDisturber (WaterDisturber::onWater,
/// WaterSurface::listen).
struct WaterEvent {
    /// What happened.
    enum Kind {
        Enter,     ///< It touched the water (was out of it last frame).
        Leave,     ///< It left the water.
        DepthPast, ///< Its depth crossed one of its depthMarks (`mark`; `deeper` says which way).
    };
    Kind kind = Enter;            ///< What happened.
    glm::vec3 position{0.0f};     ///< Where the disturber is (world, its offset applied).
    float depth = 0.0f;           ///< How far below the surface it is now (m; negative = above it).
    float speed = 0.0f;           ///< Its speed through the water (m/s, relative to the flow).
    float mark = 0.0f;            ///< DepthPast: the mark crossed (m).
    bool deeper = false;          ///< DepthPast: true if it went deeper than the mark, false if it came up past it.
    uint64_t body = 0;            ///< The River / Lake it is in (0 = the sea or none).
};

/// Called with a disturber's events.
using WaterListener = std::function<void(WaterDisturber& disturber, const WaterEvent& event)>;

/// A source of ripples and foam on an object (see the top of this file).
class WaterDisturber : public Component {
public:
    float radius = 0.4f;          ///< Size of the disturbance (m): a foot 0.3, a wheel 0.5, a hippo 1.5.
    /// How hard it pushes the water when it moves (1 = a wading person; the
    /// truck's wheels 2..3). 0: tracked (events), but leaves no ripples.
    float strength = 1.0f;
    float foam = 1.0f;            ///< How much foam it leaves when it moves (0 = none; 1 = a wading person).
    glm::vec3 offset{0.0f};       ///< Where on the object (m, local space, scaled and turned with it).
    /// Depths (m below the surface) whose crossing raises a DepthPast event
    /// (knee deep, waist deep, swimming...). Empty: only enter and leave.
    std::vector<float> depthMarks;
    /// Called with this disturber's events (also sent to WaterSurface::listen).
    WaterListener onWater;

    void start() override;

    // --- State (updated by the scene's WaterSurface every frame) ---------------
    /// Whether it touches the water: there is water here and the disturber's
    /// sphere (radius) reaches below the surface.
    bool inWater() const { return m_inWater; }
    /// How far below the surface it is (m; negative = above it). Only
    /// meaningful where there is water (water().wet).
    float depth() const { return m_depth; }
    /// Its velocity (m/s, world), from the transform's motion.
    glm::vec3 velocity() const { return m_velocity; }
    /// Where it is (world, its offset applied).
    glm::vec3 position() const { return m_position; }
    /// The water under it (Terrain::water at its position).
    const WaterSample& water() const { return m_water; }

private:
    friend class WaterSurface;
    glm::vec3 m_position{0.0f};
    glm::vec3 m_velocity{0.0f};
    WaterSample m_water;
    float m_depth = -1e30f;
    bool m_inWater = false;
    bool m_tracked = false; ///< m_position is valid (the velocity needs two frames)
};

/// One disturbance fed to the ripple simulation this frame
/// (WaterSurface::impulses; the effects module's WaterSimPass reads them).
struct WaterImpulse {
    glm::vec3 position{0.0f};  ///< Centre (world; y = the water surface there).
    float radius = 0.4f;       ///< Size (m).
    glm::vec2 velocity{0.0f};  ///< Its motion through the water (m/s, world x, z; relative to the flow).
    /// How far it pushes the surface down this frame (m): a moving disturber
    /// a little every frame, a splash once.
    float push = 0.0f;
    float foam = 0.0f;         ///< Foam it adds this frame (0..1 of full foam).
};

/// Floats a dynamic Rigidbody on the same object (see the top of this file).
/// Works on its own (Terrain::water); a WaterDisturber on the object as well
/// makes it leave ripples.
class Buoyancy : public Component {
public:
    /// Sample points (m, local space). Empty: the 8 corners of a box 80 % of
    /// the Rigidbody's shapeSize (or one point at the origin without a size).
    std::vector<glm::vec3> points;
    /// Volume that can be under water (m^3). 0: from the Rigidbody's shape
    /// (box, sphere, capsule, cylinder of shapeSize).
    float volume = 0.0f;
    /// Height each point stands for (m): a point is fully under at this depth
    /// below its own height and fully out at the surface. 0: half the shape's height.
    float pointHeight = 0.0f;
    float waterDensity = 1000.0f; ///< kg/m^3 (fresh water 1000; mud is heavier).
    /// Drag through the water (1/s: the fraction of the speed relative to the
    /// water lost per second when fully under). Also how fast the flow takes it along.
    float drag = 1.5f;
    /// Damping of its bobbing (1/s when fully under: vertical speed relative
    /// to the water lost per second). Real floats lose it to the waves they make.
    float bobDamping = 5.0f;
    float angularDrag = 1.0f;     ///< Spin damping when fully under (1/s).
    float flowPush = 1.0f;        ///< How much the river's flow carries it (0 = not at all, 1 = at the flow's speed).

    void fixedUpdate(float dt) override;

    /// How much of it is under water (0..1, the last physics step).
    float submerged() const { return m_submerged; }

private:
    float m_submerged = 0.0f;
};

class Scene;

/// The water at a point of the world: a river, a lake, the sea (Terrain::water) or a plane of it
/// (WaterSurface::setPlane), the higher of them where there are two. Main thread.
WaterSample waterAt(const Scene& scene, float x, float z);

/// Where something went into the water (waterCrossing).
struct WaterHit {
    glm::vec3 point{0.0f};  ///< Where, on the surface (world).
    float distance = 0.0f;  ///< From the start of the path (m).
    WaterSample water;      ///< The water there.
};
/// Where a straight path first goes into water from above: a shot, a throw, a fall. What stands in its way isn't looked
/// at: if a raycast along it hits something nearer, that was hit first. Main thread.
/// @return nothing if it meets none, or starts under water
std::optional<WaterHit> waterCrossing(const Scene& scene, const glm::vec3& from, const glm::vec3& to);

class TypeRegistry;
/// Registers WaterDisturber and Buoyancy with reflection (the Engine does at startup).
void registerWaterInteractionTypes(TypeRegistry& r);

} // namespace ve
