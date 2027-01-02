#pragma once

// =============================================================================
// Knockdown - being run over, or thrown by an explosion: who is in a vehicle's way, who it hits, and the
// fall (a ve::Ragdoll) and getting up again.
//
// The Npc puts a Knockdown on itself and asks vehicleComing() and vehicleHit()
// every frame. Its capsule doesn't collide with vehicles (it would shove parked
// ones): a hit is found with a query, and the limbs of the fallen body are what
// the vehicle then really bumps into.
// =============================================================================

#include <ve/scene/GameObject.hpp>
#include <ve/scene/ObjectRef.hpp>

#include <glm/glm.hpp>

#include <functional>
#include <optional>

namespace ve {
class Ragdoll;
}

namespace savanna {

/// A vehicle about to run over, or running into, somebody.
struct VehicleThreat {
    glm::vec3 velocity{0.0f}; ///< the vehicle's (m/s)
    glm::vec3 point{0.0f};    ///< vehicleComing(): where to step to, out of its way; vehicleHit(): where it touches them
    glm::vec3 side{0.0f};     ///< across its way, to the side of its middle they are on (unit length)
};

/// The vehicle (an object with a DriveSeat) that will pass over somebody standing at `feet` within `seconds`, if any.
std::optional<VehicleThreat> vehicleComing(ve::Scene& scene, const glm::vec3& feet, float seconds);
/// The vehicle touching somebody who stands at `feet` (or about to, this step), if it goes at `slowest` m/s or more.
std::optional<VehicleThreat> vehicleHit(ve::Scene& scene, const glm::vec3& feet, float slowest);

/// Lets a person (the villager's skeleton) fall over as a ragdoll, lie a moment and get up where they ended up.
class Knockdown : public ve::Component {
public:
    /// Where it stands with it.
    enum class Phase {
        Up,     ///< on its feet
        Down,   ///< a ragdoll: falling or lying
        Rising, ///< getting up
    };

    /// Falls. Also while getting up; one that is down already is thrown on.
    /// @param body the model instance: a child of this object at its origin, facing +Z, with the Animator
    /// @param velocity what it is thrown with (m/s, world)
    /// @param lies how long it lies still before it gets up (s)
    /// @return false if it has no skeleton it knows
    bool fall(ve::GameObject& body, const glm::vec3& velocity, float lies = 1.2f);
    /// The middle of the fallen body (world).
    glm::vec3 middle() const;
    /// On its feet at once, where it lies (before it is hidden).
    void standNow();
    Phase phase() const { return m_phase; }
    bool up() const { return m_phase == Phase::Up; }

    bool stayDown = false;       ///< Never gets up (dead).
    std::function<void()> onUp;  ///< It is on its feet again.

    void update(float dt) override;
    void lateUpdate(float dt) override;

private:
    void rise();
    void animate(bool on); // the Animator and the IK on the body
    void finish();

    Phase m_phase = Phase::Up;
    float m_time = 0.0f;  // in this phase (s)
    float m_still = 0.0f; // lying still for (s)
    float m_lies = 1.2f;  // gets up after that long
    ve::ObjectRef<> m_body, m_hips, m_spine, m_thighs[2], m_shins[2];
    ve::ComponentRef<ve::Ragdoll> m_ragdoll;
};

} // namespace savanna
