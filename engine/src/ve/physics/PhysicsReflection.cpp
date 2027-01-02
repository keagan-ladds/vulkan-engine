// =============================================================================
// Reflection (scene files, editor) for the physics module's components:
// registerPhysicsTypes, which the Engine calls at startup. No Jolt here.
// =============================================================================

#include "ve/physics/Physics.hpp"
#include "ve/core/Engine.hpp"

#include "ve/scene/Reflection.hpp"

#include <type_traits>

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
    constexpr bool kHinge = std::is_same_v<T, HingeJoint>; // (a hinge turns, a slider moves)
    t.category("Physics");
    t.field("connectedTo", &Joint::connectedTo).choices(objectChoices<Rigidbody>).tooltip("The object it is joined to. Empty joins it to the world.");
    t.field("anchor", &Joint::anchor).unit("m").tooltip("Where the joint is on this object, in meters along the object's axes.");
    if (axis)
        t.field("axis", &Joint::axis).tooltip(kHinge ? "The direction it turns around, along the object's axes. 0, 1, 0 is a door's hinge."
                                                     : "The direction it slides in, along the object's axes.");
    if (limits) {
        t.field("friction", &Joint::friction).unit(kHinge ? "N·m" : "N").tooltip("How hard the joint resists moving by itself. 0 moves freely.");
        t.field("useLimits", &Joint::useLimits).header("Limits").label("Limit movement").tooltip("Keeps the joint between the lowest and the highest value.");
        t.field("limitMin", &Joint::limitMin).label("Lowest").unit(kHinge ? "°" : "m")
            .tooltip(kHinge ? "How far it can turn backward. 0 or less." : "How far it can slide backward. 0 or less.");
        t.field("limitMax", &Joint::limitMax).label("Highest").unit(kHinge ? "°" : "m")
            .tooltip(kHinge ? "How far it can turn forward. 0 or more." : "How far it can slide forward. 0 or more.");
    }
    if (distance) {
        t.field("connectedAnchor", &Joint::connectedAnchor).label("Other anchor").unit("m")
            .tooltip("Where the joint is on the other object, in meters along its axes. A point in the world if there is no other object.");
        t.field("minDistance", &Joint::minDistance).label("Shortest length").unit("m")
            .tooltip("How close the two anchors can get. 0 makes a rope. Below 0 uses the distance at the start.");
        t.field("maxDistance", &Joint::maxDistance).label("Longest length").unit("m")
            .tooltip("How far apart the two anchors can get. Below 0 uses the distance at the start.");
    }
    if (limits || distance) {
        FieldRef spring = t.field("springFrequency", &Joint::springFrequency).label("Spring stiffness").unit("Hz").range(0.0f, 30.0f)
            .tooltip("Makes the ends of the movement springy. Higher is stiffer. 0 stops it hard.");
        if (distance) spring.header("Spring");
        t.field("springDamping", &Joint::springDamping).range(0.0f, 2.0f).tooltip("How quickly the spring stops bouncing. 0 keeps bouncing, 1 settles without a bounce.");
    }
    if (motor) {
        t.enumField("motor", &Joint::motor, {"Off", "Velocity", "Position"}).header("Motor").label("Drive")
            .tooltip("Velocity keeps the joint moving at a speed. Position moves it to a place and holds it there.");
        t.field("motorTarget", &Joint::motorTarget).label("Target")
            .tooltip(kHinge ? "What the motor aims for: degrees per second for Velocity, degrees for Position."
                            : "What the motor aims for: meters per second for Velocity, meters for Position.");
        t.field("motorMaxForce", &Joint::motorMaxForce).label(kHinge ? "Highest torque" : "Highest force").unit(kHinge ? "N·m" : "N")
            .tooltip("The most the motor can push. Raise it if the motor can't move the load.");
        t.field("motorFrequency", &Joint::motorFrequency).label("Stiffness").unit("Hz").range(0.1f, 30.0f)
            .tooltip("How firmly a Position motor holds its target. Higher is stiffer.");
    }
    FieldRef force = t.field("breakForce", &Joint::breakForce).unit("N").tooltip("The joint breaks when it is pulled harder than this. 0 never breaks.");
    if (limits || distance) force.header("Breaking");
    t.field("breakTorque", &Joint::breakTorque).unit("N·m").tooltip("The joint breaks when it is twisted harder than this. 0 never breaks.");
}
} // namespace

