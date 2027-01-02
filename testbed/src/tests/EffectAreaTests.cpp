// Areas: strengths over the ground that a game fills, an effect played all over them, and how they change the ground.
// "effects.area_look" is a look rather than a check:
//   testbed --fx --size 2560x1440 --shots <dir> --test effects.area_look
//   (TESTBED_AREA_EFFECT=<.effect>, TESTBED_AREA_KIND=fire|gas|frost, TESTBED_AREA_FRONT=<metres>)

#include "Probe.hpp"
#include "TestUtil.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/world/Grass.hpp>
#include <ve/world/Terrain.hpp>
#include <vfx/Area.hpp>
#include <vfx/EffectSprites.hpp>
#include <vfx/Vfx.hpp>

#include <glm/gtc/packing.hpp>

#include <cmath>
#include <cstdlib>

namespace {

using namespace tb;
using ve::Json;

template <class T>
T& pass()
{
    vfx::registerTypes();
    ve::RenderGraph& g = ve::GameObject::renderer().graph();
    if (auto* p = g.findPass<T>()) return *p;
    return g.addPass<T>();
}

TextureProbe& colorProbe()
{
    return probe("Testbed area probe", ve::RenderStage::AfterOpaque, 1000, [](ve::Renderer& r, ve::RenderGraph&) { return r.sceneColor(); }, 8);
}

glm::vec4 rgba16f(const TextureProbe& p, uint32_t x, uint32_t y)
{
    const auto* px = static_cast<const uint16_t*>(p.data()) + (size_t(y) * p.width() + x) * 4;
    return {glm::unpackHalf1x16(px[0]), glm::unpackHalf1x16(px[1]), glm::unpackHalf1x16(px[2]), glm::unpackHalf1x16(px[3])};
}

ve::Terrain& field(Context& ctx, float size)
{
    auto& ground = ctx.spawn<ve::Terrain>();
    ground.setName("Terrain");
    ground.size = size;
    ground.cellSize = 2.0f;
    ground.borderHeight = 0.0f;
    return ground;
}

ve::GrassPass& grass(ve::Terrain& ground, const char* name, float reach, float spacing)
{
    ve::GrassDesc d;
    d.name = name;
    d.boundsMin = glm::vec2(-reach);
    d.boundsMax = glm::vec2(reach);
    d.height = [&ground](glm::vec2 at) { return ground.height(at.x, at.y); };
    d.spacing = spacing;
    d.minHeight = 0.5f;
    d.maxHeight = 0.9f;
    d.lods = {{ve::GrassDesc::cardMeshCrossed(3, 0.8f), nullptr, 400.0f, {}}};
    return ve::GameObject::renderer().graph().addPass<ve::GrassPass>(std::move(d));
}

/// The data: what is set is there, what is 0 takes no room.
class AreaData : public Test {
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        vfx::Area a;
        ctx.check("nothing at first", a.empty() && a.get({5, 5}) == 0.0f && a.chunks() == 0);
        a.set({-1, -17}, 0.5f);
        a.set({1000000, 3}, 1.0f);
        ctx.check("set, far apart and below zero", std::abs(a.get({-1, -17}) - 0.5f) < 0.005f && a.get({1000000, 3}) == 1.0f && a.cells() == 2 && a.chunks() == 2);
        ctx.check("and only there", a.get({-1, -16}) == 0.0f && a.get({0, -17}) == 0.0f);
        const uint32_t v = a.version();
        a.set({1000000, 3}, 1.0f);
        ctx.check("the same again is no change", a.version() == v);
        a.set({1000000, 3}, 0.0f);
        ctx.check("0 takes no room", a.version() != v && a.cells() == 1 && a.chunks() == 1);
        a.clear();
        a.fill({0.0f, 0.0f}, 10.0f, 1.0f);
        ctx.check("a circle has its area", std::abs(float(a.cells()) - 314.0f) < 12.0f, std::to_string(a.cells()));
        size_t seen = 0;
        bool right = true;
        a.forEach([&](glm::ivec2 c, float s) { ++seen; right &= s == 1.0f && glm::length(glm::vec2(c) + 0.5f) <= 10.0f; });
        ctx.check("all of them are gone through", seen == a.cells() && right);
        ctx.check("a place is in its cell", vfx::Area::cellAt({-0.2f, 9.0f, 3.7f}) == glm::ivec2(-1, 3));
        ctx.pass();
    }
};
TB_TEST(AreaData, "effects.area", "Area: strengths over the ground, kept only where they aren't 0");

