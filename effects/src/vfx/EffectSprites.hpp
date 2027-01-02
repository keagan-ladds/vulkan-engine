#pragma once

// =============================================================================
// EffectSprites - the particles of effect files, simulated, sorted and drawn
// on the GPU (docs/31-effect-files.md). Sprite layers (EffectLayers.hpp) use it;
// games and effect files don't meet it.
//
//   SpritePool            the room for particles, shared by everything that plays.
//                         Each playing layer has an emitter: a fixed share of it.
//   EffectSimulationPass  births and motion, in compute (after the opaque scene, whose depth they collide with)
//   EffectSpritePass      finds what is in view, sorts it back to front and draws it in one go
//
// The CPU only says how many are born at each step. Nothing is allocated on the
// GPU until the first effect plays.
// =============================================================================

#include "vfx/InstancedDraw.hpp"

#include <ve/core/Curve.hpp>
#include <ve/core/Jobs.hpp>
#include <ve/render/Mesh.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/render/Renderer.hpp>

#include <glm/glm.hpp>

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ve {
class Texture;
}

namespace vfx {

/// How the particles of a layer take light.
enum class SpriteLook : uint32_t {
    Glow,   ///< Gives light: sparks, embers, flashes.
    Lit,    ///< Takes the scene's light: smoke, dust, leaves.
    Liquid, ///< Lit, wet and glossy, a blob with a ragged edge: water, blood, oil.
    Flat,   ///< Covers what is behind it in its own colour, whatever the light: rain, cartoon smoke.
};
/// Which way the particles of a layer face.
enum class SpriteFacing : uint32_t {
    Camera,   ///< The viewer, each turned at random.
    Motion,   ///< The viewer, drawn out along its motion.
    Ground,   ///< Flat across the effect's direction: rings on the ground.
    Tumbling, ///< Any way, turning over as it flies: leaves, paper.
    Upright,  ///< The viewer, standing on its place and leaning with its motion (by the stretch): flames, plumes.
};
/// Where the particles of a layer are born.
enum class SpriteShape : uint32_t {
    Point, ///< In one place.
    Ball,  ///< In an ellipsoid.
    Box,   ///< In a box.
    Disc,  ///< In a flat cylinder, across the effect's direction.
};
/// What particles do where they hit something.
enum class SpriteHit : uint32_t {
    Through, ///< They don't notice.
    Bounce,  ///< They bounce off.
    Stick,   ///< They stay there.
    Die,     ///< They are gone.
};

/// One playing layer's values as the shaders read them: VfxSprites in effect_sprites.glsl, which says what each is.
struct GpuSprites {
    glm::vec4 rows[3]{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}; ///< The effect's space to the world: turned and moved.
    glm::uvec4 ids{0};                          ///< First particle, room for, seed, flags.
    glm::uvec4 look{0};                         ///< Texture, SpriteLook, SpriteFacing, pictures across | down << 8.
    glm::vec4 shape{0.0f};                      ///< SpriteShape, its half size (m).
    glm::vec4 launch{0.0f, 0.0f, 1.0f, 0.0f};   ///< Speed from, to (m/s), cosine of the spread, share outwards.
    glm::vec4 direction{0.0f, 1.0f, 0.0f, 0.0f};///< Which way they fly (the effect's space), share of its motion.
    glm::vec4 life{1.0f, 1.0f, 0.1f, 0.1f};     ///< Seconds from, to; half width from, to (m).
    glm::vec4 force{0.0f};                      ///< Acceleration (m/s^2), drag (1/s).
    glm::vec4 air{0.0f};                        ///< What the drag pulls towards (m/s).
    glm::vec4 churn{0.0f};                      ///< Turbulence: strength (m/s^2), 1 / size (1/m), change (1/s).
    glm::vec4 vortex{0.0f};                     ///< Axis times strength (1/s^2), pull inwards (1/s^2).
    glm::vec4 attract{0.0f};                    ///< A point (world), strength (m/s^2).
    glm::vec4 collide{0.0f};                    ///< SpriteHit, bounce, friction.
    glm::vec4 ground{0.0f, 1.0f, 0.0f, 1e9f};   ///< A plane under the effect; w >= 1e8: none.
    glm::vec4 motion{0.0f};                     ///< The effect's velocity (m/s); w is the pool's.
    glm::vec4 draw{0.0f, 0.2f, 0.0f, 1.0f};     ///< Stretch (s), soft edge (m), spin (radians/s), brightness.
    glm::vec4 surface{0.3f, 0.5f, 0.0f, 0.0f};  ///< Roughness, light through it, pictures a second, points followed.
    glm::vec4 sizes[8]{};                       ///< Size over its life, 32 steps (bake()).
    glm::vec4 colors[32]{};                     ///< Colour over its life (bake()).

