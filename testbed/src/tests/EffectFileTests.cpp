// Effect files (docs/31-effect-files.md): what their layers do, on the CPU and
// on the GPU, and how games play them. Most of the effects are made here; the
// files in assets/effects are for what has to be a file.
//
// To look at any effect file (and measure it), with pictures in --shots:
//   TESTBED_EFFECT=<path of the .effect> testbed --fx --size 1280x720 --shots <dir> --test effects.view

#include "Probe.hpp"
#include "TestUtil.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Engine.hpp>
#include <ve/render/Decals.hpp>
#include <vfx/EffectLayers.hpp>
#include <vfx/EffectPlayer.hpp>
#include <vfx/EffectBudget.hpp>
#include <vfx/EffectSprites.hpp>
#include <vfx/EffectVolumes.hpp>
#include <vfx/Vfx.hpp>
#include <vfx/Water.hpp>

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {

using namespace tb;
using ve::Json;

/// The particles' pass, added if the run has no effects (--fx).
vfx::EffectSpritePass& sprites()
{
    vfx::registerTypes();
    ve::RenderGraph& g = ve::GameObject::renderer().graph();
    if (auto* p = g.findPass<vfx::EffectSpritePass>()) return *p;
    return g.addPass<vfx::EffectSpritePass>();
}

/// Plays a file from several sides at once: on the ground, against a wall. Not a check but a look.
class View : public Test {
    std::string m_file;
    std::vector<ve::ComponentRef<vfx::EffectPlayer>> m_players;
    std::vector<float> m_times;
    size_t m_next = 0;
    bool m_played = false;
    float m_start = 0.0f;
    float m_simulation = 0.0f, m_drawing = 0.0f;
    float m_volumeSimulation = 0.0f, m_volume = 0.0f;
    uint32_t m_alive = 0, m_volumes = 0;
    float m_lift = 0.0f;  ///< height of the water it plays on
    bool m_alone = false; ///< TESTBED_EFFECT_ALONE: one, on the ground, for large ones

    float timeout() const override { return 60.0f; }
    void setup(Context& ctx) override
    {
        m_file = std::getenv("TESTBED_EFFECT") ? std::getenv("TESTBED_EFFECT") : "effects/fountain.effect";
        sprites();
        m_alone = ve::env::flag("TESTBED_EFFECT_ALONE");
        if (ve::env::flag("TESTBED_EFFECT_NIGHT")) // (one test to a run then: nothing turns the sun on again)
            ctx.root().scene().forEach<ve::DirectionalLight>([](ve::DirectionalLight& l) { l.intensity = 0.02f; });
        if (!m_alone) box(ctx, "Wall", {2.2f, 1.5f, -1.5f}, {1.6f, 1.5f, 0.1f}, {0.16f, 0.14f, 0.12f, 1.0f}, ve::BodyType::Static);
        if (ve::env::flag("TESTBED_EFFECT_WATER")) {
            auto& water = ctx.root().scene().spawn<vfx::Water>();
            water.size = glm::vec2(400.0f);
            water.transform().setPosition({0.0f, 6.0f, 0.0f});
            water.rebuild();
            m_lift = 6.0f;
        }
        box(ctx, "Floor", {0.0f, -0.02f, 0.0f}, {m_alone ? 60.0f : 12.0f, 0.03f, m_alone ? 60.0f : 12.0f}, {0.10f, 0.09f, 0.075f, 1.0f}, ve::BodyType::Static);
        box(ctx, "Crate", {-2.6f, 0.4f, -1.2f}, glm::vec3(0.4f), {0.22f, 0.14f, 0.07f, 1.0f});
        const float near = ve::env::number("TESTBED_EFFECT_NEAR", 4.5f);
        if (m_alone) ctx.lookAt({0.0f, m_lift + 1.0f + near * 0.1f, near}, {0.0f, m_lift + near * 0.25f, 0.0f});
        else ctx.lookAt({0.3f, 1.3f + near * 0.08f, near}, {0.3f, 0.9f, -0.5f});
        const float length = ve::env::number("TESTBED_EFFECT_TIME", 2.0f);
        for (const float t : {0.02f, 0.06f, 0.16f, 0.35f, 0.7f, 1.0f}) m_times.push_back(t * length);
    }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 1.0f) return;
        if (!m_played) {
            m_played = true;
            m_start = ctx.time();
            m_players.emplace_back(vfx::play(m_file, {m_alone ? 0.0f : -0.9f, m_lift + 0.02f, 0.0f}, {.seed = 7}));
            if (!m_alone) m_players.emplace_back(vfx::play(m_file, {1.9f, 1.5f, -1.4f}, {.direction = {0.0f, 0.0f, 1.0f}, .seed = 8}));
        }
        ve::RenderGraph& g = ve::GameObject::renderer().graph();
        m_simulation = std::max(m_simulation, g.findPass<vfx::EffectSimulationPass>()->lastGpuTimeMs);
        m_drawing = std::max(m_drawing, sprites().lastGpuTimeMs);
        m_alive = std::max(m_alive, sprites().pool()->alive());
        if (const auto* v = g.findPass<vfx::EffectVolumePass>()) {
            m_volumes = std::max(m_volumes, v->pool()->shown());
            m_volume = std::max(m_volume, v->lastGpuTimeMs);
            m_volumeSimulation = std::max(m_volumeSimulation, g.findPass<vfx::EffectVolumeSimulationPass>()->lastGpuTimeMs);
        }
        if (m_next < m_times.size()) {
            if (ctx.time() - m_start >= m_times[m_next]) ctx.screenshot("t" + std::to_string(m_next++));
            return;
        }
        if (ctx.time() - m_start < m_times.back() + 0.3f) return;
        for (const auto& p : m_players)
            if (auto* player = p.get()) player->gameObject().destroy();
        ctx.check("it was seen", m_alive + m_volumes > 0, std::to_string(m_alive) + " particles at most; GPU ms at most: simulation " + fmt(m_simulation, 2) + ", drawing " + fmt(m_drawing, 2) +
                  "; " + std::to_string(m_volumes) + " volumes: simulation " + fmt(m_volumeSimulation, 2) + ", drawing " + fmt(m_volume, 2));
        ctx.pass();
    }
};
TB_TEST(View, "effects.view", "An effect file on the ground and against a wall (TESTBED_EFFECT = which; TESTBED_EFFECT_WATER=1: on water, _NIGHT=1: in the dark)");