/// An effect over an area: where its particles are, its limits, its end.
class AreaPlays : public Test {
    ve::ComponentRef<vfx::AreaEffect> m_area;
    int m_step = 0;
    uint32_t m_small = 0;
    float m_since = 0.0f;
    int m_lights = 0;

    float timeout() const override { return 60.0f; }
    void setup(Context& ctx) override
    {
        pass<vfx::EffectSpritePass>();
        const Json none = Json::array();
        ve::DataAssets::set("effects/made_by_test_area.effect",
                            {{"duration", 2.0f}, {"loop", true}, {"controls", none},
                             {"layers", {{{"type", "Sprites"}, {"name", "Dots"}, {"start", 0.0f}, {"length", 2.0f},
                                          {"fields", {{"burst", 0}, {"rate", 4.0f}, {"life", {1.0f, 1.0f}}, {"speed", {0.0f, 0.0f}}, {"size", {0.1f, 0.1f}}}}, {"modules", none}},
                                         {{"type", "Light"}, {"name", "Lamp"}, {"start", 0.0f}, {"length", 2.0f}, {"fields", {{"range", 4.0f}}}, {"modules", none}}}}});
        ve::GameObject& o = ctx.spawn("Area");
        auto& a = o.addComponent<vfx::AreaEffect>();
        a.effect = "effects/made_by_test_area.effect";
        a.spacing = 1.0f;
        a.most = 4000;
        a.spots = 3;
        a.area.fill({0.0f, 0.0f}, 5.0f, 1.0f);
        m_area = &a;
        ctx.lookAt({0.0f, 14.0f, 14.0f}, {0.0f, 0.0f, 0.0f});
    }
    int lights(Context& ctx)
    {
        int n = 0;
        ctx.root().scene().forEachActive<ve::PointLight>([&](ve::PointLight& l) { n += l.gameObject().name() == "Effect light" ? 1 : 0; });
        return n;
    }
    void update(Context& ctx, float dt) override
    {
        auto& pool = *pass<vfx::EffectSpritePass>().pool();
        vfx::AreaEffect& a = *m_area.get();
        m_since += dt;
        m_lights = std::max(m_lights, lights(ctx));
        switch (m_step) {
        case 0:
            if (m_since < 3.0f) return;
            m_small = pool.alive();
            ctx.screenshot("circle");
            // 78 square metres, 4 a second each, for a second. (The rings of distance overlap where one fades into the next.)
            ctx.check("as many as the area is large", m_small > 260 && m_small < 370, std::to_string(m_small) + " of 314");
            a.area.fill({0.0f, 0.0f}, 5.0f, 0.5f);
            break;
        case 1:
            if (m_since < 3.0f) return;
            ctx.check("half as strong, half as many", pool.alive() > m_small * 0.4f && pool.alive() < m_small * 0.6f, std::to_string(pool.alive()));
            a.area.fill({0.0f, 0.0f}, 60.0f, 1.0f);
            break;
        case 2:
            if (m_since < 3.0f) return;
            ctx.check("never more than its most", pool.alive() <= 4000 && pool.alive() > 1000, std::to_string(pool.alive()) + " for 45000");
            ctx.check("lights only at some places", a.playing() <= 3 + 3 && m_lights >= 2 && m_lights <= 6, std::to_string(m_lights));
            a.area.clear();
            break;
        default:
            if (m_since < 3.0f) return;
            ctx.check("it ends with its area", pool.alive() == 0 && lights(ctx) == 0 && a.playing() == 0, std::to_string(pool.alive()) + ", " + std::to_string(lights(ctx)) + " lights");
            ctx.pass();
            return;
        }
        ++m_step;
        m_since = 0.0f;
    }
};
TB_TEST(AreaPlays, "effects.area_plays", "AreaEffect: particles by the area's size and strength, within its limits, over when it is cleared");

