// =============================================================================
// Vehicle: a wheeled vehicle on Jolt's VehicleConstraint (wheeled controller).
// (Jolt-backed: see JoltInternal.hpp for the module's layout and its rule.)
//
// The constraint is also a Jolt step listener: each physics step it casts the
// wheels against the world (a cylinder cast per wheel), applies suspension and
// tyre forces to the chassis body, and runs the engine / gearbox model. This
// component only builds it from its settings, feeds it the driver's input and
// reads the results back (speed, rpm, wheel poses for the visuals).
// =============================================================================

#include "ve/physics/JoltInternal.hpp"

#include "ve/scene/Scene.hpp"

#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>

namespace ve {

using namespace physics_detail;

struct Vehicle::Impl {
    JPH::Ref<JPH::VehicleConstraint> constraint;
    JPH::Ref<JPH::VehicleCollisionTester> tester;
    uint32_t body = Rigidbody::kInvalidBody;
    std::vector<std::string> visuals; ///< per wheel (the child to pose)
    std::vector<ObjectRef<>> visualObjects;
};

namespace {

// The visual's axle is its local X and its up local Y.
const JPH::Vec3 kWheelRight(1.0f, 0.0f, 0.0f);
const JPH::Vec3 kWheelUp(0.0f, 1.0f, 0.0f);

JPH::WheeledVehicleController* controllerOf(const Vehicle::Impl* impl)
{
    return static_cast<JPH::WheeledVehicleController*>(impl->constraint->GetController());
}

} // namespace

Vehicle::Vehicle() = default;

Vehicle::~Vehicle()
{
    detach();
}

bool Vehicle::created() const
{
    return m_impl && m_impl->constraint;
}

void Vehicle::onDestroy()
{
    detach();
}

void Vehicle::rebuild()
{
    detach();
    // (fixedUpdate attaches it again with the new settings)
}

void Vehicle::detach()
{
    if (!created()) return;
    if (physicsAlive()) {
        auto& impl = Engine::get().physics().impl();
        impl.system->RemoveStepListener(m_impl->constraint);
        impl.system->RemoveConstraint(m_impl->constraint);
        std::erase(impl.vehicles, this);
    }
    m_impl->constraint = nullptr;
    m_impl->tester = nullptr;
}

void Vehicle::detachIfUsing(uint32_t bodyId)
{
    if (created() && m_impl->body == bodyId) detach();
}

bool Vehicle::attach()
{
    if (!physicsAlive()) return false;
    Rigidbody* rb = gameObject().getComponent<Rigidbody>();
    if (!rb || !rb->created() || rb->type != BodyType::Dynamic) return false;

    // Wheels: the explicit list, else four from the layout fields.
    std::vector<Wheel> list = wheels;
    if (list.empty()) {
        const char* names[4] = {"WheelFL", "WheelFR", "WheelRL", "WheelRR"};
        for (int i = 0; i < 4; ++i) {
            const bool front = i < 2, left = (i % 2) == 0;
            Wheel w;
            w.position = {left ? -halfTrack : halfTrack, wheelHeight, front ? frontAxle : rearAxle};
            w.radius = wheelRadius;
            w.width = wheelWidth;
            w.suspensionMin = 0.05f;
            w.suspensionMax = 0.05f + std::max(0.01f, suspensionTravel);
            w.suspensionFrequency = suspensionFrequency;
            w.maxSteerAngle = front ? maxSteerAngle : 0.0f;
            w.driven = front ? frontDrive : rearDrive;
            w.maxHandBrakeTorque = front ? 0.0f : 4000.0f;
            w.visual = names[i];
            list.push_back(w);
        }
    }
    if (list.empty()) return false;

    JPH::VehicleConstraintSettings vs;
    vs.mUp = JPH::Vec3(0, 1, 0);
    vs.mForward = JPH::Vec3(0, 0, -1); // the engine's forward
    vs.mMaxPitchRollAngle = glm::radians(std::clamp(maxPitchRoll, 1.0f, 180.0f));
    for (const Wheel& w : list) {
        auto* ws = new JPH::WheelSettingsWV();
        ws->mPosition = toJ(w.position);
        ws->mSuspensionForcePoint = toJ(w.position);
        ws->mWheelForward = JPH::Vec3(0, 0, -1);
        ws->mRadius = std::max(0.01f, w.radius);
        ws->mWidth = std::max(0.01f, w.width);
        ws->mSuspensionMinLength = std::max(0.0f, w.suspensionMin);
        ws->mSuspensionMaxLength = std::max(ws->mSuspensionMinLength + 0.01f, w.suspensionMax);
        ws->mSuspensionSpring = JPH::SpringSettings(JPH::ESpringMode::FrequencyAndDamping, std::max(0.1f, w.suspensionFrequency),
                                                    std::max(0.0f, w.suspensionDamping));
        ws->mMaxSteerAngle = glm::radians(std::max(0.0f, w.maxSteerAngle));
        ws->mMaxBrakeTorque = std::max(0.0f, w.maxBrakeTorque);
        ws->mMaxHandBrakeTorque = std::max(0.0f, w.maxHandBrakeTorque);
        vs.mWheels.push_back(ws);
    }

    auto* controller = new JPH::WheeledVehicleControllerSettings();
    controller->mEngine.mMaxTorque = std::max(0.0f, maxEngineTorque);
    controller->mEngine.mMaxRPM = std::max(controller->mEngine.mMinRPM + 100.0f, maxRpm);
    // Driven wheels pair up in order into differentials (left, right); an
    // odd one out gets one of its own. Torque splits evenly between them.
    std::vector<int> driven;
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].driven) driven.push_back(int(i));
    for (size_t i = 0; i < driven.size(); i += 2) {
        JPH::VehicleDifferentialSettings d;
        d.mLeftWheel = driven[i];
        d.mRightWheel = i + 1 < driven.size() ? driven[i + 1] : -1;
        controller->mDifferentials.push_back(d);
    }
    for (JPH::VehicleDifferentialSettings& d : controller->mDifferentials) d.mEngineTorqueRatio = 1.0f / float(controller->mDifferentials.size());
    vs.mController = controller;

    // Anti-roll bars on the layout's axles (wheels 0+1 and 2+3).
    if (wheels.empty() && antiRollStiffness > 0.0f) {
        for (int axle = 0; axle < 2; ++axle) {
            JPH::VehicleAntiRollBar bar;
            bar.mLeftWheel = axle * 2;
            bar.mRightWheel = axle * 2 + 1;
            bar.mStiffness = antiRollStiffness;
            vs.mAntiRollBars.push_back(bar);
        }
    }

    auto& impl = Engine::get().physics().impl();
    const JPH::BodyID id(rb->bodyId());
    JPH::Ref<JPH::VehicleConstraint> constraint;
    JPH::ObjectLayer layer = 0;
    {
        JPH::BodyLockWrite lock(impl.system->GetBodyLockInterface(), id);
        if (!lock.Succeeded()) return false;
        constraint = new JPH::VehicleConstraint(lock.GetBody(), vs);
        layer = lock.GetBody().GetObjectLayer();
    }
    // Wheels collide with what the chassis collides with (its own layer's pairs).
    if (!m_impl) m_impl = std::make_unique<Impl>();
    m_impl->tester = new JPH::VehicleCollisionTesterCastCylinder(layer);
    constraint->SetVehicleCollisionTester(m_impl->tester);
    m_impl->constraint = constraint;
    m_impl->body = rb->bodyId();
    m_impl->visuals.clear();
    for (const Wheel& w : list) m_impl->visuals.push_back(w.visual);
    m_impl->visualObjects.assign(list.size(), ObjectRef<>());
    impl.system->AddConstraint(constraint);
    impl.system->AddStepListener(constraint);
    impl.vehicles.push_back(this);
    return true;
}

