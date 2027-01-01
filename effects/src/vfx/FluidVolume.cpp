#include "vfx/FluidVolume.hpp"

#include "vfx/Atmosphere.hpp"
#include "vfx/Noise.hpp"
#include "vfx/VolumetricFog.hpp"

#include <ve/render/FrameData.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/render/Texture.hpp>
#include <ve/scene/Scene.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace vfx {

namespace {

struct FluidPush { // fluid.glsl
    glm::uvec4 src{ve::kInvalidIndex};
    uint32_t dst = 0;
    uint32_t mode = 0;
    uint32_t flags = 0;
    uint32_t cells = 0;
    float cell = 0.0f;
    float dt = 0.0f;
    float time = 0.0f;
    uint32_t noise = 0;
    glm::vec4 source{0.0f};
    glm::vec4 motion{0.0f};
    glm::vec4 burning{0.0f};
    glm::vec4 fading{0.0f};
};
static_assert(sizeof(FluidPush) <= ve::kPushConstantBytes);

constexpr uint32_t kReset = 1u, kEmit = 2u;
constexpr uint32_t kLocalXY = 8, kLocalZ = 4; // fluid.glsl's work group

struct MarchPush { // volume_march.frag
    glm::vec4 box;
    uint32_t matter, shade, glow, noise;
    uint32_t depthTex, steps;
    float cell, rise;
    glm::vec4 look;
    glm::vec4 albedo;
};

struct ResolvePush { // volume_resolve.frag
    uint32_t current, currentDistance, history, valid;
    float blend;
};

struct ApplyPush { // volume_apply.frag
    glm::vec4 fog;
    uint32_t color, distance, depthTex, fogTex;
};

} // namespace

// -----------------------------------------------------------------------------
// FluidVolume
// -----------------------------------------------------------------------------

void FluidVolume::restart()
{
    static uint32_t runs = 0;
    m_age = 0.0f;
    m_run = ++runs;
}

void FluidVolume::update(float dt)
{
    if (m_age >= 0.0f) m_age += dt;
}

// -----------------------------------------------------------------------------
// FluidSimulationPass
// -----------------------------------------------------------------------------

FluidSimulationPass::FluidSimulationPass(uint32_t cells)
    : RenderPass("Fluid simulation", ve::RenderStage::AfterOpaque, 90), m_cells(std::clamp(cells / 32u * 32u, 64u, 160u))
{
}

FluidSimulationPass::~FluidSimulationPass()
{
    for (ve::PipelineHandle* p : {&m_curlPipeline, &m_velocityPipeline, &m_matterPipeline, &m_divergencePipeline, &m_pressurePipeline,
                                  &m_projectPipeline, &m_lightPipeline})
        renderer().destroyPipeline(*p);
}

void FluidSimulationPass::create()
{
    ve::RenderGraph& g = graph();
    ve::Renderer& r = renderer();
    const auto volume = [&](const std::string& name, VkFormat format, uint32_t cells) {
        return g.createTexture("Fluid" + name, {.format = format, .width = cells, .height = cells, .depth = cells, .storage = true});
    };
    const auto pair = [&](const std::string& name, VkFormat format, uint32_t cells) {
        Pair p;
        p.texture[0] = volume(name + "A", format, cells);
        p.texture[1] = volume(name + "B", format, cells);
        return p;
    };
    constexpr VkFormat kFour = VK_FORMAT_R16G16B16A16_SFLOAT;
    m_velocity = pair("Velocity", kFour, m_cells);
    m_matter = pair("Matter", kFour, m_cells);
    m_glow = pair("Glow", kFour, m_cells / 4);
    m_curl = volume("Curl", kFour, m_cells);
    m_carried = volume("Carried", kFour, m_cells);
    m_shade = volume("Shade", VK_FORMAT_R16G16_SFLOAT, m_cells / 2);
    for (int i = 0; i < kLevels; ++i) {
        m_pressure[i] = pair("Pressure" + std::to_string(i), VK_FORMAT_R32_SFLOAT, m_cells >> i);
        m_divergence[i] = volume("Divergence" + std::to_string(i), VK_FORMAT_R32_SFLOAT, m_cells >> i);
    }
    m_curlPipeline = r.createComputePipeline("fluid_curl.comp");
    m_velocityPipeline = r.createComputePipeline("fluid_velocity.comp");
    m_matterPipeline = r.createComputePipeline("fluid_matter.comp");
    m_divergencePipeline = r.createComputePipeline("fluid_divergence.comp");
    m_pressurePipeline = r.createComputePipeline("fluid_pressure.comp");
    m_projectPipeline = r.createComputePipeline("fluid_project.comp");
    m_lightPipeline = r.createComputePipeline("fluid_light.comp");
    if (const auto* sky = g.findPass<AtmospherePass>()) {
        m_noise = sky->noiseTextureIndex();
    } else {
        constexpr uint32_t kSize = 64;
        const std::vector<uint8_t> texels = generateCloudNoise(kSize);
        m_ownNoise = ve::Texture::create3D(r, kSize, kSize, kSize, VK_FORMAT_R8G8B8A8_UNORM, texels.data(), texels.size());
        m_noise = m_ownNoise->index();
    }
    m_created = true;
}