/// How the ground and the grass on it look where an area is.
class AreaGround : public Test {
    ve::GrassPass* m_grass = nullptr;
    ve::ComponentRef<vfx::AreaEffect> m_area;
    TextureProbe* m_probe = nullptr;
    glm::vec3 m_seen[4]{};
    int m_shot = 0, m_wait = 0;
    bool m_armed = false;

    float timeout() const override { return 60.0f; }
    void setup(Context& ctx) override
    {
        pass<vfx::GroundLookPass>();
        ve::Terrain& ground = field(ctx, 128.0f);
        m_grass = &grass(ground, "Area grass", 20.0f, 0.35f);
        auto& a = ctx.spawn("Area").addComponent<vfx::AreaEffect>();
        a.tint = {0.02f, 0.02f, 0.02f, 1.0f};
        m_area = &a;
        m_probe = &colorProbe();
        const float up = ground.height(0.0f, 0.0f);
        ctx.lookAt({0.0f, up + 9.0f, 0.1f}, {0.0f, up, 0.0f});
    }
    ~AreaGround() override
    {
        if (m_grass) m_grass->enabled = false; // (it stays in the graph, switched off)
    }
    void update(Context& ctx, float) override
    {
        vfx::AreaEffect& a = *m_area.get();
        if (!m_armed) {
            if (ve::GameObject::renderer().compileStatus().busy() || ++m_wait < 20) return;
            m_probe->arm();
            m_armed = true;
            ctx.screenshot("ground" + std::to_string(m_shot));
            return;
        }
        if (!m_probe->ready()) return;
        int n = 0;
        for (uint32_t y = m_probe->height() * 2 / 5; y < m_probe->height() * 3 / 5; y += 2)
            for (uint32_t x = m_probe->width() * 2 / 5; x < m_probe->width() * 3 / 5; x += 2, ++n) m_seen[m_shot] += glm::vec3(rgba16f(*m_probe, x, y));
        m_seen[m_shot] /= float(n);
        m_armed = false;
        m_wait = 0;
        switch (m_shot++) {
        case 0: a.area.fill({0.0f, 0.0f}, 12.0f, 1.0f); break;             // burnt
        case 1: a.glow = {4.0f, 0.0f, 0.0f}, a.grass = 0.0f; break;        // glowing, without grass
        case 2: a.area.clear(); break;                                     // as it was
        default:
            const float was = glm::length(m_seen[0]);
            ctx.check("the ground and grass take its colour", glm::length(m_seen[1]) < 0.45f * was, fmt(glm::length(m_seen[1]), 3) + " of " + fmt(was, 3));
            ctx.check("and its glow", m_seen[2].r > m_seen[1].r + 0.1f && m_seen[2].g < 0.5f * m_seen[0].g, fmt(m_seen[2].r, 3));
            ctx.check("without it they are as they were", glm::length(m_seen[3] - m_seen[0]) < 0.06f * was, fmt(glm::length(m_seen[3] - m_seen[0]), 4));
            ctx.pass();
        }
    }
};
TB_TEST(AreaGround, "effects.area_ground", "An area's tint, glow and grass height on the terrain and its grass");

/// A front that moves over a field, for pictures and for what it costs.
class AreaLook : public Test {
    ve::GrassPass* m_grass = nullptr;
    ve::ComponentRef<vfx::AreaEffect> m_front, m_after;
    ve::Terrain* m_ground = nullptr;
    float m_length = 60.0f, m_gpu = 0.0f, m_sim = 0.0f, m_cpu = 0.0f, m_next = 0.0f;
    double m_gpuSum = 0.0, m_cpuSum = 0.0;
    int m_frames = 0;
    uint32_t m_alive = 0;
    int m_shot = 0;
    bool m_fire = true;