    /// Fills `sizes` and `colors`.
    /// @param scale times the size
    /// @param tint times the colour
    void bake(const ve::Curve& size, float scale, const ve::Gradient& color, const glm::vec3& tint);
};
/// GpuSprites::ids.w
enum SpriteFlags : uint32_t {
    kSpritesHollow = 1, ///< Born only on the shape's surface.
    kSpritesFollow = 2, ///< Born along the ways of moving points (SpriteEmitter::Step::points), one each in turn.
    kSpritesRibbon = 4, ///< With kSpritesFollow: drawn as a band along each point's way.
    /// Launched in a box: `direction` is the velocity in the middle and `launch` how far off it at most (m/s, world).
    /// Born in a box and a ball together: `shape` is the ball's radius and half the box (ParticleEmitter).
    kSpritesBox = 8,
};
static_assert(sizeof(GpuSprites) == 19 * 16 + 8 * 16 + 32 * 16);

/// A particle at its birth.
struct LaunchedSprite {
    glm::vec3 position; ///< World (m).
    glm::vec3 velocity; ///< m/s.
    float life;         ///< Seconds it lives.
    float size;         ///< Half its width before the curve (m).
};
/// The particle the GPU makes as number `number` of a layer, for the CPU to follow: the same numbers as in
/// effect_simulate.comp.
LaunchedSprite launchSprite(const GpuSprites& sprites, uint32_t number);

/// A shader of a module's own, run over the layer's particles each step (EffectModule::shader).
struct SpriteProgram {
    std::string shader;                 ///< File name of the compute shader.
    std::array<glm::vec4, 4> params{};  ///< Its VFX_MODULE_PARAMS.
};

/// One step of a moving point that particles follow: VfxPoint in effect_sprites.glsl.
struct GpuPoint {
    glm::vec4 from; ///< Where it was (world); w: 0 = it isn't there, 1 = it is, 2 = it has just begun.
    glm::vec4 to;   ///< Where it is now.
};

/// A playing layer's share of the pool.
struct SpriteEmitter {
    /// One step of its simulation.
    struct Step {
        float dt;         ///< Seconds.
        float time;       ///< Of the effect (s), for what changes by itself.
        uint32_t born;    ///< Number of the first particle born in it.
        uint32_t births;  ///< How many are born.
        bool scattered;   ///< Spread over the step, else all at its start.
        std::vector<GpuPoint> points; ///< kSpritesFollow: the points' ways; `births` is so many times their number.
    };
    GpuSprites gpu;                       ///< Its values now; `ids` is the pool's, but for the seed and flags.
    std::vector<SpriteProgram> programs;  ///< Shaders of its modules.
    std::vector<Step> steps;              ///< Since the last frame that was drawn.
    uint32_t first = 0;                   ///< Its first particle in the pool.
    uint32_t room = 0;                    ///< How many it has room for; then the oldest makes way.
    uint32_t born = 0;                    ///< How many were ever born.
    bool idle = false;                    ///< None of them lives: it costs nothing until this is false again.
    std::shared_ptr<ve::Texture> texture; ///< Kept alive while it is drawn.

    /// Adds a step.
    /// @param points what the particles follow (kSpritesFollow)
    void step(float dt, float time, uint32_t births, bool scattered, std::vector<GpuPoint> points = {});
    /// Forgets every particle.
    void clear();
};

/// Pictures made by the engine that effects can use without files.
enum class SpritePicture : uint32_t {
    Soft,  ///< A soft round glow.
    Smoke, ///< A puff.
    Spark, ///< A hard bright core.
    Ring,  ///< A thin soft ring: shock waves, ripples.
    Leaf,  ///< A leaf with a stem.
    Splat, ///< A blot with drops around it: what liquids leave.
    Burn,  ///< A burnt patch with rays.
    Flame, ///< A tongue of fire that moves: kFlameSheet pictures across and down. For particles only.
};

/// SpritePicture::Flame's pictures across and down.
inline constexpr uint32_t kFlameSheet = 6;

/// The particles of everything that plays.
class SpritePool {
public:
    static constexpr uint32_t kSprites = 1u << 17;   ///< Particles at most, all effects together.
    static constexpr uint32_t kEmitters = 1024;      ///< Playing sprite layers at most.
    static constexpr uint32_t kPoints = 1u << 14;    ///< Steps of followed points in a frame at most.