/// What effects cost together in the dearest frame, with the budget of the quality setting.
class Cost : public Test {
    std::vector<std::unique_ptr<vfx::EffectInstance>> m_effects;
    std::string m_file;
    bool m_played = false;
    float m_start = 0.0f, m_end = 0.0f, m_near = 9.0f;
    float m_gpu = 0.0f, m_gpuSum = 0.0f, m_cpu = 0.0f, m_cpuSum = 0.0f, m_idle = 0.0f, m_level = 1.0f;
    int m_count = 10, m_frames = 0;

    float timeout() const override { return 60.0f; }
    void setup(Context& ctx) override
    {
        m_file = std::getenv("TESTBED_EFFECT") ? std::getenv("TESTBED_EFFECT") : "effects/fountain.effect";
        m_count = std::max(1, int(ve::env::number("TESTBED_EFFECT_COUNT", 10.0f)));
        m_near = ve::env::number("TESTBED_EFFECT_NEAR", 9.0f);
        m_end = ve::env::number("TESTBED_EFFECT_TIME", 1.0f);
        sprites();
        box(ctx, "Floor", {0.0f, -0.02f, 0.0f}, {60.0f, 0.03f, 60.0f}, {0.10f, 0.09f, 0.075f, 1.0f}, ve::BodyType::Static);
        ctx.lookAt({0.0f, 1.0f + m_near * 0.15f, m_near}, {0.0f, m_near * 0.15f, 0.0f});
    }
    /// GPU ms of all effect passes in the last frame that was measured.
    static float gpu()
    {
        ve::RenderGraph& g = ve::GameObject::renderer().graph();
        float ms = sprites().lastGpuTimeMs;
        if (const auto* p = g.findPass<vfx::EffectSimulationPass>()) ms += p->lastGpuTimeMs;
        if (const auto* p = g.findPass<vfx::EffectVolumePass>()) ms += p->lastGpuTimeMs;
        if (const auto* p = g.findPass<vfx::EffectVolumeSimulationPass>()) ms += p->lastGpuTimeMs;
        return ms;
    }
    void update(Context& ctx, float dt) override
    {
        if (ctx.time() < 1.0f) return void(m_idle = gpu());
        if (!m_played) {
            m_played = true;
            m_start = ctx.time();
            const int across = std::min(m_count, 5);
            for (int i = 0; i < m_count; ++i) {
                const glm::vec3 at((float(i % across) - float(across - 1) * 0.5f) * m_near * 0.25f, 0.02f, -float(i / across) * m_near * 0.5f);
                m_effects.push_back(std::make_unique<vfx::EffectInstance>(ctx.root().scene(), m_file, at, vfx::EffectOptions{.seed = uint32_t(i + 1)}));
            }
        }
        const auto from = std::chrono::steady_clock::now();
        for (auto& e : m_effects) e->step(dt);
        const float cpu = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - from).count();
        m_cpu = std::max(m_cpu, cpu);
        m_cpuSum += cpu;
        m_gpu = std::max(m_gpu, gpu());
        m_gpuSum += gpu();
        ++m_frames;
        if (const auto* b = ve::GameObject::renderer().graph().findPass<vfx::EffectBudgetPass>()) m_level = std::min(m_level, b->level());
        if (ctx.time() - m_start < m_end) return;
        m_effects.clear();
        const float n = float(m_frames);
        ctx.check("they played", m_frames > 10, std::to_string(m_count) + " of " + m_file + ": GPU ms " + fmt(m_gpuSum / n, 2) + " on average, " + fmt(m_gpu, 2) + " at most; CPU ms " + fmt(m_cpuSum / n, 3) +
                  " on average, " + fmt(m_cpu, 3) + " at most; level " + fmt(m_level, 2) + "; before them GPU ms " + fmt(m_idle, 3));
        ctx.check("nothing playing costs next to nothing", m_idle < 0.05f, fmt(m_idle, 3) + " ms");
        ctx.pass();
    }
};
TB_TEST(Cost, "effects.cost", "What effects cost together (TESTBED_EFFECT = which, _COUNT = how many, _NEAR = how far off, _TIME = for how long)");