void FluidSimulationPass::prepare(ve::FrameData& frame)
{
    m_result.volume = nullptr;
    m_dt = 0.0f;
    if (!frame.scene) return;
    const FluidVolume* volume = nullptr;
    frame.scene->forEach<FluidVolume>([&](FluidVolume& v) {
        if (!volume && v.isActive() && v.running() && v.size > 0.0f) volume = &v;
    });
    if (!volume) return;
    if (!m_created) create();
    m_reset = volume->run() != m_run;
    if (m_reset) m_steps = 0;
    m_run = volume->run();
    m_dt = std::min(frame.deltaTime, maxStep);
    if (m_reset && m_dt <= 0.0f) m_dt = 1.0f / 60.0f; // (paused: show its first moment)
    m_result.volume = volume;
    m_result.corner = volume->transform().position() - glm::vec3(volume->size * 0.5f, 0.0f, volume->size * 0.5f);
    m_result.noise = m_noise;
    m_result.cells = m_cells;
}

void FluidSimulationPass::declare(ve::PassBuilder& b)
{
    if (!m_result.volume) return;
    // (execute() makes the transitions between its own steps.)
    for (const ve::TextureId t : {m_velocity.now(), m_matter.now(), m_glow.now()}) b.use(t, ve::Access::Sampled);
}

