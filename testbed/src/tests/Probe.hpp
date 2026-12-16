#pragma once

// TextureProbe: a render pass that copies a render-graph texture into a
// host-visible buffer when armed, so tests can check GPU results (motion
// vectors, colours). Read it once ready() (the frame that recorded the copy
// has finished on the GPU).

#include "Testbed.hpp"

#include <ve/gfx/Device.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/render/Renderer.hpp>

#include <functional>
#include <string>

namespace tb {

class TextureProbe : public ve::RenderPass {
public:
    /// Returns the texture to copy this frame (ve::kNoTexture = none / not active).
    using Source = std::function<ve::TextureId(ve::Renderer&, ve::RenderGraph&)>;

    /// @param bytesPerPixel the texture format's size per pixel (RG16F: 4, RGBA16F: 8)
    TextureProbe(const std::string& name, ve::RenderStage stage, int order, Source source, uint32_t bytesPerPixel)
        : RenderPass(name, stage, order), m_source(std::move(source)), m_bpp(bytesPerPixel)
    {
    }
    ~TextureProbe() override { renderer().device().destroyBuffer(m_buffer); }

    /// Copies the texture in the next frame that has it.
    void arm()
    {
        m_armed = true;
        m_armFrame = renderer().frameNumber();
    }
    /// The copy asked for by the last arm() is on the CPU.
    bool ready() const
    {
        return m_copied && m_copyFrame >= m_armFrame && renderer().frameNumber() > m_copyFrame + ve::Device::kFramesInFlight;
    }
    const void* data() const { return m_buffer.mapped; } ///< The copied pixels (rows of width() * bytesPerPixel).
    uint32_t width() const { return m_width; }            ///< Copied image width in pixels.
    uint32_t height() const { return m_height; }          ///< Copied image height in pixels.

    void declare(ve::PassBuilder& b) override
    {
        m_texture = m_armed ? m_source(renderer(), graph()) : ve::kNoTexture;
        if (m_texture != ve::kNoTexture) b.use(m_texture, ve::Access::TransferSrc);
    }
    void execute(ve::RenderContext& ctx) override
    {
        if (m_texture == ve::kNoTexture) return;
        const ve::Image& image = graph().get(m_texture).image;
        const VkDeviceSize size = VkDeviceSize(image.extent.width) * image.extent.height * m_bpp;
        if (m_buffer.size < size) {
            renderer().device().destroyBuffer(m_buffer);
            m_buffer = renderer().device().createBuffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, ve::MemoryUsage::GpuToCpu, "testbed probe");
        }
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = image.extent;
        vkCmdCopyImageToBuffer(ctx.cmd, image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_buffer.handle, 1, &region);
        m_width = image.extent.width;
        m_height = image.extent.height;
        m_copyFrame = ctx.frame->frameNumber;
        m_copied = true;
        m_armed = false;
    }

private:
    Source m_source;
    uint32_t m_bpp;
    ve::Buffer m_buffer;
    ve::TextureId m_texture = ve::kNoTexture;
    uint32_t m_width = 0, m_height = 0;
    uint64_t m_copyFrame = 0, m_armFrame = 0;
    bool m_armed = false, m_copied = false;
};

/// The probe pass called `name`, added on first use.
inline TextureProbe& probe(const std::string& name, ve::RenderStage stage, int order, TextureProbe::Source source, uint32_t bytesPerPixel)
{
    ve::RenderGraph& g = ve::GameObject::renderer().graph();
    if (auto* p = dynamic_cast<TextureProbe*>(g.findPass(name))) return *p;
    return g.addPass<TextureProbe>(name, stage, order, std::move(source), bytesPerPixel);
}

} // namespace tb
