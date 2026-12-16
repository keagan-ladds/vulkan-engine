// =============================================================================
// CharacterController: a walking capsule on Jolt's CharacterVirtual.
// (Jolt-backed: see JoltInternal.hpp for the module's layout and its rule.)
// =============================================================================

#include "ve/physics/JoltInternal.hpp"

#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>

namespace ve {

using namespace physics_detail;

struct CharacterController::Impl {
    JPH::Ref<JPH::CharacterVirtualSettings> settings;
    JPH::Ref<JPH::CharacterVirtual> character;
    int layer = 0; // collision layer
};

CharacterController::CharacterController() = default;

CharacterController::~CharacterController()
{
    destroy();
}

namespace {

// A capsule standing on the origin, so the character's position is its feet.
JPH::RefConst<JPH::Shape> capsuleShape(float height, float radius)
{
    const float halfHeight = std::max(0.01f, height * 0.5f - radius);
    return JPH::RotatedTranslatedShapeSettings(JPH::Vec3(0.0f, halfHeight + radius, 0.0f), JPH::Quat::sIdentity(),
                                               new JPH::CapsuleShape(halfHeight, radius))
        .Create()
        .Get();
}

} // namespace

void CharacterController::destroy()
{
    // (Jolt's CharacterVirtual removes its inner body when destroyed: it must be in the world then.)
    if (!m_collision && physicsAlive()) setCollision(true);
    if (m_impl && m_impl->character && physicsAlive()) Engine::get().physics().impl().characters.Remove(m_impl->character);
    // The character owns an inner body in the physics system; release it while the system exists.
    if (m_impl && !physicsAlive()) {
        // System already gone (shutdown): destroying the CharacterVirtual would
        // remove its inner body from the freed system. Deliberately leak the
        // small Impl instead (once, at exit) - Jolt's own memory went with the system.
        (void)m_impl.release();
        return;
    }
    m_impl.reset();
}

void CharacterController::onDestroy()
{
    destroy();
}

void CharacterController::start()
{
    auto& world = physics().impl();
    JPH::RefConst<JPH::Shape> capsule = capsuleShape(height, radius);

    m_impl = std::make_unique<Impl>();
    m_impl->settings = new JPH::CharacterVirtualSettings();
    auto& s = *m_impl->settings;
    s.mShape = capsule;
    s.mMaxSlopeAngle = glm::radians(maxSlopeDegrees);
    // Contacts below the centre of the bottom sphere count as "standing on something".
    s.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -radius);
    s.mMass = mass;
    s.mMaxStrength = pushStrength;
    // An inner rigid body so dynamic objects (thrown rocks...) can hit the character.
    s.mInnerBodyShape = capsule;
    m_impl->layer = resolveLayer(layer, gameObject().name());
    s.mInnerBodyLayer = makeLayer(Layers::Character, m_impl->layer);

    const glm::vec3 feet = transform().position();
    // The inner body carries the same user data, so contacts and queries find us.
    m_impl->character = new JPH::CharacterVirtual(&s, toJ(feet), JPH::Quat::sIdentity(), characterUserData(this),
                                                  world.system.get());
    if (collideWithCharacters) m_impl->character->SetCharacterVsCharacterCollision(&world.characters);
    m_prevPos = m_currPos = feet;
    if (m_collision) {
        if (collideWithCharacters) world.characters.Add(m_impl->character);
    } else {
        m_collision = true; // (in the world as created: take it out)
        setCollision(false);
    }
}

void CharacterController::setCollision(bool enabled)
{
    if (enabled == m_collision) return;
    m_collision = enabled;
    if (!m_impl || !m_impl->character) return;
    auto& world = physics().impl();
    JPH::BodyInterface& bodies = world.system->GetBodyInterface();
    const JPH::BodyID inner = m_impl->character->GetInnerBodyID();
    if (enabled) {
        if (!inner.IsInvalid() && !bodies.IsAdded(inner)) {
            bodies.SetPositionAndRotation(inner, m_impl->character->GetPosition(), JPH::Quat::sIdentity(),
                                          JPH::EActivation::DontActivate);
            bodies.AddBody(inner, JPH::EActivation::DontActivate);
        }
        if (collideWithCharacters) world.characters.Add(m_impl->character);
        m_impl->character->SetLinearVelocity(JPH::Vec3::sZero());
    } else {
        if (!inner.IsInvalid() && bodies.IsAdded(inner)) bodies.RemoveBody(inner);
        if (collideWithCharacters) world.characters.Remove(m_impl->character);
    }
}

