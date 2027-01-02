#include "HeatHaze.hpp"

#include <ve/render/FrameData.hpp>
#include <ve/scene/Reflection.hpp>
#include <vfx/Effect.hpp>

#include <algorithm>

namespace savanna {

namespace {

struct HeatHazeLayer : vfx::EffectLayer {
    float reach = 4.0f;
    glm::vec2 width{0.3f, 1.2f};
    float rise = 0.5f;
    float bend = 0.05f;
    float ripples = 0.25f;
    float speed = 5.0f;
    glm::vec3 offset{0.0f};
    std::unique_ptr<vfx::EffectRun> run() const override;
};

// Hot air while it is there. The pass goes through all there is.
struct HeatHazeRun : vfx::EffectRun {
    HeatHazeRun() { all().push_back(this); }
    ~HeatHazeRun() override { std::erase(all(), this); }
    void update(const vfx::EffectLayer& l, const vfx::EffectStep& step) override
    {
        const auto& layer = static_cast<const HeatHazeLayer&>(l);
        const vfx::EffectInstance& e = step.effect;
        const float size = e.options.size;
        from = glm::vec4(e.toWorld(layer.offset), layer.width.x * 0.5f * size);
        // (Hot air goes up, whichever way the jet points.)
        to = glm::vec4(e.toWorld(layer.offset + glm::vec3(0.0f, layer.reach, 0.0f)) + glm::vec3(0.0f, layer.rise * size, 0.0f), layer.width.y * 0.5f * size);
        // (Stopped or over: it cools within a moment.)
        const float wanted = step.on && !e.stopped() ? layer.bend * size * e.options.strength : 0.0f;
        strength += (wanted - strength) * std::min(step.dt * 5.0f, 1.0f);
        look = glm::vec4(strength, std::max(layer.ripples * size, 0.01f), e.total() * layer.speed * size, 0.0f);
    }
    static std::vector<HeatHazeRun*>& all()
    {
        static std::vector<HeatHazeRun*> runs;
        return runs;
    }
    glm::vec4 from{0.0f}, to{0.0f}, look{0.0f};
    float strength = 0.0f;
};

std::unique_ptr<vfx::EffectRun> HeatHazeLayer::run() const { return std::make_unique<HeatHazeRun>(); }

struct Push {
    uint32_t copy;
    uint32_t pad[3];
    glm::vec4 from, to, look;
};

} // namespace

// (After flames and smoke, which it bends too; before the shock waves, added after it.)
HeatHazePass::HeatHazePass() : RenderPass("Heat haze", ve::RenderStage::Transparent, 56) {}

HeatHazePass::~HeatHazePass() { renderer().destroyPipeline(m_pipeline); }

void HeatHazePass::setup(ve::RenderGraph& g)
{
    m_pipeline = renderer().createFullscreenPipeline({.fragment = "heat_haze.frag", .colorFormats = {ve::Renderer::kSceneColorFormat}, .blend = ve::BlendMode::AlphaBlend});
    m_copy = g.createTexture("HeatHazeCopy", {.format = ve::Renderer::kSceneColorFormat, .extraUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT});
}

void HeatHazePass::prepare(ve::FrameData& frame)
{
    m_hazes.clear();
    const glm::vec3 eye(frame.camera.position);
    const auto much = [&](const Haze& h) { return h.look.x / std::max(glm::distance(eye, glm::vec3(h.from + h.to) * 0.5f), 1.0f); };
    for (const HeatHazeRun* r : HeatHazeRun::all()) {
        const glm::vec3 a(r->from), b(r->to);
        const float reach = glm::distance(a, b) * 0.5f + std::max(r->from.w, r->to.w);
        if (r->look.x > 1e-4f && frame.camera.frustum.intersectsSphere((a + b) * 0.5f, reach)) m_hazes.push_back({r->from, r->to, r->look});
    }
    std::sort(m_hazes.begin(), m_hazes.end(), [&](const Haze& a, const Haze& b) { return much(a) > much(b); });
    if (m_hazes.size() > kMost) m_hazes.resize(kMost);
}

void HeatHazePass::declare(ve::PassBuilder& b)
{
    if (m_hazes.empty()) return;
    b.use(renderer().sceneColor(), ve::Access::ColorAttachment);
    b.use(renderer().sceneDepth(), ve::Access::Sampled);
    b.use(m_copy, ve::Access::Sampled);
}

void HeatHazePass::execute(ve::RenderContext& ctx)
{
    if (m_hazes.empty()) return;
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

    ctx.beginRendering({{scene}});
    ctx.bindPipeline(m_pipeline);
    for (const Haze& h : m_hazes) {
        ctx.push(Push{g.sampled(m_copy), {}, h.from, h.to, h.look});
        vkCmdDraw(ctx.cmd, 3, 1, 0, 0);
    }
    ctx.endRendering();
}

} // namespace savanna

VE_REGISTER_TYPE(savanna::HeatHazeLayer, "Heat haze")
{
    using L = savanna::HeatHazeLayer;
    t.category("Savanna").kindOf<vfx::EffectLayer>();
    t.field("reach", &L::reach).range(0.1f, 100.0f).speed(0.02f).tooltip("How far the hot air goes along the effect's direction (m)");
    t.field("width", &L::width).range(0.02f, 50.0f).speed(0.01f).fromTo().tooltip("How wide it is where it begins and where it ends (m)");
    t.field("rise", &L::rise).range(-10.0f, 50.0f).speed(0.01f).tooltip("How much higher its end is, as hot air goes up (m)");
    t.field("bend", &L::bend).range(0.0f, 2.0f).speed(0.002f).tooltip("How far it shifts what is seen through it (m)");
    t.field("ripples", &L::ripples).range(0.01f, 10.0f).speed(0.005f).tooltip("Size of the ripples (m)");
    t.field("speed", &L::speed).range(0.0f, 100.0f).speed(0.05f).tooltip("How fast they run along it (m/s)");
    t.field("offset", &L::offset).speed(0.01f).tooltip("Where it begins, from the effect's place (m)");
}
