// Core checks: rendering runs, bodies fall and rest, queries hit, characters
// walk, joints drive, skinned models animate.

#include "TestUtil.hpp"

#include <ve/anim/Animation.hpp>
#include <ve/assets/AssetManager.hpp>
#include <ve/assets/Model.hpp>
#include <ve/core/Time.hpp>
#include <ve/core/Window.hpp>
#include <ve/scene/Scene.hpp>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace {

using namespace tb;

// --- render -------------------------------------------------------------------------------

class RenderSmoke : public Test {
    uint64_t m_startFrame = 0;
    void setup(Context& ctx) override
    {
        box(ctx, "Red cube", {-1.5f, 0.5f, 0.0f}, glm::vec3(0.5f), {0.8f, 0.15f, 0.1f, 1.0f}, ve::BodyType::Static);
        box(ctx, "Blue cube", {1.5f, 0.5f, 0.0f}, glm::vec3(0.5f), {0.1f, 0.3f, 0.85f, 1.0f}, ve::BodyType::Static);
        ctx.lookAt({0.0f, 2.5f, 6.0f}, {0.0f, 0.5f, 0.0f});
        m_startFrame = ve::GameObject::time().frameCount;
    }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() == 5) ctx.screenshot("cubes");
        if (ctx.frame() < 10) return;
        const uint64_t frames = ve::GameObject::time().frameCount - m_startFrame;
        ctx.finish(ctx.check("frames render", frames >= 10, std::to_string(frames) + " frames"));
    }
};
TB_TEST(RenderSmoke, "render.smoke", "Two cubes render for 10 frames");

// A driver's compile time grows faster than a program's size, and loading
// waits for it: river.frag's ray tracing variant, with four copies of
// veEvaluateLighting inlined (95 ray queries), took NVIDIA's minutes, which
// looked like a hang. Counted in the SPIR-V: no GPU needed, and a warm
// pipeline cache can't hide it.
class ShaderSize : public Test {
    static constexpr int kMaxRayQueries = 60; // (water.frag, the most in use: 49)
    static constexpr int kMaxLoops = 300;     // (water.frag's ray tracing variant: 231)
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        constexpr uint32_t kMagic = 0x07230203, kOpLoopMerge = 246, kOpRayQueryInitialize = 4473;
        int programs = 0;
        std::string tooBig;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(ve::executableDirectory() / "shaders", ec)) {
            if (entry.path().extension() != ".spv") continue;
            std::ifstream in(entry.path(), std::ios::binary);
            const std::vector<char> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
            std::vector<uint32_t> words(bytes.size() / 4);
            std::memcpy(words.data(), bytes.data(), words.size() * 4);
            if (words.size() < 5 || words[0] != kMagic) continue;
            ++programs;
            int rays = 0, loops = 0;
            // (After the 5-word header, each instruction starts with its length in words << 16 | opcode.)
            for (size_t i = 5; i < words.size() && (words[i] >> 16) > 0; i += words[i] >> 16) {
                const uint32_t op = words[i] & 0xffffu;
                rays += op == kOpRayQueryInitialize;
                loops += op == kOpLoopMerge;
            }
            if (rays > kMaxRayQueries || loops > kMaxLoops)
                tooBig += (tooBig.empty() ? "" : ", ") + entry.path().filename().string() + " (" + std::to_string(rays) + " ray queries, " +
                          std::to_string(loops) + " loops)";
        }
        ctx.check("shaders found", programs > 0, std::to_string(programs) + " programs");
        ctx.check("none too big to compile quickly", tooBig.empty(), tooBig.empty() ? "within the limits" : tooBig + ": call veEvaluateLighting once (river.frag shows how)");
        ctx.pass();
    }
};
TB_TEST(ShaderSize, "render.shader_size", "No shader inlines so much that drivers take minutes to compile it");

// --- physics --------------------------------------------------------------------------------

