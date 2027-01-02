#include "ShockWave.hpp"

#include <ve/core/Curve.hpp>
#include <ve/render/FrameData.hpp>
#include <ve/scene/Reflection.hpp>
#include <vfx/Effect.hpp>

#include <algorithm>
#include <vector>

namespace savanna {

namespace {

struct ShockWaveLayer : vfx::EffectLayer {
    float radius = 14.0f;
    ve::Curve radiusOverTime{{0.0f, 0.05f}, {0.25f, 0.5f}, {1.0f, 1.0f}};
    float thickness = 1.6f;
    float bend = 0.7f;
    ve::Curve bendOverTime{{0.0f, 1.0f}, {0.5f, 0.5f}, {1.0f, 0.0f}};
    float brightness = 0.25f;
    glm::vec3 offset{0.0f, 0.3f, 0.0f};
    std::unique_ptr<vfx::EffectRun> run() const override;
};

// A wave while it runs. The pass goes through all there are.
struct ShockWaveRun : vfx::EffectRun {
    ShockWaveRun() { all().push_back(this); }
    ~ShockWaveRun() override { std::erase(all(), this); }
    void update(const vfx::EffectLayer& l, const vfx::EffectStep& step) override
    {
        const auto& layer = static_cast<const ShockWaveLayer&>(l);
        const float t = step.progress(), size = step.effect.options.size;
        centre = step.effect.toWorld(layer.offset);
        radius = layer.radius * layer.radiusOverTime.at(t) * size;
        thickness = layer.thickness * size;
        bend = step.on ? layer.bend * layer.bendOverTime.at(t) * size * step.effect.options.strength : 0.0f;
        brightness = layer.brightness * layer.bendOverTime.at(t);
    }
    static std::vector<ShockWaveRun*>& all()
    {
        static std::vector<ShockWaveRun*> runs;
        return runs;
    }
    glm::vec3 centre{0.0f};
    float radius = 0.0f, thickness = 1.0f, bend = 0.0f, brightness = 0.0f;
};

std::unique_ptr<vfx::EffectRun> ShockWaveLayer::run() const { return std::make_unique<ShockWaveRun>(); }

struct Push {
    uint32_t copy;
    int32_t count;
    uint32_t pad[2];
    glm::vec4 waves[ShockWavePass::kMost * 2];
};

} // namespace

// (After the explosion's own smoke, sparks and the heat haze, which it bends too.)
ShockWavePass::ShockWavePass() : RenderPass("Shock waves", ve::RenderStage::Transparent, 56) {}

ShockWavePass::~ShockWavePass() { renderer().destroyPipeline(m_pipeline); }

void ShockWavePass::setup(ve::RenderGraph& g)
{
    m_pipeline = renderer().createFullscreenPipeline({.fragment = "shock_wave.frag", .colorFormats = {ve::Renderer::kSceneColorFormat}});
    m_copy = g.createTexture("ShockWaveCopy", {.format = ve::Renderer::kSceneColorFormat, .extraUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT});
}

void ShockWavePass::prepare(ve::FrameData& frame)
{
    struct Seen {
        const ShockWaveRun* wave;
        float much;
    };
    std::vector<Seen> seen;
    for (const ShockWaveRun* w : ShockWaveRun::all()) {
        const float reach = w->radius + w->thickness;
        if (w->bend <= 1e-3f || !frame.camera.frustum.intersectsSphere(w->centre, reach)) continue;
        seen.push_back({w, w->bend / std::max(glm::distance(w->centre, glm::vec3(frame.camera.position)), 1.0f)});
    }
    std::sort(seen.begin(), seen.end(), [](const Seen& a, const Seen& b) { return a.much > b.much; });
    m_count = std::min(int(seen.size()), kMost);
    for (int i = 0; i < m_count; ++i) {
        const ShockWaveRun& w = *seen[size_t(i)].wave;
        m_waves[size_t(i)] = {glm::vec4(w.centre, w.radius), glm::vec4(w.thickness, w.bend, w.brightness, 0.0f)};
    }
}

void ShockWavePass::declare(ve::PassBuilder& b)
{
    if (m_count == 0) return;
    b.use(renderer().sceneColor(), ve::Access::ColorAttachment);
    b.use(renderer().sceneDepth(), ve::Access::Sampled);
    b.use(m_copy, ve::Access::Sampled);
}

void ShockWavePass::execute(ve::RenderContext& ctx)
{
    if (m_count == 0) return;
    ve::RenderGraph& g = graph();
    const ve::TextureId scene = renderer().sceneColor();
    const ve::Image &from = g.get(scene).image, &to = g.get(m_copy).image;
    g.transition(ctx.cmd, scene, ve::Access::TransferSrc);
    g.transition(ctx.cmd, m_copy, ve::Access::TransferDst);
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {std::min(from.extent.width, to.extent.width), std::min(from.extent.height, to.extent.height), 1};
    vkCmdCopyImage(ctx.cmd, from.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    g.transition(ctx.cmd, m_copy, ve::Access::Sampled);
    g.transition(ctx.cmd, scene, ve::Access::ColorAttachment);

    Push push{g.sampled(m_copy), m_count, {}, {}};
    for (size_t i = 0; i < size_t(m_count); ++i) {
        push.waves[i * 2] = m_waves[i].sphere;
        push.waves[i * 2 + 1] = m_waves[i].look;
    }
    ctx.beginRendering({{scene}});
    ctx.bindPipeline(m_pipeline);
    ctx.push(push);
    vkCmdDraw(ctx.cmd, 3, 1, 0, 0);
    ctx.endRendering();
}

} // namespace savanna

VE_REGISTER_TYPE(savanna::ShockWaveLayer, "Shock wave")
{
    using L = savanna::ShockWaveLayer;
    t.category("Savanna").kindOf<vfx::EffectLayer>();
    t.field("radius", &L::radius).range(0.1f, 300.0f).speed(0.1f).tooltip("How far it runs (m)");
    t.field("radiusOverTime", &L::radiusOverTime).range(0.0f, 1.0f).tooltip("How far it is, over the layer's length");
    t.field("thickness", &L::thickness).range(0.05f, 20.0f).speed(0.02f).tooltip("Of the shell of air (m)");
    t.field("bend", &L::bend).range(0.0f, 10.0f).speed(0.01f).tooltip("How far it shifts what is seen through its rim (m)");
    t.field("bendOverTime", &L::bendOverTime).range(0.0f, 1.0f).tooltip("Times that, over the layer's length");
    t.field("brightness", &L::brightness).range(0.0f, 2.0f).speed(0.005f).tooltip("How much the rim brightens and darkens what is behind it");
    t.field("offset", &L::offset).speed(0.01f).tooltip("Its centre, from the effect's (m)");
}
