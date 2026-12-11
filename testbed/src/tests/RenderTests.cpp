// Rendering checks that need GPU results read back: motion vectors of skinned
// meshes (a character animating in place still moves on screen, so TAA and
// DLSS don't smear its limbs).

#include "TestUtil.hpp"

#include <ve/anim/Animation.hpp>
#include <ve/assets/AssetManager.hpp>
#include <ve/assets/Model.hpp>
#include <ve/gfx/Device.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/render/passes/BuiltinPasses.hpp>
#include <ve/scene/Scene.hpp>

#include <glm/gtc/packing.hpp>

#include <cmath>
#include <cstring>

namespace {

using namespace tb;

/// Copies the Velocity texture (RG16F, UV motion; >10 = "not moving") into a
/// host-visible buffer when armed. Runs right after VelocityPass.
class VelocityProbe : public ve::RenderPass {
public:
    VelocityProbe() : RenderPass("Testbed velocity probe", ve::RenderStage::AfterOpaque, -999) {}
    ~VelocityProbe() override { renderer().device().destroyBuffer(m_buffer); }

    void arm() { m_armed = true; }
    /// Frames since the last copy was recorded (-1 = none yet); read it a few frames later.
    int64_t framesSinceCopy(uint64_t frameNumber) const { return m_copied ? int64_t(frameNumber - m_copyFrame) : -1; }
    /// The copied pixels as UV motion (half floats unpacked).
    std::vector<glm::vec2> pixels() const
    {
        std::vector<glm::vec2> out(size_t(m_width) * m_height);
        const auto* src = static_cast<const uint16_t*>(m_buffer.mapped);
        for (size_t i = 0; i < out.size(); ++i) out[i] = {glm::unpackHalf1x16(src[i * 2]), glm::unpackHalf1x16(src[i * 2 + 1])};
        return out;
    }

    void declare(ve::PassBuilder& b) override
    {
        const auto* velocity = graph().findPass<ve::VelocityPass>();
        m_active = m_armed && velocity && renderer().temporalAAActive();
        if (m_active) b.use(velocity->velocity(), ve::Access::TransferSrc);
    }
    void execute(ve::RenderContext& ctx) override
    {
        if (!m_active) return;
        const ve::Image& image = graph().get(graph().findPass<ve::VelocityPass>()->velocity()).image;
        const VkDeviceSize size = VkDeviceSize(image.extent.width) * image.extent.height * 4;
        if (m_buffer.size < size) {
            renderer().device().destroyBuffer(m_buffer);
            m_buffer = renderer().device().createBuffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, ve::MemoryUsage::GpuToCpu, "velocity probe");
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
    ve::Buffer m_buffer;
    uint32_t m_width = 0, m_height = 0;
    uint64_t m_copyFrame = 0;
    bool m_armed = false, m_active = false, m_copied = false;
};

class SkinnedMotionVectors : public Test {
    ve::Animator* m_anim = nullptr;
    VelocityProbe* m_probe = nullptr;
    bool m_taaBefore = false;
    int m_phase = 0;
    int m_frozenMoving = 0;
    uint64_t m_armedAt = 0;

    /// Pixels whose motion is a real value (not the "not moving" clear) above `minUv`.
    static int movingPixels(const std::vector<glm::vec2>& px, float minUv, float* maxMotion)
    {
        int n = 0;
        for (const glm::vec2& v : px) {
            if (std::abs(v.x) > 10.0f) continue; // cleared: not drawn by the velocity pass
            const float m = glm::length(v);
            if (m > minUv) ++n;
            if (maxMotion) *maxMotion = std::max(*maxMotion, m);
        }
        return n;
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_taaBefore = r.settings().temporalAA;
        r.settings().temporalAA = true; // motion vectors only exist with TAA / DLSS
        m_probe = r.graph().findPass<VelocityProbe>();
        if (!m_probe) m_probe = &r.graph().addPass<VelocityProbe>();
        auto model = ve::GameObject::assets().loadModel("models/villager.gltf");
        ve::GameObject& v = ctx.root().scene().instantiate(*model, &ctx.root());
        m_anim = v.getComponent<ve::Animator>();
        m_anim->play("Walk", 0.0f);
        m_anim->speed = 0.0f; // frozen first
        ctx.lookAt({0.0f, 0.7f, 2.4f}, {0.0f, 0.6f, 0.0f}); // legs fill the view
    }
    ~SkinnedMotionVectors() override { ve::GameObject::renderer().settings().temporalAA = m_taaBefore; }
    void update(Context& ctx, float) override
    {
        const uint64_t frame = ve::GameObject::renderer().frameNumber();
        switch (m_phase) {
        case 0: // frozen pose: skinned, but nothing deforms
            if (ctx.frame() < 5) return;
            m_probe->arm();
            m_armedAt = frame;
            m_phase = 1;
            return;
        case 1: {
            const int64_t since = m_probe->framesSinceCopy(frame);
            if (since < int64_t(ve::Device::kFramesInFlight) + 1 || since > int64_t(frame - m_armedAt)) return; // this arm's copy, done
            m_frozenMoving = movingPixels(m_probe->pixels(), 1e-4f, nullptr);
            m_anim->speed = 1.0f; // now it walks (in place: its world matrix never changes)
            m_phase = 2;
            return;
        }
        case 2:
            if (ctx.frame() < 15) return;
            m_probe->arm();
            m_armedAt = frame;
            m_phase = 3;
            return;
        default: {
            const int64_t since = m_probe->framesSinceCopy(frame);
            if (since < int64_t(ve::Device::kFramesInFlight) + 1 || since > int64_t(frame - m_armedAt)) return;
            float maxMotion = 0.0f;
            const int walking = movingPixels(m_probe->pixels(), 1e-4f, &maxMotion);
            ctx.check("frozen pose: no motion", m_frozenMoving < 20, std::to_string(m_frozenMoving) + " pixels move");
            ctx.check("walking in place: the limbs have motion vectors", walking > 200,
                      std::to_string(walking) + " pixels move, max " + fmt(maxMotion) + " UV/frame");
            ctx.pass();
        }
        }
    }
};
TB_TEST(SkinnedMotionVectors, "render.skinned_motion_vectors", "A villager walking in place gets motion vectors from its skinning");

} // namespace
