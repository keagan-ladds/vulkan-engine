// The effects module's simulated smoke and fire (vfx::FluidVolume): a fireball
// that swells, rises, turns to smoke and is gone; and what it costs the GPU.

#include "Probe.hpp"
#include "TestUtil.hpp"

#include <ve/core/Env.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/render/RenderGraph.hpp>
#include <vfx/FluidVolume.hpp>

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>

namespace {

using namespace tb;

/// What a probe of the volume's own picture (light, share of the scene that shows through) says.
struct Look {
    float cover = 0.0f;  ///< share of the picture the smoke and fire hide
    float height = 0.0f; ///< of their middle, from the bottom of the picture (0..1)
    float fire = 0.0f;   ///< brightest red there is
    bool finite = true;  ///< no NaN or infinity anywhere
};
Look lookOf(const TextureProbe& probe)
{
    Look l;
    const auto* px = static_cast<const uint16_t*>(probe.data());
    double cover = 0.0, height = 0.0;
    for (uint32_t y = 0; y < probe.height(); ++y)
        for (uint32_t x = 0; x < probe.width(); ++x, px += 4) {
            const glm::vec2 rg = glm::unpackHalf2x16(uint32_t(px[0]) | uint32_t(px[1]) << 16);
            const float a = glm::unpackHalf2x16(uint32_t(px[3])).x;
            if (!std::isfinite(rg.x) || !std::isfinite(a)) {
                l.finite = false;
                continue;
            }
            cover += 1.0 - a;
            height += (1.0 - a) * (1.0 - (y + 0.5) / probe.height());
            l.fire = std::max(l.fire, rg.x);
        }
    l.height = cover > 0.0 ? float(height / cover) : 0.0f;
    l.cover = float(cover / (double(probe.width()) * probe.height()));
    return l;
}

/// A barrel's worth of fuel goes up beside some crates. Run with --fx for the sky, --shots for pictures.
class Fireball : public Test {
    /// When to look at it (s after the bang).
    static constexpr float kTimes[] = {0.1f, 0.3f, 0.6f, 1.0f, 1.6f, 2.5f, 4.0f};
    static constexpr float kWarmUp = 1.0f; ///< s before the bang (the sky's history settles)
    vfx::FluidVolume* m_volume = nullptr;
    vfx::FluidVolumePass* m_pass = nullptr;
    vfx::FluidSimulationPass* m_simulation = nullptr;
    ve::PointLight* m_light = nullptr;
    TextureProbe* m_probe = nullptr;
    std::array<Look, std::size(kTimes)> m_looks{};
    size_t m_next = 0, m_read = 0;
    bool m_lit = false;
    bool m_pan = ve::env::flag("TESTBED_FLUID_PAN");
    float m_simulated = 0.0f, m_drawn = 0.0f, m_both = 0.0f; ///< dearest frame of each and of their sum (GPU ms)
    double m_sum = 0.0;
    int m_frames = 0;

