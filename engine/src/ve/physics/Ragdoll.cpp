// =============================================================================
// Ragdoll: physics bodies for a skeleton's bones on Jolt's Ragdoll.
// (Jolt-backed: see JoltInternal.hpp for the module's layout and its rule.)
//
// activate() turns the listed bones into a JPH::RagdollSettings: a Skeleton
// (each bone's parent = the nearest listed bone above it), one capsule body
// per bone placed at its joint (the capsule offset inside the body, so a
// body's transform IS its joint's world transform), and a swing-twist
// constraint to the parent at the joint. Parent / child limbs don't collide
// (a collision group per ragdoll). Each frame lateUpdate copies the bodies'
// transforms (interpolated between fixed steps) onto the joint objects.
// =============================================================================

#include "ve/physics/JoltInternal.hpp"

#include "ve/core/Log.hpp"
#include "ve/core/Time.hpp"
#include "ve/scene/Scene.hpp"

#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/Ragdoll/Ragdoll.h>
#include <Jolt/Skeleton/Skeleton.h>


#include <algorithm>
#include <cmath>
#include <numbers>

namespace ve {

using namespace physics_detail;

struct Ragdoll::Impl {
    JPH::Ref<JPH::RagdollSettings> settings;
    JPH::Ref<JPH::Ragdoll> ragdoll;
    std::vector<std::string> names;      ///< per bone (skeleton order: parents first)
    std::vector<RagdollLimb> limbs;      ///< per bone; sized once (bodies point at them)
    std::vector<glm::vec3> prevPos, currPos;
    std::vector<glm::quat> prevRot, currRot;
    std::vector<int> parent;             ///< per bone: its parent bone (-1 = the root bone)
    std::vector<glm::quat> target;       ///< per bone: motor target, rotation relative to the parent bone
    std::vector<glm::quat> nodeScratch;  ///< lateUpdate: the joints' world rotations before it poses them
    bool motorsOn = false;
    float motorTorqueSet = -1.0f, motorFrequencySet = -1.0f, motorDampingSet = -1.0f; ///< what the constraints have
};

namespace {

GameObject* findNode(GameObject& o, const std::string& name)
{
    if (o.name() == name) return &o;
    for (Transform* c : o.transform().children())
        if (GameObject* f = findNode(c->gameObject(), name)) return f;
    return nullptr;
}

int depthBelow(const GameObject& node, const GameObject& root)
{
    int d = 0;
    for (const Transform* t = &node.transform(); t && t != &root.transform(); t = t->parent()) ++d;
    return d;
}

glm::vec3 anyPerpendicular(const glm::vec3& v)
{
    const glm::vec3 a = std::abs(v.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
    return glm::normalize(glm::cross(v, a));
}

/// The rotation taking +Y to unit vector `to` (normalised: Jolt checks), also when `to` is (nearly) -Y.
glm::quat fromUp(const glm::vec3& to)
{
    const float c = to.y;
    if (c < -0.9999f) return glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(1, 0, 0));
    const glm::vec3 axis = glm::cross(glm::vec3(0, 1, 0), to);
    return glm::normalize(glm::quat(1.0f + c, axis.x, axis.y, axis.z));
}

} // namespace

Ragdoll::Ragdoll() : m_impl(std::make_unique<Impl>()) {}

Ragdoll::~Ragdoll()
{
    deactivate();
}

void Ragdoll::onDestroy()
{
    deactivate();
}

bool Ragdoll::active() const
{
    return m_impl->ragdoll != nullptr;
}

bool Ragdoll::activate(const glm::vec3& velocity)
{
    if (active()) return true;
    if (!physicsAlive()) return false;
    if (bones.empty()) {
        log::warn("Ragdoll on '{}': no bones", gameObject().name());
        return false;
    }

    // Find the joints; order them parents first (by depth below this object).
    struct Found {
        const Bone* bone;
        GameObject* node;
        GameObject* end;
        int depth;
    };
    std::vector<Found> found;
    for (const Bone& b : bones) {
        GameObject* node = findNode(gameObject(), b.node);
        GameObject* end = b.end.empty() ? nullptr : findNode(gameObject(), b.end);
        if (!node || (!b.end.empty() && !end)) {
            log::warn("Ragdoll on '{}': joint '{}' not found", gameObject().name(), node ? b.end : b.node);
            return false;
        }
        found.push_back({&b, node, end, depthBelow(*node, gameObject())});
    }
    std::stable_sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.depth < b.depth; });

    const int n = int(found.size());
    // Parent bone: the nearest found bone above each one in the hierarchy.
    std::vector<int> parent(n, -1);
    for (int i = 0; i < n; ++i) {
        for (const Transform* t = found[i].node->transform().parent(); t && parent[i] < 0; t = t->parent())
            for (int j = 0; j < i; ++j)
                if (&found[j].node->transform() == t) {
                    parent[i] = j;
                    break;
                }
        if (i > 0 && parent[i] < 0) {
            log::warn("Ragdoll on '{}': bone '{}' isn't below the root bone '{}'", gameObject().name(), found[i].bone->node,
                      found[0].bone->node);
            return false;
        }
    }

    // Capsules (in each joint's frame) and their volumes, for the mass split.
    std::vector<glm::vec3> pos(n), dir(n);
    std::vector<glm::quat> rot(n);
    std::vector<float> halfHeight(n), volume(n);
    float totalVolume = 0.0f;
    for (int i = 0; i < n; ++i) {
        const Bone& b = *found[i].bone;
        pos[i] = found[i].node->transform().position();
        rot[i] = glm::normalize(found[i].node->transform().rotation());
        glm::vec3 to = found[i].end ? found[i].end->transform().position() - pos[i] : rot[i] * glm::vec3(0, b.length, 0);
        float len = glm::length(to);
        if (len < 1e-3f) {
            to = rot[i] * glm::vec3(0, 1, 0);
            len = 2.0f * b.radius;
        }
        dir[i] = to / len;
        const float r = std::max(b.radius, 0.005f);
        halfHeight[i] = std::max(0.5f * len - r, 0.005f);
        volume[i] = std::numbers::pi_v<float> * r * r * (2.0f * halfHeight[i] + 4.0f / 3.0f * r);
        totalVolume += volume[i];
    }

    JPH::Ref<JPH::Skeleton> skeleton = new JPH::Skeleton;
    auto settings = JPH::Ref<JPH::RagdollSettings>(new JPH::RagdollSettings);
    settings->mSkeleton = skeleton;
    settings->mParts.resize(n);
    const JPH::ObjectLayer objectLayer = makeLayer(Layers::Moving, resolveLayer(layer, "Ragdoll"));
    for (int i = 0; i < n; ++i) {
        const Bone& b = *found[i].bone;
        skeleton->AddJoint(b.node, parent[i]);

        // The capsule (along Jolt's +Y) from the joint to the bone's end, in the joint's frame.
        const glm::vec3 localDir = glm::inverse(rot[i]) * dir[i];
        const glm::quat align = fromUp(glm::normalize(localDir));
        const float r = std::max(b.radius, 0.005f);
        const float len = 2.0f * (halfHeight[i] + r);
        JPH::RefConst<JPH::Shape> capsule = new JPH::CapsuleShape(halfHeight[i], r);
        JPH::RefConst<JPH::Shape> shape = new JPH::RotatedTranslatedShape(toJ(localDir * (0.5f * len)), toJ(align), capsule);

        JPH::RagdollSettings::Part& part = settings->mParts[i];
        part.SetShape(shape);
        part.mPosition = JPH::RVec3(toJ(pos[i]));
        part.mRotation = toJ(rot[i]);
        part.mMotionType = JPH::EMotionType::Dynamic;
        part.mObjectLayer = objectLayer;
        part.mFriction = friction;
        part.mLinearDamping = linearDamping;
        part.mAngularDamping = angularDamping;
        part.mLinearVelocity = toJ(velocity);
        part.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        part.mMassPropertiesOverride.mMass = std::max(mass, 0.1f) * volume[i] / totalVolume;

        if (parent[i] >= 0) {
            // At the joint, in world space: twist about the bone, swing in a cone around its rest direction.
            auto c = new JPH::SwingTwistConstraintSettings;
            c->mSpace = JPH::EConstraintSpace::WorldSpace;
            c->mPosition1 = c->mPosition2 = JPH::RVec3(toJ(pos[i]));
            const glm::vec3 plane = anyPerpendicular(dir[i]);
            c->mTwistAxis1 = c->mTwistAxis2 = toJ(dir[i]);
            c->mPlaneAxis1 = c->mPlaneAxis2 = toJ(plane);
            const float swing = glm::radians(std::clamp(b.swing, 0.0f, 179.0f));
            const float twist = glm::radians(std::clamp(b.twist, 0.0f, 179.0f));
            c->mNormalHalfConeAngle = swing;
            c->mPlaneHalfConeAngle = swing;
            c->mTwistMinAngle = -twist;
            c->mTwistMaxAngle = twist;
            part.mToParent = c;
        }
    }
    skeleton->CalculateParentJointIndices();
    if (!settings->Stabilize()) log::warn("Ragdoll on '{}': couldn't stabilise its masses", gameObject().name());
    settings->DisableParentChildCollisions();
    settings->CalculateBodyIndexToConstraintIndex();
    settings->CalculateConstraintIndexToBodyIdxPair();

    auto& world = Engine::get().physics().impl();
    JPH::Ref<JPH::Ragdoll> ragdoll = settings->CreateRagdoll(JPH::CollisionGroup::GroupID(world.nextRagdollGroup++), 0, world.system.get());
    if (!ragdoll) {
        log::warn("Ragdoll on '{}': out of physics bodies", gameObject().name());
        return false;
    }

    Impl& m = *m_impl;
    m.settings = settings;
    m.names.resize(n);
    m.limbs.assign(n, RagdollLimb{});
    JPH::BodyInterface& bi = world.system->GetBodyInterface();
    for (int i = 0; i < n; ++i) {
        m.names[i] = found[i].bone->node;
        m.limbs[i] = RagdollLimb{this, ObjectRef<>(found[i].node)};
        bi.SetUserData(ragdoll->GetBodyID(i), limbUserData(&m.limbs[i]));
    }
    m.parent = parent;
    m.target.assign(n, glm::quat(1, 0, 0, 0));
    for (int i = 1; i < n; ++i) m.target[i] = glm::normalize(glm::inverse(rot[parent[i]]) * rot[i]);
    m.motorsOn = false;
    m.motorTorqueSet = m.motorFrequencySet = m.motorDampingSet = -1.0f;
    m.prevPos = m.currPos = pos;
    m.prevRot = m.currRot = rot;
    ragdoll->AddToPhysicsSystem(JPH::EActivation::Activate);
    m.ragdoll = ragdoll;
    world.ragdolls.push_back(this);
    return true;
}

