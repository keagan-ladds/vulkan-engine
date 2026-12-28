#include "vfx/Underwater.hpp"

#include "vfx/Water.hpp"

#include <ve/render/FrameData.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/WaterSurface.hpp>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace vfx {

namespace {

/// What the pass needs of the water around the camera.
struct Found {
    bool any = false;
    float surface = 0.0f;
    uint64_t body = 0;
    glm::vec2 flow{0.0f};
    ve::WaterLook look;
    bool displaced = false; ///< a tessellated surface (rivers and lakes)
};

/// The water whose surface is over (or nearest above) `p`.
Found findWater(ve::Scene& scene, const glm::vec3& p, float reach)
{
    Found best;
    auto take = [&](const Found& f) {
        if (p.y - reach > f.surface) return;                       // the lens is clear of it
        if (best.any && f.surface < best.surface) return;          // (the higher water wins)
        best = f;
    };
    // Rivers and lakes.
    if (const auto* terrain = scene.findFirst<ve::Terrain>()) {
        const ve::WaterSample w = terrain->water(p.x, p.z);
        const auto* surface = scene.findFirst<ve::WaterSurface>();
        const ve::WaterLook* look = surface && w.body ? surface->look(w.body) : nullptr;
        if (w.wet && look) {
            Found f;
            f.any = true;
            f.surface = w.surface;
            f.body = w.body;
            f.flow = w.flow;
            f.look = *look;
            f.displaced = true;
            take(f);
        }
    }
    // Water planes.
    scene.forEachActive<Water>([&](Water& plane) {
        const glm::vec3 c = plane.transform().position();
        const glm::vec2 half = glm::max(plane.size, glm::vec2(1.0f)) * 0.5f;
        if (std::abs(p.x - c.x) > half.x || std::abs(p.z - c.z) > half.y) return;
        Found f;
        f.any = true;
        f.surface = c.y;
        f.look.deepColor = plane.deepColor;
        f.look.shallowColor = plane.shallowColor;
        f.look.absorption = plane.absorption;
        f.look.rippleScale = plane.rippleScale;
        f.look.rippleStrength = plane.rippleStrength;
        f.look.underwaterFog = plane.underwaterFog;
        f.look.godRays = plane.godRays;
        f.look.caustics = plane.caustics;
        take(f);
    });
    return best;
}

} // namespace

float UnderwaterPass::lensRadius(float nearPlane, float tanHalfFovX, float tanHalfFovY)
{
    return nearPlane * std::sqrt(1.0f + tanHalfFovX * tanHalfFovX + tanHalfFovY * tanHalfFovY) * 1.25f; // (vfxLensRadius in vfx_water_height.glsl)
}

UnderwaterPass::UnderwaterPass() : RenderPass("Underwater", ve::RenderStage::Transparent, 60) {}

UnderwaterPass::~UnderwaterPass()
{
    renderer().destroyPipeline(m_pipeline);
}

void UnderwaterPass::setup(ve::RenderGraph& g)
{
    m_copy = g.createTexture("UnderwaterScene", {.format = ve::Renderer::kSceneColorFormat, .scale = 1.0f});
    m_pipeline = renderer().createFullscreenPipeline({.fragment = "underwater.frag", .colorFormats = {ve::Renderer::kSceneColorFormat}});
}