void FluidSimulationPass::execute(ve::RenderContext& ctx)
{
    if (!m_result.volume) return;
    ve::RenderGraph& g = *ctx.graph;
    const FluidVolume& v = *m_result.volume;
    FluidPush base;
    base.dt = m_dt;
    base.time = v.age();
    base.noise = m_noise;
    base.source = {v.sourceRadius, v.sourceHeight, v.sourceSpeed, float(v.seed % 997u) * 0.618f};
    base.motion = {v.buoyancy, v.swirl, 0.15f, 0.6f};
    base.burning = {v.burnRate, v.expansion, v.heat, v.soot};
    base.fading = {v.cooling, v.smokeFade, v.thickness, v.brightness};
    base.flags = (m_reset ? kReset : 0u) | (v.age() <= v.sourceTime || m_reset ? kEmit : 0u);

    // One dispatch over a whole texture: reads `src`, writes `dst`.
    const auto run = [&](const ve::PipelineHandle& pipeline, std::initializer_list<ve::TextureId> src, ve::TextureId dst, uint32_t mode = 0) {
        FluidPush p = base;
        glm::length_t i = 0;
        for (const ve::TextureId t : src) {
            g.transition(ctx.cmd, t, ve::Access::Sampled);
            p.src[i++] = g.sampled(t);
        }
        g.transition(ctx.cmd, dst, ve::Access::StorageWrite);
        const ve::GraphTexture& out = g.get(dst);
        p.dst = out.storageIndex;
        p.mode = mode;
        p.cells = out.extent.width;
        p.cell = v.size / float(p.cells);
        ctx.bindPipeline(pipeline, VK_PIPELINE_BIND_POINT_COMPUTE);
        ctx.push(p);
        vkCmdDispatch(ctx.cmd, (p.cells + kLocalXY - 1) / kLocalXY, (p.cells + kLocalXY - 1) / kLocalXY, (p.cells + kLocalZ - 1) / kLocalZ);
    };

    if (m_dt > 0.0f) {
        ++m_steps;
        run(m_curlPipeline, {m_velocity.now()}, m_curl);
        run(m_velocityPipeline, {m_velocity.now(), m_curl, m_matter.now()}, m_velocity.next());
        m_velocity.flip();
        run(m_matterPipeline, {m_velocity.now(), m_matter.now()}, m_carried, 0);
        run(m_matterPipeline, {m_velocity.now(), m_matter.now(), m_carried}, m_matter.next(), 1);
        m_matter.flip();
        // Pressure: coarse to fine, each level starting from the one before.
        run(m_divergencePipeline, {m_velocity.now(), m_matter.now()}, m_divergence[0], 0);
        for (int i = 1; i < kLevels; ++i) run(m_divergencePipeline, {m_divergence[i - 1]}, m_divergence[i], 1);
        constexpr int kSweeps[kLevels] = {6, 10, 24};
        ve::TextureId from = ve::kNoTexture;
        for (int i = kLevels - 1; i >= 0; --i) {
            for (int s = 0; s < kSweeps[i]; ++s) {
                const bool zero = from == ve::kNoTexture;
                run(m_pressurePipeline, {zero ? m_divergence[i] : from, m_divergence[i]}, m_pressure[i].next(), zero ? 1u : 0u);
                m_pressure[i].flip();
                from = m_pressure[i].now();
            }
        }
        run(m_projectPipeline, {m_velocity.now(), from}, m_velocity.next());
        m_velocity.flip();
        constexpr int kSpread = 6;
        for (int i = 0; i < kSpread; ++i) {
            run(m_lightPipeline, {m_matter.now(), m_glow.now()}, m_glow.next(), 1);
            m_glow.flip();
            base.flags &= ~kReset;
        }
    }
    run(m_lightPipeline, {m_matter.now()}, m_shade, 0);

    m_result.matter = m_matter.now();
    m_result.shade = m_shade;
    m_result.glow = m_glow.now();
    for (const ve::TextureId t : {m_result.matter, m_result.shade, m_result.glow}) g.transition(ctx.cmd, t, ve::Access::Sampled);
}

// -----------------------------------------------------------------------------
// FluidVolumePass
// -----------------------------------------------------------------------------

FluidVolumePass::FluidVolumePass(float scale, uint32_t cells)
    : RenderPass("Fluid volume", ve::RenderStage::Transparent, 51), m_scale(scale), m_cells(cells)
{
}

FluidVolumePass::~FluidVolumePass()
{
    renderer().destroyPipeline(m_march);
    renderer().destroyPipeline(m_resolve);
    renderer().destroyPipeline(m_apply);
}

void FluidVolumePass::setup(ve::RenderGraph& g)
{
    if (!g.findPass<FluidSimulationPass>()) g.addPass<FluidSimulationPass>(m_cells);
    constexpr VkFormat kColor = VK_FORMAT_R16G16B16A16_SFLOAT, kDistance = VK_FORMAT_R32G32_SFLOAT;
    m_color = g.createTexture("FluidColor", {.format = kColor, .scale = m_scale});
    m_distance = g.createTexture("FluidDistance", {.format = kDistance, .scale = m_scale, .sampler = ve::SamplerType::NearestClamp});
    m_settled[0] = g.createTexture("FluidSettledA", {.format = kColor, .scale = m_scale});
    m_settled[1] = g.createTexture("FluidSettledB", {.format = kColor, .scale = m_scale});
    m_settledDistance =
        g.createTexture("FluidSettledDistance", {.format = kDistance, .scale = m_scale, .sampler = ve::SamplerType::NearestClamp});
    ve::Renderer& r = renderer();
    m_march = r.createFullscreenPipeline({.fragment = "volume_march.frag", .colorFormats = {kColor, kDistance}});
    m_resolve = r.createFullscreenPipeline({.fragment = "volume_resolve.frag", .colorFormats = {kColor, kDistance}});
    m_apply = r.createFullscreenPipeline({.fragment = "volume_apply.frag",
                                          .colorFormats = {ve::Renderer::kSceneColorFormat},
                                          .blend = ve::BlendMode::InscatterTransmittance});
}