void Ragdoll::deactivate(bool moveObjectToRoot)
{
    if (!m_impl || !m_impl->ragdoll) return;
    GameObject* rootBone = m_impl->limbs.empty() ? nullptr : m_impl->limbs[0].node.get();
    if (physicsAlive()) {
        m_impl->ragdoll->RemoveFromPhysicsSystem();
        std::erase(Engine::get().physics().impl().ragdolls, this);
    }
    m_impl->ragdoll = nullptr; // (releases the bodies and constraints)
    m_impl->settings = nullptr;
    m_impl->names.clear();
    m_impl->limbs.clear();
    if (!moveObjectToRoot || !rootBone) return;

    // Stand the object on the ground below the root bone, every joint staying
    // where it is: the root bone's world pose is put back after the move (its
    // local pose takes the difference, which the Animator blends away).
    const glm::vec3 hips = rootBone->transform().position();
    const glm::quat hipsRot = rootBone->transform().rotation();
    glm::vec3 to(hips.x, transform().position().y, hips.z);
    QueryFilter filter;
    filter.dynamics = false; // (the ground, not crates lying around)
    if (auto hit = Engine::get().physics().raycast(hips + glm::vec3(0, 0.5f, 0), glm::vec3(0, -1, 0), 50.0f, filter)) to.y = hit->point.y;
    transform().setPosition(to);
    rootBone->transform().setPosition(hips);
    rootBone->transform().setRotation(hipsRot);
}

