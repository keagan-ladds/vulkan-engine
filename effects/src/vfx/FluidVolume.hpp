#pragma once

// =============================================================================
// FluidVolume - smoke and fire as a simulated 3D volume: an explosion's
// fireball, a burning pool. A trial for the effects editor (docs/30-effects.md):
// one volume at a time, set up in code; not among the default effects.
//
//   renderer.graph().addPass<vfx::FluidVolumePass>();      // once
//   auto& fireball = object.addComponent<vfx::FluidVolume>();
//   fireball.size = 16.0f;                                 // the box it may fill (m)
//   fireball.restart();                                    // bang
//
// A box of `cells`^3 cells stands on the object, which is the middle of its
// floor. Each frame compute shaders (fluid_*.comp) move the gas: hot gas
// rises and swells as its fuel burns, and turns to smoke as it cools. Then
// the sun's and the fire's light inside the smoke is worked out on coarser
// grids, and a ray per pixel at half resolution draws it (volume_march.frag),
// settled over frames. Cost: the "Fluid simulation" and "Fluid volume" passes'
// times in F1; about 55 MB of textures at 96 cells (130 MB at 128), made when the first volume starts.
// =============================================================================

#include <ve/render/PipelineHandle.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

#include <memory>

namespace ve {
class Texture;
}

namespace vfx {

/// Simulated smoke and fire over its object (see the top of this file). Needs a FluidVolumePass; the first active
/// one in the scene is simulated.
class FluidVolume : public ve::Component {
public:
    float size = 16.0f;         ///< Width and height of the box it may fill (m). Smoke thins out at its open sides.
    float duration = 6.0f;      ///< Seconds from the start until it's over and costs nothing.
    float sourceRadius = 1.7f;  ///< The ball of burning fuel it starts from (m).
    float sourceHeight = 1.2f;  ///< Height of the ball's centre above the object (m).
    float sourceTime = 0.06f;   ///< Seconds the source keeps feeding: a bang is short, a fire goes on.
    float sourceSpeed = 20.0f;  ///< How fast the source throws its fuel outwards (m/s).
    float burnRate = 5.0f;      ///< Share of the fuel that burns per second (1/s): lower = longer flames.
    float expansion = 5.0f;      ///< How much the gas swells while its fuel burns (the volume grows about e^this times).
    float heat = 1.0f;          ///< Heat from a full load of fuel (1 = 2000 K).
    float cooling = 0.6f;       ///< How quickly flame cools into smoke (1/s).
    float soot = 1.0f;          ///< Smoke from a full load of fuel (1 = opaque within a metre).
    float smokeFade = 0.12f;    ///< How quickly smoke thins out (1/s).
    float buoyancy = 8.0f;      ///< Upward pull on gas of heat 1 (m/s^2).
    float swirl = 1.0f;         ///< How much flame churns and curls (0 = smooth).
    float thickness = 5.0f;     ///< Light lost per metre of full smoke (1/m).
    float brightness = 8.0f;    ///< Light of flame at heat 1 (HDR).
    float detail = 0.7f;        ///< Detail finer than the grid on edges (0..1).
    glm::vec3 color{0.11f, 0.095f, 0.08f}; ///< Smoke colour: the share of light it scatters.
    uint32_t seed = 1;          ///< Different numbers make different fireballs.

    /// Starts it, from the beginning if it was running.
    void restart();
    /// Seconds since restart() (negative: never started).
    float age() const { return m_age; }
    /// It's running: started and not past its duration.
    bool running() const { return m_age >= 0.0f && m_age < duration; }
    /// A new number for every restart() of any volume: the simulation starts afresh when it changes.
    uint32_t run() const { return m_run; }

    void update(float dt) override;

private:
    float m_age = -1.0f;
    uint32_t m_run = 0;
};

/// Simulates the scene's FluidVolume ("Fluid simulation", after the opaque stage). Draws nothing: FluidVolumePass does.
class FluidSimulationPass : public ve::RenderPass {
public:
    /// @param cells cells along each side of the box (a multiple of 32: 64 to 160)
    explicit FluidSimulationPass(uint32_t cells = 96);
    ~FluidSimulationPass() override;

    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;

    /// What the picture needs of this frame's volume.
    struct Result {
        const FluidVolume* volume = nullptr;       ///< Null: nothing to draw.
        glm::vec3 corner{0.0f};                    ///< Lowest corner of the box (world).
        ve::TextureId matter = ve::kNoTexture;     ///< Smoke, heat and fuel (fluid.glsl).
        ve::TextureId shade = ve::kNoTexture;      ///< Smoke towards the sun and the sky.
        ve::TextureId glow = ve::kNoTexture;       ///< The fire's light in the smoke.
        uint32_t noise = 0;                        ///< Bindless index of the 3D noise.
        uint32_t cells = 0;                        ///< Cells along each side.
    };
    /// This frame's volume (valid after execute()).
    const Result& result() const { return m_result; }
    /// Steps simulated since the running volume started.
    uint32_t steps() const { return m_steps; }

    float maxStep = 1.0f / 30.0f; ///< Longest frame simulated (s): a hitch slows it down instead of tearing it.

private:
    struct Pair {
        ve::TextureId texture[2] = {ve::kNoTexture, ve::kNoTexture};
        int current = 0;
        ve::TextureId now() const { return texture[current]; }
        ve::TextureId next() const { return texture[current ^ 1]; }
        void flip() { current ^= 1; }
    };
    static constexpr int kLevels = 3; ///< pressure grids: full, half, quarter
    void create();

    uint32_t m_cells;
    bool m_created = false;
    Pair m_velocity, m_matter, m_glow;
    Pair m_pressure[kLevels];
    ve::TextureId m_divergence[kLevels]{};
    ve::TextureId m_curl = ve::kNoTexture, m_carried = ve::kNoTexture, m_shade = ve::kNoTexture;
    ve::PipelineHandle m_curlPipeline, m_velocityPipeline, m_matterPipeline, m_divergencePipeline, m_pressurePipeline,
        m_projectPipeline, m_lightPipeline;
    uint32_t m_noise = 0xFFFFFFFFu;
    std::shared_ptr<ve::Texture> m_ownNoise; ///< without an AtmospherePass
    uint32_t m_run = 0;
    uint32_t m_steps = 0;
    float m_dt = 0.0f;
    bool m_reset = false;
    Result m_result;
};

/// Draws the smoke and fire FluidSimulationPass simulated ("Fluid volume", after the fog), and adds that pass.
class FluidVolumePass : public ve::RenderPass {
public:
    /// @param scale resolution of the rays (0.5 = half the render size)
    /// @param cells see FluidSimulationPass
    explicit FluidVolumePass(float scale = 0.5f, uint32_t cells = 96);
    ~FluidVolumePass() override;

    void setup(ve::RenderGraph& graph) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;
    void onGui() override;

    int steps = 96;       ///< Lit samples per ray at most.
    float blend = 0.25f;  ///< Weight of the new frame (1 = no accumulation: grainy).

private:
    float m_scale;
    uint32_t m_cells;
    ve::TextureId m_color = ve::kNoTexture, m_distance = ve::kNoTexture;
    ve::TextureId m_settled[2] = {ve::kNoTexture, ve::kNoTexture};
    ve::TextureId m_settledDistance = ve::kNoTexture;
    ve::PipelineHandle m_march, m_resolve, m_apply;
    uint32_t m_frame = 0;
    bool m_valid = false;
};

} // namespace vfx