// --- Effects made here --------------------------------------------------------------

Json module(const std::string& type, Json fields = Json::object()) { return {{"type", type}, {"fields", std::move(fields)}}; }
Json layer(const std::string& type, const std::string& name, float length, Json fields, Json modules = Json::array())
{
    return {{"type", type}, {"name", name}, {"start", 0.0f}, {"length", length}, {"fields", std::move(fields)}, {"modules", std::move(modules)}};
}
/// Gives the tests an effect "file" that is on no disk.
std::string effect(const std::string& name, float duration, bool loop, Json layers, Json controls = Json::array())
{
    const std::string path = "effects/made_by_test_" + name + ".effect";
    ve::DataAssets::set(path, {{"duration", duration}, {"loop", loop}, {"layers", std::move(layers)}, {"controls", std::move(controls)}});
    return path;
}

/// A particle as the GPU has it (VfxSprite in effect_sprites.glsl).
struct Sprite {
    glm::vec3 position;
    float age;
    glm::vec3 velocity;
    float life;
    uint32_t seed;
    float size, rotation, spin;
    bool alive() const { return age < life; }
};
static_assert(sizeof(Sprite) == 48);

/// Copies the particles to where the CPU can read them, each frame while it is on.
class SpriteProbe : public ve::RenderPass {
public:
    SpriteProbe() : RenderPass("Testbed effect probe", ve::RenderStage::AfterOpaque, 95) {}
    ~SpriteProbe() override { drop(); }
    static SpriteProbe& get()
    {
        ve::RenderGraph& g = ve::GameObject::renderer().graph();
        if (auto* p = g.findPass<SpriteProbe>()) return *p;
        return g.addPass<SpriteProbe>();
    }
    void arm()
    {
        m_wanted = true;
        m_copied = false;
    }
    bool ready() const { return m_copied && renderer().frameNumber() > m_frame + ve::Device::kFramesInFlight; }
    /// The living particles of a layer.
    std::vector<Sprite> of(const vfx::SpriteEmitter& e) const
    {
        std::vector<Sprite> all(e.room), out;
        std::memcpy(all.data(), static_cast<const Sprite*>(m_buffer.mapped) + e.first, all.size() * sizeof(Sprite));
        for (uint32_t i = 0; i < std::min(e.room, e.born); ++i)
            if (all[i].alive()) out.push_back(all[i]);
        return out;
    }
    void declare(ve::PassBuilder&) override {}
    void execute(ve::RenderContext& ctx) override
    {
        const ve::Buffer& from = sprites().pool()->sprites();
        if (!m_wanted || !from.handle) return;
        if (!m_buffer.handle) m_buffer = renderer().device().createBuffer(from.size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, ve::MemoryUsage::GpuToCpu, "testbed effect probe");
        ve::vk::memoryBarrier(ctx.cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                              VK_ACCESS_2_TRANSFER_READ_BIT);
        const VkBufferCopy all{0, 0, from.size};
        vkCmdCopyBuffer(ctx.cmd, from.handle, m_buffer.handle, 1, &all);
        m_frame = ctx.frame->frameNumber;
        m_copied = true;
        m_wanted = false;
    }

private:
    void drop() { renderer().device().destroyBuffer(m_buffer); }
    ve::Buffer m_buffer;
    uint64_t m_frame = 0;
    bool m_wanted = false, m_copied = false;
};

/// The GPU moves particles the way the CPU follows single drops to where they land.
class Particles : public Test {
    vfx::EffectPlayer* m_player = nullptr;
    bool m_armed = false;

