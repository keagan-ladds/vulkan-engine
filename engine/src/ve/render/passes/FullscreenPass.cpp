#include "ve/render/passes/FullscreenPass.hpp"

#include "ve/render/Renderer.hpp"

namespace ve {

FullscreenPass::FullscreenPass(std::string name, RenderStage stage, int order, Desc desc)
    : RenderPass(std::move(name), stage, order), m_desc(std::move(desc))
{
}

FullscreenPass::~FullscreenPass()
{
    if (m_pipeline) renderer().destroyPipeline(m_pipeline);
    if (m_hdrPipeline) renderer().destroyPipeline(m_hdrPipeline);
    if (m_visibilityPipeline) renderer().destroyPipeline(m_visibilityPipeline);
}

void FullscreenPass::setup(RenderGraph& g)
{
    m_postOutput = m_desc.output == "PostColor"; // resolved per frame (outputTexture)
    m_output = m_postOutput ? renderer().sceneColor() : g.texture(m_desc.output);
    if (m_output == kNoTexture) throw std::runtime_error(name() + ": unknown output texture " + m_desc.output);
    for (const auto& in : m_desc.inputs) {
        if (in == "PostColor") { // resolved per frame (inputTexture)
            m_inputs.push_back(kNoTexture);
            continue;
        }
        const TextureId id = g.texture(in);
        if (id == kNoTexture) throw std::runtime_error(name() + ": unknown input texture " + in);
        m_inputs.push_back(id);
    }
    if (!m_desc.depth.empty()) m_depth = g.texture(m_desc.depth);

    Renderer::FullscreenPipelineDesc p;
    p.fragment = m_desc.fragment;
    // The backbuffer is another image on HDR displays, with another format (execute()).
    p.colorFormats = {m_output == renderer().displayTarget() ? renderer().swapchain().sdrFormat() : g.get(m_output).desc.format};
    p.blend = m_desc.blend;
    if (m_depth != kNoTexture) {
        p.depthFormat = g.get(m_depth).desc.format;
        p.depthCompare = m_desc.depthCompare;
    }
    m_pipeline = renderer().createFullscreenPipeline(p);
    if (m_desc.lightVisibility) {
        p.fragment += ".lv";
        m_visibilityPipeline = renderer().createFullscreenPipeline(p);
    }
}

void FullscreenPass::declare(PassBuilder& b)
{
    for (size_t i = 0; i < m_inputs.size(); ++i) b.use(inputTexture(i), Access::Sampled);
    if (m_depth != kNoTexture) b.use(m_depth, Access::DepthRead);
    if (m_desc.samplesShadows) {
        b.use(renderer().dirShadowMap(), Access::Sampled);
        b.use(renderer().pointShadowMap(), Access::Sampled);
    }
    b.use(outputTexture(), Access::ColorAttachment);
}

void FullscreenPass::execute(RenderContext& ctx)
{
    DepthTarget depth;
    if (m_depth != kNoTexture) {
        depth.texture = m_depth;
        depth.readOnly = true;
    }
    ctx.beginRendering({{outputTexture(), m_desc.clear, m_desc.clearColor}}, depth);
    auto draw = [&](VkPipeline pipeline) {
        ctx.bindPipeline(pipeline);
        if (m_pushSize > 0) ctx.pushConstants(m_push.data(), m_pushSize);
        ctx.drawFullscreen();
    };
    const bool hdr = m_output == renderer().displayTarget() && renderer().hdrFrame();
    if (hdr && !m_hdrPipeline)
        m_hdrPipeline = renderer().createFullscreenPipeline({.fragment = m_desc.fragment,
                                                             .colorFormats = {renderer().backbufferFormat()},
                                                             .blend = m_desc.blend,
                                                             .depthFormat = m_depth != kNoTexture ? graph().get(m_depth).desc.format : VK_FORMAT_UNDEFINED,
                                                             .depthCompare = m_desc.depthCompare});
    draw(hdr ? m_hdrPipeline : m_pipeline);
    if (m_visibilityPipeline && renderer().depthPrepassDrawn()) draw(m_visibilityPipeline); // (each its own pixels: veVisibilityAt)
    ctx.endRendering();
}

uint32_t FullscreenPass::inputIndex(size_t i) const
{
    return graph().sampled(inputTexture(i));
}

TextureId FullscreenPass::outputTexture() const
{
    if (m_postOutput) return renderer().postColor();
    return m_output == renderer().displayTarget() ? renderer().backbuffer() : m_output;
}

TextureId FullscreenPass::inputTexture(size_t i) const
{
    return m_inputs[i] == kNoTexture ? renderer().postColor() : m_inputs[i];
}

} // namespace ve
