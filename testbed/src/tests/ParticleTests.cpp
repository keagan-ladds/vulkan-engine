// Particle emitters placed by a scene file (vfx::ParticleEmitter as a scene
// type): their settings are read and written back, and one with `prewarm`
// has its smoke standing when the scene starts.

#include "TestUtil.hpp"

#include <ve/scene/Scene.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <vfx/Particles.hpp>
#include <vfx/Vfx.hpp>

#include <algorithm>
#include <cmath>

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

} // namespace
