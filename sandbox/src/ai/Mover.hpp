#pragma once

// =============================================================================
// Mover - "get me there", whatever the NPC travels by
// (docs/19-npc-architecture.md, "Movement").
//
// The brain only talks to a Mover: moveTo(), stop(), state(). FootMover walks
// on the navmesh (ve::NavAgent); DriverMover (Driving.hpp) drives a vehicle.
// The Npc swaps them when it gets in or out.
// =============================================================================

#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

namespace ve {
class NavAgent;
}

namespace savanna {

/// How fast to go.
enum class Urgency {
    Walk, ///< patrolling, investigating
    Run,  ///< chasing, taking cover, answering an alarm
};

/// Where a move stands.
enum class MoveState {
    Idle,    ///< no destination
    Moving,  ///< on its way
    Arrived, ///< reached the destination (within its stopping distance)
    Failed,  ///< can't get there (no path, stuck)
};

/// A MoveState's name for logs and the debug overlay.
const char* moveStateName(MoveState s);

/// Something that takes an NPC places: on foot, at the wheel.
class Mover {
public:
    virtual ~Mover() = default;
    /// Heads for `target` (world position) at `urgency`; replaces any earlier destination.
    virtual void moveTo(const glm::vec3& target, Urgency urgency) = 0;
    /// Stops where it is.
    virtual void stop() = 0;
    /// How the current move is going.
    virtual MoveState state() const = 0;
    /// The destination of the current move (meaningless when Idle).
    virtual glm::vec3 destination() const = 0;
    /// Current velocity (m/s).
    virtual glm::vec3 velocity() const = 0;
    /// "foot", "driver", ... for logs and the overlay.
    virtual const char* kind() const = 0;
};

/// Walking and running on the navmesh, through the NavAgent on the same object.
class FootMover : public ve::Component, public Mover {
public:
    float walkSpeed = 1.5f; ///< m/s (Urgency::Walk)
    float runSpeed = 4.0f;  ///< m/s (Urgency::Run)
    float stuckTime = 3.0f; ///< seconds without progress before a move Fails

    void update(float dt) override;

    void moveTo(const glm::vec3& target, Urgency urgency) override;
    void stop() override;
    MoveState state() const override { return m_state; }
    glm::vec3 destination() const override { return m_target; }
    glm::vec3 velocity() const override;
    const char* kind() const override { return "foot"; }

    /// Gets out of the way: runs to `to` (world position) at `pace` m/s for at most `seconds`, then goes on with its move.
    void stepAside(const glm::vec3& to, float pace, float seconds);
    /// It is doing so now.
    bool steppingAside() const { return m_aside > 0.0f; }

private:
    ve::NavAgent* agent() const;
    MoveState m_state = MoveState::Idle;
    glm::vec3 m_target{0.0f};
    float m_aside = 0.0f, m_pace = 0.0f, m_acceleration = 0.0f; // stepAside(): time left; the move's own speed, the agent's own acceleration
    float m_noProgress = 0.0f, m_bestRemaining = 0.0f, m_since = 0.0f;
};

} // namespace savanna
