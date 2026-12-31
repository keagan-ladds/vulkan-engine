// Physics beyond falling and hitting: collision layers, surfaces, shape queries, triggers and contact events, and the
// joints other than a hinge's position motor (CoreTests.cpp).

#include "TestUtil.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace {

using namespace tb;

/// Counts what its body touches and what enters it.
class Contacts : public ve::Component {
public:
    int enters = 0, stays = 0, exits = 0, triggerEnters = 0, triggerExits = 0;
    std::string surface, layer;
    float impact = 0.0f;
    void onCollisionEnter(const ve::Collision& c) override
    {
        if (enters++ == 0) {
            surface = c.otherSurface;
            layer = physics().layerName(c.otherLayer);
            impact = c.impactSpeed;
        }
    }
    void onCollisionStay(const ve::Collision&) override { ++stays; }
    void onCollisionExit(const ve::Collision&) override { ++exits; }
    void onTriggerEnter(ve::GameObject&) override { ++triggerEnters; }
    void onTriggerExit(ve::GameObject&) override { ++triggerExits; }
};

/// A platform that boxes of one layer fall through and others rest on; the queries see the same layers and surfaces.
class Layers : public Test {
    ve::GameObject *m_platform = nullptr, *m_ghost = nullptr, *m_solid = nullptr, *m_character = nullptr;
    void setup(Context& ctx) override
    {
        ve::PhysicsWorld& ph = ve::GameObject::physics();
        const int platform = ph.addLayer("TestPlatform"), ghost = ph.addLayer("TestGhost");
        ctx.check("adding a layer again gives the same one", ph.addLayer("TestGhost") == ghost);
        ph.setCollision(platform, ghost, false);
        m_platform = &box(ctx, "Platform", {0.0f, 4.0f, 0.0f}, {2.5f, 0.15f, 1.5f}, {0.6f, 0.6f, 0.6f, 1.0f}, ve::BodyType::Static);
        m_platform->getComponent<ve::Rigidbody>()->layer = "TestPlatform";
        m_platform->getComponent<ve::Rigidbody>()->surface = "Stone";
        m_ghost = &box(ctx, "Ghost", {-0.8f, 5.5f, 0.0f}, glm::vec3(0.2f), {0.6f, 0.8f, 1.0f, 1.0f});
        m_ghost->getComponent<ve::Rigidbody>()->layer = "TestGhost";
        m_solid = &box(ctx, "Solid", {0.4f, 5.5f, 0.0f}, glm::vec3(0.2f), {0.9f, 0.5f, 0.2f, 1.0f});
        m_solid->addComponent<Contacts>();
        m_character = &ctx.spawn("Character");
        m_character->transform().setPosition({2.0f, 4.2f, 0.0f});
        m_character->addComponent<ve::CharacterController>();
        ctx.lookAt({0.0f, 6.0f, 9.0f}, {0.0f, 3.0f, 0.0f});
    }
    void fixedUpdate(Context&, float dt) override { m_character->getComponent<ve::CharacterController>()->move(glm::vec3(0.0f), dt); }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 2.0f) return;
        const float ghost = m_ghost->transform().position().y, solid = m_solid->transform().position().y;
        ctx.check("a layer that doesn't collide falls through", ghost < 1.0f, "y " + fmt(ghost));
        const auto* contact = m_solid->getComponent<Contacts>();
        ctx.check("another rests on it", std::abs(solid - 4.35f) < 0.03f, "y " + fmt(solid));
        ctx.check("the contact names surface and layer", contact->surface == "Stone" && contact->layer == "TestPlatform" && contact->impact > 3.0f,
                  contact->surface + " / " + contact->layer + ", " + fmt(contact->impact) + " m/s");
        ctx.check("a character knows what it stands on", m_character->getComponent<ve::CharacterController>()->groundSurface() == "Stone");

        const ve::PhysicsWorld& ph = ve::GameObject::physics();
        const glm::vec3 above(-1.8f, 7.0f, 0.0f), down(0.0f, -1.0f, 0.0f);
        ve::QueryFilter noPlatform;
        noPlatform.layers = ~ph.layerMask({"TestPlatform"});
        const auto all = ph.raycast(above, down, 20.0f, ve::QueryFilter{}), masked = ph.raycast(above, down, 20.0f, noPlatform);
        ctx.check("a ray hits it, with its surface", all && all->gameObject == m_platform && all->surface == "Stone");
        ctx.check("a ray that leaves its layer out goes on to the ground", masked && masked->gameObject != m_platform && masked->point.y < 0.5f);
        // Shapes: a sphere touches sooner than a ray; a box as wide as the solid one touches it from the side.
        const auto ball = ph.sphereCast(above, 0.5f, down, 20.0f);
        ctx.check("a cast sphere stops its radius above", ball && std::abs(ball->distance - (7.0f - 4.15f - 0.5f)) < 0.03f, ball ? fmt(ball->distance) + " m" : "missed");
        const auto side = ph.boxCast({0.4f, 4.4f, 5.0f}, glm::vec3(0.15f), glm::quat(1, 0, 0, 0), {0.0f, 0.0f, -1.0f}, 10.0f);
        ctx.check("a cast box hits the box", side && side->gameObject == m_solid && std::abs(side->distance - 4.65f) < 0.05f, side ? fmt(side->distance) + " m" : "missed");
        const auto near = ph.overlapSphere(m_solid->transform().position(), 0.5f);
        const auto has = [&](const ve::GameObject* o) { return std::any_of(near.begin(), near.end(), [&](const ve::RaycastHit& h) { return h.gameObject == o; }); };
        ctx.check("an overlap finds both that are near", has(m_solid) && has(m_platform) && !has(m_ghost), std::to_string(near.size()) + " hits");
        ctx.pass();
    }
};
TB_TEST(Layers, "physics.layers", "Collision layers and surfaces: in contacts, under a character, in rays, casts and overlaps");

