#pragma once

// =============================================================================
// WaterSimPass - ripples and foam on rivers and lakes (docs/11-rivers.md
// section 9): a height-field wave simulation that the engine's
// WaterDisturbers and WaterSurface::splash feed (ve::WaterSurface::impulses).
//
// Nested square windows ("cascades") around the camera, each twice the size
// of the one inside it at the same texel count (ve::RendererSettings::waterSim:
// 3 x 512^2 from 32 m = 6.25 cm, 12.5 cm, 25 cm texels). Each sits ahead of the
// camera along its view by `lookAhead` of its size, and scrolls in whole
// texels of its own size; texels that come in start flat. Per cascade and
// step (water_sim.frag, a full-screen pass into the cascade's texture):
//
//   - a damped 2D wave equation on the height (r) with last step's height (g);
//   - everything carried along by the river's flow (semi-Lagrangian: each
//     texel reads where its water was a step ago), from a 32^2 flow grid per
//     cascade filled from ve::waterAt() when the window has moved;
//     on land (the grid's wet flag) waves die out quickly: shores absorb;
//   - the impulses pushed in (first step of a frame) and foam (b) added,
//     which then decays over seconds.
//
// The fine cascade takes as many steps as the wave speed needs (CFL) and the
// coarse ones the same. river.frag samples the finest cascade holding a pixel
// and blends into the next over the outer 10 % of each window (vfx_water.glsl
// vfxWaterSim); globals: SlotWaterSimOrigins01/23 (window corners),
// SlotWaterSimTextures (sampled indices, -1 none), SlotWaterSim (inner size,
// cascade count).
//
// addDefaultEffects adds it; F1 > Water shows its cascades and cost.
// =============================================================================

#include "vfx/InstancedDraw.hpp"

#include <ve/render/PipelineHandle.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/render/RendererSettings.hpp>

#include <glm/glm.hpp>

#include <array>
#include <memory>

namespace ve {
class Scene;
class TerrainData;
}

namespace vfx {

/// The ripple and foam simulation (see the top of this file).
class WaterSimPass : public ve::RenderPass {
public:
    WaterSimPass();
    ~WaterSimPass() override;

    void setup(ve::RenderGraph& graph) override;
    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;
    void onGui() override;

    float waveSpeed = 1.2f;  ///< How fast ripples spread (m/s).
    float damping = 1.6f;    ///< How quickly ripples die out (1/s).
    float foamDecay = 0.45f; ///< How quickly foam (bubbles lying on the surface) fades (1/s: about 1.5 s to half; fresh water's foam is short-lived).
    float frothDecay = 3.0f; ///< How quickly froth (the white, air-filled water of a fresh splash) clears (1/s); part of it stays behind as foam.
    /// The surface's up-and-down speed from which it takes in air and foams
    /// (m/s): a splash's crown falling back and its first rings do, a wading
    /// person's ripples don't. 0 = only disturbers make foam.
    float breakSpeed = 0.8f;
    float maxStep = 1.0f / 20.0f; ///< Longest frame simulated (s): a hitch doesn't blow it up.

    static constexpr int kMaxCascades = 4;       ///< ve::WaterSimSettings::cascades at most.
    static constexpr int kFlowSize = 32;         ///< Flow grid texels across each cascade.
    static constexpr int kMaxImpulses = 256;     ///< ve::WaterSimSettings::maxDisturbers at most.

    /// One window, as last simulated (tests, F1).
    struct CascadeInfo {
        glm::vec2 origin{0.0f};  ///< World x, z of its corner (m).
        float size = 0.0f;       ///< Width (m).
        float texel = 0.0f;      ///< Texel size (m).
        ve::TextureId texture = ve::kNoTexture; ///< The texture holding its latest state.
    };
    /// The cascades simulated last frame (empty when off).
    std::vector<CascadeInfo> cascades() const;
    /// Steps taken last frame (per cascade).
    int steps() const { return m_steps; }
    /// Impulses fed last frame.
    uint32_t impulses() const { return m_impulseCount; }

private:
    struct Cascade {
        ve::TextureId state[2] = {ve::kNoTexture, ve::kNoTexture};
        ve::TextureId flow = ve::kNoTexture;
        int current = 0;              ///< state[current] holds the latest step
        bool valid = false;           ///< has been stepped since (re)creation
        glm::vec2 origin{0.0f};       ///< corner of the window last simulated
        glm::vec2 next{0.0f};         ///< this frame's corner (prepare)
        glm::vec2 flowCentre{0.0f};   ///< centre of the flow grid
        float flowSize = 0.0f;        ///< width of the flow grid (m)
        bool flowValid = false;
        bool flowUpload = false;      ///< this frame copies a new flow grid
        glm::vec2 pendingCentre{0.0f}; ///< ...centred here
        float pendingSize = 0.0f;     ///< ...this wide
    };
    void createTextures();
    void fillFlow(const ve::Scene& scene, glm::vec2 centre, float size, uint16_t* out) const;

    ve::WaterSimSettings m_settings;  ///< what the textures were made for
    bool m_active = false;            ///< simulate this frame (prepare)
    int m_count = 0;                  ///< cascades this frame
    int m_steps = 0;                  ///< steps this frame
    float m_dt = 0.0f;                ///< each step's length
    uint32_t m_impulseCount = 0;
    std::array<Cascade, kMaxCascades> m_cascades{};
    ve::TextureId m_impulses = ve::kNoTexture;
    FrameBuffers m_upload;            ///< impulses then the flow grids, per frame in flight
    uint32_t m_slot = 0;
    ve::PipelineHandle m_pipeline;
    std::shared_ptr<const ve::TerrainData> m_flowData; ///< the snapshot the flow grids came from
    uint32_t m_flowPlanes = ~0u;      ///< ...and the state of the water planes
    float m_flowMs = 0.0f;            ///< the last flow grid fill (CPU)
};

} // namespace vfx
