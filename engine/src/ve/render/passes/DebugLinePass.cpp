#include "ve/render/passes/DebugLinePass.hpp"

#include "ve/gfx/Pipeline.hpp"
#include "ve/render/DebugLines.hpp"
#include "ve/render/Renderer.hpp"

#include <imgui.h>

#include <cstring>

namespace ve {

namespace {
struct LinePush { // ve.glsl's draw block: model[0][0] = alpha (debug_line.vert)
    glm::mat4 model;
};
LinePush alpha(float a)
{
    LinePush p{glm::mat4(0.0f)};
    p.model[0][0] = a;
    return p;
}
} // namespace

DebugLineBuffer& DebugLineBuffer::get()
{
    static DebugLineBuffer buffer;
    return buffer;
}

DebugLinePass::~DebugLinePass()
{
    Renderer& r = renderer();
    for (const Pipelines& p : {m_sdr, m_hdr}) {
        r.destroyPipeline(p.visible);
        r.destroyPipeline(p.hidden);
        r.destroyPipeline(p.onTop);
    }
    Device* device = &r.device();
    for (Buffer b : m_buffers)
        if (b.handle) device->deferDestroy([device, b]() mutable { device->destroyBuffer(b); });
}

void DebugLinePass::setup(RenderGraph&)
{
    Renderer& r = renderer();
    for (auto& b : m_buffers)
        b = r.device().createBuffer(sizeof(DebugLine) * kMaxLines, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, MemoryUsage::CpuToGpu,
                                    "debug lines");
    m_sdr = build(r.swapchain().sdrFormat());
}

DebugLinePass::Pipelines DebugLinePass::build(VkFormat format)
{
    Renderer& r = renderer();
    const VkVertexInputBindingDescription binding{0, sizeof(DebugLine), VK_VERTEX_INPUT_RATE_INSTANCE};
    const VkVertexInputAttributeDescription attrs[3] = {
        {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(DebugLine, a)},
        {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(DebugLine, b)},
        {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(DebugLine, color)},
    };
    auto make = [&](bool test, VkCompareOp op) {
        VkShaderModule vs = r.loadShader("debug_line.vert");
        VkShaderModule fs = r.loadShader("debug_line.frag");
        VkPipeline p = PipelineBuilder()
                           .shaders(vs, fs)
                           .vertexInput({&binding, 1}, attrs)
                           .colorAttachment(format, BlendMode::AlphaBlend)
                           .depthAttachment(Renderer::kDepthFormat)
                           .depthTest(test, false, op)
                           .layout(r.pipelineLayout())
                           .build(r.device().handle());
        vkDestroyShaderModule(r.device().handle(), vs, nullptr);
        vkDestroyShaderModule(r.device().handle(), fs, nullptr);
        return p;
    };
    // Reversed Z: nearer = greater.
    return {make(true, VK_COMPARE_OP_GREATER_OR_EQUAL), make(true, VK_COMPARE_OP_LESS), make(false, VK_COMPARE_OP_ALWAYS)};
}

void DebugLinePass::prepare(FrameData&)
{
    m_tested = m_untested = 0;
    const auto& lines = DebugLineBuffer::get().lines;
    if (lines.empty()) return;
    m_slot = uint32_t(renderer().frameNumber() % Device::kFramesInFlight); // the renderer's frame slot
    auto* out = static_cast<DebugLine*>(m_buffers[m_slot].mapped);
    // Depth-tested lines first, then the ones on top.
    for (const DebugLine& l : lines)
        if (l.b.w > 0.5f && m_tested < kMaxLines) out[m_tested++] = l;
    for (const DebugLine& l : lines)
        if (l.b.w <= 0.5f && m_tested + m_untested < kMaxLines) out[m_tested + m_untested++] = l;
}

void DebugLinePass::declare(PassBuilder& b)
{
    Renderer& r = renderer();
    b.use(r.backbuffer(), Access::ColorAttachment);
    b.use(r.outputDepth(), Access::DepthRead);
}

void DebugLinePass::execute(RenderContext& ctx)
{
    if (m_tested + m_untested == 0) return;
    Renderer& r = renderer();
    if (r.hdrFrame() && !m_hdr.visible) m_hdr = build(r.backbufferFormat());
    const Pipelines& pipelines = r.hdrFrame() ? m_hdr : m_sdr;
    DepthTarget depth;
    depth.texture = r.outputDepth();
    depth.readOnly = true;
    ctx.beginRendering({{r.backbuffer()}}, depth);
    VkBuffer vb = m_buffers[m_slot].handle;
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(ctx.cmd, 0, 1, &vb, &offset);
    if (m_tested > 0) {
        ctx.bindPipeline(pipelines.hidden);
        ctx.push(alpha(0.25f));
        vkCmdDraw(ctx.cmd, 6, m_tested, 0, 0);
        ctx.bindPipeline(pipelines.visible);
        ctx.push(alpha(1.0f));
        vkCmdDraw(ctx.cmd, 6, m_tested, 0, 0);
    }
    if (m_untested > 0) {
        ctx.bindPipeline(pipelines.onTop);
        ctx.push(alpha(1.0f));
        vkCmdDraw(ctx.cmd, 6, m_untested, 0, m_tested);
    }
    ctx.endRendering();
}

void DebugLinePass::onGui()
{
    ImGui::Text("Lines: %u depth-tested, %u on top", m_tested, m_untested);
}

} // namespace ve