/// A ball drops through a trigger box and onto the ground; then it is taken away.
class Events : public Test {
    ve::GameObject *m_ball = nullptr, *m_trigger = nullptr;
    bool m_lifted = false;
    void setup(Context& ctx) override
    {
        m_trigger = &box(ctx, "Trigger", {0.0f, 2.5f, 0.0f}, glm::vec3(0.5f), {0.3f, 0.9f, 0.4f, 1.0f}, ve::BodyType::Static);
        m_trigger->getComponent<ve::Rigidbody>()->isTrigger = true;
        m_trigger->addComponent<Contacts>();
        m_ball = &box(ctx, "Crate", {0.0f, 5.0f, 0.0f}, glm::vec3(0.2f), {0.9f, 0.5f, 0.2f, 1.0f});
        m_ball->addComponent<Contacts>();
        ctx.lookAt({0.0f, 3.0f, 8.0f}, {0.0f, 2.0f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        const auto* seen = m_trigger->getComponent<Contacts>();
        const auto* felt = m_ball->getComponent<Contacts>();
        if (!m_lifted) {
            if (ctx.time() < 2.0f) return;
            ctx.check("the trigger saw it come and go, once", seen->triggerEnters == 1 && seen->triggerExits == 1,
                      std::to_string(seen->triggerEnters) + " in, " + std::to_string(seen->triggerExits) + " out");
            ctx.check("and didn't stop it", m_ball->transform().position().y < 0.3f && seen->enters == 0);
            ctx.check("the ground was hit", felt->enters >= 1 && felt->stays > 0, std::to_string(felt->enters) + " enter, " + std::to_string(felt->stays) + " stay");
            ve::QueryFilter triggers;
            triggers.statics = triggers.dynamics = false;
            triggers.triggers = true;
            const auto found = ve::GameObject::physics().overlapSphere({0.0f, 2.5f, 0.0f}, 0.2f, triggers);
            ctx.check("a query can ask for triggers only", found.size() == 1 && found[0].gameObject == m_trigger);
            ctx.check("and leaves them out otherwise", ve::GameObject::physics().overlapSphere({0.0f, 2.5f, 0.0f}, 0.2f).empty());
            m_ball->getComponent<ve::Rigidbody>()->teleport({0.0f, 2.5f, 3.0f}, glm::quat(1, 0, 0, 0));
            m_ball->getComponent<ve::Rigidbody>()->setLinearVelocity({0.0f, 3.0f, 0.0f});
            m_lifted = true;
            return;
        }
        if (felt->exits == 0) return;
        ctx.check("lifted off, the contact ended", felt->exits >= 1);
        ctx.pass();
    }
};
TB_TEST(Events, "physics.events", "Triggers see a body come and go without stopping it; contacts begin, stay and end");

/// A pendulum with limits, a wheel on a velocity motor, a slider on a position motor, a rope, and a weld that breaks.
class Joints : public Test {
    ve::HingeJoint* m_pendulum = nullptr;
    ve::Rigidbody* m_wheel = nullptr;
    ve::SliderJoint* m_slider = nullptr;
    ve::GameObject* m_ropeEnd = nullptr;
    ve::FixedJoint* m_weld = nullptr;
    int m_broke = 0;
    float m_widest = 0.0f;
    static constexpr glm::vec3 kRope{8.0f, 5.0f, 0.0f};
    void setup(Context& ctx) override
    {
        const glm::vec4 c(0.9f, 0.6f, 0.3f, 1.0f);
        auto& bob = box(ctx, "Pendulum", {-6.0f, 2.0f, 0.0f}, glm::vec3(0.15f), c);
        m_pendulum = &bob.addComponent<ve::HingeJoint>();
        m_pendulum->anchor = {0.0f, 1.2f, 0.0f};
        m_pendulum->axis = {0.0f, 0.0f, 1.0f};
        m_pendulum->useLimits = true;
        m_pendulum->limitMin = -60.0f;
        m_pendulum->limitMax = 60.0f;
        bob.getComponent<ve::Rigidbody>()->setLinearVelocity({7.0f, 0.0f, 0.0f}); // (enough for more than 90 degrees)

        auto& wheel = box(ctx, "Wheel", {-2.0f, 2.0f, 0.0f}, {0.6f, 0.06f, 0.06f}, c);
        auto& motor = wheel.addComponent<ve::HingeJoint>();
        motor.axis = {0.0f, 0.0f, 1.0f};
        motor.motor = ve::Joint::Motor::Velocity;
        motor.motorTarget = 180.0f;
        m_wheel = wheel.getComponent<ve::Rigidbody>();

        auto& sled = box(ctx, "Slider", {1.0f, 1.0f, 0.0f}, glm::vec3(0.2f), c);
        m_slider = &sled.addComponent<ve::SliderJoint>();
        m_slider->useLimits = true;
        m_slider->limitMin = -2.0f;
        m_slider->limitMax = 2.0f;
        m_slider->motor = ve::Joint::Motor::Position;
        m_slider->motorTarget = 1.5f;
        m_slider->motorMaxForce = 2000.0f;

        for (int i = 0; i < 4; ++i) {
            const float along = 0.35f * float(i + 1);
            auto& link = box(ctx, "Link", kRope + glm::vec3(along, -along, 0.0f), glm::vec3(0.06f), c);
            link.getComponent<ve::Rigidbody>()->mass = 0.5f;
            auto& rope = link.addComponent<ve::DistanceJoint>();
            if (m_ropeEnd) rope.connect(m_ropeEnd);
            else rope.connectedAnchor = kRope; // (the world)
            rope.minDistance = 0.0f;
            rope.maxDistance = 0.5f;
            m_ropeEnd = &link;
        }

        auto& plank = box(ctx, "Plank", {13.0f, 1.0f, 0.0f}, {0.8f, 0.05f, 0.2f}, c);
        plank.getComponent<ve::Rigidbody>()->mass = 4.0f;
        m_weld = &plank.addComponent<ve::FixedJoint>();
        m_weld->anchor = {-0.8f, 0.0f, 0.0f};
        m_weld->breakForce = m_weld->breakTorque = 1500.0f;
        m_weld->onBreak = [this](ve::Joint&) { ++m_broke; };
        box(ctx, "Block", {13.6f, 2.6f, 0.0f}, glm::vec3(0.25f), {0.4f, 0.4f, 0.45f, 1.0f}).getComponent<ve::Rigidbody>()->mass = 120.0f;
        ctx.lookAt({4.0f, 5.0f, 16.0f}, {4.0f, 2.0f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        if (m_pendulum->attached()) m_widest = std::max(m_widest, std::abs(m_pendulum->angle()));
        if (ctx.time() < 3.0f) return;
        ctx.check("the pendulum swings to its limit, not past it", m_widest > 50.0f && m_widest < 66.0f, fmt(m_widest) + " degrees");
        const float spin = glm::degrees(std::abs(m_wheel->angularVelocity().z));
        ctx.check("the motor turns its wheel at the speed asked for", std::abs(spin - 180.0f) < 5.0f, fmt(spin) + " degrees/s");
        ctx.check("the slider stands where its motor holds it", std::abs(m_slider->position() - 1.5f) < 0.05f, fmt(m_slider->position()) + " m");
        const float rope = glm::distance(m_ropeEnd->transform().position(), kRope);
        ctx.check("the rope hangs at its length", rope > 1.6f && rope < 2.05f, fmt(rope) + " m of 4 x 0.5");
        ctx.check("the weld broke under the block, once", m_weld->broken() && !m_weld->attached() && m_broke == 1, std::to_string(m_broke) + " calls");
        ctx.pass();
    }
};
TB_TEST(Joints, "physics.joints", "Hinge limits and motor, slider motor, a rope of distance joints, a weld that breaks");

} // namespace
