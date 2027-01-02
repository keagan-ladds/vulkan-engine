#pragma once

// =============================================================================
// EffectVolumes - the smoke and fire of effect files: simulated 3D volumes,
// lit and drawn on the GPU (docs/31-effect-files.md). The Volume layer
// (EffectLayers.hpp) uses it; games and effect files don't meet it.
//
//   VolumePool                  every volume that plays, and the room for them
//   EffectVolumeSimulationPass  moves, records, plays back and lights them (after the opaque scene)
//   EffectVolumePass            draws them all with one ray per pixel (after the fog)
//
// Each volume is a box of cells in which compute shaders (fluid_*.comp) move
// gas: fuel burns, hot gas swells and rises, and cools into smoke. Two ways:
//
//   live      simulated for this one effect: it can take the wind and what it
//             stands on can move
//   recorded  simulated once, while the first effect with these values plays,
//             and kept; every further one only plays the recording
//
// Nothing is allocated on the GPU until the first volume plays.
// =============================================================================

#include "vfx/InstancedDraw.hpp"

#include <ve/render/RenderGraph.hpp>
#include <ve/render/Renderer.hpp>

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <tuple>
#include <vector>

namespace ve {
class Texture;
}

namespace vfx {

struct EffectLamp;

/// The shape of what a volume's smoke and fire come out of.
enum class VolumeShape : uint32_t {
    Ball, ///< A lumpy ball: a bang, a puff.
    Box,  ///< A box: a car, a crate, a wall.
    Disc, ///< A flat round one: a pool, a camp fire.
};

/// One step of one volume as the shaders read it: VfxFluid in fluid.glsl, which says what each is.
struct GpuFluid {
    glm::vec4 source{0.5f, 0.5f, 0.5f, 0.5f};   ///< Half its size, height of its middle (m).
    glm::vec4 launch{0.0f};                     ///< VolumeShape, speed outwards, upwards (m/s), seed.
    glm::vec4 feed{0.0f, 1.0f, 1.0f, 0.0f};     ///< How much now (0..1), fuel, heat, smoke.
    glm::vec4 motion{8.0f, 1.0f, 0.15f, 0.6f};  ///< Buoyancy (m/s^2), swirl, drag (1/s), weight of smoke (m/s^2).
    glm::vec4 burning{5.0f, 5.0f, 1.0f, 1.0f};  ///< Burn rate (1/s), expansion, heat and soot of its fuel.
    glm::vec4 fading{0.6f, 0.12f, 5.0f, 8.0f};  ///< Cooling, smoke fading (1/s), extinction (1/m), brightness.
    glm::vec4 wind{0.0f};                       ///< m/s, how soon it takes the gas along (1/s).
    glm::vec4 shift{0.0f, 0.0f, 0.0f, 1.0f};    ///< How far the box moved (m), 1 = its floor is solid.
    glm::vec4 sun{0.0f, 1.0f, 0.0f, 0.0f};      ///< Towards the sun; w = 0: none.
    glm::vec4 tint{1.0f};                       ///< Times the light of flames.
    bool operator==(const GpuFluid&) const = default; ///< The same values.
};
static_assert(sizeof(GpuFluid) == 160);

/// What a volume's simulation depends on: effects with the same values share a recording.
struct VolumeRecipe {
    int cells = 64;                ///< Across (32, 64, 96 or 128).
    int tall = 64;                 ///< Up (a multiple of 8).
    float width = 8.0f;            ///< Of the box (m).
    float feeds = 0.1f;            ///< Seconds the source is on.
    float total = 5.0f;            ///< Seconds until it is over.
    bool loop = false;             ///< It goes on until it is stopped.
    std::array<float, 16> amount{};///< How much the source gives over the time it is on (0..1).
    GpuFluid fluid;                ///< The rest (feed.x, wind, sun and the box's motion are set each step).
    bool operator==(const VolumeRecipe&) const = default; ///< The same values.
    /// How much the source gives at a time (s).
    float feedAt(float time) const;
};

/// A playing layer's volume.
struct VolumeEmitter {
    /// One step of a live one.
    struct Step {
        float dt;        ///< Seconds.
        float time;      ///< Seconds since it began.
        float amount;    ///< What the source gives (0..1).
        glm::vec3 shift; ///< How far the box moved (m, its own axes, size 1).
        glm::vec4 wind;  ///< In its own axes (m/s), how soon it takes the gas along (1/s).
    };
    VolumeRecipe recipe;          ///< What is simulated.
    bool live = false;            ///< Simulated for itself, not recorded.
    glm::vec3 position{0.0f};     ///< The middle of the box's floor (world).
    float yaw = 0.0f;             ///< Turned round +Y (radians).
    float size = 1.0f;            ///< This many times as large as it is simulated.
    float presence = 1.0f;        ///< Fades it in and out (0..1).
    float detail = 0.7f;          ///< Detail finer than the cells (0..1).
    glm::vec3 color{0.1f};        ///< Of the smoke: the share of light it scatters.
    float brightness = 8.0f;      ///< Of the flames (HDR).
    glm::vec3 flame{1.0f};        ///< Times the colour of the flames.
    float lampLight = 0.0f;       ///< How much `lamps` light the smoke (0 = not at all: it costs nothing).
    std::shared_ptr<const std::vector<EffectLamp>> lamps; ///< Lamps of its effect; the three that light it most count.
    float age = 0.0f;             ///< Seconds since it began.
    bool idle = false;            ///< Not there: it costs nothing until this is false again.

