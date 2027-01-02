// Effects on water: asking where it is, splashes on any kind of it, and the wake of a hull.
// "effects.boat" is a look rather than a check:
//   testbed --fx --size 2560x1440 --shots <dir> --test effects.boat     (TESTBED_BOAT_SPEED, TESTBED_BOAT_SPRAY=<.effect>)

#include "Probe.hpp"
#include "TestUtil.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/world/WaterInteraction.hpp>
#include <ve/world/WaterSurface.hpp>
#include <vfx/EffectPlayer.hpp>
#include <vfx/EffectSprites.hpp>
#include <vfx/Vfx.hpp>
#include <vfx/Wake.hpp>
#include <vfx/Water.hpp>
#include <vfx/WaterSim.hpp>

#include <glm/gtc/packing.hpp>

#include <cmath>
#include <cstdlib>

namespace {

using namespace tb;
using ve::Json;

/// A pass the test needs, added if the run has no effects (--fx).
template <class T>
T& pass()
{
    vfx::registerTypes();
    ve::RenderGraph& g = ve::GameObject::renderer().graph();
    if (auto* p = g.findPass<T>()) return *p;
    return g.addPass<T>();
}

vfx::Water& sea(Context& ctx, float height)
{
    vfx::registerTypes();
    vfx::Water& w = ctx.root().scene().spawn<vfx::Water>();
    w.setParent(&ctx.root(), false); // (it goes with its test: the next one has a sea of its own)
    w.transform().setPosition({0.0f, height, 0.0f});
    w.size = glm::vec2(1200.0f);
    w.deepColor = {0.012f, 0.05f, 0.06f, 1.0f};
    w.shallowColor = {0.05f, 0.16f, 0.16f, 1.0f};
    w.rebuild();
    return w;
}

/// Water that belongs to no terrain: found, hit, splashed in.
class WaterHits : public Test {
    ve::ComponentRef<vfx::EffectPlayer> m_player;
    ve::ObjectRef<vfx::Water> m_sea;
    int m_step = 0;
    float m_rings = 0.0f;

