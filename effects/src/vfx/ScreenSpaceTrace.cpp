#include "vfx/ScreenSpaceTrace.hpp"

#include <ve/render/passes/BuiltinPasses.hpp>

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

ScreenSpaceTracePass::Targets ScreenSpaceTracePass::createTargets(const std::string& prefix, float scale)
{
    ve::RenderGraph& g = graph();
    Targets t;
    t.buffer = g.createTexture(prefix + "Buffer", {.format = VK_FORMAT_R16G16B16A16_SFLOAT, .scale = scale});
    if (m_shaders.lit)
        t.reflectance = g.createTexture(prefix + "Reflectance",
                                        {.format = VK_FORMAT_R16G16B16A16_SFLOAT, .scale = scale, .sampler = ve::SamplerType::NearestClamp});
    if (m_shaders.hitDistance && m_rayTrace)
        t.hitDistance = g.createTexture(prefix + "HitDistance",
                                        {.format = VK_FORMAT_R16_SFLOAT, .scale = scale, .sampler = ve::SamplerType::NearestClamp});
    return t;
}

void ScreenSpaceTracePass::setup(ve::RenderGraph& g)
{
    temporal.setup(renderer(), g, m_shaders.prefix, m_scale);
    ve::Renderer& r = renderer();
    m_trace = r.createFullscreenPipeline({.fragment = m_shaders.trace, .colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT}});
    if (m_shaders.lit) {
        m_drawReflectance = r.createFullscreenPipeline({.fragment = "lit_reflectance.frag", .colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT}});
        m_drawReflectanceVisibility =
            r.createFullscreenPipeline({.fragment = "lit_reflectance.frag.lv", .colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT}});
    }
    // (Ray queries in a shader need the GPU feature even to create the module.)
    if (!m_shaders.rayTrace.empty() && r.rayTracing().supported()) {
        std::vector<VkFormat> formats{VK_FORMAT_R16G16B16A16_SFLOAT};
        if (m_shaders.hitDistance) formats.push_back(VK_FORMAT_R16_SFLOAT);
        m_rayTrace = r.createFullscreenPipeline({.fragment = m_shaders.rayTrace, .colorFormats = formats});
    }
    m_targets = createTargets(m_shaders.prefix, m_scale);
    m_apply = r.createFullscreenPipeline({.fragment = m_shaders.apply,
                                          .colorFormats = {ve::Renderer::kSceneColorFormat},
                                          .blend = m_shaders.applyBlend});
}

void ScreenSpaceTracePass::prepare(ve::FrameData&)
{
    ve::Renderer& r = renderer();
    // Ray Reconstruction denoises the rays itself, and takes whatever was
    // averaged or enlarged before it for detail: it gets one result per pixel.
    m_raw = rayTracing && m_rayTrace && r.rayTracing().active() && r.rayReconstructionActive();
    if (m_raw && m_rawTargets.buffer == ve::kNoTexture) m_rawTargets = createTargets(m_shaders.prefix + "Raw", 1.0f);
    if (m_raw && m_shaders.hitDistance)
        if (auto* upscale = graph().findPass<ve::UpscalePass>()) upscale->specularHitDistance = m_rawTargets.hitDistance;
}

void ScreenSpaceTracePass::declare(ve::PassBuilder& b)
{
    ve::Renderer& r = renderer();
    b.use(r.sceneDepth(), ve::Access::Sampled);
    b.use(r.sceneNormal(), ve::Access::Sampled);
    if (m_shaders.materials) b.use(r.sceneAlbedo(), ve::Access::Sampled);
    b.use(r.sceneColor(), ve::Access::Sampled); // becomes a colour attachment for the apply
    if (m_shaders.lit) {
        b.use(r.dirShadowMap(), ve::Access::Sampled);
        b.use(r.pointShadowMap(), ve::Access::Sampled);
        b.use(targets().reflectance, ve::Access::ColorAttachment);
    }
    b.use(targets().buffer, ve::Access::ColorAttachment);
    if (targets().hitDistance != ve::kNoTexture) b.use(targets().hitDistance, ve::Access::ColorAttachment);
    if (!m_raw) temporal.declare(b);
}

void ScreenSpaceTracePass::execute(ve::RenderContext& ctx)
{
    ve::Renderer& r = renderer();
    ve::RenderGraph& g = graph();
    const Targets& t = targets();
    const Inputs in{g.sampled(r.sceneDepth()), g.sampled(r.sceneNormal()),
                    g.sampled(r.sceneColor()), m_shaders.lit ? g.sampled(t.reflectance) : 0u,
                    m_shaders.materials ? g.sampled(r.sceneAlbedo()) : 0u};
    if (m_shaders.lit) {
        ctx.beginRendering({{t.reflectance}});
        // (Each lights its own pixels: veVisibilityAt.)
        for (VkPipeline p : {VkPipeline(m_drawReflectance), r.depthPrepassDrawn() ? VkPipeline(m_drawReflectanceVisibility) : VK_NULL_HANDLE}) {
            if (!p) continue;
            ctx.bindPipeline(p);
            ctx.push(ReflectancePush{in.depth, in.normal, in.color});
            ctx.drawFullscreen();
        }
        ctx.endRendering();
        g.transition(ctx.cmd, t.reflectance, ve::Access::Sampled);
    }

    // 1. Trace (the shaders write every pixel, so no clear). Switching between
    // rays and screen-space marching drops the history (they converge differently).
    const bool rt = rayTracing && m_rayTrace && r.rayTracing().active();
    if (rt != m_rayTraced) temporal.invalidate();
    m_rayTraced = rt;
    if (rt && t.hitDistance != ve::kNoTexture) ctx.beginRendering({{t.buffer}, {t.hitDistance}});
    else ctx.beginRendering({{t.buffer}});
    ctx.bindPipeline(rt ? m_rayTrace : m_trace);
    pushTrace(ctx, in);
    ctx.drawFullscreen();
    ctx.endRendering();
    g.transition(ctx.cmd, t.buffer, ve::Access::Sampled);

    // 2. Accumulate over frames (the traces jitter every frame) - unless DLSS
    // Ray Reconstruction denoises the ray-traced signal itself: it wants this
    // frame's raw samples (the history restarts when it stops).
    if (m_raw) temporal.invalidate();
    const ve::TextureId result = m_raw ? t.buffer : temporal.resolve(ctx, t.buffer);

    // 3. Upsample (raw(): as it is) and blend over the scene.
    g.transition(ctx.cmd, r.sceneColor(), ve::Access::ColorAttachment);
    ctx.beginRendering({{r.sceneColor()}});
    ctx.bindPipeline(m_apply);
    const VkExtent2D e = g.get(t.buffer).extent;
    pushApply(ctx, in, g.sampled(result), {float(e.width), float(e.height)});
    ctx.drawFullscreen();
    ctx.endRendering();
}

} // namespace vfx