    float timeout() const override { return 30.0f; }
    void setup(Context& ctx) override
    {
        ve::RenderGraph& g = ve::GameObject::renderer().graph();
        m_pass = g.findPass<vfx::FluidVolumePass>();
        if (!m_pass) m_pass = &g.addPass<vfx::FluidVolumePass>(0.5f, uint32_t(ve::env::number("TESTBED_FLUID_CELLS", 96.0f)));
        m_simulation = g.findPass<vfx::FluidSimulationPass>();
        m_pass->enabled = m_simulation->enabled = true;
        for (int i = 0; i < 5; ++i)
            box(ctx, "Crate", {-5.0f + 2.6f * float(i), 0.5f, i % 2 ? 4.5f : -3.5f}, glm::vec3(0.5f), {0.62f, 0.45f, 0.26f, 1.0f});
        ve::GameObject& o = ctx.spawn("Fireball");
        m_volume = &o.addComponent<vfx::FluidVolume>();
        ve::GameObject& lamp = ctx.spawn("Flash");
        m_light = &lamp.addComponent<ve::PointLight>();
        m_light->color = {1.0f, 0.5f, 0.18f};
        m_light->range = 40.0f;
        m_light->intensity = 0.0f;
        m_probe = &probe("Testbed fluid probe", ve::RenderStage::Transparent, 900,
                         [](ve::Renderer&, ve::RenderGraph& graph) { return graph.texture("FluidSettledA"); }, 8u);
        look(ctx);
    }
    /// A wide view. For measuring: near = the fireball fills the picture, the dearest case; pan = walking past it at 4 m/s.
    void look(Context& ctx)
    {
        const float x = m_pan && m_lit ? 4.0f * (m_volume->age() - 1.0f) : 0.0f;
        if (ve::env::flag("TESTBED_FLUID_NEAR")) ctx.lookAt({x, 1.8f, 11.0f}, {x * 0.5f, 4.0f, 0.0f});
        else ctx.lookAt({3.0f + x, 2.0f, 15.0f}, {x * 0.5f, 4.6f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        if (!m_lit) {
            if (ctx.time() < kWarmUp) return;
            m_lit = true;
            m_volume->restart();
            return;
        }
        const float age = m_volume->age();
        if (m_pan) look(ctx);
        m_light->intensity = 260.0f * std::exp(-2.2f * age) * std::min(age * 20.0f, 1.0f);
        m_light->transform().setPosition({0.0f, 2.0f + 2.0f * age, 0.0f});
        if (m_volume->running() && age > 0.15f) {
            m_simulated = std::max(m_simulated, m_simulation->lastGpuTimeMs);
            m_drawn = std::max(m_drawn, m_pass->lastGpuTimeMs);
            m_both = std::max(m_both, m_simulation->lastGpuTimeMs + m_pass->lastGpuTimeMs);
            m_sum += double(m_simulation->lastGpuTimeMs) + double(m_pass->lastGpuTimeMs);
            ++m_frames;
        }
        if (m_read < m_next && m_probe->ready()) m_looks[m_read++] = lookOf(*m_probe);
        if (m_next < std::size(kTimes) && m_read == m_next && age >= kTimes[m_next]) {
            m_probe->arm();
            ctx.screenshot("t" + fmt(kTimes[m_next++], 1));
        }
        if (m_volume->running()) return;
        bool finite = true;
        std::string covers;
        for (const Look& l : m_looks) {
            finite &= l.finite;
            covers += fmt(l.cover * 100.0f, 1) + " ";
        }
        ctx.check("every look was read", m_read == std::size(kTimes), std::to_string(m_read));
        ctx.check("nothing blew up", finite);
        ctx.check("it swells", m_looks[2].cover > m_looks[0].cover * 2.0f && m_looks[2].cover > 0.02f, "covers " + covers + "% of the picture");
        ctx.check("it rises", m_looks[4].height > m_looks[0].height + 0.1f, fmt(m_looks[0].height) + " to " + fmt(m_looks[4].height));
        ctx.check("it starts as fire", m_looks[1].fire > 2.0f, "brightest " + fmt(m_looks[1].fire, 1));
        ctx.check("it ends as smoke", m_looks[6].fire < m_looks[1].fire * 0.25f, "brightest " + fmt(m_looks[6].fire, 1));
        ctx.check("it costs something only while it runs", m_simulation->steps() > 0 && !m_volume->running(),
                  "GPU ms: simulation " + fmt(m_simulated, 2) + ", drawing " + fmt(m_drawn, 2) + ", both " + fmt(m_both, 2) + " at most; both " +
                      fmt(float(m_sum / std::max(m_frames, 1)), 2) + " on average");
        m_pass->enabled = m_simulation->enabled = false;
        ctx.pass();
    }
};
TB_TEST(Fireball, "render.fireball", "Simulated smoke and fire: a fireball swells, rises and cools into smoke");

} // namespace
