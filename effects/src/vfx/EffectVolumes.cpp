#include "vfx/EffectVolumes.hpp"

#include "vfx/Effect.hpp"

#include "vfx/EffectBudget.hpp"

#include "vfx/Atmosphere.hpp"
#include "vfx/Noise.hpp"
#include "vfx/VolumetricFog.hpp"

#include <ve/render/FrameData.hpp>
#include <ve/render/Texture.hpp>
#include <ve/render/passes/BuiltinPasses.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>

namespace vfx {

namespace {

// --- fluid.glsl ----------------------------------------------------------------------

struct FluidPush {
    glm::uvec4 src{ve::kInvalidIndex};
    uint32_t dst = 0, mode = 0, flags = 0, cells = 0;
    float cell = 0.0f, dt = 0.0f, time = 0.0f;
    uint32_t noise = 0;
    VkDeviceAddress steps = 0;
    uint32_t step = 0;
    float amount = 0.0f;
};
static_assert(sizeof(FluidPush) == 64);
constexpr uint32_t kReset = 1u;
constexpr uint32_t kLocalXY = 8, kLocalZ = 4; // the work group
constexpr int kLevels = 3;                    // pressure grids: full, half, quarter

// --- effect_volumes.glsl ---------------------------------------------------------------

struct GpuVolume {
    glm::vec4 rows[3];
    glm::vec4 box;
    glm::uvec4 tex;
    glm::vec4 look, albedo, flame;
    glm::uvec4 more{ve::kInvalidIndex};
};
static_assert(sizeof(GpuVolume) == 144);

constexpr size_t kLamps = 3; // that light one volume
struct LampPush {
    glm::vec4 place[kLamps], color[kLamps];
    VkDeviceAddress volumes;
    uint32_t volume, count, cells, dst;
};
static_assert(sizeof(LampPush) <= 128);

struct MarchPush {
    VkDeviceAddress volumes;
    uint32_t count, depth, steps;
};
struct SunPush {
    glm::vec4 corner, across, up, way;
    VkDeviceAddress volumes;
    uint32_t count, dst, size;
};
struct ResolvePush {
    uint32_t current, currentDistance, history, valid;
    float blend;
};
struct ApplyPush {
    glm::vec4 fog;
    uint32_t color, distance, depthTex, fogTex;
};
struct MotionPush {
    uint32_t color, distance;
};

constexpr VkFormat kFour = VK_FORMAT_R16G16B16A16_SFLOAT, kTwo = VK_FORMAT_R16G16_SFLOAT, kOne = VK_FORMAT_R32_SFLOAT, kRecord = VK_FORMAT_R8G8_UNORM;
constexpr uint32_t kSteps = 512;    // of all volumes in a frame
constexpr uint32_t kSunMap = 256;   // texels
constexpr float kTick = 1.0f / 60.0f; // a step of a recording (s)

// --- Recordings: when its moments are ----------------------------------------------------

constexpr int kAcross = 4, kDeep = 3; // moments side by side in the texture
constexpr float kRound = 2.4f, kSeam = 0.4f; // one that repeats: its length, what its end fades into (s)
/// Before that it burns in, until its smoke has filled the box (s).
float warmOf(const VolumeRecipe& r) { return std::clamp(0.45f * r.width * float(r.tall) / float(r.cells), 2.5f, 8.0f); }

int momentsOf(const VolumeRecipe& r) { return kAcross * kDeep * (r.tall > r.cells ? 2 : 4); }
float totalOf(const VolumeRecipe& r) { return r.loop ? warmOf(r) + kRound + kSeam : r.total; }
/// Close together at first, when a bang is fast.
float momentTime(const VolumeRecipe& r, int i)
{
    const float u = float(i) / float(momentsOf(r) - 1);
    return r.loop ? warmOf(r) + (kRound + kSeam) * u : r.total * u * std::sqrt(u);
}
float momentAt(const VolumeRecipe& r, float time)
{
    const float n = float(momentsOf(r) - 1);
    return r.loop ? std::clamp((time - warmOf(r)) / (kRound + kSeam), 0.0f, 1.0f) * n : std::pow(std::clamp(time / std::max(r.total, 0.01f), 0.0f, 1.0f), 2.0f / 3.0f) * n;
}
int tileOf(const VolumeRecipe& r, int moment)
{
    const int up = momentsOf(r) / (kAcross * kDeep);
    return moment % kAcross | (moment / kAcross % up) << 8 | (moment / kAcross / up) << 16;
}

glm::vec3 centerOf(const VolumeEmitter& e) { return e.position + glm::vec3(0.0f, e.recipe.width * float(e.recipe.tall) / float(e.recipe.cells) * 0.5f * e.size, 0.0f); }
float radiusOf(const VolumeEmitter& e)
{
    const float w = e.recipe.width * 0.5f, h = w * float(e.recipe.tall) / float(e.recipe.cells);
    return std::sqrt(2.0f * w * w + h * h) * e.size;
}

} // namespace

// -----------------------------------------------------------------------------
// VolumeRecipe, VolumeEmitter
// -----------------------------------------------------------------------------

float VolumeRecipe::feedAt(float time) const
{
    if (loop) {
        // (It starts as its curve does, and then stays at the middle of it.)
        return time < 1.0f ? std::max(amount[0], std::min(time * 4.0f, 1.0f) * amount[8]) : amount[8];
    }
    if (time > feeds) return 0.0f;
    const float x = std::clamp(time / std::max(feeds, 1e-3f), 0.0f, 1.0f) * float(amount.size() - 1);
    const size_t i = std::min(size_t(x), amount.size() - 2);
    return glm::mix(amount[i], amount[i + 1], x - float(i));
}

void VolumeEmitter::step(const Step& step)
{
    age += step.dt;
    m_pending += step.dt;
    if (!live) return;
    if (m_steps.size() >= kSteps) m_steps.clear(); // (nothing has been drawn for long: don't hoard)
    m_steps.push_back(step);
}

void VolumeEmitter::restart()
{
    age = m_pending = m_phase = 0.0f;
    m_steps.clear();
    m_recording = -1;
    m_follows = false;
    m_fresh = true;
}

// -----------------------------------------------------------------------------
// VolumePool
// -----------------------------------------------------------------------------

VolumePool::~VolumePool()
{
    ve::Device* d = &m_renderer.device();
    for (auto* set : {&m_steps, &m_volumes})
        for (ve::Buffer& b : *set)
            if (b.handle) d->deferDestroy([d, b]() mutable { d->destroyBuffer(b); });
}

std::shared_ptr<VolumeEmitter> VolumePool::add()
{
    auto e = std::make_shared<VolumeEmitter>();
    m_emitters.push_back(e);
    return e;
}

uint32_t VolumePool::recordings() const
{
    return uint32_t(std::count_if(m_recordings.begin(), m_recordings.end(), [](const Recording& r) { return r.done; }));
}

uint64_t VolumePool::memory() const
{
    uint64_t sum = 0;
    for (const ve::TextureId id : m_all) {
        const auto& d = m_renderer.graph().get(id).desc;
        sum += uint64_t(d.width) * d.height * d.depth * (d.format == kFour ? 8 : d.format == kRecord ? 2 : 4);
    }
    return sum;
}

ve::TextureId VolumePool::take(VkFormat format, int across, int up, int deep)
{
    auto& free = m_free[{int(format), across, up, deep}];
    if (!free.empty()) {
        const ve::TextureId t = free.back();
        free.pop_back();
        return t;
    }
    const ve::TextureId t = m_renderer.graph().createTexture(
        "EffectVolume" + std::to_string(m_names++),
        {.format = format, .width = uint32_t(across), .height = uint32_t(up), .depth = uint32_t(deep), .storage = true});
    m_all.push_back(t);
    return t;
}

void VolumePool::give(ve::TextureId& texture)
{
    if (texture == ve::kNoTexture) return;
    const auto& d = m_renderer.graph().get(texture).desc;
    m_free[{int(d.format), int(d.width), int(d.height), int(d.depth)}].push_back(texture);
    texture = ve::kNoTexture;
}

int VolumePool::takeFluid(int cells, int tall)
{
    size_t i = 0;
    while (i < m_fluids.size() && m_fluids[i].used) ++i;
    if (i >= kSimulated) return -1;
    if (i == m_fluids.size()) m_fluids.emplace_back();
    m_fluids[i] = {true, cells, tall, take(kFour, cells, tall, cells), take(kFour, cells, tall, cells)};
    return int(i);
}

void VolumePool::dropFluid(int& fluid)
{
    if (fluid < 0) return;
    Fluid& f = m_fluids[size_t(fluid)];
    give(f.velocity);
    give(f.matter);
    f.used = false;
    fluid = -1;
}

VolumePool::Scratch& VolumePool::scratch(int cells, int tall)
{
    const auto at = m_scratch.find({cells, tall});
    if (at != m_scratch.end()) return at->second;
    Scratch s{};
    for (ve::TextureId* t : {&s.velocity, &s.matter, &s.curl, &s.carried}) *t = take(kFour, cells, tall, cells);
    for (int i = 0; i < kLevels; ++i) {
        for (ve::TextureId& t : s.pressure[i]) t = take(kOne, cells >> i, tall >> i, cells >> i);
        s.divergence[i] = take(kOne, cells >> i, tall >> i, cells >> i);
    }
    return m_scratch[{cells, tall}] = s;
}

void VolumePool::drop(Recording& r)
{
    dropFluid(r.fluid);
    give(r.texture);
    r = {};
}

int VolumePool::record(const VolumeRecipe& recipe)
{
    for (size_t i = 0; i < m_recordings.size(); ++i)
        if (m_recordings[i].texture != ve::kNoTexture && m_recordings[i].recipe == recipe) return int(i);
    // Unfinished ones that nobody plays make way (an edit in the editor makes a new one each time).
    for (Recording& r : m_recordings)
        if (r.texture != ve::kNoTexture && !r.done && r.seen + 2 < m_frame) drop(r);
    const int up = momentsOf(recipe) / (kAcross * kDeep);
    const glm::ivec3 size(recipe.cells * kAcross, recipe.tall * up, recipe.cells * kDeep);
    const uint64_t bytes = uint64_t(size.x) * uint64_t(size.y) * uint64_t(size.z) * 2;
    // Room: the one that wasn't played for longest goes.
    for (;;) {
        uint64_t sum = bytes;
        Recording* oldest = nullptr;
        for (Recording& r : m_recordings) {
            sum += r.bytes;
            if (r.texture != ve::kNoTexture && r.seen + 2 < m_frame && (!oldest || r.seen < oldest->seen)) oldest = &r;
        }
        if (sum <= kRecorded) break;
        if (!oldest) return -1; // (all of them are playing)
        ve::TextureId t = oldest->texture;
        oldest->texture = ve::kNoTexture;
        drop(*oldest);
        m_renderer.graph().recreateTexture(t, {.format = kRecord, .width = uint32_t(size.x), .height = uint32_t(size.y), .depth = uint32_t(size.z), .storage = true});
        give(t);
    }
    const int fluid = takeFluid(recipe.cells, recipe.tall);
    if (fluid < 0) return -1;
    size_t i = 0;
    while (i < m_recordings.size() && m_recordings[i].texture != ve::kNoTexture) ++i;
    if (i == m_recordings.size()) m_recordings.emplace_back();
    Recording& r = m_recordings[i];
    r = {};
    r.recipe = recipe;
    r.fluid = fluid;
    r.texture = take(kRecord, size.x, size.y, size.z);
    r.bytes = bytes;
    r.seen = m_frame;
    return int(i);
}

void VolumePool::gather(ve::FrameData& frame)
{
    ++m_frame;
    m_slot = FrameBuffers::slot(m_renderer);
    m_jobs.clear();
    std::vector<std::shared_ptr<VolumeEmitter>> all;
    std::erase_if(m_emitters, [&](const auto& w) {
        if (auto e = w.lock()) { all.push_back(std::move(e)); return false; }
        return true;
    });
    // What they held that are gone.
    std::vector<bool> fluids(m_fluids.size()), shown(m_shown.size());
    for (const auto& e : all) {
        if (e->idle) continue;
        if (e->m_fluid >= 0) fluids[size_t(e->m_fluid)] = true;
        if (e->m_shown >= 0) shown[size_t(e->m_shown)] = true;
    }
    for (const Recording& r : m_recordings)
        if (r.fluid >= 0) fluids[size_t(r.fluid)] = true;
    for (size_t i = 0; i < m_fluids.size(); ++i)
        if (m_fluids[i].used && !fluids[i]) { int f = int(i); dropFluid(f); }
    const auto hide = [&](int& index) {
        if (index < 0) return;
        Shown& s = m_shown[size_t(index)];
        for (ve::TextureId* t : {&s.matter, &s.shade, &s.glow[0], &s.glow[1], &s.lamps}) give(*t);
        s.used = false;
        index = -1;
    };
    for (size_t i = 0; i < m_shown.size(); ++i)
        if (m_shown[i].used && !shown[i]) { int s = int(i); hide(s); }
    std::erase_if(all, [](const auto& e) {
        if (e->idle) e->m_fluid = e->m_shown = -1;
        return e->idle || e->m_pending + e->age <= 0.0f;
    });

    // Those that look largest first; what is out of view is neither lit nor drawn.
    const glm::vec3 eye(frame.globals.cameraPosition);
    const ve::Frustum frustum = ve::Frustum::fromMatrix(frame.globals.viewProj);
    const auto large = [&](const VolumeEmitter& e) {
        const float r = radiusOf(e);
        if (!frustum.intersectsSphere(centerOf(e), r * 1.3f)) return 0.0f;
        return r / std::max(glm::distance(eye, centerOf(e)) - r, 0.5f) * (0.2f + e.presence);
    };
    std::stable_sort(all.begin(), all.end(), [&](const auto& a, const auto& b) { return large(*a) > large(*b); });
    uint32_t count = 0, steps = 0;
    for (const auto& e : all) {
        const bool visible = large(*e) > 0.004f && count < std::min(kShown, effectLimits().volumes);
        Job job;
        job.emitter = e;
        if (e->live) {
            // (A bang goes on out of view; a fire that burns on waits.)
            if (!visible && e->recipe.loop) e->m_steps.clear();
            if (e->m_fluid >= 0 && (m_fluids[size_t(e->m_fluid)].cells != e->recipe.cells || m_fluids[size_t(e->m_fluid)].tall != e->recipe.tall)) {
                dropFluid(e->m_fluid);
                e->m_fresh = true;
            }
            if (e->m_fluid < 0 && !e->m_steps.empty()) {
                e->m_fluid = takeFluid(e->recipe.cells, e->recipe.tall);
                e->m_fresh = true;
            }
            if (e->m_fluid < 0) e->m_steps.clear();
            if (steps + e->m_steps.size() > kSteps - kShown) e->m_steps.resize(kSteps - kShown - steps);
            steps += uint32_t(e->m_steps.size());
        } else {
            const int before = e->m_recording;
            e->m_recording = record(e->recipe);
            if (e->m_recording < 0) { hide(e->m_shown); e->m_pending = 0.0f; continue; }
            Recording& r = m_recordings[size_t(e->m_recording)];
            r.seen = m_frame;
            const float total = totalOf(r.recipe), warm = warmOf(r.recipe);
            if (before != e->m_recording) {
                e->m_follows = r.recipe.loop && !r.done;
                if (r.recipe.loop && r.done) e->m_phase = std::fmod(float(m_frame % 1024) * 0.6180339f, 1.0f) * kRound;
                e->m_fresh = true;
            }
            if (r.recipe.loop) r.passed = std::max(r.passed, e->m_pending);
            else if (!r.done) r.debt = std::max(r.debt, e->age - r.time);
            float at = e->age;
            if (r.recipe.loop) {
                if (e->m_follows && r.time >= warm + kRound) { // from here on it is in the recording
                    e->m_follows = false;
                    e->m_phase = r.time - warm - kRound - e->age;
                }
                at = e->m_follows ? total : warm + e->age + e->m_phase - kRound * std::floor((e->age + e->m_phase) / kRound);
            }
            const float moment = momentAt(r.recipe, at);
            const int last = momentsOf(r.recipe) - 1, k = std::min(int(moment), last);
            if (r.captured > std::min(k + 1, last)) {
                job.tiles[0] = tileOf(r.recipe, k);
                job.tiles[1] = tileOf(r.recipe, std::min(k + 1, last));
                job.between = moment - float(k);
                if (r.recipe.loop && at - warm < kSeam) { // its end runs into its beginning
                    const int end = std::min(int(std::lround(momentAt(r.recipe, at + kRound))), r.captured - 1);
                    job.tiles[2] = tileOf(r.recipe, end);
                    job.seam = 1.0f - (at - warm) / kSeam;
                }
            }
        }
        e->m_pending = 0.0f;
        const bool something = e->live ? e->m_fluid >= 0 : true;
        if (!visible || !something) {
            hide(e->m_shown);
            if (e->live && !e->m_steps.empty()) m_jobs.push_back(std::move(job));
            continue;
        }
        if (e->m_shown >= 0 && (m_shown[size_t(e->m_shown)].cells != e->recipe.cells || m_shown[size_t(e->m_shown)].tall != e->recipe.tall)) hide(e->m_shown);
        if (e->m_shown < 0) {
            size_t i = 0;
            while (i < m_shown.size() && m_shown[i].used) ++i;
            if (i == m_shown.size()) m_shown.emplace_back();
            const int c = e->recipe.cells, t = e->recipe.tall;
            m_shown[i] = {true, c, t, e->live ? ve::kNoTexture : take(kFour, c, t, c), take(kTwo, c / 2, t / 2, c / 2),
                          {take(kFour, c / 4, t / 4, c / 4), take(kFour, c / 4, t / 4, c / 4)}};
            e->m_shown = int(i);
            e->m_fresh = true;
        }
        ++count;
        m_jobs.push_back(std::move(job));
    }
    // Recordings go on even if nobody watches, but one that catches up takes a few frames.
    for (Recording& r : m_recordings) {
        r.steps = 0;
        if (r.texture == ve::kNoTexture || r.done) continue;
        r.debt = std::max(r.debt + std::exchange(r.passed, 0.0f), r.seen == m_frame ? 0.0f : kTick);
        r.steps = std::min(int(r.debt / kTick + (r.recipe.loop ? 0.01f : 0.999f)), 24);
        if (r.time == 0.0f) r.steps = std::max(r.steps, 1);
        if (steps + uint32_t(r.steps) > kSteps - kShown) r.steps = int(kSteps - kShown - steps);
        r.debt = std::max(r.debt - float(r.steps) * kTick, 0.0f);
        if (!r.recipe.loop) r.debt = 0.0f;
        steps += uint32_t(r.steps);
    }
    m_count = count;
    if ((steps > 0 || count > 0) && !m_steps[0].handle) {
        ve::Device& d = m_renderer.device();
        constexpr VkBufferUsageFlags kStorage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        for (ve::Buffer& b : m_steps) b = d.createBuffer(kSteps * sizeof(GpuFluid), kStorage, ve::MemoryUsage::CpuToGpu, "effect volume steps");
        for (ve::Buffer& b : m_volumes) b = d.createBuffer(kShown * sizeof(GpuVolume), kStorage, ve::MemoryUsage::CpuToGpu, "effect volumes");
    }
}

// -----------------------------------------------------------------------------
// EffectVolumeSimulationPass
// -----------------------------------------------------------------------------

EffectVolumeSimulationPass::EffectVolumeSimulationPass(std::shared_ptr<VolumePool> pool)
    : RenderPass("Effect volume simulation", ve::RenderStage::AfterOpaque, 92), m_pool(std::move(pool)) // (after EffectSimulationPass, which steps the editor's effects)
{
}

EffectVolumeSimulationPass::~EffectVolumeSimulationPass()
{
    renderer().setSunFilter({});
    for (ve::PipelineHandle* p : {&m_curl, &m_velocity, &m_matter, &m_divergence, &m_pressure, &m_project, &m_light, &m_lamps, &m_play, &m_sun}) renderer().destroyPipeline(*p);
}

void EffectVolumeSimulationPass::setup(ve::RenderGraph&)
{
    ve::Renderer& r = renderer();
    m_curl = r.createComputePipeline("fluid_curl.comp");
    m_velocity = r.createComputePipeline("fluid_velocity.comp");
    m_matter = r.createComputePipeline("fluid_matter.comp");
    m_divergence = r.createComputePipeline("fluid_divergence.comp");
    m_pressure = r.createComputePipeline("fluid_pressure.comp");
    m_project = r.createComputePipeline("fluid_project.comp");
    m_light = r.createComputePipeline("fluid_light.comp");
    m_lamps = r.createComputePipeline("volume_lamps.comp");
    m_play = r.createComputePipeline("fluid_play.comp");
    m_sun = r.createComputePipeline("volume_sun.comp");
}

void EffectVolumeSimulationPass::prepare(ve::FrameData& frame)
{
    m_pool->gather(frame);
    if (m_noise != 0xFFFFFFFFu || !m_pool->m_steps[0].handle) return;
    if (const auto* sky = graph().findPass<AtmospherePass>()) {
        m_noise = sky->noiseTextureIndex();
    } else {
        constexpr uint32_t kSize = 64;
        const std::vector<uint8_t> texels = generateCloudNoise(kSize);
        m_ownNoise = ve::Texture::create3D(renderer(), kSize, kSize, kSize, VK_FORMAT_R8G8B8A8_UNORM, texels.data(), texels.size());
        m_noise = m_ownNoise->index();
    }
}

void EffectVolumeSimulationPass::execute(ve::RenderContext& ctx)
{
    VolumePool& pool = *m_pool;
    pool.m_simulated = 0;
    const bool recording = std::any_of(pool.m_recordings.begin(), pool.m_recordings.end(), [](const auto& r) { return r.steps > 0; });
    if (pool.m_jobs.empty() && !recording) {
        renderer().setSunFilter({});
        return;
    }
    ve::RenderGraph& g = graph();
    ve::Device& d = renderer().device();
    auto* out = static_cast<GpuFluid*>(pool.m_steps[pool.m_slot].mapped);
    uint32_t used = 0;
    FluidPush base;
    base.noise = m_noise;
    base.steps = d.bufferAddress(pool.m_steps[pool.m_slot].handle);

    // One dispatch over a whole texture: reads `src`, writes `dst`.
    const auto run = [&](const ve::PipelineHandle& pipeline, float width, std::initializer_list<ve::TextureId> src, ve::TextureId dst, uint32_t mode = 0) {
        FluidPush p = base;
        glm::length_t i = 0;
        for (const ve::TextureId t : src) {
            g.transition(ctx.cmd, t, ve::Access::Sampled);
            p.src[i++] = g.sampled(t);
        }
        g.transition(ctx.cmd, dst, ve::Access::StorageWrite);
        const ve::GraphTexture& to = g.get(dst);
        p.dst = to.storageIndex;
        p.mode = mode;
        p.cells = to.desc.width | to.desc.height << 16;
        p.cell = width / float(to.desc.width);
        ctx.bindPipeline(pipeline, VK_PIPELINE_BIND_POINT_COMPUTE);
        ctx.push(p);
        vkCmdDispatch(ctx.cmd, (to.desc.width + kLocalXY - 1) / kLocalXY, (to.desc.height + kLocalXY - 1) / kLocalXY, (to.desc.depth + kLocalZ - 1) / kLocalZ);
    };
    /// A step of a simulation.
    const auto simulate = [&](VolumePool::Fluid& f, const GpuFluid& values, float width, float dt, float time, bool reset) {
        VolumePool::Scratch& s = pool.scratch(f.cells, f.tall);
        out[used] = values;
        base.step = used++;
        base.dt = dt;
        base.time = time;
        base.flags = reset ? kReset : 0u;
        run(m_curl, width, {f.velocity}, s.curl);
        run(m_velocity, width, {f.velocity, s.curl, f.matter}, s.velocity);
        std::swap(f.velocity, s.velocity);
        run(m_matter, width, {f.velocity, f.matter}, s.carried, 0);
        run(m_matter, width, {f.velocity, f.matter, s.carried}, s.matter, 1);
        std::swap(f.matter, s.matter);
        // Pressure: coarse to fine, each level starting from the one before.
        run(m_divergence, width, {f.velocity, f.matter}, s.divergence[0], 0);
        for (int i = 1; i < kLevels; ++i) run(m_divergence, width, {s.divergence[i - 1]}, s.divergence[i], 1);
        constexpr int kSweeps[kLevels] = {6, 10, 24};
        ve::TextureId from = ve::kNoTexture;
        for (int i = kLevels - 1; i >= 0; --i)
            for (int k = 0; k < kSweeps[i]; ++k) {
                const bool zero = from == ve::kNoTexture;
                run(m_pressure, width, {zero ? s.divergence[i] : from, s.divergence[i]}, s.pressure[i][k & 1], zero ? 1u : 0u);
                from = s.pressure[i][k & 1];
            }
        run(m_project, width, {f.velocity, from}, s.velocity);
        std::swap(f.velocity, s.velocity);
    };

    for (VolumePool::Recording& r : pool.m_recordings) {
        if (r.steps > 0) ++pool.m_simulated;
        for (int k = 0; k < r.steps && !r.done; ++k) {
            VolumePool::Fluid& f = pool.m_fluids[size_t(r.fluid)];
            GpuFluid values = r.recipe.fluid;
            values.feed.x = r.recipe.feedAt(r.time);
            simulate(f, values, r.recipe.width, kTick, r.time, r.time == 0.0f);
            r.time += kTick;
            const int moments = momentsOf(r.recipe);
            while (r.captured < moments && r.time + 1e-4f >= momentTime(r.recipe, r.captured)) {
                // (The texture is written a moment at a time: the push says which, the dispatch covers only it.)
                g.transition(ctx.cmd, f.matter, ve::Access::Sampled);
                g.transition(ctx.cmd, r.texture, ve::Access::StorageWrite);
                FluidPush p = base;
                p.src = {g.sampled(f.matter), 0u, uint32_t(tileOf(r.recipe, r.captured)), ve::kInvalidIndex};
                p.dst = g.get(r.texture).storageIndex;
                p.cells = uint32_t(f.cells) | uint32_t(f.tall) << 16;
                ctx.bindPipeline(m_play, VK_PIPELINE_BIND_POINT_COMPUTE);
                ctx.push(p);
                vkCmdDispatch(ctx.cmd, uint32_t(f.cells) / kLocalXY, uint32_t(f.tall) / kLocalXY, uint32_t(f.cells) / kLocalZ);
                ++r.captured;
            }
            r.done = r.captured >= moments;
        }
    }

    glm::vec3 sun(0.0f, 1.0f, 0.0f);
    const ve::LightBuffer& lights = *ctx.frame->lights;
    const bool lit = ctx.frame->globals.lightCounts.x > 0;
    if (lit) sun = -glm::vec3(lights.directional[0].direction);
    auto* volumes = static_cast<GpuVolume*>(pool.m_volumes[pool.m_slot].mapped);
    uint32_t count = 0;
    for (const VolumePool::Job& job : pool.m_jobs) {
        VolumeEmitter& e = *job.emitter;
        const VolumeRecipe& recipe = e.recipe;
        const float c = std::cos(e.yaw), s = std::sin(e.yaw);
        const glm::mat3 turn(glm::vec3(c, 0.0f, -s), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(s, 0.0f, c));
        ve::TextureId matter = ve::kNoTexture;
        if (e.live) {
            VolumePool::Fluid& f = pool.m_fluids[size_t(e.m_fluid)];
            bool reset = e.m_fresh && e.m_shown < 0;
            reset = reset || (e.m_fresh && !e.m_steps.empty());
            for (const VolumeEmitter::Step& step : e.m_steps) {
                GpuFluid values = recipe.fluid;
                values.feed.x = step.amount;
                values.wind = step.wind;
                values.shift = glm::vec4(step.shift, recipe.fluid.shift.w);
                simulate(f, values, recipe.width, step.dt, step.time, reset);
                reset = false;
            }
            if (!e.m_steps.empty()) ++pool.m_simulated;
            e.m_steps.clear();
            matter = f.matter;
        }
        if (e.m_shown < 0) {
            e.m_fresh = false;
            continue;
        }
        VolumePool::Shown& shown = pool.m_shown[size_t(e.m_shown)];
        GpuFluid values = recipe.fluid;
        values.sun = glm::vec4(glm::transpose(turn) * sun, lit ? 1.0f : 0.0f);
        values.fading.z *= e.presence;
        values.fading.w = e.brightness * e.presence;
        values.tint = glm::vec4(e.flame, 1.0f);
        out[used] = values;
        base.step = used++;
        base.time = e.age;
        base.flags = e.m_fresh ? kReset : 0u;
        if (!e.live) {
            const VolumePool::Recording& r = pool.m_recordings[size_t(e.m_recording)];
            if (job.tiles[0] < 0) {
                matter = pool.m_fluids[size_t(r.fluid)].matter;
            } else {
                FluidPush p = base;
                g.transition(ctx.cmd, r.texture, ve::Access::Sampled);
                g.transition(ctx.cmd, shown.matter, ve::Access::StorageWrite);
                p.src = {g.sampled(r.texture), uint32_t(job.tiles[0]), uint32_t(job.tiles[1]), job.tiles[2] < 0 ? ve::kInvalidIndex : uint32_t(job.tiles[2])};
                p.dst = g.get(shown.matter).storageIndex;
                p.mode = 1;
                p.cells = uint32_t(shown.cells) | uint32_t(shown.tall) << 16;
                p.amount = job.between;
                p.dt = job.seam;
                ctx.bindPipeline(m_play, VK_PIPELINE_BIND_POINT_COMPUTE);
                ctx.push(p);
                vkCmdDispatch(ctx.cmd, uint32_t(shown.cells) / kLocalXY, uint32_t(shown.tall) / kLocalXY, uint32_t(shown.cells) / kLocalZ);
                matter = shown.matter;
            }
        }
        constexpr int kSpread = 6;
        for (int i = 0; i < kSpread; ++i) {
            run(m_light, recipe.width, {matter, shown.glow[0]}, shown.glow[1], 1);
            std::swap(shown.glow[0], shown.glow[1]);
            base.flags = 0;
        }
        run(m_light, recipe.width, {matter}, shown.shade, 0);
        for (const ve::TextureId t : {matter, shown.shade, shown.glow[0]}) g.transition(ctx.cmd, t, ve::Access::Sampled);
        e.m_fresh = false;

        GpuVolume v;
        for (int i = 0; i < 3; ++i) v.rows[i] = glm::vec4(turn[0][i], turn[1][i], turn[2][i], 0.0f) * e.size + glm::vec4(0.0f, 0.0f, 0.0f, e.position[i]);
        v.box = {recipe.width * 0.5f, recipe.width * float(recipe.tall) / float(recipe.cells), recipe.width / float(recipe.cells), e.size};
        v.tex = {g.sampled(matter), g.sampled(shown.shade), g.sampled(shown.glow[0]), m_noise};
        const float seed = recipe.fluid.launch.w;
        v.look = {recipe.fluid.fading.z * e.presence / std::max(e.size, 1e-3f), e.brightness, std::clamp(e.detail, 0.0f, 1.0f), seed};
        v.albedo = glm::vec4(e.color, 0.55f);
        // The fine detail drifts up with the gas: a bang starts fast and slows, a fire goes on.
        const float period = recipe.width * 0.5f / 1.68f; // (the noise's own: no seam)
        const float rise = recipe.loop ? std::fmod(e.age * std::sqrt(std::max(recipe.fluid.motion.x, 0.0f) * recipe.width) * 0.18f, period)
                                       : recipe.fluid.motion.x * 0.35f * (1.0f - std::exp(-0.5f * e.age));
        v.flame = glm::vec4(e.flame, rise);
        // Its effect's lamps, those that light it most.
        LampPush lamps{};
        if (e.lampLight > 0.0f && e.lamps) {
            const glm::vec3 middle = centerOf(e);
            const float radius = radiusOf(e);
            const auto much = [&](const EffectLamp& l) {
                const float away = std::max(glm::distance(l.position, middle) - radius, 0.0f);
                return away < l.range ? std::max({l.color.r, l.color.g, l.color.b}) / (away * away + 1.0f) : 0.0f;
            };
            std::vector<EffectLamp> best = *e.lamps;
            std::erase_if(best, [&](const EffectLamp& l) { return much(l) <= 0.0f; });
            std::stable_sort(best.begin(), best.end(), [&](const EffectLamp& a, const EffectLamp& b) { return much(a) > much(b); });
            lamps.count = uint32_t(std::min(best.size(), kLamps));
            for (size_t i = 0; i < lamps.count; ++i) {
                lamps.place[i] = glm::vec4(glm::transpose(turn) * (best[i].position - e.position) / std::max(e.size, 1e-3f), best[i].range);
                lamps.color[i] = glm::vec4(best[i].color * e.lampLight, 0.0f);
            }
        }
        if (lamps.count > 0) {
            if (shown.lamps == ve::kNoTexture) shown.lamps = pool.take(kFour, shown.cells / 2, shown.tall / 2, shown.cells / 2);
            g.transition(ctx.cmd, shown.lamps, ve::Access::StorageWrite);
            const ve::GraphTexture& to = g.get(shown.lamps);
            lamps.volumes = d.bufferAddress(pool.m_volumes[pool.m_slot].handle);
            lamps.volume = count;
            lamps.cells = to.desc.width | to.desc.height << 16;
            lamps.dst = to.storageIndex;
            ctx.bindPipeline(m_lamps, VK_PIPELINE_BIND_POINT_COMPUTE);
            ctx.push(lamps);
            vkCmdDispatch(ctx.cmd, (to.desc.width + kLocalXY - 1) / kLocalXY, (to.desc.height + kLocalXY - 1) / kLocalXY, (to.desc.depth + kLocalZ - 1) / kLocalZ);
            g.transition(ctx.cmd, shown.lamps, ve::Access::Sampled);
            v.more.x = g.sampled(shown.lamps);
        } else {
            pool.give(shown.lamps);
        }
        volumes[count++] = v;
    }
    pool.m_count = count;
    if (lit && count > 0) sunFilter(ctx, count);
    else renderer().setSunFilter({});
}

void EffectVolumeSimulationPass::sunFilter(ve::RenderContext& ctx, uint32_t volumes)
{
    ve::RenderGraph& g = graph();
    if (m_sunMap == ve::kNoTexture) m_sunMap = g.createTexture("EffectVolumeSun", {.format = kFour, .width = kSunMap, .height = kSunMap, .storage = true});
    const glm::vec3 way(ctx.frame->lights->directional[0].direction);
    const glm::vec3 across = glm::normalize(std::abs(way.y) < 0.99f ? glm::cross(way, glm::vec3(0.0f, 1.0f, 0.0f)) : glm::vec3(1.0f, 0.0f, 0.0f));
    const glm::vec3 up = glm::cross(across, way);
    // Around all of them, as the light sees them; far off ones would only make it coarse.
    const glm::vec3 eye(ctx.frame->globals.cameraPosition);
    glm::vec3 lo(1e9f), hi(-1e9f);
    uint32_t n = 0;
    for (const VolumePool::Job& job : m_pool->m_jobs) {
        const VolumeEmitter& e = *job.emitter;
        if (e.m_shown < 0) continue;
        if (n++ > 0 && glm::distance(eye, centerOf(e)) > 150.0f) continue;
        const glm::vec3 m = centerOf(e), c(glm::dot(m, across), glm::dot(m, up), glm::dot(m, way));
        const float r = radiusOf(e);
        lo = glm::min(lo, c - r);
        hi = glm::max(hi, c + r);
    }
    // (In steps of a texel, so that shadows don't crawl.)
    const float size = std::max(hi.x - lo.x, hi.y - lo.y) * 1.02f, texel = size / float(kSunMap);
    lo.x = std::floor(lo.x / texel) * texel;
    lo.y = std::floor(lo.y / texel) * texel;
    const glm::vec3 corner = across * lo.x + up * lo.y + way * lo.z;
    g.transition(ctx.cmd, m_sunMap, ve::Access::StorageWrite);
    ctx.bindPipeline(m_sun, VK_PIPELINE_BIND_POINT_COMPUTE);
    ctx.push(SunPush{glm::vec4(corner, 0.0f), glm::vec4(across * size, 0.0f), glm::vec4(up * size, 0.0f), glm::vec4(way, 0.0f),
                     renderer().device().bufferAddress(m_pool->m_volumes[m_pool->m_slot].handle), volumes, g.get(m_sunMap).storageIndex, kSunMap});
    vkCmdDispatch(ctx.cmd, kSunMap / 8, kSunMap / 8, 1);
    g.transition(ctx.cmd, m_sunMap, ve::Access::Sampled);
    ve::Renderer::SunFilter filter;
    filter.texture = g.sampled(m_sunMap);
    filter.rows[0] = glm::vec4(across / size, -lo.x / size);
    filter.rows[1] = glm::vec4(up / size, -lo.y / size);
    filter.rows[2] = glm::vec4(way, -lo.z);
    renderer().setSunFilter(filter);
}

// -----------------------------------------------------------------------------
// EffectVolumePass
// -----------------------------------------------------------------------------

EffectVolumePass::EffectVolumePass() : RenderPass("Effect volumes", ve::RenderStage::Transparent, 51) {} // (after the fog)

EffectVolumePass::~EffectVolumePass()
{
    for (ve::PipelineHandle* p : {&m_march, &m_resolve, &m_apply, &m_motion}) renderer().destroyPipeline(*p);
}

void EffectVolumePass::setup(ve::RenderGraph& g)
{
    ve::Renderer& r = renderer();
    m_pool = std::make_shared<VolumePool>(r);
    g.addPass<EffectVolumeSimulationPass>(m_pool);
    constexpr VkFormat kDistance = VK_FORMAT_R32G32_SFLOAT;
    m_march = r.createFullscreenPipeline({.fragment = "volume_march.frag", .colorFormats = {kFour, kDistance}});
    m_resolve = r.createFullscreenPipeline({.fragment = "volume_resolve.frag", .colorFormats = {kFour, kDistance}});
    m_apply = r.createFullscreenPipeline({.fragment = "volume_apply.frag", .colorFormats = {ve::Renderer::kSceneColorFormat}, .blend = ve::BlendMode::InscatterTransmittance});
    m_motion = r.createFullscreenPipeline({.fragment = "volume_motion.frag", .colorFormats = {VK_FORMAT_R16G16_SFLOAT}});
}

void EffectVolumePass::declare(ve::PassBuilder& b)
{
    m_front = {};
    if (m_pool->shown() == 0) return;
    ve::RenderGraph& g = graph();
    if (m_color == ve::kNoTexture) {
        constexpr VkFormat kDistance = VK_FORMAT_R32G32_SFLOAT;
        constexpr float kScale = 0.5f;
        m_color = g.createTexture("EffectVolumeColor", {.format = kFour, .scale = kScale});
        m_distance = g.createTexture("EffectVolumeDistance", {.format = kDistance, .scale = kScale, .sampler = ve::SamplerType::NearestClamp});
        m_settled[0] = g.createTexture("EffectVolumeSettledA", {.format = kFour, .scale = kScale});
        m_settled[1] = g.createTexture("EffectVolumeSettledB", {.format = kFour, .scale = kScale});
        m_settledDistance = g.createTexture("EffectVolumeSettledDistance", {.format = kDistance, .scale = kScale, .sampler = ve::SamplerType::NearestClamp});
    }
    m_front = {m_settled[m_frame & 1u], m_settledDistance};
    ve::Renderer& r = renderer();
    b.use(r.sceneDepth(), ve::Access::Sampled);
    b.use(r.dirShadowMap(), ve::Access::Sampled);
    b.use(r.sceneColor(), ve::Access::ColorAttachment);
    b.use(m_color, ve::Access::ColorAttachment);
    b.use(m_distance, ve::Access::ColorAttachment);
    b.use(m_settled[m_frame & 1u], ve::Access::ColorAttachment);
    b.use(m_settledDistance, ve::Access::ColorAttachment);
    b.use(m_settled[(m_frame & 1u) ^ 1u], ve::Access::Sampled);
    const auto* velocity = g.findPass<ve::VelocityPass>();
    m_moves = velocity && velocity->enabled && (r.temporalAAActive() || r.activeVendorUpscaler());
    if (m_moves) b.use(velocity->velocity(), ve::Access::ColorAttachment);
}

EffectVolumePass::Front EffectVolumePass::front(ve::RenderGraph& graph)
{
    const auto* pass = graph.findPass<EffectVolumePass>();
    return pass && pass->enabled ? pass->m_front : Front{};
}

void EffectVolumePass::execute(ve::RenderContext& ctx)
{
    if (m_pool->shown() == 0 || m_color == ve::kNoTexture) {
        m_valid = false;
        return;
    }
    ve::RenderGraph& g = graph();
    const uint32_t depth = g.sampled(renderer().sceneDepth());
    ctx.fullscreen({{m_color}, {m_distance}}, m_march,
                   MarchPush{renderer().device().bufferAddress(m_pool->m_volumes[m_pool->m_slot].handle), m_pool->shown(), depth, uint32_t(std::max(steps > 0 ? steps : effectLimits().samples, 1))});
    g.transition(ctx.cmd, m_color, ve::Access::Sampled);
    g.transition(ctx.cmd, m_distance, ve::Access::Sampled);

    const uint32_t w = m_frame & 1u;
    ctx.fullscreen({{m_settled[w]}, {m_settledDistance}}, m_resolve,
                   ResolvePush{g.sampled(m_color), g.sampled(m_distance), g.sampled(m_settled[w ^ 1u]), m_valid ? 1u : 0u, std::clamp(blend, 0.05f, 1.0f)});
    g.transition(ctx.cmd, m_settled[w], ve::Access::Sampled);
    g.transition(ctx.cmd, m_settledDistance, ve::Access::Sampled);
    m_valid = true;
    ++m_frame;

    const FogFront fog = VolumetricFogPass::front(g);
    ctx.fullscreen({{renderer().sceneColor()}}, m_apply, ApplyPush{fog.height, g.sampled(m_settled[w]), g.sampled(m_settledDistance), depth, fog.texture});
    if (m_moves) ctx.fullscreen({{g.findPass<ve::VelocityPass>()->velocity()}}, m_motion, MotionPush{g.sampled(m_settled[w]), g.sampled(m_settledDistance)});
}

void EffectVolumePass::onGui()
{
    ImGui::Text("Volumes: %u drawn, %u simulated, %u recordings", m_pool->shown(), m_pool->simulated(), m_pool->recordings());
    ImGui::SliderInt("Steps (0: the quality's)", &steps, 0, 200);
    ImGui::SliderFloat("New frame's weight", &blend, 0.05f, 1.0f);
    ImGui::TextDisabled("%.0f MB. The simulation is its own pass: Effect volume simulation", double(m_pool->memory()) / 1e6);
}

} // namespace vfx
