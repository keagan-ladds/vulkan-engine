#include "ai/Mover.hpp"

#include <ve/nav/Navigation.hpp>

#include <algorithm>

namespace savanna {

const char* moveStateName(MoveState s)
{
    switch (s) {
    case MoveState::Idle: return "idle";
    case MoveState::Moving: return "moving";
    case MoveState::Arrived: return "arrived";
    case MoveState::Failed: return "failed";
    }
    return "?";
}

ve::NavAgent* FootMover::agent() const
{
    return gameObject().getComponent<ve::NavAgent>();
}

void FootMover::moveTo(const glm::vec3& target, Urgency urgency)
{
    ve::NavAgent* a = agent();
    if (!a) {
        m_state = MoveState::Failed;
        return;
    }
    a->speed = urgency == Urgency::Run ? runSpeed : walkSpeed;
    // The same destination again (a brain re-issuing its order every frame): keep going, or stay arrived.
    if ((m_state == MoveState::Moving || m_state == MoveState::Arrived) && glm::distance(target, m_target) < 0.25f) return;
    m_target = target;
    m_noProgress = 0.0f;
    m_since = 0.0f;
    m_bestRemaining = 1e9f;
    a->setDestination(target); // (before the agent is on the navmesh, it keeps the target for later)
    m_state = MoveState::Moving;
}

void FootMover::stop()
{
    if (ve::NavAgent* a = agent()) a->stop();
    m_state = MoveState::Idle;
}

glm::vec3 FootMover::velocity() const
{
    const ve::NavAgent* a = agent();
    return a ? a->velocity() : glm::vec3(0.0f);
}

void FootMover::update(float dt)
{
    if (m_state != MoveState::Moving) return;
    ve::NavAgent* a = agent();
    if (!a) {
        m_state = MoveState::Failed;
        return;
    }
    // Arrived, or as close as the navmesh gets (an unreachable target: the path ends short of it).
    // (Not in the first moments: the crowd plans the path over a few frames.)
    m_since += dt;
    if (a->onNavMesh() && (a->arrived() || (m_since > 0.4f && a->remainingDistance() < 0.5f))) {
        m_state = MoveState::Arrived;
        return;
    }
    // Progress: the remaining path has to shrink now and then.
    const float remaining = a->onNavMesh() ? a->remainingDistance() : 1e9f;
    if (remaining < m_bestRemaining - 0.2f) {
        m_bestRemaining = remaining;
        m_noProgress = 0.0f;
    } else if ((m_noProgress += dt) > stuckTime) {
        a->stop();
        m_state = MoveState::Failed;
    }
}

} // namespace savanna
