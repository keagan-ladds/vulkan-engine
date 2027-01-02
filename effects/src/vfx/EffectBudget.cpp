#include "vfx/EffectBudget.hpp"

#include "vfx/EffectSprites.hpp"
#include "vfx/EffectVolumes.hpp"

#include <ve/core/Env.hpp>
#include <ve/render/FrameData.hpp>
#include <ve/render/Renderer.hpp>

#include <glm/glm.hpp>
#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace vfx {

namespace {

const EffectLimits* s_limits = nullptr;

/// What each quality (RendererSettings::EffectsQuality) allows at most.
struct Quality {
    float ms;
    int samples;
    uint32_t volumes;
    float particles, close;
};
constexpr Quality kQualities[] = {{1.5f, 40, 4, 0.4f, 0.7f}, {2.5f, 64, 8, 0.7f, 1.0f}, {4.0f, 96, 16, 1.0f, 1.0f}, {8.0f, 128, 16, 1.0f, 1.0f}};

} // namespace

const EffectLimits& effectLimits()
{
    static const EffectLimits none;
    return s_limits ? *s_limits : none;
}

float EffectLimits::share(float away) const { return glm::mix(close, particles, std::clamp(away / 60.0f, 0.0f, 1.0f)); }

EffectBudgetPass::EffectBudgetPass() : RenderPass("Effect budget", ve::RenderStage::Shadow, -101)
{
    budget = ve::env::number("VE_EFFECTS_BUDGET", -1.0f);
    s_limits = &m_limits;
}

void EffectBudgetPass::setup(ve::RenderGraph&) { apply(); }

EffectBudgetPass::~EffectBudgetPass()
{
    if (s_limits == &m_limits) s_limits = nullptr;
}

float EffectBudgetPass::allowed() const { return budget >= 0.0f ? budget : kQualities[std::clamp(int(renderer().settings().effectsQuality), 0, 3)].ms; }

void EffectBudgetPass::measure(float ms, float dt)
{
    dt = std::clamp(dt, 0.0f, 0.1f);
    m_cost += (ms - m_cost) * std::min(dt * 8.0f, 1.0f);
    const float most = allowed(), load = most > 0.0f ? m_cost / most : 0.0f;
    // Down at once when it is much too much, up slowly and only with room to spare: it must not swing.
    if (load > 1.0f) m_level = std::max(m_level - std::min(load - 1.0f, 1.0f) * 1.5f * dt, 0.0f);
    else if (load < 0.7f) m_level = std::min(m_level + 0.12f * dt, 1.0f);
    apply();
}

void EffectBudgetPass::apply()
{
    const Quality& q = kQualities[std::clamp(int(renderer().settings().effectsQuality), 0, 3)];
    const auto between = [&](float from, float to) { return std::clamp((m_level - from) / (to - from), 0.0f, 1.0f); };
    m_limits.samples = int(std::lround(float(q.samples) * (0.4f + 0.6f * between(0.5f, 1.0f))));
    m_limits.live = m_level > 0.6f && q.samples > kQualities[0].samples;
    m_limits.particles = q.particles * (0.25f + 0.75f * between(0.2f, 0.7f));
    m_limits.close = q.close * (0.6f + 0.4f * between(0.0f, 0.4f));
    m_limits.volumes = m_level <= 0.03f ? 0u : std::max(uint32_t(std::lround(float(q.volumes) * between(0.0f, 0.5f))), 1u);
}

void EffectBudgetPass::prepare(ve::FrameData& frame)
{
    float ms = 0.0f;
    // (A pass that has nothing to do keeps the time of when it last had.)
    if (const auto* p = graph().findPass<EffectSpritePass>(); p && p->pool()->alive() > 0) {
        ms += p->lastGpuTimeMs;
        if (const auto* s = graph().findPass<EffectSimulationPass>()) ms += s->lastGpuTimeMs;
    }
    if (const auto* p = graph().findPass<EffectVolumePass>(); p && p->pool()->shown() + p->pool()->simulated() > 0) {
        ms += p->lastGpuTimeMs;
        if (const auto* s = graph().findPass<EffectVolumeSimulationPass>()) ms += s->lastGpuTimeMs;
    }
    measure(ms, frame.globals.time.y);
}

void EffectBudgetPass::onGui()
{
    ImGui::Text("Effects: %.2f ms of %.1f, level %.2f", double(m_cost), double(allowed()), double(m_level));
    ImGui::Text("%d samples, %u volumes, %s, particles %.0f %% near, %.0f %% far", m_limits.samples, m_limits.volumes, m_limits.live ? "live" : "recorded only",
                double(m_limits.close * 100.0f), double(m_limits.particles * 100.0f));
}

} // namespace vfx
