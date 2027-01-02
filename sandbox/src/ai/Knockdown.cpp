#include "ai/Knockdown.hpp"

#include "Vehicles.hpp"

#include <ve/anim/Animation.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/MathUtil.hpp>
#include <ve/nav/Navigation.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/Transform.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace savanna {

namespace {

constexpr float kHalfWidth = 0.9f;  // m: a jeep's
constexpr float kBodyRadius = 0.35f;
constexpr float kRoom = 0.6f;       // m kept clear beside it
constexpr float kBlend = 1.0f;      // s from lying to crouching
constexpr float kRise = 1.9f;       // s to get up in all

glm::vec3 flat(const glm::vec3& v) { return {v.x, 0.0f, v.z}; }

ve::GameObject* below(ve::GameObject& root, const std::string& name)
{
    if (root.name() == name) return &root;
    for (ve::Transform* c : root.transform().children())
        if (ve::GameObject* g = below(c->gameObject(), name)) return g;
    return nullptr;
}

// The villager's skeleton (testbed/src/tests/RagdollTests.cpp has the same).
std::vector<ve::Ragdoll::Bone> bones()
{
    return {
        {"Hips", "Spine", 0.2f, 0.12f, 0.0f, 0.0f},
        {"Spine", "Chest", 0.2f, 0.11f, 25.0f, 15.0f},
        {"Chest", "Head", 0.2f, 0.12f, 25.0f, 15.0f},
        {"Head", "", 0.24f, 0.1f, 40.0f, 40.0f},
        {"UpperArm.L", "LowerArm.L", 0.2f, 0.05f, 80.0f, 40.0f},
        {"LowerArm.L", "Hand.L", 0.2f, 0.045f, 70.0f, 10.0f},
        {"UpperArm.R", "LowerArm.R", 0.2f, 0.05f, 80.0f, 40.0f},
        {"LowerArm.R", "Hand.R", 0.2f, 0.045f, 70.0f, 10.0f},
        {"UpperLeg.L", "LowerLeg.L", 0.2f, 0.07f, 60.0f, 20.0f},
        {"LowerLeg.L", "Foot.L", 0.2f, 0.06f, 70.0f, 5.0f},
        {"UpperLeg.R", "LowerLeg.R", 0.2f, 0.07f, 60.0f, 20.0f},
        {"LowerLeg.R", "Foot.R", 0.2f, 0.06f, 70.0f, 5.0f},
    };
}

} // namespace

std::optional<VehicleThreat> vehicleComing(ve::Scene& scene, const glm::vec3& feet, float seconds)
{
    std::optional<VehicleThreat> found;
    float soonest = seconds;
    scene.forEachActive<DriveSeat>([&](DriveSeat& seat) {
        const auto* body = seat.gameObject().getComponent<ve::Rigidbody>();
        if (!body) return;
        const glm::vec3 v = flat(body->linearVelocity()), to = flat(feet - seat.transform().position());
        const float speed = glm::length(v);
        if (speed < 0.7f || std::abs(feet.y - seat.transform().position().y) > 2.5f) return;
        const glm::vec3 way = v / speed, side(-way.z, 0.0f, way.x);
        const float ahead = glm::dot(to, way), off = glm::dot(to, side);
        const float clear = kHalfWidth + kBodyRadius + kRoom;
        const float time = std::max(ahead - 2.0f, 0.0f) / speed; // (2 m: from its middle to its front)
        if (ahead < -1.0f || std::abs(off) > clear || time >= soonest) return;
        soonest = time;
        // To the nearer side, a little further than it takes.
        const float which = off < 0.0f ? -1.0f : 1.0f;
        found = VehicleThreat{body->linearVelocity(), feet + side * (which * (clear + 1.0f) - off), side * which};
    });
    return found;
}