    void setup(Context& ctx) override
    {
        sprites();
        SpriteProbe::get();
        ctx.lookAt({0.0f, 4.0f, 12.0f}, {0.0f, 4.0f, 0.0f});
        const std::string file = effect("drops", 1.0f, false,
                                        {layer("Sprites", "Drops", 0.0f,
                                               {{"burst", 300}, {"life", {2.0, 3.0}}, {"shape", "Ball"}, {"shapeSize", {1.0, 0.5, 2.0}}, {"spread", 50}, {"outwards", 0.3},
                                                {"speed", {2.0, 6.0}}, {"drag", 0.6}, {"look", "Liquid"}, {"size", {0.05, 0.1}}})});
        m_player = vfx::play(file, {0.0f, 5.0f, 0.0f}, {.direction = {1.0f, 1.0f, 0.3f}, .size = 1.5f, .seed = 3});
        m_player->gameObject().setParent(&ctx.root());
    }
    void update(Context& ctx, float) override
    {
        if (!m_armed && ctx.time() > 0.6f) {
            SpriteProbe::get().arm();
            m_armed = true;
        }
        if (!m_armed || !SpriteProbe::get().ready()) return;
        const vfx::SpriteEmitter& e = *m_player->instance()->sprites("Drops");
        const std::vector<Sprite> gpu = SpriteProbe::get().of(e);
        ctx.check("all of them are there", gpu.size() == 300, std::to_string(gpu.size()));
        float off = 0.0f, sizes = 0.0f;
        for (uint32_t n = 0; n < uint32_t(gpu.size()); ++n) {
            vfx::LaunchedSprite p = vfx::launchSprite(e.gpu, n);
            const float dt = 1.0f / 30.0f;
            for (int i = 0; i < int(std::lround(gpu[n].age / dt)); ++i) {
                p.velocity = (p.velocity + glm::vec3(e.gpu.force) * dt) * std::exp(-e.gpu.force.w * dt);
                p.position += p.velocity * dt;
            }
            off = std::max(off, glm::distance(p.position, gpu[n].position));
            sizes = std::max(sizes, std::abs(p.size - gpu[n].size));
        }
        ctx.check("they have moved", !gpu.empty() && gpu[0].age > 0.4f);
        ctx.check("the CPU finds the same places", off < 0.01f, "up to " + fmt(off, 4) + " m apart");
        ctx.check("and sizes", sizes < 1e-4f);
        ctx.check("size 1.5 is half as large again", e.gpu.life.z == 0.05f * 0.5f * 1.5f && std::abs(e.gpu.force.y + 9.81f * 1.5f) < 1e-3f);
        ctx.pass();
    }
};
TB_TEST(Particles, "effects.particles", "The particles of an effect file, on the GPU and as the CPU follows them");

/// What particles do where they hit something: in the picture, and behind the camera.
class Collisions : public Test {
    std::vector<vfx::EffectPlayer*> m_players;
    bool m_armed = false;

    void setup(Context& ctx) override
    {
        sprites();
        SpriteProbe::get();
        box(ctx, "Floor", {0.0f, -0.05f, 0.0f}, {30.0f, 0.05f, 30.0f}, {0.4f, 0.4f, 0.4f, 1.0f}, ve::BodyType::Static);
        box(ctx, "Block", {2.0f, 0.5f, 0.0f}, glm::vec3(0.5f), {0.5f, 0.3f, 0.2f, 1.0f}, ve::BodyType::Static);
        ctx.lookAt({0.0f, 3.0f, 9.0f}, {0.0f, 0.5f, 0.0f});
        for (const char* hit : {"Bounce", "Stick", "Die", "Through"}) {
            const std::string file = effect(std::string("hit_") + hit, 1.0f, false,
                                            {layer("Sprites", "Balls", 0.0f, {{"burst", 64}, {"life", {5.0, 5.0}}, {"shape", "Box"}, {"shapeSize", {0.6, 0.2, 0.6}}, {"speed", {0, 0}}},
                                                   {module("Collision", {{"hit", hit}, {"bounce", 0.5}})})});
            m_players.push_back(vfx::play(file, {-3.0f + 1.5f * float(m_players.size()), 2.0f, 2.5f}));
        }
        const std::string stick = "effects/made_by_test_hit_Stick.effect";
        m_players.push_back(vfx::play(stick, {2.0f, 2.5f, 0.0f}));   // onto the block
        m_players.push_back(vfx::play(stick, {0.0f, 2.0f, 14.0f}));  // where nobody looks
        for (auto* p : m_players) p->gameObject().setParent(&ctx.root());
    }
    void update(Context& ctx, float) override
    {
        if (!m_armed && ctx.time() > 1.0f) {
            SpriteProbe::get().arm();
            m_armed = true;
        }
        if (!m_armed || !SpriteProbe::get().ready()) return;
        struct Found {
            size_t count;
            float low = 1e9f, high = -1e9f, fastest = 0.0f;
        };
        std::vector<Found> f;
        for (auto* p : m_players) {
            const auto all = SpriteProbe::get().of(*p->instance()->sprites("Balls"));
            Found& o = f.emplace_back(Found{all.size()});
            for (const Sprite& s : all) {
                o.low = std::min(o.low, s.position.y);
                o.high = std::max(o.high, s.position.y);
                o.fastest = std::max(o.fastest, glm::length(s.velocity));
            }
        }
        const auto said = [](const Found& o) { return std::to_string(o.count) + " at " + fmt(o.low) + " to " + fmt(o.high) + " m"; };
        ctx.check("Bounce: they stay above the floor", f[0].count == 64 && f[0].low > -0.03f, said(f[0]));
        ctx.check("Bounce: they come up again", f[0].high > 0.1f, said(f[0]));
        ctx.check("Stick: they lie on it", f[1].count == 64 && f[1].low > -0.03f && f[1].high < 0.06f && f[1].fastest < 0.01f, said(f[1]));
        ctx.check("Die: they are gone", f[2].count == 0, said(f[2]));
        ctx.check("Through: they fall on", f[3].count == 64 && f[3].high < -1.0f, said(f[3]));
        ctx.check("they land on things too", f[4].count == 64 && f[4].low > 0.95f && f[4].high < 1.1f, said(f[4]));
        ctx.check("and where the camera doesn't look", f[5].count == 64 && f[5].low > -0.03f && f[5].high < 0.06f, said(f[5]));
        ctx.pass();
    }
};
TB_TEST(Collisions, "effects.collision", "Particles bounce, stick and die on what they hit, in view or not");

