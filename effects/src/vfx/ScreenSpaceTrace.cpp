#include "vfx/ScreenSpaceTrace.hpp"

namespace vfx {

namespace {
struct ReflectancePush {
    uint32_t depthTex;
    uint32_t normalTex;
    uint32_t colorTex;
};
} // namespace

ScreenSpaceTracePass::ScreenSpaceTracePass(std::string name, int order, float resolutionScale, Shaders shaders)
    : RenderPass(std::move(name), ve::RenderStage::AfterOpaque, order), m_scale(resolutionScale),
      m_shaders(std::move(shaders))
{
}

ScreenSpaceTracePass::~ScreenSpaceTracePass()
{
    renderer().destroyPipeline(m_trace);
    renderer().destroyPipeline(m_drawReflectance);
    renderer().destroyPipeline(m_drawReflectanceVisibility);
    renderer().destroyPipeline(m_apply);
    renderer().destroyPipeline(m_rayTrace);
}

void ScreenSpaceTracePass::setup(ve::RenderGraph& g)
{
    m_buffer = g.createTexture(m_shaders.prefix + "Buffer", {.format = VK_FORMAT_R16G16B16A16_SFLOAT, .scale = m_scale});
    temporal.setup(renderer(), g, m_shaders.prefix, m_scale);
    ve::Renderer& r = renderer();
    m_trace = r.createFullscreenPipeline({.fragment = m_shaders.trace, .colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT}});
    if (m_shaders.lit) {
        m_reflectance = g.createTexture(m_shaders.prefix + "Reflectance",
                                        {.format = VK_FORMAT_R16G16B16A16_SFLOAT, .scale = m_scale, .sampler = ve::SamplerType::NearestClamp});
        m_drawReflectance = r.createFullscreenPipeline({.fragment = "lit_reflectance.frag", .colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT}});
        m_drawReflectanceVisibility =
            r.createFullscreenPipeline({.fragment = "lit_reflectance.frag.lv", .colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT}});
    }
    // (Ray queries in a shader need the GPU feature even to create the module.)
    if (!m_shaders.rayTrace.empty() && r.rayTracing().supported())
        m_rayTrace = r.createFullscreenPipeline({.fragment = m_shaders.rayTrace, .colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT}});
    m_apply = r.createFullscreenPipeline({.fragment = m_shaders.apply,
                                          .colorFormats = {ve::Renderer::kSceneColorFormat},
                                          .blend = m_shaders.applyBlend});
}

void ScreenSpaceTracePass::declare(ve::PassBuilder& b)
{
    ve::Renderer& r = renderer();
    b.use(r.sceneDepth(), ve::Access::Sampled);
    b.use(r.sceneNormal(), ve::Access::Sampled);
    b.use(r.sceneColor(), ve::Access::Sampled); // becomes a colour attachment for the apply
    if (m_shaders.lit) {
        b.use(r.dirShadowMap(), ve::Access::Sampled);
        b.use(r.pointShadowMap(), ve::Access::Sampled);
        b.use(m_reflectance, ve::Access::ColorAttachment);
    }
    b.use(m_buffer, ve::Access::ColorAttachment);
    temporal.declare(b);
}

void ScreenSpaceTracePass::execute(ve::RenderContext& ctx)
{
    ve::Renderer& r = renderer();
    ve::RenderGraph& g = graph();
    const Inputs in{g.sampled(r.sceneDepth()), g.sampled(r.sceneNormal()),
                    g.sampled(r.sceneColor()), m_shaders.lit ? g.sampled(m_reflectance) : 0u};
    if (m_shaders.lit) {
        ctx.beginRendering({{m_reflectance}});
        // (Each lights its own pixels: veVisibilityAt.)
        for (VkPipeline p : {VkPipeline(m_drawReflectance), r.depthPrepassDrawn() ? VkPipeline(m_drawReflectanceVisibility) : VK_NULL_HANDLE}) {
            if (!p) continue;
            ctx.bindPipeline(p);
            ctx.push(ReflectancePush{in.depth, in.normal, in.color});
            ctx.drawFullscreen();
        }
        ctx.endRendering();
        g.transition(ctx.cmd, m_reflectance, ve::Access::Sampled);
    }

    // 1. Trace (the shaders write every pixel, so no clear). Switching between
    // rays and screen-space marching drops the history (they converge differently).
    const bool rt = rayTracing && m_rayTrace && r.rayTracing().active();
    if (rt != m_rayTraced) temporal.invalidate();
    m_rayTraced = rt;
    ctx.beginRendering({{m_buffer}});
    ctx.bindPipeline(rt ? m_rayTrace : m_trace);
    pushTrace(ctx, in);
    ctx.drawFullscreen();
    ctx.endRendering();
    g.transition(ctx.cmd, m_buffer, ve::Access::Sampled);

    // 2. Accumulate over frames (the traces jitter every frame) - unless DLSS
    // Ray Reconstruction denoises the ray-traced signal itself: it wants this
    // frame's raw samples (the history restarts when it stops).
    const bool raw = rt && r.rayReconstructionActive();
    if (raw) temporal.invalidate();
    const ve::TextureId result = raw ? m_buffer : temporal.resolve(ctx, m_buffer);

    // 3. Upsample and blend over the scene.
    g.transition(ctx.cmd, r.sceneColor(), ve::Access::ColorAttachment);
    ctx.beginRendering({{r.sceneColor()}});
    ctx.bindPipeline(m_apply);
    const VkExtent2D e = g.get(m_buffer).extent;
    pushApply(ctx, in, g.sampled(result), {float(e.width), float(e.height)});
    ctx.drawFullscreen();
    ctx.endRendering();
}

} // namespace vfx
