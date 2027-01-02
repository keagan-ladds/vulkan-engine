// Particle emitters placed by a scene file (vfx::ParticleEmitter as a scene
// type): their settings are read and written back, and one with `prewarm`
// has its smoke standing when the scene starts. What of particles and fires is
// drawn: only what the camera sees. And how effects give way when there are too
// many of them.

#include "TestUtil.hpp"

#include <ve/app/VideoSettings.hpp>
#include <ve/render/Mesh.hpp>
#include <ve/render/Primitives.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <vfx/EffectBudget.hpp>
#include <vfx/EffectSprites.hpp>
#include <vfx/Fire.hpp>
#include <vfx/Particles.hpp>
#include <vfx/Vfx.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace {

using namespace tb;

template <class T>
T& passOf()
{
    ve::RenderGraph& g = ve::GameObject::renderer().graph();
    if (T* p = g.findPass<T>()) return *p;
    return g.addPass<T>(); // (stays when the test ends; it costs nothing while nothing plays)
}

class EmitterFromScene : public Test {
    vfx::ParticleEmitter* m_smoke = nullptr; ///< runs 20 s ahead
    vfx::ParticleEmitter* m_cold = nullptr;  ///< the same without `prewarm`
    int m_frame = 0;

    void setup(Context& ctx) override
    {
        vfx::registerTypes(); // (the testbed runs without the effects)
        passOf<vfx::EffectSpritePass>();
        const auto emitter = [](const char* id, const char* name, float x, float prewarm) {
            return ve::Json{{"id", id}, {"type", "GameObject"}, {"name", name}, {"position", {x, 0.0f, 0.0f}},
                            {"components", {{{"type", "ParticleEmitter"}, {"fields", {
                                {"rate", 5.0f}, {"maxParticles", 200}, {"prewarm", prewarm}, {"lifetimeMin", 10.0f}, {"lifetimeMax", 10.0f},
                                {"velocity", {0.0f, 1.0f, 0.0f}}, {"velocityRandom", {0.0f, 0.0f, 0.0f}}, {"gravity", {0.0f, 0.0f, 0.0f}},
                                {"drag", 0.0f}, {"windInfluence", 0.0f}, {"sizeStart", 0.5f}, {"sizeEnd", 2.0f},
                                {"colorStart", {0.1f, 0.1f, 0.1f, 0.6f}}, {"sprite", "Smoke"}}}}}}};
        };
        const ve::Json scene{{"version", 1}, {"objects", {emitter("00000000e0000001", "Smoke", 0.0f, 20.0f), emitter("00000000e0000002", "Cold", 4.0f, 0.0f)}}};
        for (ve::GameObject* o : ve::SceneSerializer::loadJson(ctx.root().scene(), scene)) {
            o->transform().setParent(&ctx.root().transform());
            (o->name() == "Smoke" ? m_smoke : m_cold) = o->getComponent<vfx::ParticleEmitter>();
        }
        ctx.lookAt({2.0f, 18.0f, 1.0f}, {2.0f, 16.0f, -10.0f}); // (nothing of it in view)
    }
    void update(Context& ctx, float) override
    {
        if (!m_smoke || !m_cold) return ctx.fail("the scene's emitters didn't load");
        if (++m_frame < 3) return;
        if (m_frame > 3) {
            // The column reaches 10 m: look at its top half only.
            if (m_frame == 4) ctx.lookAt({0.0f, 12.5f, 8.0f}, {0.0f, 12.5f, 0.0f});
            if (m_frame < 20) return;
            const uint32_t seen = passOf<vfx::EffectSpritePass>().pool()->drawn();
            ctx.check("up to 10 m", seen >= 5 && seen < m_smoke->alive(), std::to_string(seen) + " puffs near the top");
            return ctx.pass();
        }
        const vfx::ParticleSettings& s = m_smoke->settings;
        ctx.check("the settings are the file's", s.rate == 5.0f && s.maxParticles == 200u && s.sizeEnd == 2.0f && s.colorStart.a == 0.6f &&
                                                     s.sprite == vfx::ParticleSettings::Sprite::Smoke);
        // 5 a second living 10 s: 50 stand in a column from the ground to 10 m.
        const uint32_t n = m_smoke->alive();
        ctx.check("the smoke already stands", n >= 45 && n <= 55, std::to_string(n) + " puffs");
        ctx.check("without prewarm it starts empty", m_cold->alive() < 5, std::to_string(m_cold->alive()) + " puffs");
    }
};
TB_TEST(EmitterFromScene, "world.scene_emitter", "Particle emitters from a scene file: settings, and smoke that already stands when the scene starts");