class FallingBox : public Test {
    ve::GameObject* m_box = nullptr;
    void setup(Context& ctx) override
    {
        m_box = &box(ctx, "Crate", {0.0f, 3.0f, 0.0f}, glm::vec3(0.5f), {0.75f, 0.55f, 0.3f, 1.0f});
        ctx.lookAt({0.0f, 2.0f, 6.0f}, {0.0f, 1.0f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 3.0f) return;
        const float y = m_box->transform().position().y;
        const auto* rb = m_box->getComponent<ve::Rigidbody>();
        ctx.check("rests on the ground", std::abs(y - 0.5f) < 0.03f, "centre y " + fmt(y) + " (Jolt allows ~2 cm penetration)");
        ctx.check("still", glm::length(rb->linearVelocity()) < 0.05f, "speed " + fmt(glm::length(rb->linearVelocity())));
        ctx.pass();
    }
};
TB_TEST(FallingBox, "physics.falling_box", "A crate dropped from 3 m comes to rest on the ground");

class Raycast : public Test {
    void setup(Context& ctx) override { box(ctx, "Target", {0.0f, 1.0f, -3.0f}, glm::vec3(0.5f), {0.2f, 0.7f, 0.3f, 1.0f}, ve::BodyType::Static); }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() < 2) return;
        const auto down = ve::GameObject::physics().raycast({0.0f, 5.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 20.0f);
        ctx.check("down hits the ground", down && std::abs(down->point.y) < 1e-3f && down->surface == "Ground",
                  down ? "y " + fmt(down->point.y) + ", surface '" + down->surface + "'" : "no hit");
        const auto ahead = ve::GameObject::physics().raycast({0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, 20.0f);
        ctx.check("forward hits the box face", ahead && std::abs(ahead->distance - 2.5f) < 1e-3f && ahead->gameObject &&
                                                   ahead->gameObject->name() == "Target",
                  ahead ? "distance " + fmt(ahead->distance) : "no hit");
        ctx.pass();
    }
};
TB_TEST(Raycast, "physics.raycast", "Rays hit the ground and a box at the right distance");

class CharacterWalk : public Test {
    ve::CharacterController* m_cc = nullptr;
    void setup(Context& ctx) override
    {
        ve::GameObject& c = ctx.spawn("Walker");
        c.transform().setPosition({0.0f, 0.0f, 0.0f});
        m_cc = &c.addComponent<ve::CharacterController>();
        ctx.lookAt({4.0f, 3.0f, 6.0f}, {0.0f, 1.0f, -2.0f});
    }
    void fixedUpdate(Context&, float dt) override { m_cc->move({0.0f, 0.0f, -2.0f}, dt); }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 2.0f) return;
        const glm::vec3 p = m_cc->gameObject().transform().position();
        ctx.check("walked ~4 m", p.z < -3.5f && p.z > -4.5f, "position " + fmt(p));
        ctx.check("grounded", m_cc->grounded());
        ctx.pass();
    }
};
TB_TEST(CharacterWalk, "physics.character_walk", "A character walks 2 m/s for 2 s on flat ground");

class HingeMotor : public Test {
    ve::HingeJoint* m_hinge = nullptr;
    void setup(Context& ctx) override
    {
        ve::GameObject& door = box(ctx, "Door", {0.5f, 1.05f, 0.0f}, {0.5f, 1.0f, 0.05f}, {0.5f, 0.35f, 0.2f, 1.0f});
        m_hinge = &door.addComponent<ve::HingeJoint>();
        m_hinge->anchor = {-0.5f, 0.0f, 0.0f};
        m_hinge->axis = {0.0f, 1.0f, 0.0f};
        m_hinge->motor = ve::Joint::Motor::Position;
        m_hinge->motorTarget = 90.0f;
        ctx.lookAt({2.0f, 2.5f, 4.0f}, {0.0f, 1.0f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 3.0f) return;
        ctx.check("door swung to 90 degrees", std::abs(std::abs(m_hinge->angle()) - 90.0f) < 3.0f, fmt(m_hinge->angle(), 1));
        ctx.pass();
    }
};
TB_TEST(HingeMotor, "physics.hinge_motor", "A position motor swings a hinged door to 90 degrees");

// --- animation ------------------------------------------------------------------------------

class SkinnedWalk : public Test {
    ve::Animator* m_anim = nullptr;
    ve::GameObject* m_leg = nullptr;
    glm::quat m_first{1, 0, 0, 0};
    float m_maxAngle = 0.0f;
    void setup(Context& ctx) override
    {
        auto model = ve::GameObject::assets().loadModel("models/villager.gltf");
        ve::GameObject& v = ctx.root().scene().instantiate(*model, &ctx.root());
        m_anim = v.getComponent<ve::Animator>();
        m_leg = findBelow(v, "UpperLeg.L");
        if (m_anim) m_anim->play("Walk", 0.0f);
        ctx.lookAt({2.0f, 1.5f, 3.0f}, {0.0f, 0.9f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() == 1 && !ctx.check("animator and leg joint", m_anim && m_leg)) return ctx.fail("model not set up");
        const glm::quat q = m_leg->transform().localRotation();
        if (ctx.frame() == 1) m_first = q;
        m_maxAngle = std::max(m_maxAngle, glm::degrees(2.0f * std::acos(std::min(1.0f, std::abs(glm::dot(q, m_first))))));
        if (ctx.time() < 1.5f) return;
        ctx.check("plays Walk", m_anim->current() == "Walk", m_anim->current());
        ctx.check("the leg swings", m_maxAngle > 10.0f, fmt(m_maxAngle, 1) + " degrees");
        ctx.pass();
    }
};
TB_TEST(SkinnedWalk, "anim.skinned_walk", "The villager plays Walk and its legs swing");

} // namespace