std::optional<VehicleThreat> vehicleHit(ve::Scene& scene, const glm::vec3& feet, float slowest)
{
    std::optional<VehicleThreat> found;
    scene.forEachActive<DriveSeat>([&](DriveSeat& seat) {
        const auto* body = seat.gameObject().getComponent<ve::Rigidbody>();
        if (found || !body || glm::distance(seat.transform().position(), feet) > 6.0f) return;
        const glm::vec3 v = body->linearVelocity(), to = flat(feet - seat.transform().position());
        if (glm::length(flat(v)) < std::max(slowest, 0.01f) || glm::dot(to, v) < 0.0f) return; // (nor one that has gone past)
        ve::QueryFilter filter;
        filter.statics = false;
        for (const float height : {0.5f, 1.0f}) {
            // (Where they stand seen from the vehicle two steps on: it mustn't be inside them when they fall.)
            const glm::vec3 at = feet + glm::vec3(0.0f, height, 0.0f);
            for (const ve::RaycastHit& hit : ve::Engine::get().physics().overlapSphere(at - v * 0.033f, kBodyRadius, filter))
                if (hit.body == body) {
                    const glm::vec3 way = glm::normalize(flat(v)), side(-way.z, 0.0f, way.x);
                    found = VehicleThreat{v, at - way * 0.2f, glm::dot(to, side) < 0.0f ? -side : side};
                    return;
                }
        }
    });
    return found;
}

// -----------------------------------------------------------------------------
// Knockdown
// -----------------------------------------------------------------------------

void Knockdown::animate(bool on)
{
    ve::GameObject* body = m_body.get(gameObject().scene());
    if (!body) return;
    if (auto* c = body->getComponent<ve::Animator>()) c->enabled = on;
    if (auto* c = body->getComponent<ve::LookAtIK>()) c->enabled = on && up();
    if (auto* c = body->getComponent<ve::AimIK>()) c->enabled = on && up();
    if (auto* c = body->getComponent<ve::FootIK>()) c->enabled = on && up();
}

glm::vec3 Knockdown::middle() const
{
    const ve::Ragdoll* r = m_phase == Phase::Down ? m_ragdoll.get(gameObject().scene()) : nullptr;
    return r && r->active() ? r->rootPosition() : transform().position() + glm::vec3(0.0f, 0.9f, 0.0f);
}

bool Knockdown::fall(ve::GameObject& body, const glm::vec3& velocity, float lies)
{
    if (m_phase == Phase::Down) {
        if (ve::Ragdoll* r = m_ragdoll.get(gameObject().scene())) r->addVelocity(velocity);
        m_lies = std::max(m_lies, lies);
        m_time = m_still = 0.0f;
        return true;
    }
    ve::GameObject* hips = below(body, "Hips");
    if (!hips) return false;
    m_body = &body;
    m_hips = hips;
    m_spine = below(body, "Spine");
    for (int i = 0; i < 2; ++i) {
        m_thighs[i] = below(body, i ? "UpperLeg.R" : "UpperLeg.L");
        m_shins[i] = below(body, i ? "LowerLeg.R" : "LowerLeg.L");
    }
    ve::Ragdoll* ragdoll = body.getComponent<ve::Ragdoll>();
    if (!ragdoll) {
        ragdoll = &body.addComponent<ve::Ragdoll>();
        ragdoll->bones = bones();
        ragdoll->linearDamping = 0.15f;
        ragdoll->angularDamping = 1.0f;
        ragdoll->friction = 0.8f;
        ragdoll->surface = "Flesh";
    }
    m_ragdoll = ragdoll;
    animate(false);
    if (!ragdoll->activate(velocity)) {
        animate(true);
        return false;
    }
    // It is hit low: the legs are swept away under it, the head stays behind, and it goes over rather than sailing off upright.
    const glm::vec3 pushed = flat(velocity);
    if (const float speed = glm::length(pushed); speed > 0.1f) {
        const glm::vec3 middle = ragdoll->bonePosition(0);
        const float spin = std::min(0.8f + 0.25f * speed, 4.5f); // rad/s
        float total = 0.0f;
        std::vector<float> share;
        for (const auto& b : ragdoll->bones) {
            const int i = ragdoll->boneIndex(b.node);
            const ve::GameObject* end = b.end.empty() ? nullptr : below(body, b.end);
            const float length = end ? glm::distance(end->transform().position(), ragdoll->bonePosition(i)) : b.length;
            share.push_back(b.radius * b.radius * std::max(length, 2.0f * b.radius)); // (about its volume: how the ragdoll splits its mass)
            total += share.back();
        }
        for (size_t k = 0; k < share.size(); ++k) {
            const int i = ragdoll->boneIndex(ragdoll->bones[k].node);
            const glm::vec3 turn = pushed / speed * spin * (middle.y - ragdoll->bonePosition(i).y); // m/s
            ragdoll->addImpulse(i, turn * ragdoll->mass * share[k] / total);
        }
    }
    m_phase = Phase::Down;
    m_lies = lies;
    m_time = m_still = 0.0f;
    return true;
}