/// Nearer particles are drawn over further ones, whatever order the effects began in.
class Sorted : public Test {
    TextureProbe* m_probe = nullptr;
    int m_round = 0;
    bool m_armed = false;
    float m_since = 0.0f;
    std::vector<vfx::EffectPlayer*> m_players;
    glm::vec3 m_seen[2]{};

    void setup(Context& ctx) override
    {
        sprites();
        ctx.lookAt({0.0f, 2.0f, 6.0f}, {0.0f, 2.0f, 0.0f});
        m_probe = &probe("Testbed effect colour", ve::RenderStage::Transparent, 901, [](ve::Renderer& r, ve::RenderGraph&) { return r.sceneColor(); }, 8u);
        begin();
    }
    void begin()
    {
        for (auto* p : m_players) p->gameObject().destroy();
        m_players.clear();
        // Two solid discs, one behind the other; the second time the nearer one is the older.
        const auto disc = [](const char* name, Json color) {
            return effect(name, 9.0f, false, {layer("Sprites", "Disc", 0.0f, {{"burst", 1}, {"life", {9, 9}}, {"speed", {0, 0}}, {"weight", 0}, {"look", "Lit"}, {"picture", "Splat"}, {"size", {3, 3}}, {"color", std::move(color)}})});
        };
        const std::string red = disc("red", {1, 0.02, 0.02, 1}), green = disc("green", {0.02, 1, 0.02, 1});
        const auto put = [&](const std::string& file, float z) { m_players.push_back(vfx::play(file, {0.0f, 2.0f, z}, {.seed = 5})); };
        if (m_round == 0) {
            put(green, -1.0f);
            put(red, 1.0f);
        } else {
            put(red, 1.0f);
            put(green, -1.0f);
        }
        m_since = 0.0f;
        m_armed = false;
    }
    void update(Context& ctx, float dt) override
    {
        m_since += dt;
        if (!m_armed && m_since > 0.3f) {
            m_probe->arm();
            m_armed = true;
        }
        if (!m_armed || !m_probe->ready()) return;
        const auto* px = static_cast<const uint16_t*>(m_probe->data()) + (size_t(m_probe->height() / 2) * m_probe->width() + m_probe->width() / 2) * 4;
        const glm::vec2 rg = glm::unpackHalf2x16(uint32_t(px[0]) | uint32_t(px[1]) << 16);
        m_seen[m_round] = {rg, glm::unpackHalf2x16(uint32_t(px[2])).x};
        if (++m_round < 2) return begin();
        ctx.check("the nearer one is in front", m_seen[0].r > m_seen[0].g * 3.0f && m_seen[0].r > 0.01f, fmt(m_seen[0]));
        ctx.check("also when it is the older one", m_seen[1].r > m_seen[1].g * 3.0f, fmt(m_seen[1]));
        ctx.check("both are in view", sprites().pool()->drawn() == 2, std::to_string(sprites().pool()->drawn()));
        for (auto* p : m_players) p->gameObject().destroy();
        ctx.pass();
    }
};
TB_TEST(Sorted, "effects.sorted", "Particles of different effects cover each other by distance");

/// Lamps, marks and stains: there while they should be, on what they hit, and gone afterwards.
class Layers : public Test {
    ve::ComponentRef<vfx::EffectPlayer> m_player;
    ve::GameObject* m_crate = nullptr;
    uint32_t m_before = 0, m_mostDecals = 0;
    float m_first = 0.0f, m_last = 0.0f;
    bool m_shifted = false;
    ve::DecalSystem& decals() { return ve::GameObject::renderer().decals(); }

