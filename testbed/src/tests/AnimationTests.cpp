// Animation checks beyond playing clips: root motion (a clip that strides
// forwards moves the object, or drives a character, and its root joint stays
// in place).

#include "TestUtil.hpp"

#include <ve/anim/Animation.hpp>
#include <ve/assets/AssetManager.hpp>

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <memory>

namespace {

using namespace tb;

/// A one-joint "skeleton": `owner` with a child "Hips" (a box to see) and an
/// Animator looping "Stride", where the hips travel 1.5 m along +Z per second
/// while bobbing up and down.
ve::Animator& strider(Context& ctx, ve::GameObject& owner)
{
    ve::GameObject& hips = box(ctx, "Hips", glm::vec3(0.0f), {0.25f, 0.4f, 0.15f}, {0.9f, 0.6f, 0.2f, 1.0f}, ve::BodyType::Static, false);
    hips.setParent(&owner, false);
    hips.transform().setLocalPosition({0.0f, 1.0f, 0.0f});

    auto clip = std::make_shared<ve::AnimationClip>();
    clip->name = "Stride";
    clip->duration = 1.0f;
    ve::AnimationChannel ch;
    ch.node = 0;
    ch.path = ve::AnimationChannel::Path::Translation;
    ch.times = {0.0f, 0.5f, 1.0f};
    ch.values = {{0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 1.1f, 0.75f, 0.0f}, {0.0f, 1.0f, 1.5f, 0.0f}};
    clip->channels.push_back(ch);

    auto& anim = owner.addComponent<ve::Animator>();
    anim.bind({clip}, {&hips});
    anim.rootMotionNode = "Hips";
    return anim;
}

class RootMotionApply : public Test {
    ve::GameObject* m_owner = nullptr;
    ve::Animator* m_anim = nullptr;
    void setup(Context& ctx) override
    {
        m_owner = &ctx.spawn("Strider");
        // Turned 90 degrees: its +Z (where the clip strides) is the world's +X.
        m_owner->transform().setRotation(glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 1, 0)));
        m_anim = &strider(ctx, *m_owner);
        m_anim->applyRootMotion = true;
        ctx.lookAt({2.0f, 3.0f, 7.0f}, {2.0f, 1.0f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 2.5f) return;
        const glm::vec3 p = m_owner->transform().position();
        const float travelled = ctx.time() * 1.5f;
        ctx.check("moved by the clip, turned with the object", std::abs(p.x - travelled) < 0.2f && std::abs(p.z) < 0.05f && p.y == 0.0f,
                  "position " + fmt(p) + " (expected x ~" + fmt(travelled) + ")");
        const glm::vec3 v = m_anim->rootMotionVelocity();
        ctx.check("reports its velocity", std::abs(v.x - 1.5f) < 0.1f && std::abs(v.z) < 0.05f, "velocity " + fmt(v));
        const ve::GameObject* hips = findBelow(*m_owner, "Hips");
        const glm::vec3 h = hips->transform().localPosition();
        ctx.check("root joint stays in place (bob kept)", std::abs(h.x) < 1e-4f && std::abs(h.z) < 1e-4f && h.y >= 1.0f, "hips local " + fmt(h));
        ctx.pass();
    }
};
TB_TEST(RootMotionApply, "anim.root_motion", "A clip that strides forwards moves its object (in the object's facing) and its root joint stays put");

