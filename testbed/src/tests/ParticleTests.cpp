// Particle emitters placed by a scene file (vfx::ParticleEmitter as a scene
// type): their settings are read and written back, and one with `prewarm`
// has its smoke standing when the scene starts. And what of particles and
// fires is drawn: only what the camera sees.

#include "TestUtil.hpp"

#include <ve/render/Renderer.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <vfx/Fire.hpp>
#include <vfx/Particles.hpp>
#include <vfx/Vfx.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace {

using namespace tb;

class EmitterFromScene : public Test {
    vfx::ParticleEmitter* m_smoke = nullptr; ///< runs 20 s ahead
    vfx::ParticleEmitter* m_cold = nullptr;  ///< the same without `prewarm`
    int m_frame = 0;

    void setup(Context& ctx) override
    {
        vfx::registerTypes(); // (the testbed runs without the effects)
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
        ctx.lookAt({2.0f, 5.0f, 16.0f}, {2.0f, 5.0f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        if (!m_smoke || !m_cold) return ctx.fail("the scene's emitters didn't load");
        if (++m_frame < 3) return;
        const vfx::ParticleSettings& s = m_smoke->settings;
        ctx.check("the settings are the file's", s.rate == 5.0f && s.maxParticles == 200u && s.sizeEnd == 2.0f && s.colorStart.a == 0.6f &&
                                                     s.sprite == vfx::ParticleSettings::Sprite::Smoke);
        // 5 a second living 10 s: 50 stand in a column from the ground to 10 m.
        float top = 0.0f;
        for (const vfx::ParticleEmitter::Particle& p : m_smoke->particles()) top = std::max(top, p.position.y);
        const size_t n = m_smoke->particles().size();
        ctx.check("the smoke already stands", n >= 45 && n <= 55 && top > 9.0f && top < 10.5f, std::to_string(n) + " puffs up to " + fmt(top, 1) + " m");
        ctx.check("without prewarm it starts empty", m_cold->particles().size() < 5, std::to_string(m_cold->particles().size()) + " puffs");
        ctx.pass();
    }
};
TB_TEST(EmitterFromScene, "world.scene_emitter", "Particle emitters from a scene file: settings, and smoke that already stands when the scene starts");

/// ParticlePass and FirePass leave out what the camera can't see: counted for particles and fires put before it, behind
/// it and across the edge of the picture.
class EffectsInView : public Test {
    static constexpr uint32_t kCrowd = 40000; ///< more than the pass can draw
    vfx::ParticlePass* m_particles = nullptr;
    vfx::FirePass* m_flames = nullptr;
    bool m_particlesOn = false, m_flamesOn = false; ///< before the test
    vfx::ParticleEmitter* m_emitter = nullptr;
    vfx::ParticleEmitter* m_crowd = nullptr;
    vfx::Fire* m_fire = nullptr;
    size_t m_step = 0;
    int m_wait = 0;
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
        m_particles = pass<vfx::ParticlePass>(m_particlesOn);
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
        if (m_particles) m_particles->enabled = m_particlesOn;
        if (m_flames) m_flames->enabled = m_flamesOn;
    }
    void update(Context& ctx, float) override
    {
        if (++m_wait < 3) return; // (the camera's place and the last step's picture)
        m_wait = 0;
        if (m_edge == 0.0f) {
            m_edge = 20.0f / std::abs(ve::GameObject::renderer().frameData().camera.proj[0][0]);
            return place(kSteps[0]);
        }
        if (m_step < std::size(kSteps)) {
            const Step& s = kSteps[m_step];
            const uint32_t n = s.fire > 0.0f ? m_flames->drawn() : m_particles->drawn();
            ctx.check(s.what, n == s.drawn, std::to_string(n) + " drawn");
            if (++m_step < std::size(kSteps)) return place(kSteps[m_step]);
            // More than fits, far behind the camera: they took the place of those in front (the farthest go first).
            place(kSteps[0]);
            m_crowd->transform().setPosition({0.0f, 0.0f, 100.0f});
            m_crowd->burst(kCrowd);
            return;
        }
        ctx.check("a crowd behind the camera doesn't take their place", m_crowd->particles().size() == kCrowd && m_particles->drawn() == 10, std::to_string(m_particles->drawn()) + " drawn");
        ctx.pass();
    }
};
TB_TEST(EffectsInView, "render.effects_in_view", "Particles and fires out of the camera's view aren't drawn; those that reach into it are");

} // namespace