    /// Made by EffectSpritePass.
    explicit SpritePool(ve::Renderer& renderer);
    ~SpritePool();
    SpritePool(const SpritePool&) = delete;
    SpritePool& operator=(const SpritePool&) = delete;

    /// Room for `sprites` particles until the emitter is released. Main thread.
    /// @return null if the pool is full (logged once)
    std::shared_ptr<SpriteEmitter> add(uint32_t sprites);
    /// A built-in picture, made on first use.
    std::shared_ptr<ve::Texture> picture(SpritePicture which);

    /// A mesh that effects share (pieces of debris), made on first use.
    /// @param name what it is kept by
    std::shared_ptr<ve::Mesh> mesh(const std::string& name, const std::function<ve::MeshData()>& make);

    uint32_t reserved() const; ///< Particles there is room set aside for now.
    /// Sets a scene's emitters going while the game is paused, and hides those of inactive objects. EffectSimulationPass calls it.
    void tend();
    uint32_t alive() const { return m_alive; }  ///< Particles that lived a few frames ago.
    uint32_t drawn() const { return m_drawn; }  ///< Of them, those in view.
    /// Graphics memory the pool has taken (bytes).
    uint64_t memory() const;
    /// The particles' buffer (48 bytes each: VfxSprite), for tests; null handle until something has played.
    const ve::Buffer& sprites() const { return m_sprites; }

private:
    friend class EffectSimulationPass;
    friend class EffectSpritePass;
    /// What one emitter does in the frame being recorded.
    struct Job {
        uint32_t used;
        std::vector<SpriteEmitter::Step> steps;
        std::vector<SpriteProgram> programs;
    };
    void create();
    void gather(); ///< Once a frame: copies the emitters for the GPU and takes their steps.

    ve::Renderer& m_renderer;
    std::vector<std::weak_ptr<SpriteEmitter>> m_emitters;
    std::vector<Job> m_jobs; ///< by place in this frame's emitter buffer
    std::vector<std::shared_ptr<ve::Texture>> m_held[ve::Device::kFramesInFlight]; ///< textures of the frames in flight
    std::array<std::shared_ptr<ve::Texture>, 8> m_pictures;
    struct Painted {
        struct Out {
            std::vector<uint8_t> pixels; ///< RGBA8
            uint32_t size = 0;           ///< across and down
        };
        std::shared_ptr<Out> out;
        ve::jobs::Handle job; ///< paints it
    };
    std::array<Painted, 8> m_painted; ///< m_pictures until they are used the first time
    std::map<std::string, std::shared_ptr<ve::Mesh>> m_meshes;
    ve::Buffer m_sprites, m_lit, m_counts, m_found, m_bins, m_order;
    std::array<ve::Buffer, ve::Device::kFramesInFlight> m_values, m_points, m_readback;
    uint32_t m_slot = 0, m_alive = 0, m_drawn = 0;
    bool m_full = false;
};

/// Moves the particles (EffectSpritePass adds it).
class EffectSimulationPass : public ve::RenderPass {
public:
    explicit EffectSimulationPass(std::shared_ptr<SpritePool> pool);
    ~EffectSimulationPass() override;

    void setup(ve::RenderGraph& graph) override;
    void prepare(ve::FrameData& frame) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;

private:
    std::shared_ptr<SpritePool> m_pool;
    ve::PipelineHandle m_simulate;
    std::vector<std::pair<std::string, ve::PipelineHandle>> m_programs; ///< modules' own, by file name
};

/// Draws the particles of effect files (transparent stage). One of the default effects.
class EffectSpritePass : public ve::RenderPass {
public:
    EffectSpritePass();
    ~EffectSpritePass() override;

    void setup(ve::RenderGraph& graph) override;
    void declare(ve::PassBuilder& builder) override;
    void execute(ve::RenderContext& ctx) override;
    void onGui() override;

    /// The particles; outlives the pass while something plays.
    const std::shared_ptr<SpritePool>& pool() const { return m_pool; }

private:
    std::shared_ptr<SpritePool> m_pool;
    ve::PipelineHandle m_cull, m_sort, m_draw;
};

} // namespace vfx