/// EffectSpritePass and FirePass leave out what the camera can't see: counted for particles and fires put before it, behind
/// it and across the edge of the picture.
class EffectsInView : public Test {
    static constexpr uint32_t kCrowd = 40000;
    vfx::EffectSpritePass* m_particles = nullptr;
    vfx::FirePass* m_flames = nullptr;
    bool m_particlesOn = false, m_flamesOn = false; ///< before the test
    vfx::ParticleEmitter* m_emitter = nullptr;
    vfx::ParticleEmitter* m_crowd = nullptr;
    vfx::Fire* m_fire = nullptr;
    size_t m_step = 0;
    int m_wait = 0;
    bool m_hidden = false;
    float m_edge = 0.0f; ///< x of the picture's right edge, 20 m off

    /// One thing to look at, 20 m off.
    struct Step {
        const char* what;
        float x, z;      ///< its place; x from the picture's right edge if `edge`
        bool edge;
        float size;      ///< a particle's (m)
        bool streak;     ///< 20 m long, across the picture
        float fire;      ///< > 0: a fire this high (m) instead of particles
        uint32_t drawn;
    };
    static constexpr Step kSteps[] = {
        {"particles in front are drawn", 0.0f, -20.0f, false, 0.5f, false, 0.0f, 10},
        {"behind the camera they aren't", 0.0f, 20.0f, false, 0.5f, false, 0.0f, 0},
        {"nor beside the picture", 3.0f, -20.0f, true, 0.5f, false, 0.0f, 0},
        {"a big one beside it that reaches in is", 3.0f, -20.0f, true, 4.0f, false, 0.0f, 10},
        {"and a streak that does", 3.0f, -20.0f, true, 0.5f, true, 0.0f, 10},
        {"a fire in front is drawn", 0.0f, -20.0f, false, 0.0f, false, 2.0f, 1},
        {"behind the camera it isn't", 0.0f, 20.0f, false, 0.0f, false, 2.0f, 0},
        {"nor beside the picture", 8.0f, -20.0f, true, 0.0f, false, 2.0f, 0},
        {"a big one beside it that reaches in is", 8.0f, -20.0f, true, 0.0f, false, 16.0f, 1},
    };