void Ragdoll::applyMotors()
{
    Impl& m = *m_impl;
    const bool on = motorTorque > 0.0f;
    if (!on && !m.motorsOn) return;
    const bool settingsChanged = motorTorque != m.motorTorqueSet || motorFrequency != m.motorFrequencySet || motorDamping != m.motorDampingSet;
    for (int i = 0; i < boneCount(); ++i) {
        const int ci = m.settings->GetConstraintIndexForBodyIndex(i);
        if (ci < 0) continue;
        auto* c = static_cast<JPH::SwingTwistConstraint*>(m.ragdoll->GetConstraint(ci));
        if (!on) {
            c->SetSwingMotorState(JPH::EMotorState::Off);
            c->SetTwistMotorState(JPH::EMotorState::Off);
            continue;
        }
        if (settingsChanged || !m.motorsOn) {
            for (JPH::MotorSettings* ms : {&c->GetSwingMotorSettings(), &c->GetTwistMotorSettings()}) {
                ms->mSpringSettings = JPH::SpringSettings(JPH::ESpringMode::FrequencyAndDamping, std::max(motorFrequency, 0.1f),
                                                          std::max(motorDamping, 0.0f));
                ms->SetTorqueLimit(motorTorque);
            }
            c->SetSwingMotorState(JPH::EMotorState::Position);
            c->SetTwistMotorState(JPH::EMotorState::Position);
        }
        c->SetTargetOrientationBS(toJ(m.target[i]));
    }
    if (on && !m.motorsOn) m.ragdoll->Activate(); // (sleeping limbs don't feel motors)
    m.motorsOn = on;
    m.motorTorqueSet = motorTorque;
    m.motorFrequencySet = motorFrequency;
    m.motorDampingSet = motorDamping;
}