void Knockdown::rise()
{
    ve::Scene& scene = gameObject().scene();
    ve::GameObject *body = m_body.get(scene), *hips = m_hips.get(scene);
    if (ve::Ragdoll* r = m_ragdoll.get(scene)) r->deactivate();
    if (!body || !hips) return finish();
    // This object goes to where the body lies, facing the way it will sit up; the joints stay as they lie.
    const glm::vec3 at = hips->transform().position();
    const glm::quat turn = hips->transform().rotation();
    glm::vec3 facing = flat(turn * glm::vec3(0.0f, 1.0f, 0.0f)); // towards the head: lying on its front
    if ((turn * glm::vec3(0.0f, 0.0f, 1.0f)).y > 0.0f) facing = -facing; // on its back
    glm::vec3 ground = at;
    ve::QueryFilter filter;
    filter.dynamics = false;
    if (const auto hit = ve::Engine::get().physics().raycast(at + glm::vec3(0.0f, 0.5f, 0.0f), {0.0f, -1.0f, 0.0f}, 4.0f, filter)) ground = hit->point;
    if (ve::NavMeshSurface* nav = ve::NavMeshSurface::find(scene))
        if (const auto p = nav->nearestPoint(ground, {6.0f, 4.0f, 6.0f})) ground = {p->x, glm::distance(flat(*p), flat(ground)) < 0.5f ? ground.y : p->y, p->z};
    ve::Transform& t = gameObject().transform();
    t.setPosition(ground);
    if (glm::length(facing) > 0.1f) t.setRotation(glm::angleAxis(ve::math::yawOf(facing), glm::vec3(0, 1, 0)));
    body->transform().setLocalPosition(glm::vec3(0.0f));
    hips->transform().setPosition(at);
    hips->transform().setRotation(turn);
    m_phase = Phase::Rising;
    m_time = 0.0f;
    animate(true);
    if (auto* animator = body->getComponent<ve::Animator>()) {
        animator->speed = 1.0f;
        animator->blendFromCurrentPose(kBlend);
        animator->play("Idle", 0.0f);
    }
}

void Knockdown::finish()
{
    m_phase = Phase::Up;
    m_time = 0.0f;
    if (ve::GameObject* body = m_body.get(gameObject().scene())) body->transform().setLocalPosition(glm::vec3(0.0f));
    animate(true);
    if (onUp) onUp();
}

void Knockdown::standNow()
{
    if (m_phase == Phase::Down) rise();
    if (m_phase == Phase::Rising) finish();
}

void Knockdown::update(float dt)
{
    if (m_phase == Phase::Up) return;
    m_time += dt;
    if (m_phase == Phase::Rising) {
        if (m_time >= kRise) finish();
        return;
    }
    if (stayDown) return;
    const ve::Ragdoll* r = m_ragdoll.get(gameObject().scene());
    if (!r || !r->active()) return finish();
    m_still = glm::length(r->boneVelocity(0)) < 0.25f ? m_still + dt : 0.0f;
    // Not while a vehicle stands over it.
    if ((m_still > m_lies || m_time > m_lies + 7.0f) && !vehicleHit(gameObject().scene(), r->rootPosition() - glm::vec3(0.0f, 0.2f, 0.0f), 0.0f)) rise();
}

void Knockdown::lateUpdate(float)
{
    // There is no clip for it: from lying into a crouch, then up, over what the Animator posed this frame.
    if (m_phase != Phase::Rising) return;
    ve::Scene& scene = gameObject().scene();
    const float crouch = glm::smoothstep(0.0f, kBlend, m_time) * (1.0f - glm::smoothstep(kBlend, kRise, m_time));
    const auto bend = [&](const ve::ObjectRef<>& joint, float degrees) {
        if (ve::GameObject* j = joint.get(scene))
            j->transform().setLocalRotation(j->transform().localRotation() * glm::angleAxis(glm::radians(degrees * crouch), glm::vec3(1, 0, 0)));
    };
    for (int i = 0; i < 2; ++i) {
        bend(m_thighs[i], -80.0f);
        bend(m_shins[i], 130.0f);
    }
    bend(m_spine, 30.0f);
    if (ve::GameObject* body = m_body.get(scene)) body->transform().setLocalPosition({0.0f, -0.5f * crouch, 0.0f});
}

} // namespace savanna