void UnderwaterPass::prepare(ve::FrameData& frame)
{
    m_state = {};
    if (!enabled || !frame.scene) return;
    const ve::CameraData& cam = frame.camera;
    // The lens: a dome around the camera (vfx_water_height.glsl). Its points
    // in view, on a grid: the lowest decides whether the pass draws.
    const float tanY = std::tan(cam.fovY * 0.5f), tanX = tanY * cam.aspect;
    const float radius = lensRadius(cam.nearPlane, tanX, tanY);
    constexpr int kAcross = 17, kDown = 33;
    float lowest = 1e30f;
    std::array<float, kAcross * kDown> heights{};
    for (int j = 0; j < kDown; ++j)
        for (int i = 0; i < kAcross; ++i) {
            const float u = float(i) / float(kAcross - 1) * 2.0f - 1.0f, v = 1.0f - float(j) / float(kDown - 1) * 2.0f;
            const glm::vec3 dir = glm::normalize(cam.forward + cam.right * (u * tanX) + cam.up * (v * tanY));
            const float y = cam.position.y + dir.y * radius;
            heights[size_t(j * kAcross + i)] = y;
            lowest = std::min(lowest, y);
        }

    // (ripples and waves can lift the surface over a lens just above it;
    // and the water clings a little higher on the glass: vfxLensCling)
    constexpr float kRipples = 0.25f;
    const float cling = radius * 0.025f;
    const Found water = findWater(*frame.scene, cam.position, cam.position.y - lowest + kRipples + cling + 0.5f);
    if (!water.any) return;
    const float reach = cling + (water.displaced ? kRipples : 0.0f) + std::max(water.look.waveHeight, 0.0f);
    m_state.surface = water.surface;
    m_state.depth = water.surface - cam.position.y;
    m_state.eyeUnder = m_state.depth > 0.0f;
    m_state.body = water.body;
    float under = 0.0f;
    for (float y : heights) under += y < water.surface ? 1.0f : y == water.surface ? 0.5f : 0.0f;
    m_state.covered = under / float(heights.size());
    m_state.inWater = lowest < water.surface + reach;
    if (!m_state.inWater) return;

    const ve::WaterLook& look = water.look;
    // What the water takes from each colour per metre: river.frag's model
    // (the shallow colour's hue passes most).
    const glm::vec3 shallow(look.shallowColor);
    const glm::vec3 hue = shallow / std::max({shallow.r, shallow.g, shallow.b, 1e-3f});
    const glm::vec3 extinction = std::max(look.absorption * look.underwaterFog * fog, 0.0f) * (glm::vec3(1.2f) - 0.6f * hue);
    const bool tessellated = water.displaced && renderer().settings().waterTessellation.enabled && renderer().device().features().tessellation;
    const float lines = std::max(frame.globals.screenSize.y, 1.0f);
    m_push.scatter = glm::vec4(glm::vec3(look.deepColor), water.surface);
    m_push.extinction = glm::vec4(extinction, std::max(look.godRays * godRays, 0.0f));
    m_push.caustics = {std::max(look.caustics * caustics, 0.0f), std::max(look.causticScale, 0.25f),
                       std::clamp(look.causticDispersion, 0.0f, 1.0f), std::max(look.waveHeight, 0.0f)};
    m_push.flow = {water.flow.x, water.flow.y, look.rippleScale, tessellated ? 1.0f : 0.0f};
    m_push.lens = {std::max(meniscusWidth, 0.0f) * lines / 1080.0f, std::max(distortion, 0.0f),
                   float(std::clamp(godRaySteps, 0, 48)), std::max(meniscusStrength, 0.0f)};
    m_push.optics = {std::max(chromaticAberration, 0.0f), 0.0f, 0.0f, 0.0f};
}

void UnderwaterPass::declare(ve::PassBuilder& b)
{
    if (!m_state.inWater) return;
    ve::Renderer& r = renderer();
    b.use(r.sceneColor(), ve::Access::TransferSrc);
    b.use(m_copy, ve::Access::TransferDst);
    b.use(r.sceneDepth(), ve::Access::Sampled);
    b.use(r.dirShadowMap(), ve::Access::Sampled);
}

void UnderwaterPass::execute(ve::RenderContext& ctx)
{
    if (!m_state.inWater) return;
    ve::Renderer& r = renderer();
    ve::RenderGraph& g = *ctx.graph;
    // The frame so far, to read while drawing over it.
    const ve::GraphTexture& src = g.get(r.sceneColor());
    const ve::GraphTexture& dst = g.get(m_copy);
    VkImageCopy region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {std::min(src.extent.width, dst.extent.width), std::min(src.extent.height, dst.extent.height), 1};
    vkCmdCopyImage(ctx.cmd, src.image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.image.handle,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    g.transition(ctx.cmd, m_copy, ve::Access::Sampled);
    g.transition(ctx.cmd, r.sceneColor(), ve::Access::ColorAttachment);

    m_push.scene = g.sampled(m_copy);
    m_push.depth = g.sampled(r.sceneDepth());
    ctx.fullscreen({{r.sceneColor()}}, m_pipeline, m_push);
}

void UnderwaterPass::onGui()
{
    ImGui::Checkbox("Enabled", &enabled);
    ImGui::SliderFloat("Fog", &fog, 0.0f, 4.0f);
    ImGui::SliderFloat("Caustics", &caustics, 0.0f, 3.0f);
    ImGui::SliderFloat("God rays", &godRays, 0.0f, 3.0f);
    ImGui::SliderInt("God ray steps", &godRaySteps, 4, 48);
    ImGui::SliderFloat("Meniscus width (px at 1080)", &meniscusWidth, 0.0f, 24.0f);
    ImGui::SliderFloat("Meniscus strength", &meniscusStrength, 0.0f, 2.0f);
    ImGui::SliderFloat("View wobble", &distortion, 0.0f, 0.01f, "%.4f");
    ImGui::SliderFloat("Chromatic aberration", &chromaticAberration, 0.0f, 4.0f);
    if (m_state.inWater)
        ImGui::Text("In water: %.2f m %s the surface, %.0f %% of the picture under", std::abs(m_state.depth),
                    m_state.eyeUnder ? "below" : "above", m_state.covered * 100.0f);
    else
        ImGui::TextUnformatted("Out of the water");
}

} // namespace vfx