    float timeout() const override { return 90.0f; }
    void setup(Context& ctx) override
    {
        pass<vfx::EffectSpritePass>();
        pass<vfx::GroundLookPass>();
        m_length = ve::env::number("TESTBED_AREA_FRONT", 60.0f);
        m_ground = &field(ctx, 512.0f);
        m_grass = &grass(*m_ground, "Look grass", 120.0f, 0.3f);
        const char* kind = std::getenv("TESTBED_AREA_KIND");
        const std::string k = kind ? kind : "fire";
        m_fire = k == "fire";
        auto& front = ctx.spawn("Front").addComponent<vfx::AreaEffect>();
        if (const char* e = std::getenv("TESTBED_AREA_EFFECT")) front.effect = e;
        front.glow = m_fire ? glm::vec3(2.5f, 0.7f, 0.1f) : glm::vec3(0.0f);
        m_front = &front;
        auto& after = ctx.spawn("After").addComponent<vfx::AreaEffect>();
        after.tint = m_fire ? glm::vec4(0.012f, 0.011f, 0.01f, 0.95f) : k == "gas" ? glm::vec4(0.1f, 0.13f, 0.02f, 0.5f) : glm::vec4(0.75f, 0.85f, 0.95f, 0.8f);
        after.grass = m_fire ? 0.12f : 0.9f;
        m_after = &after;
    }
    ~AreaLook() override
    {
        if (m_grass) m_grass->enabled = false;
    }
    void update(Context& ctx, float) override
    {
        const float t = ctx.time();
        vfx::AreaEffect &front = *m_front.get(), &after = *m_after.get();
        if (t >= m_next) { // it moves towards -z, half a metre a second, its line uneven
            m_next = t + 0.25f;
            const int half = int(m_length * 0.5f);
            for (int x = -half; x < half; ++x) {
                const float line = 4.0f - t * 0.5f + 2.5f * std::sin(float(x) * 0.13f) + 1.2f * std::sin(float(x) * 0.41f + 1.0f);
                for (int z = -30; z < 40; ++z) {
                    const float behind = float(z) - line;
                    if (m_fire) {
                        front.area.set({x, z}, behind < 0.0f || behind > 4.0f ? 0.0f : 1.0f - std::abs(behind - 1.2f) / 2.8f);
                        after.area.set({x, z}, std::clamp(behind / 2.0f, 0.0f, 1.0f));
                    } else {
                        front.area.set({x, z}, std::abs(float(x)) < 9.0f && std::abs(float(z)) < 9.0f ? 1.0f : 0.0f);
                        after.area.set({x, z}, std::clamp(1.3f - glm::length(glm::vec2(float(x), float(z))) / 10.0f, 0.0f, 1.0f));
                    }
                }
            }
        }
        const float g = m_ground->height(0.0f, 0.0f);
        constexpr float kTimes[3] = {8.0f, 9.5f, 11.0f};
        switch (m_shot) {
        case 0: ctx.lookAt({5.0f, g + 1.8f, -11.0f}, {-2.0f, g + 1.2f, 4.0f}); break;
        case 1: ctx.lookAt({-9.0f, g + 4.5f, 13.0f}, {3.0f, g, -2.0f}); break;
        default: ctx.lookAt({20.0f, g + 14.0f, -48.0f}, {0.0f, g, 0.0f}); break;
        }
        if (t > 5.0f) {
            const float gpu = pass<vfx::EffectSpritePass>().lastGpuTimeMs, sim = ve::GameObject::renderer().graph().findPass<vfx::EffectSimulationPass>()->lastGpuTimeMs;
            m_gpu = std::max(m_gpu, gpu);
            m_sim = std::max(m_sim, sim);
            m_gpuSum += gpu + sim;
            m_cpu = std::max(m_cpu, front.cpuMs());
            m_cpuSum += front.cpuMs();
            ++m_frames;
            m_alive = std::max(m_alive, pass<vfx::EffectSpritePass>().pool()->alive());
        }
        if (m_shot < 3) {
            if (t >= kTimes[m_shot]) ctx.screenshot("area" + std::to_string(m_shot++));
            return;
        }
        if (t < 11.5f) return;
        ctx.check("it plays", front.effect.empty() || m_alive > 50,
                  "GPU ms: " + fmt(float(m_gpuSum / m_frames), 2) + " on average; at most draw " + fmt(m_gpu, 2) + ", simulation " + fmt(m_sim, 2) + " (" + std::to_string(m_alive) + " particles); CPU ms: " +
                      fmt(float(m_cpuSum / m_frames), 3) + " on average, at most " + fmt(m_cpu, 3));
        ctx.pass();
    }
};
TB_TEST(AreaLook, "effects.area_look", "A front that moves over a field of grass (for a look and its cost)");

} // namespace