    template <class T>
    static T* pass(bool& before)
    {
        ve::RenderGraph& g = ve::GameObject::renderer().graph();
        T* p = g.findPass<T>();
        before = p && p->enabled;
        if (!p) p = &g.addPass<T>(); // (stays, switched off, when the test ends)
        p->enabled = true;
        return p;
    }
    static vfx::ParticleEmitter& emitter(ve::GameObject& o, uint32_t most)
    {
        auto& e = o.addComponent<vfx::ParticleEmitter>();
        e.emitting = false;
        e.settings.maxParticles = most;
        e.settings.lifetimeMin = e.settings.lifetimeMax = 1000.0f;
        e.settings.velocity = e.settings.velocityRandom = glm::vec3(0.0f);
        e.settings.sizeRandom = 0.0f;
        return e;
    }
    void place(const Step& s)
    {
        const glm::vec3 at((s.edge ? m_edge : 0.0f) + s.x, 0.0f, s.z);
        m_emitter->clear();
        m_fire->height = s.fire;
        m_fire->radius = s.fire * 0.4f;
        m_fire->transform().setPosition(at);
        if (s.fire > 0.0f) return;
        vfx::ParticleSettings& p = m_emitter->settings;
        m_emitter->transform().setPosition(at);
        p.sizeStart = p.sizeEnd = s.size;
        p.stretchWithVelocity = s.streak;
        p.stretch = 20.0f;
        p.velocity = {s.streak ? 1.0f : 0.0f, 0.0f, 0.0f};
        m_emitter->burst(10);
    }
    void setup(Context& ctx) override
    {
        m_particles = pass<vfx::EffectSpritePass>(m_particlesOn);
        m_flames = pass<vfx::FirePass>(m_flamesOn);
        m_emitter = &emitter(ctx.spawn("Particles"), 10);
        m_crowd = &emitter(ctx.spawn("Crowd"), kCrowd);
        m_fire = &ctx.spawn("Fire").addComponent<vfx::Fire>();
        m_fire->height = 0.0f;
        m_fire->windInfluence = 0.0f;
        ctx.lookAt({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -10.0f});
    }
    ~EffectsInView() override
    {
        if (m_particles) m_particles->enabled = true;
        if (m_flames) m_flames->enabled = m_flamesOn;
    }
    void update(Context& ctx, float) override
    {
        if (++m_wait < 8) return; // (the camera's place, and the GPU's count of some frames ago)
        m_wait = 0;
        if (m_edge == 0.0f) {
            m_edge = 20.0f / std::abs(ve::GameObject::renderer().frameData().camera.proj[0][0]);
            return place(kSteps[0]);
        }
        if (m_step < std::size(kSteps)) {
            const Step& s = kSteps[m_step];
            const uint32_t n = s.fire > 0.0f ? m_flames->drawn() : m_particles->pool()->drawn();
            ctx.check(s.what, n == s.drawn, std::to_string(n) + " drawn");
            if (++m_step < std::size(kSteps)) return place(kSteps[m_step]);
            // Very many far behind the camera: they must not take the place of those in front.
            place(kSteps[0]);
            m_crowd->transform().setPosition({0.0f, 0.0f, 100.0f});
            m_crowd->burst(kCrowd);
            return;
        }
        if (m_hidden) {
            ctx.check("those of an object that is switched off are hidden", m_particles->pool()->drawn() == 0, std::to_string(m_particles->pool()->drawn()) + " drawn");
            return ctx.pass();
        }
        ctx.check("a crowd behind the camera doesn't take their place", m_crowd->alive() == kCrowd && m_particles->pool()->drawn() == 10, std::to_string(m_particles->pool()->drawn()) + " drawn");
        m_hidden = true;
        m_emitter->gameObject().setActive(false);
    }
};
TB_TEST(EffectsInView, "render.effects_in_view", "Particles and fires out of the camera's view aren't drawn; those that reach into it are");

/// Rain (ParticleEmitter::settings.collide) ends on a roof: in the dry under it nothing falls, beside it it does.
class RainStopsAtRoofs : public Test {
    void setup(Context& ctx) override
    {
        passOf<vfx::EffectSpritePass>();
        ve::Renderer& r = ve::GameObject::renderer();
        ve::GameObject& roof = ctx.spawn("Roof");
        roof.transform().setPosition({0.0f, 5.0f, 0.0f});
        roof.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(glm::vec3(16.0f, 0.3f, 16.0f))), r.createStandardMaterial());
        ve::GameObject& rain = ctx.spawn("Rain");
        rain.transform().setPosition({0.0f, 9.0f, 0.0f});
        auto& e = rain.addComponent<vfx::ParticleEmitter>();
        vfx::ParticleSettings& s = e.settings;
        s.rate = 2000.0f;
        s.maxParticles = 4000;
        s.lifetimeMin = s.lifetimeMax = 1.0f;
        s.spawnBox = {3.0f, 0.2f, 3.0f};
        s.velocity = {0.0f, -12.0f, 0.0f};
        s.velocityRandom = glm::vec3(0.0f);
        s.sizeStart = s.sizeEnd = 0.02f;
        s.sizeRandom = 0.0f;
        s.collide = true;
        m_rain = &e;
        // Under the roof, looking down: the roof and what falls on it are out of view.
        ctx.lookAt({0.0f, 1.5f, 12.0f}, {0.0f, -3.5f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < (m_moved ? 3.0f : 1.5f)) return;
        const uint32_t seen = passOf<vfx::EffectSpritePass>().pool()->drawn();
        if (!m_moved) {
            ctx.check("none under the roof", seen == 0 && m_rain->alive() > 1000, std::to_string(seen) + " in view");
            m_moved = true;
            m_rain->transform().setPosition({0.0f, 9.0f, -14.0f}); // beside it
            return;
        }
        ctx.check("beside it they fall", seen > 200, std::to_string(seen) + " in view");
        ctx.pass();
    }
    vfx::ParticleEmitter* m_rain = nullptr;
    bool m_moved = false;
};
TB_TEST(RainStopsAtRoofs, "effects.rain_roof", "Particles that collide end on a roof the camera doesn't see them hit");

