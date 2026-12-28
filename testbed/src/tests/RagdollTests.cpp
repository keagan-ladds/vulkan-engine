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

namespace {

using namespace tb;

class RagdollMotors : public Test {
    ve::Ragdoll* m_limp = nullptr;
    ve::Ragdoll* m_powered = nullptr;
    ve::Animator* m_limpAnim = nullptr;
    ve::Animator* m_poweredAnim = nullptr;
    float m_t0 = -1.0f;
    void setup(Context& ctx) override
    {
        ve::GameObject& a = villager(ctx, m_limp, m_limpAnim);
        ve::GameObject& b = villager(ctx, m_powered, m_poweredAnim);
        a.transform().setPosition({-0.8f, 0.0f, 0.0f});
        b.transform().setPosition({0.8f, 0.0f, 0.0f});
        if (m_limpAnim) m_limpAnim->play("Idle", 0.0f);
        if (m_poweredAnim) m_poweredAnim->play("Idle", 0.0f);
        ctx.lookAt({0.0f, 1.4f, 4.0f}, {0.0f, 0.6f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        if (!m_limpAnim || !m_poweredAnim) return ctx.fail("villager has no Animator");
        if (m_t0 < 0.0f) {
            if (ctx.time() < 0.3f) return;
            m_limpAnim->enabled = false; // limp: nothing to follow
            m_powered->motorTorque = 150.0f; // powered: the Animator stays on and is the target
            ctx.check("both activate", m_limp->activate() && m_powered->activate());
            // The same shove to both chests: both go over.
            m_limp->addImpulse(m_limp->boneIndex("Chest"), {0.0f, 0.0f, 45.0f});
            m_powered->addImpulse(m_powered->boneIndex("Chest"), {0.0f, 0.0f, 45.0f});
            m_t0 = ctx.time();
            return;
        }
        if (ctx.time() - m_t0 < 2.5f) return;
        const float limp = m_limp->poseError(), powered = m_powered->poseError();
        ctx.check("the powered ragdoll keeps the animated pose", powered < 12.0f && powered < 0.4f * limp,
                  "pose error: powered " + fmt(powered, 1) + " deg, limp " + fmt(limp, 1) + " deg");
        const float headLimp = m_limp->bonePosition(m_limp->boneIndex("Head")).y;
        const float headPowered = m_powered->bonePosition(m_powered->boneIndex("Head")).y;
        ctx.check("both were knocked over (the motors don't balance it)", headLimp < 0.6f && headPowered < 0.8f,
                  "head y limp " + fmt(headLimp) + ", powered " + fmt(headPowered));
        ctx.screenshot("ragdoll_motors");
        ctx.pass();
    }
};
TB_TEST(RagdollMotors, "physics.ragdoll_motors", "Both villagers are shoved over; the powered one keeps its animated (Idle) pose, the limp one flops");

class RagdollGetUp : public Test {
    ve::GameObject* m_v = nullptr;
    ve::Ragdoll* m_rd = nullptr;
    ve::Animator* m_anim = nullptr;
    int m_stage = 0;
    float m_t0 = 0.0f;
    std::vector<glm::vec3> m_lying; ///< every bone joint's position when it went to get up
    std::vector<ve::GameObject*> m_joints;
    bool m_midShot = false;
    float maxMove() const
    {
        float d = 0.0f;
        for (size_t i = 0; i < m_joints.size(); ++i) d = std::max(d, glm::distance(m_joints[i]->transform().position(), m_lying[i]));
        return d;
    }
    void setup(Context& ctx) override
    {
        m_v = &villager(ctx, m_rd, m_anim);
        for (const auto& b : m_rd->bones) m_joints.push_back(findBelow(*m_v, b.node));
        ctx.lookAt({2.5f, 1.6f, 2.5f}, {0.0f, 0.6f, 0.5f});
    }
    void update(Context& ctx, float) override
    {
        if (!m_anim) return ctx.fail("villager has no Animator");
        switch (m_stage) {
        case 0:
            if (ctx.time() < 0.4f) return;
            m_anim->enabled = false;
            m_rd->activate({0.0f, 0.0f, 1.5f}); // tripping forwards
            m_t0 = ctx.time();
            m_stage = 1;
            return;
        case 1: {
            if (!m_rd->atRest() && ctx.time() - m_t0 < 6.0f) return;
            m_lying.clear();
            for (auto* j : m_joints) m_lying.push_back(j->transform().position());
            const glm::vec3 before = m_v->transform().position();
            m_rd->deactivate(true);
            const glm::vec3 obj = m_v->transform().position(), hips = findBelow(*m_v, "Hips")->transform().position();
            ctx.check("the object moved to below the hips", glm::length(glm::vec2(obj.x - hips.x, obj.z - hips.z)) < 0.01f && std::abs(obj.y) < 0.01f &&
                          glm::distance(obj, before) > 0.3f,
                      "object " + fmt(obj) + " (was " + fmt(before) + "), hips " + fmt(hips));
            ctx.check("no joint moved with it", maxMove() < 1e-3f, fmt(maxMove(), 5) + " m");
            m_anim->enabled = true;
            m_anim->blendFromCurrentPose(0.6f);
            m_anim->play("Idle", 0.0f);
            m_t0 = ctx.time();
            m_stage = 2;
            return;
        }
        case 2: // the next frame: still (almost) where it lay
            ctx.check("no snap when the Animator takes over", maxMove() < 0.1f, fmt(maxMove()) + " m in the first frame");
            m_stage = 3;
            return;
        default: {
            if (ctx.time() - m_t0 < 0.3f) return;
            if (!m_midShot) {
                ctx.screenshot("ragdoll_getup_mid");
                m_midShot = true;
            }
            if (ctx.time() - m_t0 < 0.8f) return;
            const float hipsY = findBelow(*m_v, "Hips")->transform().position().y, headY = findBelow(*m_v, "Head")->transform().position().y;
            ctx.check("standing in Idle after the blend", !m_anim->blendingFromPose() && hipsY > 0.85f && headY > 1.35f,
                      "hips y " + fmt(hipsY) + ", head y " + fmt(headY));
            ctx.screenshot("ragdoll_getup_done");
            ctx.pass();
        }
        }
    }
};
TB_TEST(RagdollGetUp, "anim.ragdoll_getup", "A fallen ragdoll hands back to the Animator where it lies and blends into Idle without a snap");

} // namespace