    void setup(Context& ctx) override
    {
        pass<vfx::EffectSpritePass>();
        pass<vfx::WaterSimPass>();
        m_sea = &sea(ctx, 2.0f);
        ctx.lookAt({0.0f, 5.0f, 8.0f}, {0.0f, 2.0f, 0.0f});
        const Json none = Json::array();
        ve::DataAssets::set("effects/made_by_test_hit.effect",
                            {{"duration", 2.0f}, {"loop", false}, {"controls", none},
                             {"layers", {{{"type", "Splash"}, {"name", "Rings"}, {"start", 0.0f}, {"length", 0.0f}, {"fields", {{"radius", 0.5f}, {"strength", 0.2f}}}, {"modules", none}},
                                         {{"type", "Sprites"}, {"name", "Drops"}, {"start", 0.0f}, {"length", 0.0f},
                                          {"fields", {{"burst", 50}, {"life", {20.0f, 20.0f}}, {"speed", {2.0f, 2.0f}}, {"weight", 1.0f}}},
                                          {"modules", {{{"type", "Collision"}, {"fields", {{"hit", "Die"}, {"water", true}}}}}}}}}});
        ve::DataAssets::set("effects/made_by_test.impacts", {{"water", "effects/made_by_test_hit.effect"}});
    }
    void update(Context& ctx, float) override
    {
        ve::Scene& scene = ctx.root().scene();
        auto& surface = ve::WaterSurface::ensure(scene);
        if (m_step == 0) {
            if (surface.planes().empty()) return;
            const ve::WaterSample w = ve::waterAt(scene, 3.0f, -4.0f);
            ctx.check("the sea is there", w.wet && std::abs(w.surface - 2.0f) < 1e-4f);
            ctx.check("and ends where it ends", !ve::waterAt(scene, 700.0f, 0.0f).wet);
            const auto hit = ve::waterCrossing(scene, {0.0f, 12.0f, 0.0f}, {20.0f, -8.0f, 0.0f});
            ctx.check("a shot goes in half way", hit && glm::distance(hit->point, glm::vec3(10.0f, 2.0f, 0.0f)) < 0.01f, hit ? fmt(hit->point.x, 3) : "no hit");
            ctx.check("one over it doesn't", !ve::waterCrossing(scene, {0.0f, 12.0f, 0.0f}, {20.0f, 3.0f, 0.0f}));
            ctx.check("one from below doesn't", !ve::waterCrossing(scene, {0.0f, 1.0f, 0.0f}, {0.0f, -5.0f, 0.0f}));
            vfx::waterImpact("effects/made_by_test.impacts", {0.0f, 6.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
            scene.forEach<vfx::EffectPlayer>([&](vfx::EffectPlayer& p) { m_player = &p; });
            auto* p = m_player.get();
            ctx.check("its effect plays there", p && std::abs(p->transform().position().y - 2.0f) < 1e-3f);
            m_step = 1;
            return;
        }
        for (const ve::WaterImpulse& i : surface.impulses()) m_rings = std::max(m_rings, i.push);
        if (ctx.time() < 2.5f) return;
        if (m_step == 1) {
            ctx.check("the Splash layer pushes the sea", std::abs(m_rings - 0.2f) < 1e-4f, fmt(m_rings, 3));
            ctx.check("the drops that fell back are gone", pass<vfx::EffectSpritePass>().pool()->alive() == 0, std::to_string(pass<vfx::EffectSpritePass>().pool()->alive()));
            if (auto* p = m_player.get()) p->gameObject().destroy();
            if (auto* w = m_sea.get(scene)) w->destroy();
            m_step = 2;
            return;
        }
        if (ctx.time() < 2.8f) return;
        ctx.check("the sea goes with its object", !ve::waterAt(scene, 3.0f, -4.0f).wet);
        ctx.pass();
    }
};
TB_TEST(WaterHits, "effects.water_hits", "Water of a plane: found, shot at, splashed in; drops end on it");

/// A hull driven straight on at a steady speed: how wide its V is, in the map the water shaders read.
class WakeAngle : public Test {
    std::vector<ve::ComponentRef<vfx::WaterWake>> m_hulls;
    TextureProbe* m_probe = nullptr;
    bool m_armed = false;
    glm::vec3 m_at[2]{}; ///< where they were when the map was copied
    static constexpr float kSpeeds[2] = {2.5f, 12.0f}, kLength = 5.0f, kTime = 8.0f;

    float timeout() const override { return 40.0f; }
    void setup(Context& ctx) override
    {
        pass<vfx::WakePass>();
        sea(ctx, 0.0f);
        m_probe = &probe("Testbed wake probe", ve::RenderStage::AfterOpaque, 99,
                                [](ve::Renderer&, ve::RenderGraph& g) { return g.findPass<vfx::WakePass>()->window(0).texture; }, 8);
        for (int i = 0; i < 2; ++i) {
            auto& hull = box(ctx, "Hull", {i ? 22.0f : -22.0f, 0.0f, 50.0f}, {0.8f, 0.3f, 2.5f}, {0.8f, 0.8f, 0.8f, 1.0f}, ve::BodyType::Static, false);
            auto& wake = hull.addComponent<vfx::WaterWake>();
            wake.length = kLength;
            wake.width = 1.6f;
            m_hulls.emplace_back(&wake);
        }
    }
    void update(Context& ctx, float dt) override
    {
        // (the fast one starts further back; both arrive at z = -40 together)
        for (int i = 0; i < 2; ++i)
            if (auto* w = m_hulls[size_t(i)].get()) {
                const float z = -40.0f + kSpeeds[i] * (kTime - ctx.time());
                w->transform().setPosition({i ? 22.0f : -22.0f, 0.0f, z});
            }
        ctx.lookAt({0.0f, 30.0f, 38.0f}, {0.0f, 0.0f, 0.0f});
        (void)dt;
        if (m_armed) {
            if (m_probe->ready()) measure(ctx);
            return;
        }
        if (ctx.time() < kTime) return;
        for (int i = 0; i < 2; ++i) m_at[i] = m_hulls[size_t(i)].get()->transform().position();
        m_probe->arm();
        m_armed = true;
    }
    void measure(Context& ctx)
    {
        const auto& w = pass<vfx::WakePass>().window(0);
        const auto* px = static_cast<const uint16_t*>(m_probe->data());
        const auto at = [&](float x, float z, int c) {
            const glm::ivec2 t = glm::ivec2((glm::vec2(x, z) - w.corner) / w.size * float(m_probe->width()));
            if (t.x < 0 || t.y < 0 || t.x >= int(m_probe->width()) || t.y >= int(m_probe->height())) return 0.0f;
            return glm::unpackHalf1x16(px[(size_t(t.y) * m_probe->width() + size_t(t.x)) * 4 + size_t(c)]);
        };
        for (int i = 0; i < 2; ++i) {
            auto* hull = m_hulls[size_t(i)].get();
            const glm::vec3 p = m_at[i];
            const float want = vfx::wakeAngle(kSpeeds[i], kLength);
            ctx.check("its speed", std::abs(hull->speed() - kSpeeds[i]) < 0.4f, fmt(hull->speed()));
            // How far to the side the waves are, by their height to some power.
            const auto side = [&](float from, float to, double power) {
                double sum = 0.0, weight = 0.0;
                for (float z = from; z < to; z += 0.125f)
                    for (float x = 1.0f; x < 20.0f; x += 0.125f) {
                        const double e = std::pow(std::abs(double(at(p.x + x, p.z + z, 0))), power);
                        sum += e * x;
                        weight += e;
                    }
                return weight > 0.0 ? float(sum / weight) : 0.0f;
            };
            // The slow one: the line through the crests near and far behind it. The fast one's crests run almost along its path, one
            // every 20 m: the middle of them all over that length.
            const float angle = i == 0 ? std::atan((side(13.0f, 17.0f, 6.0) - side(5.0f, 9.0f, 6.0)) / 8.0f) : std::atan((side(26.0f, 47.0f, 2.0) - 0.5f) / 39.0f);
            ctx.check(i ? "a fast hull's V is narrow" : "a slow hull's V is Kelvin's", std::abs(glm::degrees(angle - want)) < 3.0f,
                      fmt(glm::degrees(angle)) + " degrees, " + fmt(glm::degrees(want)) + " expected");
            if (i) ctx.check("foam lies behind it", at(p.x, p.z + 10.0f, 2) > 0.2f && at(p.x + 8.0f, p.z + 10.0f, 2) < 0.05f, fmt(at(p.x, p.z + 10.0f, 2)));
        }
        ctx.check("the slow one's is 19.5 degrees", std::abs(glm::degrees(vfx::wakeAngle(1.0f, kLength)) - 19.47f) < 0.01f);
        ctx.pass();
    }
};
TB_TEST(WakeAngle, "effects.wake", "A hull's wake: the V at its true angle for its speed, foam behind it");

/// Drives a hull past, for pictures and for what it costs.
class Boat : public Test {
    ve::ObjectRef<> m_boat;
    float m_speed = 10.0f, m_wake = 0.0f, m_sim = 0.0f, m_drops = 0.0f;
    uint32_t m_alive = 0;
    int m_shot = 0;
    static constexpr float kSea = 6.0f; ///< (over the testbed's floor)

    float timeout() const override { return 60.0f; }
    void setup(Context& ctx) override
    {
        m_speed = ve::env::number("TESTBED_BOAT_SPEED", 10.0f);
        pass<vfx::EffectSpritePass>();
        pass<vfx::WaterSimPass>();
        pass<vfx::WakePass>();
        sea(ctx, kSea);
        box(ctx, "Bed", {0.0f, -0.4f, 0.0f}, {600.0f, 0.5f, 600.0f}, {0.1f, 0.1f, 0.08f, 1.0f}, ve::BodyType::Static, false);
        ve::GameObject& boat = ctx.spawn("Boat");
        const auto part = [&](glm::vec3 at, glm::vec3 half, glm::vec4 color) {
            ve::GameObject& o = box(ctx, "Part", {}, half, color, ve::BodyType::Static, false);
            o.setParent(&boat, false);
            o.transform().setLocalPosition(at);
            return &o;
        };
        part({0.0f, 0.25f, 0.6f}, {1.05f, 0.5f, 2.4f}, {0.75f, 0.75f, 0.72f, 1.0f});
        part({0.0f, 0.3f, -2.3f}, {0.74f, 0.42f, 0.74f}, {0.75f, 0.75f, 0.72f, 1.0f})->transform().setLocalRotation(glm::angleAxis(0.785f, glm::vec3(0, 1, 0)));
        part({0.0f, 1.0f, -0.2f}, {0.8f, 0.3f, 0.08f}, {0.05f, 0.07f, 0.09f, 1.0f});
        part({0.0f, 0.9f, 2.9f}, {0.25f, 0.45f, 0.25f}, {0.04f, 0.04f, 0.05f, 1.0f});
        auto& wake = boat.addComponent<vfx::WaterWake>();
        if (const char* spray = std::getenv("TESTBED_BOAT_SPRAY")) wake.spray = spray;
        m_boat = &boat;
    }
    void update(Context& ctx, float) override
    {
        ve::GameObject* boat = m_boat.get(ctx.root().scene());
        // Straight on, then a wide turn.
        const float t = ctx.time(), turnAt = 9.0f, radius = m_speed * 3.0f;
        glm::vec3 p(0.0f, kSea + 0.1f, 90.0f - m_speed * std::min(t, turnAt));
        float yaw = 0.0f;
        if (t > turnAt) {
            yaw = (t - turnAt) * m_speed / radius;
            p += glm::vec3(radius * (1.0f - std::cos(yaw)), 0.0f, -radius * std::sin(yaw));
        }
        const glm::quat turn = glm::angleAxis(-yaw, glm::vec3(0.0f, 1.0f, 0.0f));
        boat->transform().setPosition(p);
        boat->transform().setRotation(turn * glm::angleAxis(0.06f, glm::vec3(1.0f, 0.0f, 0.0f)));
        switch (m_shot) {
        case 0: ctx.lookAt(p + glm::vec3(7.0f, 5.0f, 17.0f), p + glm::vec3(0.0f, 0.0f, 3.0f)); break;
        case 1: ctx.lookAt(p + glm::vec3(5.5f, 1.3f, -6.0f), p + glm::vec3(0.0f, 0.4f, 0.5f)); break;
        case 2: ctx.lookAt(p + glm::vec3(-4.0f, 34.0f, 46.0f), p + glm::vec3(0.0f, 0.0f, 20.0f)); break;
        default: ctx.lookAt({45.0f, 36.0f, 45.0f}, {10.0f, kSea, -5.0f}); break;
        }
        ve::RenderGraph& g = ve::GameObject::renderer().graph();
        if (t > 3.0f) {
            m_wake = std::max(m_wake, pass<vfx::WakePass>().lastGpuTimeMs);
            m_sim = std::max(m_sim, pass<vfx::WaterSimPass>().lastGpuTimeMs);
            m_drops = std::max(m_drops, pass<vfx::EffectSpritePass>().lastGpuTimeMs + g.findPass<vfx::EffectSimulationPass>()->lastGpuTimeMs);
            m_alive = std::max(m_alive, pass<vfx::EffectSpritePass>().pool()->alive());
        }
        constexpr float kTimes[4] = {5.5f, 6.5f, 8.0f, 14.0f};
        if (m_shot < 4) {
            if (t >= kTimes[m_shot]) ctx.screenshot("boat" + std::to_string(m_shot++));
            return;
        }
        if (t < 14.5f) return;
        ctx.check("it left a wake", pass<vfx::WakePass>().points() > 20, "GPU ms at most: wake map " + fmt(m_wake, 2) + ", ripples " + fmt(m_sim, 2) + ", spray " + fmt(m_drops, 2) + " (" + std::to_string(m_alive) + ")");
        ctx.pass();
    }
};
TB_TEST(Boat, "effects.boat", "A hull driven over the sea: wake, spray, a turn (for a look and its cost)");

} // namespace