class RootMotionCharacter : public Test {
    ve::Animator* m_anim = nullptr;
    ve::CharacterController* m_cc = nullptr;
    void setup(Context& ctx) override
    {
        ve::GameObject& o = ctx.spawn("Walker");
        m_cc = &o.addComponent<ve::CharacterController>();
        m_anim = &strider(ctx, o); // unrotated: strides along +Z
        ctx.lookAt({5.0f, 3.0f, 3.0f}, {0.0f, 1.0f, 2.0f});
    }
    void fixedUpdate(Context&, float dt) override { m_cc->move(m_anim->rootMotionVelocity(), dt); }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 2.0f) return;
        const glm::vec3 p = m_cc->gameObject().transform().position();
        ctx.check("the character walks with the clip", std::abs(p.z - ctx.time() * 1.5f) < 0.3f && std::abs(p.x) < 0.05f && m_cc->grounded(),
                  "position " + fmt(p));
        ctx.pass();
    }
};
TB_TEST(RootMotionCharacter, "anim.root_motion_character", "Root motion velocity drives a CharacterController");

/// The villager walks in place and waves with one arm (a layer), its steps report themselves, its left hand reaches a
/// point (two-bone IK) and its head looks at another.
class Layers : public Test {
    ve::GameObject* m_owner = nullptr;
    ve::Animator* m_anim = nullptr;
    ve::TwoBoneIK* m_reach = nullptr;
    ve::LookAtIK* m_look = nullptr;
    int m_wave = -1, m_steps = 0, m_strange = 0;
    void setup(Context& ctx) override
    {
        m_owner = &ctx.root().scene().instantiate(*ve::GameObject::assets().loadModel("models/villager.gltf"), &ctx.root());
        m_anim = m_owner->getComponent<ve::Animator>();
        if (!m_anim) return;
        m_wave = m_anim->addLayer("Wave", "UpperArm.R");
        m_anim->addEvent("Walk", 0.25f, "step");
        m_anim->addEvent("Walk", 0.75f, "step");
        m_anim->addEvent("Idle", 0.25f, "never");
        m_anim->onEvent = [this](const std::string& e, const std::string&) { ++(e == "step" ? m_steps : m_strange); };
        m_anim->play("Walk", 0.0f);
        m_anim->play(m_wave, "Wave", 0.1f);
        m_reach = &m_owner->addComponent<ve::TwoBoneIK>("UpperArm.L", "LowerArm.L", "Hand.L");
        m_reach->pole = {0.0f, 0.0f, -1.0f}; // (elbow back)
        m_look = &m_owner->addComponent<ve::LookAtIK>();
        m_look->setTarget({1.5f, 1.9f, 2.0f});
        ctx.lookAt({0.8f, 1.6f, 4.0f}, {0.0f, 1.0f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        if (!m_anim) return ctx.fail("the villager has no Animator");
        const ve::GameObject* shoulder = findBelow(*m_owner, "UpperArm.L");
        if (shoulder) m_reach->target = shoulder->transform().position() + glm::vec3(0.05f, 0.05f, 0.35f);
        if (ctx.time() < 3.0f) return;
        const ve::GameObject *right = findBelow(*m_owner, "Hand.R"), *left = findBelow(*m_owner, "Hand.L"), *head = findBelow(*m_owner, "Head");
        if (!right || !left || !head || !shoulder) return ctx.fail("the villager's joints have other names");
        ctx.check("two layers play two clips", m_anim->layerCount() == 2 && m_anim->current() == "Walk" && m_anim->current(m_wave) == "Wave",
                  m_anim->current() + " / " + m_anim->current(m_wave));
        ctx.check("the waving hand is over the head", right->transform().position().y > head->transform().position().y);
        ctx.check("only the clip that plays has events", m_steps >= 3 && m_strange == 0, std::to_string(m_steps) + " steps");
        m_reach->solve(); // (the next frame's animation resets the arm first)
        const float miss = glm::distance(left->transform().position(), m_reach->target);
        ctx.check("the hand is where it was asked to be", miss < 0.02f, fmt(miss) + " m off");
        ctx.check("the head looks at its target", m_look->blend() > 0.99f && m_look->lastError() < 2.0f, fmt(m_look->lastError()) + " degrees off");
        ctx.pass();
    }
};
TB_TEST(Layers, "anim.layers_ik", "A wave over a walk, events of the clip that plays, a hand and a head that reach their targets");

} // namespace