    static int lamps(float* brightest = nullptr)
    {
        int n = 0;
        ve::Engine::get().scene().forEachActive<ve::PointLight>([&](ve::PointLight& l) {
            if (l.gameObject().name() != "Effect light") return;
            ++n;
            if (brightest) *brightest = l.intensity;
        });
        return n;
    }
    void setup(Context& ctx) override
    {
        sprites();
        box(ctx, "Floor", {0.0f, -0.05f, 0.0f}, {20.0f, 0.05f, 20.0f}, {0.4f, 0.4f, 0.4f, 1.0f}, ve::BodyType::Static);
        m_crate = &box(ctx, "Lift", {3.0f, 0.5f, 0.0f}, glm::vec3(0.5f), {0.5f, 0.3f, 0.2f, 1.0f}, ve::BodyType::Kinematic);
        ctx.lookAt({0.0f, 3.0f, 7.0f}, {1.0f, 0.5f, 0.0f});
        decals().clear();
        const std::string file = effect("layers", 0.5f, false,
                                        {layer("Light", "Lamp", 0.5f, {{"brightness", 20}}), layer("Mark", "Mark", 0.0f, {{"size", {0.5, 0.5}}}),
                                         layer("Sprites", "Drops", 0.0f, {{"burst", 60}, {"life", {2, 2}}, {"speed", {1, 3}}, {"look", "Liquid"}},
                                               {module("Collision", {{"hit", "Die"}}), module("Stains", {{"share", 0.25}, {"most", 10}, {"stays", 0.0}})})});
        m_player = vfx::play(file, {0.0f, 0.01f, 0.0f}, {.seed = 11});
        const std::string mark = effect("mark", 0.1f, false, {layer("Mark", "Mark", 0.0f, {{"stays", 0.0}})});
        vfx::play(mark, {3.0f, 1.0f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        m_mostDecals = std::max(m_mostDecals, decals().count());
        float bright = 0.0f;
        if (lamps(&bright) > 0) {
            if (m_first == 0.0f) m_first = bright;
            m_last = bright;
        }
        if (!m_shifted && ctx.time() > 0.5f) {
            m_shifted = true;
            m_crate->transform().setPosition({3.0f, 1.5f, 0.0f});
        }
        if (ctx.time() < 3.0f) return;
        ctx.check("the lamp dims over its length", m_first > 10.0f && m_last < m_first * 0.4f, fmt(m_first, 1) + " to " + fmt(m_last, 1));
        ctx.check("and is gone", lamps() == 0);
        ctx.check("two marks and ten stains", decals().count() == 12, std::to_string(decals().count()));
        float onFloor = 0.0f, lifted = -1.0f;
        for (const auto& e : decals().entries())
            if (e.serial != 0) {
                if (e.parent != 0) lifted = e.world[3].y;
                else onFloor = std::max(onFloor, std::abs(e.world[3].y));
            }
        ctx.check("the stains are on the floor", onFloor < 0.03f, fmt(onFloor));
        ctx.check("a mark moves with what it is on", std::abs(lifted - 2.0f) < 0.02f, fmt(lifted));
        ctx.check("the effect is over and its object gone", m_player.get() == nullptr);
        ctx.check("its particles' room is free again", sprites().pool()->reserved() == 0, std::to_string(sprites().pool()->reserved()));
        decals().clear();
        ctx.pass();
    }
};
TB_TEST(Layers, "effects.layers", "An effect's lamp, mark and the stains its drops leave");

/// What a game does with effects: the component, play(), controls, stopping, following, and edits while they play.
class Playing : public Test {
    vfx::EffectPlayer* m_fountain = nullptr;
    ve::ComponentRef<vfx::EffectPlayer> m_follower;
    ve::GameObject* m_cart = nullptr;
    ve::GameObject* m_owner = nullptr;
    int m_step = 0;
    std::string m_loop;

    float timeout() const override { return 30.0f; }
    void setup(Context& ctx) override
    {
        sprites();
        ctx.lookAt({0.0f, 2.0f, 7.0f}, {0.0f, 1.0f, 0.0f});
        m_owner = &ctx.spawn("Fountain");
        m_fountain = &m_owner->addComponent<vfx::EffectPlayer>();
        m_fountain->effect = "effects/fountain.effect"; // (a file, with a control)
        m_fountain->controls = "flow:2";
        m_cart = &ctx.spawn("Cart");
        m_loop = effect("loop", 0.5f, true, {layer("Sprites", "Puffs", 0.0f, {{"burst", 10}, {"life", {0.2, 0.2}}}), layer("Nobody knows this", "Strange", 0.0f, Json::object())});
        m_follower = vfx::play(m_loop, {1.0f, 0.0f, 0.0f}, {.follow = m_cart});
    }
    void update(Context& ctx, float) override
    {
        const float t = ctx.time();
        vfx::EffectPlayer* follower = m_follower.get();
        if (m_step == 0 && t > 1.3f) {
            ++m_step;
            const auto* water = m_fountain->instance() ? m_fountain->instance()->sprites("Water") : nullptr;
            const float rate = water ? float(water->born) / m_fountain->instance()->total() : 0.0f;
            ctx.check("the component plays by itself, its control doubles the rate", std::abs(rate - 240.0f) < 12.0f, fmt(rate, 0) + " a second");
            ctx.check("an unknown layer is left out", follower && follower->instance()->file().layers.size() == 1);
            const uint32_t born = follower ? follower->instance()->sprites("Puffs")->born : 0;
            ctx.check("it repeats", born == 30, std::to_string(born) + " born in three rounds");
            m_cart->transform().setPosition({0.0f, 3.0f, 0.0f});
            Json edited = *ve::DataAssets::get(m_loop);
            edited["layers"][0]["fields"]["speed"] = {7.0, 7.0};
            ve::DataAssets::set(m_loop, edited);
        } else if (m_step == 1 && t > 1.6f) {
            ++m_step;
            ctx.check("it follows its object", follower && glm::distance(follower->instance()->position(), glm::vec3(1.0f, 3.0f, 0.0f)) < 1e-3f);
            const auto* puffs = follower ? follower->instance()->sprites("Puffs") : nullptr;
            ctx.check("an edit shows while it plays on", puffs && puffs->gpu.launch.x == 7.0f && follower->instance()->total() > 1.2f);
            if (follower) follower->stop();
            m_fountain->stop();
        } else if (m_step == 2 && t > 1.95f) {
            ++m_step;
            ctx.check("stopped, it ends when its last particle does", !follower && m_fountain->playing());
        } else if (m_step == 3 && t > 3.0f) {
            ++m_step;
            ctx.check("the component's too, and its object stays", !m_fountain->playing() && !m_owner->isDestroyed());
            m_fountain->play();
            m_follower = vfx::play(m_loop, {0.0f, 0.0f, 0.0f}, {.follow = m_cart});
            m_cart->destroy();
        } else if (m_step == 4 && t > 3.2f) {
            ctx.check("it plays again when told to", m_fountain->playing());
            ctx.check("an effect goes with the object it follows", m_follower.get() == nullptr);
            // The pool has an end, and what is given back can be used again.
            vfx::SpritePool& pool = *sprites().pool();
            {
                const auto half = pool.add(vfx::SpritePool::kSprites / 2);
                const auto most = pool.add(vfx::SpritePool::kSprites);
                ctx.check("there is an end to the pool", half && !most);
            }
            ctx.check("and room again afterwards", pool.add(vfx::SpritePool::kSprites / 2) != nullptr);
            ctx.pass();
        }
    }
};
TB_TEST(Playing, "effects.playing", "Effects on objects and from code: controls, rounds, stopping, following, live edits");

// --- Kinds of layers and modules a game adds -----------------------------------------

int g_ticks = 0;
/// A layer that only counts.
struct TickLayer : vfx::EffectLayer {
    int each = 2; ///< added at each step
    struct Run : vfx::EffectRun {
        void update(const vfx::EffectLayer& l, const vfx::EffectStep& step) override
        {
            if (step.on) g_ticks += static_cast<const TickLayer&>(l).each;
        }
    };
    std::unique_ptr<vfx::EffectRun> run() const override { return std::make_unique<Run>(); }
};
VE_REGISTER_TYPE(TickLayer, "Testbed tick")
{
    t.category("Testbed").kindOf<vfx::EffectLayer>();
    t.field("each", &TickLayer::each);
}
/// A module with a shader of its own (shaders/testbed_effect_lift.comp).
struct LiftModule : vfx::EffectModule {
    float speed = 2.0f; ///< m/s
    void apply(vfx::SpriteEmitter& s, const vfx::EffectStep&) const override { s.programs.push_back({"testbed_effect_lift.comp", {glm::vec4(speed)}}); }
};
VE_REGISTER_TYPE(LiftModule, "Testbed lift")
{
    t.category("Testbed").kindOf<vfx::EffectModule>();
    t.field("speed", &LiftModule::speed);
}

/// A game's own layer and module work like the built-in ones and are listed with them.
class OwnKinds : public Test {
    vfx::EffectPlayer* m_player = nullptr;
    bool m_armed = false;

    void setup(Context& ctx) override
    {
        sprites();
        SpriteProbe::get();
        ctx.lookAt({0.0f, 2.0f, 9.0f}, {0.0f, 2.0f, 0.0f});
        g_ticks = 0;
        m_player = vfx::play(effect("own", 5.0f, false, {layer("Testbed tick", "Ticks", 0.5f, {{"each", 3}}), layer("Sprites", "Balls", 0.0f, {{"burst", 20}, {"life", {5, 5}}}, {module("Testbed lift", {{"speed", 3.0}})})}),
                             glm::vec3(0.0f));
        m_player->gameObject().setParent(&ctx.root());
    }
    void update(Context& ctx, float) override
    {
        if (!m_armed && ctx.time() > 0.8f) {
            m_armed = true;
            SpriteProbe::get().arm();
        }
        if (!m_armed || !SpriteProbe::get().ready()) return;
        ctx.check("its layer ran for its length", g_ticks == 45, std::to_string(g_ticks) + " (3 x 15 steps)");
        const auto balls = SpriteProbe::get().of(*m_player->instance()->sprites("Balls"));
        bool lifted = balls.size() == 20;
        for (const Sprite& s : balls) lifted &= s.velocity == glm::vec3(0.0f, 3.0f, 0.0f) && s.position.y > 1.5f;
        ctx.check("its module's shader moved the particles", lifted, balls.empty() ? "none" : fmt(balls[0].position));
        size_t layers = 0, modules = 0;
        for (const ve::TypeInfo* t : ve::TypeRegistry::get().kindsOf<vfx::EffectLayer>()) layers += t->name == "Testbed tick" || t->name == "Sprites";
        for (const ve::TypeInfo* t : ve::TypeRegistry::get().kindsOf<vfx::EffectModule>()) modules += t->name == "Testbed lift" || t->name == "Wind";
        ctx.check("both are listed for the editor", layers == 2 && modules == 2);
        ctx.pass();
    }
};
TB_TEST(OwnKinds, "effects.own_kinds", "A layer and a module that a game adds, with a shader of its own");

/// Curves and gradients, and how they are written.
class Curves : public Test {
    void setup(Context& ctx) override
    {
        const ve::Curve curve{{1.0f, 0.0f}, {0.0f, 2.0f}, {0.5f, 4.0f}}; // (in any order)
        ctx.check("a curve goes through its keys", curve.at(0.0f) == 2.0f && std::abs(curve.at(0.5f) - 4.0f) < 1e-5f && curve.at(1.0f) == 0.0f);
        bool within = true;
        for (int i = 0; i <= 100; ++i) within &= curve.at(float(i) * 0.01f) <= 4.00001f && curve.at(float(i) * 0.01f) >= -0.00001f;
        ctx.check("never beyond them", within && curve.at(-1.0f) == 2.0f && curve.at(2.0f) == 0.0f);
        ve::Curve read;
        ve::detail::fromJson(ve::detail::toJson(curve), read);
        ctx.check("written and read it is the same", read == curve);
        ve::detail::fromJson(Json(3.0f), read);
        ctx.check("a number is a curve that stays there", read.constant() && read.at(0.7f) == 3.0f);
        const ve::Gradient gradient{{0.0f, {8.0f, 0.0f, 0.0f, 1.0f}}, {1.0f, {0.0f, 0.0f, 2.0f, 0.0f}}};
        const glm::vec4 middle = gradient.at(0.5f);
        ctx.check("a gradient goes straight from key to key", glm::distance(middle, glm::vec4(4.0f, 0.0f, 1.0f, 0.5f)) < 1e-4f);
        ve::Gradient colour;
        ve::detail::fromJson(ve::detail::toJson(gradient), colour);
        ctx.check("written and read too", colour == gradient);
        ve::detail::fromJson(Json::array({0.1f, 0.2f, 0.3f, 1.0f}), colour);
        ctx.check("a plain colour is one everywhere", colour.constant() && std::abs(colour.at(0.9f).g - 0.2f) < 1e-6f);
        ctx.pass();
    }
    void update(Context&, float) override {}
};
TB_TEST(Curves, "effects.curves", "Curves and gradients: values between keys, and in files");

/// Far more than an effect has: soft lit smoke that covers itself many times, in front of the camera.
class Heavy : public Test {
    static constexpr int kPuffs = 20000;
    float m_simulation = 0.0f, m_drawing = 0.0f;
    uint32_t m_alive = 0, m_drawn = 0;
    int m_frames = 0;
    vfx::EffectPlayer* m_player = nullptr;

    float timeout() const override { return 60.0f; }
    void setup(Context& ctx) override
    {
        sprites();
        ctx.lookAt({0.0f, 3.0f, 16.0f}, {0.0f, 3.0f, 0.0f});
        m_player = vfx::play(effect("heavy", 9.0f, false, {layer("Sprites", "Smoke", 0.0f,
                      {{"burst", kPuffs}, {"life", {20, 20}}, {"shape", "Box"}, {"shapeSize", {14, 6, 14}}, {"speed", {0, 0.5}}, {"weight", 0}, {"look", "Lit"}, {"picture", "Smoke"}, {"size", {0.3, 0.6}}, {"color", {0.5, 0.5, 0.5, 0.2}}},
                      {module("Turbulence"), module("Wind"), module("Collision")})}), {0.0f, 3.0f, 0.0f}, {.seed = 3});
    }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 1.0f) return;
        const auto& simulation = *ve::GameObject::renderer().graph().findPass<vfx::EffectSimulationPass>();
        m_simulation += simulation.lastGpuTimeMs;
        m_drawing += sprites().lastGpuTimeMs;
        m_alive = sprites().pool()->alive();
        m_drawn = std::max(m_drawn, sprites().pool()->drawn());
        if (++m_frames < 60) return;
        ctx.check("all of them live", m_alive == uint32_t(kPuffs), std::to_string(m_alive));
        ctx.check("and most are in view", m_drawn > uint32_t(kPuffs) / 2, std::to_string(m_drawn));
        ctx.check("GPU ms on average: simulation " + fmt(m_simulation / 60.0f) + ", drawing " + fmt(m_drawing / 60.0f), true);
        m_player->gameObject().destroy(); // (the tests after it want the room)
        ctx.pass();
    }
};
TB_TEST(Heavy, "effects.heavy", "Twenty thousand lit particles with three modules, and what they cost");

} // namespace
