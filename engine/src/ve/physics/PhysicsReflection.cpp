// =============================================================================
// Reflection (scene files, editor) for the physics module's components:
// registerPhysicsTypes, which the Engine calls at startup. No Jolt here.
// =============================================================================

#include "ve/physics/Physics.hpp"
#include "ve/core/Engine.hpp"

#include "ve/scene/Reflection.hpp"

namespace ve {

namespace {
std::vector<FieldChoice> layerChoices()
{
    std::vector<FieldChoice> out;
    const PhysicsWorld& world = Engine::get().physics();
    for (int i = 0; i < world.layerCount(); ++i) out.push_back({world.layerName(i), {}});
    return out;
}
template <class T>
void jointFields(TypeBuilder<T>& t, bool axis, bool limits, bool motor, bool distance)
{
    t.category("Physics");
    t.field("connectedTo", &Joint::connectedTo).choices(objectChoices<Rigidbody>).tooltip("the other body's object name (empty = the world)");
    t.field("anchor", &Joint::anchor).tooltip("the pivot, in this object's space");
    if (axis) t.field("axis", &Joint::axis).tooltip("in this object's space");
    if (limits) {
        t.field("useLimits", &Joint::useLimits);
        t.field("limitMin", &Joint::limitMin).tooltip("hinge: degrees, slider: metres (<= 0)");
        t.field("limitMax", &Joint::limitMax).tooltip("hinge: degrees, slider: metres (>= 0)");
        t.field("friction", &Joint::friction);
    }
    if (distance) {
        t.field("connectedAnchor", &Joint::connectedAnchor).tooltip("in the other's space (world point if none)");
        t.field("minDistance", &Joint::minDistance).tooltip("< 0: the distance when created (0 = a rope)");
        t.field("maxDistance", &Joint::maxDistance).tooltip("< 0: the distance when created");
    }
    if (limits || distance) {
        t.field("springFrequency", &Joint::springFrequency).range(0.0f, 30.0f).tooltip("Hz; 0 = rigid limits");
        t.field("springDamping", &Joint::springDamping).range(0.0f, 2.0f);
    }
    if (motor) {
        t.enumField("motor", &Joint::motor, {"Off", "Velocity", "Position"});
        t.field("motorTarget", &Joint::motorTarget).tooltip("velocity: deg/s or m/s; position: degrees or metres");
        t.field("motorMaxForce", &Joint::motorMaxForce);
        t.field("motorFrequency", &Joint::motorFrequency).range(0.1f, 30.0f);
    }
    t.field("breakForce", &Joint::breakForce).tooltip("N; 0 = never breaks");
    t.field("breakTorque", &Joint::breakTorque).tooltip("N m; 0 = never breaks");
}
} // namespace

void registerPhysicsTypes(TypeRegistry& r)
{
    r.add<FixedJoint>("FixedJoint", [](TypeBuilder<FixedJoint>& t) { jointFields(t, false, false, false, false); });
    r.add<HingeJoint>("HingeJoint", [](TypeBuilder<HingeJoint>& t) { jointFields(t, true, true, true, false); });
    r.add<SliderJoint>("SliderJoint", [](TypeBuilder<SliderJoint>& t) { jointFields(t, true, true, true, false); });
    r.add<DistanceJoint>("DistanceJoint", [](TypeBuilder<DistanceJoint>& t) { jointFields(t, false, false, false, true); });
    r.add<Vehicle>("Vehicle", [](TypeBuilder<Vehicle>& t) {
        t.category("Physics");
        t.field("frontAxle", &Vehicle::frontAxle).tooltip("front wheels' z (m; negative = ahead)");
        t.field("rearAxle", &Vehicle::rearAxle).tooltip("rear wheels' z (m)");
        t.field("halfTrack", &Vehicle::halfTrack).range(0.05f, 10.0f).tooltip("wheels' |x| (m)");
        t.field("wheelHeight", &Vehicle::wheelHeight).tooltip("suspension tops' y (m)");
        t.field("wheelRadius", &Vehicle::wheelRadius).range(0.05f, 5.0f);
        t.field("wheelWidth", &Vehicle::wheelWidth).range(0.02f, 2.0f);
        t.field("suspensionTravel", &Vehicle::suspensionTravel).range(0.01f, 2.0f).tooltip("m");
        t.field("suspensionFrequency", &Vehicle::suspensionFrequency).range(0.1f, 10.0f).tooltip("Hz: stiffness");
        t.field("maxSteerAngle", &Vehicle::maxSteerAngle).range(0.0f, 80.0f).tooltip("front wheels, degrees");
        t.field("frontDrive", &Vehicle::frontDrive);
        t.field("rearDrive", &Vehicle::rearDrive);
        t.field("antiRollStiffness", &Vehicle::antiRollStiffness).range(0.0f, 100000.0f).tooltip("N/m per axle");
        t.field("maxEngineTorque", &Vehicle::maxEngineTorque).range(0.0f, 100000.0f).tooltip("N m");
        t.field("maxRpm", &Vehicle::maxRpm).range(1500.0f, 20000.0f);
        t.field("maxPitchRoll", &Vehicle::maxPitchRoll).range(1.0f, 180.0f).tooltip("degrees from upright (180 = no limit)");
        t.onChanged([](Vehicle& v) { v.rebuild(); });
    });
    r.add<Ragdoll>("Ragdoll", [](TypeBuilder<Ragdoll>& t) {
        t.category("Physics");
        t.field("mass", &Ragdoll::mass).range(0.1f, 1000.0f).tooltip("kg, all limbs together");
        t.field("friction", &Ragdoll::friction).range(0.0f, 2.0f);
        t.field("linearDamping", &Ragdoll::linearDamping).range(0.0f, 10.0f);
        t.field("angularDamping", &Ragdoll::angularDamping).range(0.0f, 10.0f).tooltip("higher: limbs settle sooner");
        t.field("layer", &Ragdoll::layer).choices(layerChoices, true).tooltip("collision layer of the limbs");
        t.field("surface", &Ragdoll::surface);
        t.field("motorTorque", &Ragdoll::motorTorque).range(0.0f, 2000.0f).tooltip("N m per joint towards the animated pose (0 = limp)");
        t.field("motorFrequency", &Ragdoll::motorFrequency).range(0.1f, 30.0f).tooltip("Hz: stiffness");
        t.field("motorDamping", &Ragdoll::motorDamping).range(0.0f, 2.0f);
    });
    r.add<Rigidbody>("Rigidbody", [](TypeBuilder<Rigidbody>& t) {
        t.category("Physics");
        t.enumField("type", &Rigidbody::type, {"Static", "Kinematic", "Dynamic"});
        t.enumField("shape", &Rigidbody::shape, {"Custom (code)", "Box", "Sphere", "Capsule", "Cylinder"});
        t.field("shapeSize", &Rigidbody::shapeSize).range(0.01f, 1000.0f).tooltip("Box: full size. Sphere: x = diameter. Capsule/Cylinder: x = diameter, y = height");
        t.field("shapeOffset", &Rigidbody::shapeOffset);
        t.field("mass", &Rigidbody::mass).range(0.0f, 100000.0f).tooltip("kg; 0 = from volume");
        t.field("friction", &Rigidbody::friction).range(0.0f, 2.0f).speed(0.01f);
        t.field("restitution", &Rigidbody::restitution).range(0.0f, 1.0f).speed(0.01f);
        t.field("linearDamping", &Rigidbody::linearDamping).range(0.0f, 10.0f).speed(0.01f);
        t.field("angularDamping", &Rigidbody::angularDamping).range(0.0f, 10.0f).speed(0.01f);
        t.field("centerOfMassOffset", &Rigidbody::centerOfMassOffset).tooltip("m, local; lower it for vehicles (dynamic bodies)");
        t.field("continuousCollision", &Rigidbody::continuousCollision);
        t.field("isTrigger", &Rigidbody::isTrigger).tooltip("Trigger volume: no collision, sends onTriggerEnter/Exit");
        t.field("layer", &Rigidbody::layer).choices(layerChoices, true).tooltip("collision layer name (PhysicsWorld::addLayer); Default if empty");
        t.field("surface", &Rigidbody::surface).tooltip("physics material surface: Wood, Stone... (hits, contacts, footsteps)");
        t.onChanged([](Rigidbody& rb) { rb.rebuild(); });
    });
}

} // namespace ve
