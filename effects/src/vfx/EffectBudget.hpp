#pragma once

// =============================================================================
// EffectBudget - keeps what effects cost the graphics card within a budget
// (docs/31-effect-files.md, 4). RendererSettings::effectsQuality sets it, the
// player's "Effects quality". While they cost more, effects give way step by
// step, the smallest in the picture first: fewer samples through smoke, no new
// live simulations, fewer particles far off, fewer volumes, and at last no
// volumes at all.
// =============================================================================

#include <ve/render/RenderGraph.hpp>

#include <cstdint>

namespace vfx {

/// What effects may use in this frame.
struct EffectLimits {
    int samples = 96;         ///< Lit samples a ray takes through smoke at most.
    uint32_t volumes = 16;    ///< Volumes shown at once, those that look largest.
    bool live = true;         ///< New effects may simulate smoke for themselves; otherwise they play recordings.
    float particles = 1.0f;   ///< Share of the particles of effects 60 m off and further...
    float close = 1.0f;       ///< ...and of those right before the camera; in between it is between the two.
    /// The share of its particles that something at a distance makes.
    /// @param away metres from the camera
    float share(float away) const;
};

/// The limits now: those of the EffectBudgetPass, or no limit at all without one.
const EffectLimits& effectLimits();

/// Measures effects and sets effectLimits() (see the top of this file). addDefaultEffects adds it.
class EffectBudgetPass : public ve::RenderPass {
public:
    EffectBudgetPass();
    ~EffectBudgetPass() override;
    void setup(ve::RenderGraph& graph) override;
    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder&) override {}
    void execute(ve::RenderContext&) override {}
    void onGui() override;

    /// GPU ms effects may take a frame. Below 0 (the usual): what the quality setting says. 0: as much as they like.
    /// VE_EFFECTS_BUDGET sets it at the start.
    float budget = -1.0f;
    /// What they cost lately (GPU ms, smoothed).
    float cost() const { return m_cost; }
    /// How much of what the quality setting allows they get (1 = all .. 0 = the least).
    float level() const { return m_level; }
    /// Takes a measured cost into account.
    /// @param ms GPU ms of the last frame
    /// @param dt seconds since the one before
    void measure(float ms, float dt);

private:
    void apply();
    float allowed() const;

    EffectLimits m_limits;
    float m_cost = 0.0f, m_level = 1.0f;
};

} // namespace vfx