/// The budget for effects: what gives way first, and that it all comes back.
class EffectsBudget : public Test {
    vfx::EffectBudgetPass* m_pass = nullptr;
    ve::EffectsQuality m_before = ve::EffectsQuality::High;
    void setup(Context& ctx) override
    {
        m_pass = &passOf<vfx::EffectBudgetPass>();
        m_before = ve::GameObject::renderer().settings().effectsQuality;
        quality(ve::EffectsQuality::High);
        ctx.lookAt({0.0f, 0.0f, 5.0f}, {0.0f, 0.0f, 0.0f});
    }
    ~EffectsBudget() override
    {
        quality(m_before);
        if (m_pass) ve::GameObject::renderer().graph().removePass(*m_pass); // (other tests play without limits)
    }
    static void quality(ve::EffectsQuality q)
    {
        ve::RendererSettings s = ve::GameObject::renderer().settings();
        s.effectsQuality = q;
        ve::applyRendererSettings(ve::GameObject::renderer(), s);
    }
    void run(float ms, float seconds)
    {
        for (float t = 0.0f; t < seconds; t += 0.02f) m_pass->measure(ms, 0.02f);
    }
    void update(Context& ctx, float) override
    {
        const vfx::EffectLimits& l = vfx::effectLimits();
        run(0.0f, 20.0f);
        ctx.check("with room to spare all of it plays", m_pass->level() == 1.0f && l.samples == 96 && l.live && l.volumes == 16 && l.particles == 1.0f && l.close == 1.0f);
        run(4.2f, 1.5f);
        ctx.check("a little too much: coarser smoke first", m_pass->level() < 1.0f && l.samples < 96 && l.live && l.volumes == 16 && l.particles == 1.0f,
                  std::to_string(l.samples) + " samples");
        for (int i = 0; i < 400 && l.live; ++i) run(6.0f, 0.02f);
        ctx.check("then no new live smoke, and every particle still", !l.live && l.close == 1.0f && l.volumes == 16);
        for (int i = 0; i < 400 && l.particles > 0.6f; ++i) run(6.0f, 0.02f);
        ctx.check("then fewer particles far off", l.share(100.0f) <= 0.6f && l.share(0.0f) == 1.0f && l.volumes > 8);
        run(40.0f, 5.0f);
        ctx.check("much too much: particles only", m_pass->level() == 0.0f && l.volumes == 0 && l.share(0.0f) >= 0.5f && l.share(100.0f) > 0.0f);
        run(3.5f, 5.0f);
        ctx.check("near the limit it holds still", m_pass->level() == 0.0f);
        run(0.5f, 20.0f);
        ctx.check("and it all comes back", m_pass->level() == 1.0f && l.volumes == 16 && l.live);
        quality(ve::EffectsQuality::Low);
        run(0.0f, 0.1f);
        ctx.check("low quality: less to begin with, recordings only", l.samples == 40 && !l.live && l.volumes == 4 && l.particles < 0.5f);
        ctx.pass();
    }
};
TB_TEST(EffectsBudget, "effects.budget", "EffectBudgetPass: what gives way first when effects cost too much, and how it comes back");

} // namespace