void registerPhysicsTypes(TypeRegistry& r)
{
    r.add<FixedJoint>("FixedJoint", [](TypeBuilder<FixedJoint>& t) {
        t.about("Welds the object to another one, or to the world, until it breaks.");
        jointFields(t, false, false, false, false);
    });
    r.add<HingeJoint>("HingeJoint", [](TypeBuilder<HingeJoint>& t) {
        t.about("Lets the object turn around one axis: doors, wheels, levers.");
        jointFields(t, true, true, true, false);
    });
    r.add<SliderJoint>("SliderJoint", [](TypeBuilder<SliderJoint>& t) {
        t.about("Lets the object slide along one axis: drawers, pistons, lifts.");
        jointFields(t, true, true, true, false);
    });
    r.add<DistanceJoint>("DistanceJoint", [](TypeBuilder<DistanceJoint>& t) {
        t.about("Keeps two objects within a distance of each other: ropes, chains, springs.");
        jointFields(t, false, false, false, true);
    });
    r.add<Vehicle>("Vehicle", [](TypeBuilder<Vehicle>& t) {
        t.category("Physics").about("Makes the object a car or truck with wheels, an engine and suspension. It needs a dynamic rigidbody.");
        t.field("maxEngineTorque", &Vehicle::maxEngineTorque).label("Engine torque").unit("N·m").range(0.0f, 100000.0f)
            .tooltip("How hard the engine can turn the wheels. Higher speeds up faster and climbs better.");
        t.field("maxRpm", &Vehicle::maxRpm).label("Highest engine speed").unit("rpm").range(1500.0f, 20000.0f).tooltip("How fast the engine can turn.");
        t.field("frontDrive", &Vehicle::frontDrive).label("Front-wheel drive")
            .tooltip("The engine turns the front wheels. With rear-wheel drive too, it has the most grip.");
        t.field("rearDrive", &Vehicle::rearDrive).label("Rear-wheel drive").tooltip("The engine turns the rear wheels. On its own, the tires spin more easily.");
        t.field("maxSteerAngle", &Vehicle::maxSteerAngle).label("Steering angle").unit("°").range(0.0f, 80.0f)
            .tooltip("How far the front wheels turn at full steering. Higher turns tighter.");
        t.field("wheelRadius", &Vehicle::wheelRadius).header("Wheels").unit("m").range(0.05f, 5.0f).tooltip("Distance from a wheel's center to its tread.");
        t.field("wheelWidth", &Vehicle::wheelWidth).unit("m").range(0.02f, 2.0f).tooltip("How wide the tires are.");
        t.field("frontAxle", &Vehicle::frontAxle).unit("m").tooltip("Where the front wheels are along the vehicle, from the object's center. Negative is ahead.");
        t.field("rearAxle", &Vehicle::rearAxle).unit("m").tooltip("Where the rear wheels are along the vehicle, from the object's center. Negative is ahead.");
        t.field("halfTrack", &Vehicle::halfTrack).label("Wheels to center").unit("m").range(0.05f, 10.0f)
            .tooltip("Sideways distance from the vehicle's center line to each wheel. Wider is more stable.");
        t.field("wheelHeight", &Vehicle::wheelHeight).label("Mounting height").unit("m")
            .tooltip("Height of the suspension's top, from the object's center. The wheels hang below it.");
        t.field("suspensionTravel", &Vehicle::suspensionTravel).header("Suspension").label("Travel").unit("m").range(0.01f, 2.0f)
            .tooltip("How far a wheel can move up and down. Rough ground needs more.");
        t.field("suspensionFrequency", &Vehicle::suspensionFrequency).label("Stiffness").unit("Hz").range(0.1f, 10.0f)
            .tooltip("How stiff the springs are. Cars are about 1 to 2. Higher is stiffer.");
        t.field("antiRollStiffness", &Vehicle::antiRollStiffness).label("Roll resistance").unit("N/m").range(0.0f, 100000.0f)
            .tooltip("How strongly the vehicle resists leaning in corners. 0 turns it off.");
        t.field("maxPitchRoll", &Vehicle::maxPitchRoll).label("Tilt limit").unit("°").range(1.0f, 180.0f)
            .tooltip("The vehicle can't tilt further than this from upright, so it can't roll over. 180 is no limit.");
        t.onChanged([](Vehicle& v) { v.rebuild(); });
    });
    r.add<Ragdoll>("Ragdoll", [](TypeBuilder<Ragdoll>& t) {
        t.category("Physics").about("Lets a character go limp and fall with physics. Game code sets its bones and turns it on.");
        t.field("mass", &Ragdoll::mass).unit("kg").range(0.1f, 1000.0f).tooltip("Weight of the whole body, shared between its limbs by their size.");
        t.field("friction", &Ragdoll::friction).range(0.0f, 2.0f).tooltip("How much the limbs grip what they touch. 0 slides like ice, 1 grips like rubber.");
        t.field("surface", &Ragdoll::surface).label("Surface type").tooltip("What hits and contacts report the limbs are made of. Empty is none.");
        t.field("layer", &Ragdoll::layer).label("Collision layer").choices(layerChoices, true).tooltip("Decides what the limbs collide with.");
        t.field("linearDamping", &Ragdoll::linearDamping).header("Movement").label("Movement damping").range(0.0f, 10.0f)
            .tooltip("How quickly the limbs lose speed, like air drag. 0 is none.");
        t.field("angularDamping", &Ragdoll::angularDamping).label("Spin damping").range(0.0f, 10.0f)
            .tooltip("How quickly the limbs stop turning. Higher settles sooner. 0 is none.");
        t.field("motorTorque", &Ragdoll::motorTorque).header("Motors").label("Strength").unit("N·m").range(0.0f, 2000.0f)
            .tooltip("How hard each joint pulls toward the animated pose. 0 is limp, 50 to 200 staggers but holds a pose.");
        t.field("motorFrequency", &Ragdoll::motorFrequency).label("Stiffness").unit("Hz").range(0.1f, 30.0f)
            .tooltip("How fast the joints pull toward the pose. Higher is stiffer. Below about 8 the body sags.");
        t.field("motorDamping", &Ragdoll::motorDamping).label("Damping").range(0.0f, 2.0f).tooltip("Stops the joints from swinging past the pose. 1 doesn't overshoot.");
    });
    r.add<Rigidbody>("Rigidbody", [](TypeBuilder<Rigidbody>& t) {
        t.category("Physics").about("Makes the object solid, and lets it fall, collide and be pushed if its type is Dynamic.");
        t.enumField("type", &Rigidbody::type, {"Static", "Kinematic", "Dynamic"})
            .tooltip("Static never moves. Kinematic is moved by code and pushes others. Dynamic is moved by physics.");
        t.field("mass", &Rigidbody::mass).unit("kg").zero("Automatic").usableIf<Rigidbody>([](const Rigidbody& b) { return b.type == BodyType::Dynamic; }).range(0.0f, 100000.0f)
            .tooltip("Weight of a Dynamic body. Automatic works it out from the shape's volume, as if it were water.");
        t.field("isTrigger", &Rigidbody::isTrigger).label("Trigger")
            .tooltip("Nothing collides with it. It tells game code when something enters or leaves, for pickups and zones.");
        t.field("layer", &Rigidbody::layer).label("Collision layer").choices(layerChoices, true).tooltip("Decides what it collides with. Empty is Default.");
        t.enumField("shape", &Rigidbody::shape, {"Custom (code)", "Box", "Sphere", "Capsule", "Cylinder"}).header("Collision shape")
            .tooltip("The shape used for collisions. Custom is set by game code.");
        t.field("shapeSize", &Rigidbody::shapeSize).label("Size").unit("m").range(0.01f, 1000.0f)
            .tooltip("Size in meters. Box: width, height, depth. Sphere: X is the diameter. Capsule and cylinder: X is the diameter, Y the height.");
        t.field("shapeOffset", &Rigidbody::shapeOffset).label("Offset").unit("m").tooltip("Moves the shape away from the object, in meters along the object's axes.");
        t.field("friction", &Rigidbody::friction).header("Surface").range(0.0f, 2.0f).speed(0.01f)
            .tooltip("How much it grips what it touches. 0 slides like ice, 1 grips like rubber.");
        t.field("restitution", &Rigidbody::restitution).label("Bounciness").range(0.0f, 1.0f).speed(0.01f)
            .tooltip("How much speed it keeps when it bounces. 0 doesn't bounce.");
        t.field("surface", &Rigidbody::surface).label("Surface type")
            .tooltip("What it is made of, such as Wood or Stone. Hits, contacts and footsteps report it.");
        t.field("linearDamping", &Rigidbody::linearDamping).header("Movement").label("Movement damping").range(0.0f, 10.0f).speed(0.01f)
            .tooltip("How quickly it loses speed, like air drag. 0 is none.");
        t.field("angularDamping", &Rigidbody::angularDamping).label("Spin damping").range(0.0f, 10.0f).speed(0.01f)
            .tooltip("How quickly it stops spinning. 0 is none.");
        t.field("centerOfMassOffset", &Rigidbody::centerOfMassOffset).label("Center of mass").unit("m")
            .tooltip("Moves the balance point from the shape's center, in meters. Lower it so that vehicles don't tip over. Dynamic bodies only.");
        t.field("continuousCollision", &Rigidbody::continuousCollision).label("Fast object")
            .tooltip("Keeps small, fast things such as projectiles from passing through walls. Costs more.");
        t.onChanged([](Rigidbody& rb) { rb.rebuild(); });
    });
}

} // namespace ve
