// The layers of effect files that throw things or reach beyond them
// (EffectPieces.hpp): debris, trails, shaking, events, effects in effects;
// what a game calls for impacts; and one effect for every player.

#include "TestUtil.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Process.hpp>
#include <ve/net/Network.hpp>
#include <ve/physics/Physics.hpp>
#include <vfx/EffectLayers.hpp>
#include <vfx/EffectPlayer.hpp>
#include <vfx/EffectSprites.hpp>
#include <vfx/Vfx.hpp>

#include <algorithm>
#include <cmath>

namespace {

using namespace tb;
using ve::Json;

/// The particles' pass, added if the run has no effects (--fx).
vfx::EffectSpritePass& particles()
{
    vfx::registerTypes();
    ve::RenderGraph& g = ve::GameObject::renderer().graph();
    if (auto* p = g.findPass<vfx::EffectSpritePass>()) return *p;
    return g.addPass<vfx::EffectSpritePass>();
}

Json part(const char* type, const char* name, float length, Json fields, float start = 0.0f)
{
    return {{"type", type}, {"name", name}, {"enabled", true}, {"start", start}, {"length", length}, {"fields", std::move(fields)}, {"modules", Json::array()}};
}

/// An effect file that exists only in memory.
std::string file(const std::string& name, float duration, Json layers)
{
    const std::string path = "effects/testbed_made_" + name + ".effect";
    ve::DataAssets::set(path, {{"duration", duration}, {"loop", false}, {"controls", Json::array()}, {"layers", std::move(layers)}});
    return path;
}

/// Debris flies, lands on what is there, lies still and goes; a trail follows it.
class Debris : public Test {
    ve::ComponentRef<vfx::EffectPlayer> m_player;
    float m_top = 0.0f;
    uint32_t m_bodies = 0, m_left = 0;
    int m_step = 0;

    float timeout() const override { return 20.0f; }
    void setup(Context& ctx) override
    {
        particles();
        box(ctx, "Floor", {0.0f, -0.1f, 0.0f}, {30.0f, 0.1f, 30.0f}, {0.2f, 0.2f, 0.2f, 1.0f}, ve::BodyType::Static);
        ctx.lookAt({0.0f, 3.0f, 9.0f}, {0.0f, 1.0f, 0.0f});
        const std::string path = file("debris", 1.0f,
                                      {part("Debris", "Chunks", 0.0f, {{"burst", 24}, {"life", {3.0, 3.5}}, {"speed", {3.0, 6.0}}, {"size", {0.1, 0.2}}, {"spread", 50}}),
                                       part("Trail", "Smoke", 3.0f, {{"from", "Layer"}, {"layer", "Chunks"}, {"ribbon", true}, {"rate", 30}, {"life", {0.5, 0.5}}, {"drift", 0.0}, {"rise", 0.0}})});
        m_player = vfx::play(path, {0.0f, 0.1f, 0.0f}, {.seed = 5});
    }
    void update(Context& ctx, float) override
    {
        if (m_step == 0) m_bodies = ve::GameObject::physics().bodyCount();
        m_step = std::max(m_step, 1);
        vfx::EffectPlayer* p = m_player.get();
        const auto* points = p && p->instance() ? p->instance()->points("Chunks") : nullptr;
        if (points)
            for (const auto& c : *points) m_top = std::max(m_top, c.now.y);
        if (m_step == 1 && ctx.time() > 0.6f) {
            m_step = 2;
            ctx.check("24 pieces", points && points->size() == 24);
            const vfx::SpriteEmitter* trail = p ? p->instance()->sprites("Smoke") : nullptr;
            const float each = trail ? float(trail->born) / 24.0f / p->instance()->total() : 0.0f;
            ctx.check("each leaves its trail", trail && trail->born % 24 == 0 && std::abs(each - 30.0f) < 3.0f, fmt(each, 1) + " joints a second");
            ctx.check("they are in nobody's way", ve::GameObject::physics().bodyCount() == m_bodies);
        } else if (m_step == 2 && ctx.time() > 2.8f) {
            m_step = 3;
            ctx.check("they flew", m_top > 0.8f, fmt(m_top) + " m up");
            float low = 1e9f, high = -1e9f, moving = 0.0f;
            if (points)
                for (const auto& c : *points) {
                    low = std::min(low, c.now.y);
                    high = std::max(high, c.now.y);
                    moving = std::max(moving, glm::distance(c.before, c.now));
                }
            ctx.check("and lie on the floor", low > 0.0f && high < 0.08f, fmt(low) + " to " + fmt(high));
            ctx.check("still", moving < 1e-4f, fmt(moving, 5));
        } else if (m_step == 3 && ctx.time() > 5.0f) {
            ctx.check("gone with the effect", m_player.get() == nullptr && particles().pool()->reserved() == 0);
            ctx.pass();
        }
    }
};
TB_TEST(Debris, "effects.debris", "Debris flies, lands, lies still and goes; a trail follows each piece");

/// A band goes unbroken from where something was to where it is.
class Trail : public Test {
    vfx::EffectPlayer* m_player = nullptr;
    ve::GameObject* m_mover = nullptr;
    int m_step = 0;
    float m_dark = 0.0f;

