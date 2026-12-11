// Ragdolls: the villager's skeleton turned into physics limbs. It collapses
// onto the ground in one piece within its joint limits, rays hit its limbs,
// a push knocks it over in that direction, and deactivating removes the limbs
// while the joints keep their pose.

#include "TestUtil.hpp"

#include <ve/anim/Animation.hpp>
#include <ve/assets/AssetManager.hpp>
#include <ve/assets/Model.hpp>
#include <ve/scene/Scene.hpp>

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <optional>

namespace {

using namespace tb;

/// The villager's ragdoll: pelvis, spine, chest, head, arms and legs.
std::vector<ve::Ragdoll::Bone> villagerBones()
{
    using B = ve::Ragdoll::Bone;
    auto bone = [](const char* node, const char* end, float radius, float swing, float twist, float length = 0.2f) {
        B b;
        b.node = node;
        b.end = end;
        b.radius = radius;
        b.swing = swing;
        b.twist = twist;
        b.length = length;
        return b;
    };
    return {
        bone("Hips", "Spine", 0.12f, 0.0f, 0.0f),
        bone("Spine", "Chest", 0.11f, 25.0f, 15.0f),
        bone("Chest", "Head", 0.12f, 25.0f, 15.0f),
        bone("Head", "", 0.1f, 40.0f, 40.0f, 0.24f),
        bone("UpperArm.L", "LowerArm.L", 0.05f, 80.0f, 40.0f),
        bone("LowerArm.L", "Hand.L", 0.045f, 70.0f, 10.0f),
        bone("UpperArm.R", "LowerArm.R", 0.05f, 80.0f, 40.0f),
        bone("LowerArm.R", "Hand.R", 0.045f, 70.0f, 10.0f),
        bone("UpperLeg.L", "LowerLeg.L", 0.07f, 60.0f, 20.0f),
        bone("LowerLeg.L", "Foot.L", 0.06f, 70.0f, 5.0f),
        bone("UpperLeg.R", "LowerLeg.R", 0.07f, 60.0f, 20.0f),
        bone("LowerLeg.R", "Foot.R", 0.06f, 70.0f, 5.0f),
    };
}

/// A villager playing Walk, with a ragdoll set up (not active yet).
ve::GameObject& villager(Context& ctx, ve::Ragdoll*& ragdoll, ve::Animator*& anim)
{
    auto model = ve::GameObject::assets().loadModel("models/villager.gltf");
    ve::GameObject& v = ctx.root().scene().instantiate(*model, &ctx.root());
    anim = v.getComponent<ve::Animator>();
    if (anim) anim->play("Walk", 0.0f);
    ragdoll = &v.addComponent<ve::Ragdoll>();
    ragdoll->bones = villagerBones();
    return v;
}

/// Degrees between two rotations.
float angleBetween(const glm::quat& a, const glm::quat& b)
{
    return glm::degrees(2.0f * std::acos(std::min(1.0f, std::abs(glm::dot(a, b)))));
}

class RagdollCollapse : public Test {
    ve::GameObject* m_v = nullptr;
    ve::Ragdoll* m_rd = nullptr;
    ve::Animator* m_anim = nullptr;
    glm::quat m_kneeRest{1, 0, 0, 0}; ///< lower leg relative to the upper leg when it went limp
    float m_maxKnee = 0.0f;
    float m_activatedAt = -1.0f;
    void setup(Context& ctx) override
    {
        m_v = &villager(ctx, m_rd, m_anim);
        ctx.lookAt({2.2f, 1.4f, 2.2f}, {0.0f, 0.4f, 0.0f});
    }
    glm::quat knee() const
    {
        const int u = m_rd->boneIndex("UpperLeg.L"), l = m_rd->boneIndex("LowerLeg.L");
        return glm::inverse(m_rd->boneRotation(u)) * m_rd->boneRotation(l);
    }
    void update(Context& ctx, float) override
    {
        if (!m_anim) return ctx.fail("villager has no Animator");
        if (m_activatedAt < 0.0f) {
            if (ctx.time() < 0.5f) return; // walk a little: it goes limp mid-stride
            m_anim->enabled = false;
            if (!ctx.check("activates", m_rd->activate({0.0f, 0.0f, 0.5f}))) return ctx.fail("activate failed");
            ctx.check("a body per bone", m_rd->boneCount() == int(m_rd->bones.size()), std::to_string(m_rd->boneCount()));
            ctx.check("the root bone is the hips", m_rd->boneName(0) == "Hips", m_rd->boneName(0));
            m_kneeRest = knee();
            m_activatedAt = ctx.time();
            return;
        }
        m_maxKnee = std::max(m_maxKnee, angleBetween(m_kneeRest, knee()));
        if (ctx.time() - m_activatedAt < 1.0f) return;
        if (!m_rd->atRest() && ctx.time() - m_activatedAt < 8.0f) return;

        ctx.check("comes to rest", m_rd->atRest(), fmt(ctx.time() - m_activatedAt, 1) + " s");
        const ve::GameObject* hips = findBelow(*m_v, "Hips");
        const float hipsY = hips->transform().position().y;
        ctx.check("collapsed: hips near the ground", hipsY < 0.35f, "hips y " + fmt(hipsY));
        ctx.check("the hips object follows its body", glm::length(hips->transform().position() - m_rd->rootPosition()) < 0.05f,
                  fmt(hips->transform().position()) + " vs " + fmt(m_rd->rootPosition()));
        float lowest = 1e9f;
        for (int i = 0; i < m_rd->boneCount(); ++i) lowest = std::min(lowest, m_rd->bonePosition(i).y);
        ctx.check("no joint sinks into the ground", lowest > -0.03f, "lowest joint y " + fmt(lowest));
        // Joints stay joined: limb lengths as modelled.
        const auto gap = [&](const char* a, const char* b) {
            return glm::distance(findBelow(*m_v, a)->transform().position(), findBelow(*m_v, b)->transform().position());
        };
        const float thigh = gap("UpperLeg.L", "LowerLeg.L"), upperArm = gap("UpperArm.R", "LowerArm.R"), neck = gap("Chest", "Head");
        ctx.check("limbs stay joined", std::abs(thigh - 0.42f) < 0.03f && std::abs(upperArm - 0.27f) < 0.03f && std::abs(neck - 0.16f) < 0.03f,
                  "thigh " + fmt(thigh) + ", upper arm " + fmt(upperArm) + ", neck " + fmt(neck));
        ctx.check("the knee stays within its limits", m_maxKnee < 70.0f + 5.0f + 8.0f, fmt(m_maxKnee, 1) + " degrees at most");
        ctx.screenshot("ragdoll_collapse");
        ctx.pass();
    }
};
TB_TEST(RagdollCollapse, "physics.ragdoll_collapse", "The walking villager goes limp and collapses onto the ground in one piece");

class RagdollPush : public Test {
    ve::GameObject* m_v = nullptr;
    ve::Ragdoll* m_rd = nullptr;
    ve::Animator* m_anim = nullptr;
    int m_stage = 0;
    float m_t0 = 0.0f;
    glm::vec3 m_hipsAtStop{0.0f};
    void setup(Context& ctx) override
    {
        m_v = &villager(ctx, m_rd, m_anim);
        if (m_anim) m_anim->stop(0.0f);
        ctx.lookAt({0.8f, 1.6f, 4.5f}, {0.8f, 0.6f, 0.0f});
    }
    std::optional<ve::RaycastHit> chestRay() const
    {
        // From the front (the arms hang at the sides).
        return ve::GameObject::physics().raycast({0.0f, 1.3f, 3.0f}, {0.0f, 0.0f, -1.0f}, 6.0f);
    }
    void update(Context& ctx, float) override
    {
        if (!m_anim) return ctx.fail("villager has no Animator");
        if (ctx.frame() < 3) return;
        if (m_stage == 0) {
            auto before = chestRay();
            ctx.check("no limbs before activating", !before, before ? "hit at z " + fmt(before->point.z) : "");
            m_anim->enabled = false;
            m_rd->activate();
            auto hit = chestRay();
            const std::string name = hit && hit->gameObject ? hit->gameObject->name() : "";
            ctx.check("a ray hits a limb, reported as its joint object", name == "Chest" || name == "Spine",
                      hit ? "hit '" + name + "' at z " + fmt(hit->point.z) : "no hit");
            m_rd->addImpulse(m_rd->boneIndex("Chest"), {50.0f, 0.0f, 0.0f});
            m_stage = 1;
            m_t0 = ctx.time();
            return;
        }
        if (m_stage == 1) {
            if (ctx.time() - m_t0 < 2.5f) return;
            const glm::vec3 hips = m_rd->rootPosition(), head = m_rd->bonePosition(m_rd->boneIndex("Head"));
            ctx.check("knocked over towards the push", head.x > 0.6f && head.y < 0.5f, "head " + fmt(head) + ", hips " + fmt(hips));
            ctx.screenshot("ragdoll_push");
            m_hipsAtStop = findBelow(*m_v, "Hips")->transform().position();
            m_rd->deactivate();
            m_stage = 2;
            return;
        }
        // A frame after deactivating: the limbs are gone, the pose stays.
        auto after = ve::GameObject::physics().raycast(m_hipsAtStop + glm::vec3(0, 2, 0), {0, -1, 0}, 4.0f);
        const bool limb = after && after->point.y > 0.01f; // (the ground is at y = 0)
        ctx.check("deactivated: no limbs left", !m_rd->active() && m_rd->boneCount() == 0 && !limb,
                  after ? "ray hit y " + fmt(after->point.y) : "no hit");
        const glm::vec3 hips = findBelow(*m_v, "Hips")->transform().position();
        ctx.check("the joints keep their pose", glm::distance(hips, m_hipsAtStop) < 1e-3f, fmt(hips) + " vs " + fmt(m_hipsAtStop));
        ctx.pass();
    }
};
TB_TEST(RagdollPush, "physics.ragdoll_push", "Rays hit the ragdoll's limbs, a push to the chest knocks it over, deactivating removes the limbs");

} // namespace