void CharacterController::move(const glm::vec3& horizontalVelocity, float dt)
{
    if (!m_impl || dt <= 0.0f || !m_collision) return;
    auto& world = physics().impl();
    JPH::CharacterVirtual& c = *m_impl->character;

    // Velocity update, following Jolt's CharacterVirtual sample:
    // on the ground we move with the ground (moving platforms) and may jump;
    // in the air we keep our vertical speed. Gravity always applies.
    c.UpdateGroundVelocity();
    const JPH::Vec3 groundVelocity = c.GetGroundVelocity();
    const JPH::Vec3 current = c.GetLinearVelocity();
    const bool movingTowardsGround = (current.GetY() - groundVelocity.GetY()) < 0.1f;
    const bool wasGrounded = c.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
    JPH::Vec3 v;
    if (c.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround && movingTowardsGround) {
        v = groundVelocity;
        if (m_jumpSpeed > 0.0f) v += JPH::Vec3(0.0f, m_jumpSpeed, 0.0f);
    } else {
        v = JPH::Vec3(0.0f, current.GetY(), 0.0f);
    }
    m_jumpSpeed = 0.0f;
    v += world.system->GetGravity() * dt;
    v += JPH::Vec3(horizontalVelocity.x, 0.0f, horizontalVelocity.z);
    c.SetLinearVelocity(v);

    JPH::CharacterVirtual::ExtendedUpdateSettings update;
    update.mStickToFloorStepDown = JPH::Vec3(0.0f, -std::max(stepHeight, 0.3f), 0.0f);
    update.mWalkStairsStepUp = JPH::Vec3(0.0f, stepHeight, 0.0f);
    JPH::IgnoreSingleBodyFilter ignoreSelf(c.GetInnerBodyID());
    const JPH::ObjectLayer as = makeLayer(Layers::Moving, m_impl->layer); // walks into what its layer collides with
    c.ExtendedUpdate(dt, world.system->GetGravity(), update, world.system->GetDefaultBroadPhaseLayerFilter(as),
                     world.system->GetDefaultLayerFilter(as), ignoreSelf, {}, *world.temp);

    m_prevPos = m_currPos;
    m_currPos = toG(c.GetPosition());

    // Landed this step: report how fast it came down (relative to the ground).
    if (!wasGrounded && c.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround) {
        m_landingSpeed = std::max(0.0f, groundVelocity.GetY() - v.GetY());
        if (onLand) onLand(m_landingSpeed);
    }
}

bool CharacterController::setHeight(float newHeight)
{
    newHeight = std::max(newHeight, radius * 2.0f + 0.02f);
    if (!m_impl) {
        height = newHeight;
        return true;
    }
    auto& world = physics().impl();
    JPH::CharacterVirtual& c = *m_impl->character;
    JPH::RefConst<JPH::Shape> shape = capsuleShape(newHeight, radius);
    JPH::IgnoreSingleBodyFilter ignoreSelf(c.GetInnerBodyID());
    const JPH::ObjectLayer as = makeLayer(Layers::Moving, m_impl->layer);
    // Jolt checks the new shape against the world: more than a sliver of
    // overlap (the padding) means it doesn't fit.
    if (!c.SetShape(shape, 1.5f * m_impl->settings->mCharacterPadding, world.system->GetDefaultBroadPhaseLayerFilter(as),
                    world.system->GetDefaultLayerFilter(as), ignoreSelf, {}, *world.temp))
        return false;
    c.SetInnerBodyShape(shape);
    height = newHeight;
    return true;
}

uint32_t CharacterController::innerBodyId() const
{
    return m_impl ? m_impl->character->GetInnerBodyID().GetIndexAndSequenceNumber() : Rigidbody::kInvalidBody;
}

bool CharacterController::grounded() const
{
    return m_impl && m_impl->character->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
}

bool CharacterController::onSteepGround() const
{
    return m_impl && m_impl->character->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnSteepGround;
}

glm::vec3 CharacterController::velocity() const
{
    return m_impl ? toG(m_impl->character->GetLinearVelocity()) : glm::vec3(0.0f);
}

glm::vec3 CharacterController::groundNormal() const
{
    return m_impl ? toG(m_impl->character->GetGroundNormal()) : glm::vec3(0, 1, 0);
}

namespace {
template <class F>
auto withGround(const CharacterController::Impl* impl, F&& f) -> decltype(f(std::declval<const JPH::Body&>()))
{
    if (!impl || !physicsAlive() || impl->character->GetGroundState() == JPH::CharacterVirtual::EGroundState::InAir) return {};
    const JPH::BodyID id = impl->character->GetGroundBodyID();
    if (id.IsInvalid()) return {};
    JPH::BodyLockRead lock(Engine::get().physics().impl().system->GetBodyLockInterface(), id);
    if (!lock.Succeeded()) return {};
    return f(lock.GetBody());
}
} // namespace

std::string CharacterController::groundSurface() const
{
    return withGround(m_impl.get(), [](const JPH::Body& b) { return surfaceOf(b); });
}

GameObject* CharacterController::groundObject() const
{
    return withGround(m_impl.get(), [](const JPH::Body& b) { return ownerOf(b.GetUserData()).gameObject; });
}

uint32_t CharacterController::groundUserValue() const
{
    return withGround(m_impl.get(), [](const JPH::Body& b) { return ownerOf(b.GetUserData()).userValue; });
}

void CharacterController::teleport(const glm::vec3& feet)
{
    transform().setPosition(feet);
    m_prevPos = m_currPos = feet;
    if (m_impl) {
        m_impl->character->SetPosition(toJ(feet));
        m_impl->character->SetLinearVelocity(JPH::Vec3::sZero());
    }
}

} // namespace ve