void FluidVolumePass::declare(ve::PassBuilder& b)
{
    const auto* sim = graph().findPass<FluidSimulationPass>();
    if (!sim || !sim->enabled || !sim->result().volume) return;
    b.use(renderer().sceneDepth(), ve::Access::Sampled);
    b.use(renderer().dirShadowMap(), ve::Access::Sampled);
    b.use(renderer().sceneColor(), ve::Access::ColorAttachment);
    b.use(m_color, ve::Access::ColorAttachment);
    b.use(m_distance, ve::Access::ColorAttachment);
    b.use(m_settled[m_frame & 1u], ve::Access::ColorAttachment);
    b.use(m_settledDistance, ve::Access::ColorAttachment);
    b.use(m_settled[(m_frame & 1u) ^ 1u], ve::Access::Sampled);
}

void FluidVolumePass::execute(ve::RenderContext& ctx)
{
    ve::RenderGraph& g = graph();
    const auto* sim = g.findPass<FluidSimulationPass>();
    if (!sim || !sim->enabled || !sim->result().volume) {
        m_valid = false;
        return;
    }
    const FluidSimulationPass::Result& res = sim->result();
    const FluidVolume& v = *res.volume;
    const uint32_t depth = g.sampled(renderer().sceneDepth());

    MarchPush p{};
    p.box = glm::vec4(res.corner, v.size);
    p.matter = g.sampled(res.matter);
    p.shade = g.sampled(res.shade);
    p.glow = g.sampled(res.glow);
    p.noise = res.noise;
    p.depthTex = depth;
    p.steps = uint32_t(std::max(steps, 1));
    p.cell = v.size / float(res.cells);
    // The fine detail drifts up with the gas, which starts fast and slows.
    p.rise = v.buoyancy * 0.35f * (1.0f - std::exp(-0.5f * v.age()));
    p.look = {v.thickness, v.brightness, v.detail, float(v.seed % 997u) * 0.618f};
    p.albedo = glm::vec4(v.color, 0.55f);
    ctx.fullscreen({{m_color}, {m_distance}}, m_march, p);
    g.transition(ctx.cmd, m_color, ve::Access::Sampled);
    g.transition(ctx.cmd, m_distance, ve::Access::Sampled);

    const uint32_t w = m_frame & 1u;
    const ResolvePush settle{g.sampled(m_color), g.sampled(m_distance), g.sampled(m_settled[w ^ 1u]), m_valid && sim->steps() > 1 ? 1u : 0u,
                             std::clamp(blend, 0.05f, 1.0f)};
    ctx.fullscreen({{m_settled[w]}, {m_settledDistance}}, m_resolve, settle);
    g.transition(ctx.cmd, m_settled[w], ve::Access::Sampled);
    g.transition(ctx.cmd, m_settledDistance, ve::Access::Sampled);
    m_valid = true;
    ++m_frame;

    const FogFront fog = VolumetricFogPass::front(g);
    ctx.fullscreen({{renderer().sceneColor()}}, m_apply,
                   ApplyPush{fog.height, g.sampled(m_settled[w]), g.sampled(m_settledDistance), depth, fog.texture});
}

void FluidVolumePass::onGui()
{
    ImGui::SliderInt("Steps", &steps, 16, 200);
    ImGui::SliderFloat("New frame's weight", &blend, 0.05f, 1.0f);
    ImGui::TextDisabled("The simulation is its own pass: Fluid simulation");
}

} // namespace vfx