    /// Lets time pass.
    void step(const Step& step);
    /// From the beginning.
    void restart();

private:
    friend class VolumePool;
    friend class EffectVolumeSimulationPass;
    std::vector<Step> m_steps;    ///< since the last frame that was drawn (live)
    float m_pending = 0.0f;       ///< seconds since then
    int m_fluid = -1;             ///< live: its simulation
    int m_shown = -1;             ///< its lit volume
    int m_recording = -1;         ///< what it played last
    float m_phase = 0.0f;         ///< where in a repeating recording it is at age 0 (s)
    bool m_follows = false;       ///< it shows the recording as it is made
    bool m_fresh = true;          ///< nothing was simulated or lit yet
};

/// The volumes that play, and the GPU memory for them. Owned by the passes.
class VolumePool {
public:
    explicit VolumePool(ve::Renderer& renderer) : m_renderer(renderer) {} ///< Made by EffectVolumePass.
    ~VolumePool();
    VolumePool(const VolumePool&) = delete;
    VolumePool& operator=(const VolumePool&) = delete;

    /// A volume of its own for a layer; it goes when the last owner lets go of it.
    std::shared_ptr<VolumeEmitter> add();
    uint32_t shown() const { return m_count; }           ///< Volumes lit and drawn in the last frame.
    uint32_t simulated() const { return m_simulated; }   ///< Simulations that ran in the last frame.
    uint32_t recordings() const;                         ///< Finished recordings that are kept.
    uint64_t memory() const;                             ///< GPU memory of it all (bytes).

    static constexpr uint32_t kShown = 16;       ///< Volumes drawn at once; of more, those that look largest.
    static constexpr uint32_t kSimulated = 8;    ///< Simulated at once, live ones and recordings being made.
    static constexpr uint64_t kRecorded = 300'000'000; ///< Recordings kept (bytes); then the one not played for longest goes.

private:
    friend class EffectVolumeSimulationPass;
    friend class EffectVolumePass;
    using Size = std::tuple<int, int, int, int>; ///< format, across, up, deep

    /// What is carried from step to step.
    struct Fluid {
        bool used = false;
        int cells = 0, tall = 0;
        ve::TextureId velocity = ve::kNoTexture, matter = ve::kNoTexture;
    };
    /// A volume as it is lit and drawn.
    struct Shown {
        bool used = false;
        int cells = 0, tall = 0;
        ve::TextureId matter = ve::kNoTexture; ///< of a recording that is played
        ve::TextureId shade = ve::kNoTexture, glow[2] = {ve::kNoTexture, ve::kNoTexture};
        ve::TextureId lamps = ve::kNoTexture;  ///< the light of its effect's lamps, while any shine on it
    };
    /// What the simulation needs only within a step, for each size of volume.
    struct Scratch {
        ve::TextureId velocity, matter, curl, carried;
        ve::TextureId pressure[3][2], divergence[3];
    };
    struct Recording {
        VolumeRecipe recipe;
        int fluid = -1;      ///< while it is made
        ve::TextureId texture = ve::kNoTexture;
        int captured = 0;    ///< moments in it
        float time = 0.0f;   ///< simulated so far (s)
        float debt = 0.0f;   ///< time to catch up with
        float passed = 0.0f; ///< since the last frame (one that repeats)
        int steps = 0;       ///< to simulate this frame
        uint64_t seen = 0;   ///< frame it was last played
        bool done = false;
        uint64_t bytes = 0;
    };
    /// What the simulation pass does for one volume this frame.
    struct Job {
        std::shared_ptr<VolumeEmitter> emitter;
        int tiles[3] = {-1, -1, -1}; ///< moments to mix; -1 in the first: the recording as it is made
        float between = 0.0f, seam = 0.0f;
    };