void Vehicle::fixedUpdate(float)
{
    if (!created() && !attach()) return;
    const float fwd = std::clamp(throttle, -1.0f, 1.0f), right = std::clamp(steering, -1.0f, 1.0f);
    const float br = std::clamp(brake, 0.0f, 1.0f), hb = std::clamp(handBrake, 0.0f, 1.0f);
    controllerOf(m_impl.get())->SetDriverInput(fwd, right, br, hb);
    // A parked vehicle may sleep; any input wakes it.
    if (fwd != 0.0f || right != 0.0f || br != 0.0f || hb != 0.0f) bodies().ActivateBody(JPH::BodyID(m_impl->body));
}

void Vehicle::update(float)
{
    if (!created()) return;
    // Pose the wheel visuals (children of the chassis: local poses).
    for (int i = 0; i < wheelCount(); ++i) {
        const std::string& name = m_impl->visuals[size_t(i)];
        if (name.empty()) continue;
        ObjectRef<>& ref = m_impl->visualObjects[size_t(i)];
        GameObject* o = ref.get(gameObject().scene());
        if (!o) {
            for (Transform* c : transform().children())
                if (c->gameObject().name() == name) o = &c->gameObject();
            if (!o) continue;
            ref = o;
        }
        const glm::mat4 m = wheelLocalMatrix(i);
        o->transform().setLocalPosition(glm::vec3(m[3]));
        o->transform().setLocalRotation(glm::quat_cast(glm::mat3(m)));
    }
}

float Vehicle::forwardSpeed() const
{
    if (!created()) return 0.0f;
    const JPH::BodyID id(m_impl->body);
    const glm::vec3 v = toG(bodies().GetLinearVelocity(id));
    const glm::vec3 forward = toG(bodies().GetRotation(id)) * glm::vec3(0.0f, 0.0f, -1.0f);
    return glm::dot(v, forward);
}

float Vehicle::engineRpm() const
{
    return created() ? controllerOf(m_impl.get())->GetEngine().GetCurrentRPM() : 0.0f;
}

int Vehicle::gear() const
{
    return created() ? controllerOf(m_impl.get())->GetTransmission().GetCurrentGear() : 0;
}

int Vehicle::wheelCount() const
{
    return created() ? int(m_impl->constraint->GetWheels().size()) : 0;
}

bool Vehicle::wheelGrounded(int i) const
{
    return i >= 0 && i < wheelCount() && m_impl->constraint->GetWheel(JPH::uint(i))->HasContact();
}

glm::mat4 Vehicle::wheelLocalMatrix(int i) const
{
    if (i < 0 || i >= wheelCount()) return glm::mat4(1.0f);
    const JPH::Mat44 m = m_impl->constraint->GetWheelLocalTransform(JPH::uint(i), kWheelRight, kWheelUp);
    glm::mat4 out;
    m.StoreFloat4x4(reinterpret_cast<JPH::Float4*>(glm::value_ptr(out)));
    return out;
}

} // namespace ve