float Ragdoll::poseError() const
{
    const int n = boneCount();
    float sum = 0.0f;
    int count = 0;
    for (int i = 0; i < n; ++i) {
        const int p = m_impl->parent[i];
        if (p < 0) continue;
        const glm::quat rel = glm::inverse(boneRotation(p)) * boneRotation(i);
        sum += glm::degrees(2.0f * std::acos(std::min(1.0f, std::abs(glm::dot(rel, m_impl->target[i])))));
        ++count;
    }
    return count ? sum / float(count) : 0.0f;
}

bool Ragdoll::atRest() const
{
    if (!active()) return false;
    return !m_impl->ragdoll->IsActive();
}

int Ragdoll::boneCount() const
{
    return active() ? int(m_impl->names.size()) : 0;
}

int Ragdoll::boneIndex(const std::string& node) const
{
    for (int i = 0; i < boneCount(); ++i)
        if (m_impl->names[i] == node) return i;
    return -1;
}

const std::string& Ragdoll::boneName(int i) const
{
    static const std::string none;
    return i >= 0 && i < boneCount() ? m_impl->names[i] : none;
}

glm::vec3 Ragdoll::bonePosition(int i) const
{
    if (i < 0 || i >= boneCount()) return glm::vec3(0.0f);
    return toG(JPH::Vec3(bodies().GetPosition(m_impl->ragdoll->GetBodyID(i))));
}

glm::quat Ragdoll::boneRotation(int i) const
{
    if (i < 0 || i >= boneCount()) return glm::quat(1, 0, 0, 0);
    return toG(bodies().GetRotation(m_impl->ragdoll->GetBodyID(i)));
}

glm::vec3 Ragdoll::boneVelocity(int i) const
{
    if (i < 0 || i >= boneCount()) return glm::vec3(0.0f);
    return toG(bodies().GetLinearVelocity(m_impl->ragdoll->GetBodyID(i)));
}

glm::vec3 Ragdoll::rootPosition() const
{
    return bonePosition(0);
}

void Ragdoll::addImpulse(int bone, const glm::vec3& impulse)
{
    if (bone < 0 || bone >= boneCount()) return;
    bodies().AddImpulse(m_impl->ragdoll->GetBodyID(bone), toJ(impulse));
}

void Ragdoll::addVelocity(const glm::vec3& velocity)
{
    if (!active()) return;
    m_impl->ragdoll->AddLinearVelocity(toJ(velocity));
}

void Ragdoll::fixedUpdate(float)
{
    // Runs before each physics step: the pose the coming step starts from.
    if (!active()) return;
    Impl& m = *m_impl;
    applyMotors();
    for (int i = 0; i < boneCount(); ++i) {
        JPH::RVec3 p;
        JPH::Quat q;
        bodies().GetPositionAndRotation(m.ragdoll->GetBodyID(i), p, q);
        m.prevPos[i] = toG(JPH::Vec3(p));
        m.prevRot[i] = toG(q);
    }
}

void Ragdoll::lateUpdate(float)
{
    if (!active()) return;
    Impl& m = *m_impl;
    const float alpha = std::clamp(Engine::get().time().fixedAlpha, 0.0f, 1.0f);
    if (motorTorque > 0.0f) {
        // The motors' target: the pose the joints have now, before the bodies
        // pose them (what an enabled Animator wrote this frame).
        m.nodeScratch.resize(size_t(boneCount()));
        for (int i = 0; i < boneCount(); ++i) {
            GameObject* node = m.limbs[i].node.get();
            m.nodeScratch[i] = node ? node->transform().rotation() : m.currRot[i];
        }
        for (int i = 1; i < boneCount(); ++i)
            m.target[i] = glm::normalize(glm::inverse(m.nodeScratch[m.parent[i]]) * m.nodeScratch[i]);
    }
    // Parents first (skeleton order), so each child is placed under its parent's new pose.
    for (int i = 0; i < boneCount(); ++i) {
        JPH::RVec3 p;
        JPH::Quat q;
        bodies().GetPositionAndRotation(m.ragdoll->GetBodyID(i), p, q);
        m.currPos[i] = toG(JPH::Vec3(p));
        m.currRot[i] = toG(q);
        GameObject* node = m.limbs[i].node.get();
        if (!node) continue;
        node->transform().setPosition(glm::mix(m.prevPos[i], m.currPos[i], alpha));
        node->transform().setRotation(glm::normalize(glm::slerp(m.prevRot[i], m.currRot[i], alpha)));
    }
}

} // namespace ve