    void gather(ve::FrameData& frame);
    ve::TextureId take(VkFormat format, int across, int up, int deep);
    void give(ve::TextureId& texture);
    int takeFluid(int cells, int tall);
    void dropFluid(int& fluid);
    Scratch& scratch(int cells, int tall);
    int record(const VolumeRecipe& recipe);
    void drop(Recording& recording);

    ve::Renderer& m_renderer;
    std::vector<std::weak_ptr<VolumeEmitter>> m_emitters;
    std::vector<Fluid> m_fluids;
    std::vector<Shown> m_shown;
    std::vector<Recording> m_recordings; ///< places stay (emitters keep their number)
    std::map<std::pair<int, int>, Scratch> m_scratch;
    std::map<Size, std::vector<ve::TextureId>> m_free;
    std::vector<ve::TextureId> m_all;
    std::vector<Job> m_jobs;
    std::array<ve::Buffer, ve::Device::kFramesInFlight> m_steps{}, m_volumes{};
    uint32_t m_slot = 0, m_count = 0, m_simulated = 0;
    uint64_t m_frame = 0;
    uint32_t m_names = 0;
};

/// Moves, records, plays back and lights the volumes of a VolumePool, and maps their shadow. EffectVolumePass adds it.
class EffectVolumeSimulationPass : public ve::RenderPass {
public:
    /// Made by EffectVolumePass.
    explicit EffectVolumeSimulationPass(std::shared_ptr<VolumePool> pool);
    ~EffectVolumeSimulationPass() override;
    void setup(ve::RenderGraph& graph) override;
    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder&) override {} // (execute() makes the transitions between its own steps)
    void execute(ve::RenderContext& ctx) override;

private:
    void sunFilter(ve::RenderContext& ctx, uint32_t volumes);

    std::shared_ptr<VolumePool> m_pool;
    ve::PipelineHandle m_curl, m_velocity, m_matter, m_divergence, m_pressure, m_project, m_light, m_lamps, m_play, m_sun;
    ve::TextureId m_sunMap = ve::kNoTexture;
    uint32_t m_noise = 0xFFFFFFFFu;
    std::shared_ptr<ve::Texture> m_ownNoise; ///< without an AtmospherePass
};

/// Draws the volumes of effect files. Needs nothing else; it adds the simulation's pass.
class EffectVolumePass : public ve::RenderPass {
public:
    EffectVolumePass();
    ~EffectVolumePass() override;
    void setup(ve::RenderGraph& graph) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;
    void onGui() override;
    /// The volumes that play.
    const std::shared_ptr<VolumePool>& pool() const { return m_pool; }

    /// This frame's smoke, for what is drawn after it and can be behind it: give both to declare() as Access::Sampled.
    struct Front {
        ve::TextureId color = ve::kNoTexture;    ///< Alpha: the share of light that comes through all of it. None: no smoke.
        ve::TextureId distance = ve::kNoTexture; ///< Red: how far off it is (m; 0 = none there).
    };
    /// Ask in declare() or execute() of a later pass.
    static Front front(ve::RenderGraph& graph);

    int steps = 0;        ///< Lit samples per ray at most; 0 = as many as the quality setting says (effectLimits()).
    float blend = 0.25f;  ///< Weight of the new frame (1 = no accumulation: grainy).

private:
    std::shared_ptr<VolumePool> m_pool;
    ve::TextureId m_color = ve::kNoTexture, m_distance = ve::kNoTexture;
    ve::TextureId m_settled[2] = {ve::kNoTexture, ve::kNoTexture};
    ve::TextureId m_settledDistance = ve::kNoTexture;
    Front m_front;
    ve::PipelineHandle m_march, m_resolve, m_apply, m_motion;
    uint32_t m_frame = 0;
    bool m_valid = false, m_moves = false;
};

} // namespace vfx