    float timeout() const override { return 20.0f; }
    void setup(Context& ctx) override
    {
        particles();
        ctx.lookAt({0.0f, 2.0f, 6.0f}, {0.0f, 2.0f, 0.0f});
        m_mover = &ctx.spawn("Mover");
        m_mover->transform().setPosition({-2.0f, 2.0f, 0.0f});
        m_player = &m_mover->addComponent<vfx::EffectPlayer>();
        m_player->effect = file("trail", 30.0f, {part("Trail", "Band", 30.0f, {{"from", "Effect"}, {"ribbon", true}, {"rate", 20}, {"offset", {0, 0, 0}}, {"life", {20, 20}},
                                                                              {"size", {0.3, 0.3}}, {"drift", 0}, {"rise", 0}, {"softness", 0}, {"color", Json::array({{0, 0, 40, 0, 1}, {1, 0, 40, 0, 1}})}})});
    }
    void update(Context& ctx, float) override
    {
        const float t = std::clamp(ctx.time() - 0.3f, 0.0f, 1.5f) / 1.5f;
        m_mover->transform().setPosition({-2.0f + 4.0f * t, 2.0f, 0.0f});
        if (m_step == 0 && ctx.time() > 2.2f) {
            m_step = 1;
            const auto* band = m_player->instance() ? m_player->instance()->sprites("Band") : nullptr;
            ctx.check("its joints", band && std::abs(float(band->born) / m_player->instance()->total() - 20.0f) < 2.0f);
            ctx.check("the GPU draws all of them but the first", particles().pool()->drawn() + 1 == particles().pool()->alive(),
                      std::to_string(particles().pool()->drawn()) + " of " + std::to_string(particles().pool()->alive()));
            ctx.pass();
        }
    }
};
TB_TEST(Trail, "effects.trail", "A band follows what moves, joint by joint");

/// Shaking is added to the camera and taken off again; events; effects in effects.
class Moments : public Test {
    std::vector<std::string> m_events;
    float m_most = 0.0f, m_far = 0.0f;
    int m_step = 0;
    std::string m_shake;

    float timeout() const override { return 20.0f; }
    void setup(Context& ctx) override
    {
        particles();
        ctx.lookAt({0.0f, 1.0f, 3.0f}, {0.0f, 1.0f, 0.0f});
        m_shake = file("shake", 0.6f, {part("Shake", "Shake", 0.5f, {{"strength", 1.0}, {"distance", {5, 20}}}), part("Event", "Bang", 0.0f, Json::object(), 0.2f)});
        const std::string outer = file("outer", 0.8f, {part("Effect file", "Inner", 0.0f, {{"effect", m_shake}}, 0.1f), part("Event", "End", 0.0f, {{"event", "over"}}, 0.7f)});
        // (One that plays itself has to end.)
        const std::string self = "effects/testbed_made_self.effect";
        file("self", 0.2f, {part("Effect file", "Me", 0.0f, {{"effect", self}}), part("Event", "Turn", 0.0f, Json::object())});
        vfx::EffectPlayer* p = vfx::play(outer, {0.0f, 1.0f, 0.0f});
        p->onEvent = [this](const std::string& e) { m_events.push_back(e); };
        vfx::EffectPlayer* q = vfx::play(self, {0.0f, 1.0f, 0.0f});
        q->onEvent = [this](const std::string& e) { m_events.push_back(e); };
    }
    void update(Context& ctx, float) override
    {
        const ve::Camera* camera = ve::GameObject::engine().scene().mainCamera();
        const float now = glm::length(camera->viewOffset) + glm::length(camera->viewTurn);
        if (m_step == 0) {
            m_most = std::max(m_most, now);
            if (ctx.time() < 1.6f) return;
            m_step = 1;
            ctx.check("the camera shakes", m_most > 0.02f, fmt(m_most, 3));
            ctx.check("and is as it was afterwards", camera->viewOffset == glm::vec3(0.0f) && camera->viewTurn == glm::vec3(0.0f));
            const auto times = [&](const char* name) { return std::count(m_events.begin(), m_events.end(), name); };
            ctx.check("events, from an effect in it too", times("Bang") == 1 && times("over") == 1);
            ctx.check("one that plays itself stops somewhere", times("Turn") == vfx::SubEffectLayer::kDeepest, std::to_string(times("Turn")));
            vfx::play(m_shake, {0.0f, 1.0f, -40.0f});
        } else {
            m_far = std::max(m_far, now);
            if (ctx.time() < 2.0f) return;
            ctx.check("nothing of one far away", m_far == 0.0f);
            ctx.pass();
        }
    }
};
TB_TEST(Moments, "effects.moments", "Shaking, events and effects in effects");

/// Which effect a surface gets.
class Impacts : public Test {
    void setup(Context& ctx) override
    {
        particles();
        const std::string wood = file("wood", 0.5f, {part("Event", "Wood", 0.0f, Json::object())}), other = file("other", 0.5f, {part("Event", "Other", 0.0f, Json::object())});
        const std::string table = "effects/testbed_made.impacts";
        ve::DataAssets::set(table, {{"surfaces", "Wood = " + wood + "; Water = "}, {"otherwise", other}});
        ve::RaycastHit hit;
        hit.point = {1.0f, 2.0f, 3.0f};
        hit.normal = {1.0f, 0.0f, 0.0f};
        hit.surface = "wood";
        const vfx::EffectPlayer* a = vfx::impact(table, hit);
        ctx.check("wood's, where it was hit", a && a->effect == wood && glm::distance(a->transform().position(), hit.point) < 1e-4f);
        ctx.check("away from it", a && glm::distance(a->transform().rotation() * glm::vec3(0.0f, 1.0f, 0.0f), hit.normal) < 1e-4f);
        hit.surface = "Stone";
        const vfx::EffectPlayer* b = vfx::impact(table, hit);
        ctx.check("any other surface's", b && b->effect == other);
        hit.surface = "Water";
        ctx.check("a surface that gets none", vfx::impact(table, hit) == nullptr);
    }
    void update(Context& ctx, float) override { ctx.pass(); }
};
TB_TEST(Impacts, "effects.impacts", "A table of surfaces and their effects");

} // namespace
