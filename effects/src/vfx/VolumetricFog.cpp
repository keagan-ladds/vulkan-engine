#include "vfx/VolumetricFog.hpp"

#include "vfx/Atmosphere.hpp"
#include "vfx/Vfx.hpp"

#include <ve/render/Renderer.hpp>

#include <imgui.h>

#include <algorithm>
#include <cstring>

namespace vfx {

namespace {
struct FogPush {
    glm::vec4 density;
    glm::vec4 scatter;
    glm::vec4 sunColor;
    glm::vec4 tint;
    glm::vec4 shadeRect;
    glm::vec2 wind;
    uint32_t depthTex;
    uint32_t skyLut;
    uint32_t noiseTex;
    uint32_t temporal;
    uint32_t shadeTex;
    float reach;
};
} // namespace

VolumetricFogPass::VolumetricFogPass(float resolutionScale)
    : RenderPass("Volumetric fog", ve::RenderStage::Transparent, 50), m_scale(resolutionScale)
{
}

VolumetricFogPass::~VolumetricFogPass()
{
    renderer().destroyPipeline(m_march);
    renderer().destroyPipeline(m_apply);
}

void VolumetricFogPass::setup(ve::RenderGraph& g)
{
    m_lut = g.texture("SkyViewLUT");
    if (m_lut == ve::kNoTexture) throw std::runtime_error("VolumetricFogPass requires AtmospherePass (SkyViewLUT)");
    if (auto* atmo = g.findPass<AtmospherePass>()) m_noise = atmo->noiseTextureIndex();
    m_fog = g.createTexture("FogBuffer", {.format = VK_FORMAT_R16G16B16A16_SFLOAT, .scale = m_scale});
    m_history.setup(renderer(), g, "Fog", m_scale);
    m_shade.setup(renderer(), g);
    m_history.reprojection = TemporalAccumulator::Reprojection::SurfacesAndSky;
    m_history.blend = 0.12f;
    m_history.clipGamma = 1.25f;

    ve::Renderer& r = renderer();
    m_march = r.createFullscreenPipeline({.fragment = "fog.frag", .colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT}});
    m_apply = r.createFullscreenPipeline({.fragment = "fog_apply.frag",
                                          .colorFormats = {ve::Renderer::kSceneColorFormat},
                                          .blend = ve::BlendMode::InscatterTransmittance});
}

void VolumetricFogPass::prepare(ve::FrameData& frame)
{
    m_wind += windVelocity * frame.deltaTime;
    m_shade.prepare(frame);
    // The weather's fog multiplier lives in globalParams[SlotWeather].w;
    // default it to 1 if nobody set it.
    glm::vec4& weather = frame.globals.globalParams[SlotWeather];
    if (weather.w <= 0.0f) weather.w = 1.0f;
}

void VolumetricFogPass::declare(ve::PassBuilder& b)
{
    ve::Renderer& r = renderer();
    b.use(r.sceneDepth(), ve::Access::Sampled);
    b.use(m_lut, ve::Access::Sampled);
    b.use(r.dirShadowMap(), ve::Access::Sampled);
    b.use(m_fog, ve::Access::ColorAttachment);
    m_history.enabled = temporal;
    m_history.declare(b);
    m_shade.declare(b);
    b.use(r.sceneColor(), ve::Access::ColorAttachment);
}

void VolumetricFogPass::execute(ve::RenderContext& ctx)
{
    if (density <= 0.0f) {
        m_result = ve::kNoTexture;
        return;
    }
    ve::Renderer& r = renderer();
    ve::RenderGraph& g = graph();
    const ve::FrameData& frame = *ctx.frame;

    // 0. How high the hills' shadow stands, for the fog beyond the shadow cascades.
    const auto* atmosphere = g.findPass<AtmospherePass>();
    m_shade.render(ctx, glm::vec3(frame.globals.globalParams[SlotSun]), glm::radians(0.27f * (atmosphere ? atmosphere->sunDiskSize : 1.0f)));

    FogPush p{};
    p.density = {density, heightFalloff, baseHeight, noise};
    p.scatter = {anisotropy, maxDistance, static_cast<float>(temporal ? temporalSteps : steps), ambient};
    p.sunColor = glm::vec4(glm::vec3(frame.globals.globalParams[SlotSunColor]), sunShafts);
    p.tint = glm::vec4(albedo, pointLightGlow);
    p.wind = m_wind;
    p.depthTex = g.sampled(r.sceneDepth());
    p.skyLut = g.sampled(m_lut);
    p.noiseTex = m_noise;
    p.temporal = temporal ? 1u : 0u;
    p.shadeTex = m_shade.textureIndex();
    p.shadeRect = m_shade.rect();
    p.reach = surfaceDistance > 0.0f ? surfaceDistance : maxDistance;

    // 1. Raymarch at reduced resolution.
    ctx.fullscreen({{m_fog}}, m_march, p);
    g.transition(ctx.cmd, m_fog, ve::Access::Sampled);
    const ve::TextureId fogTex = m_history.resolve(ctx, m_fog); // (the raw buffer when not temporal)

    // 2. Upsample + blend over the scene.
    ctx.beginRendering({{r.sceneColor()}});
    ctx.bindPipeline(m_apply);
    struct ApplyPush {
        glm::vec2 size;
        uint32_t fog;
        uint32_t smoothed;
    };
    m_result = fogTex;
    const ve::GraphTexture& fog = g.get(fogTex);
    ctx.push(ApplyPush{{float(fog.extent.width), float(fog.extent.height)}, fog.sampledIndex, temporal ? 1u : 0u});
    ctx.drawFullscreen();
    ctx.endRendering();
}

FogFront VolumetricFogPass::front(ve::RenderGraph& graph)
{
    const auto* fog = graph.findPass<VolumetricFogPass>();
    if (!fog || !fog->enabled || fog->m_result == ve::kNoTexture) return {};
    // (Its own upsample left the texture ready to sample.)
    return {{fog->density, fog->heightFalloff, fog->baseHeight, std::max(fog->maxDistance, fog->surfaceDistance)}, graph.sampled(fog->m_result)};
}

void VolumetricFogPass::onGui()
{
    ImGui::SliderFloat("Density", &density, 0.0f, 0.1f, "%.4f", ImGuiSliderFlags_Logarithmic);
    ImGui::SliderFloat("Height falloff", &heightFalloff, 0.001f, 0.5f, "%.3f", ImGuiSliderFlags_Logarithmic);
    ImGui::SliderFloat("Base height", &baseHeight, -50.0f, 100.0f);
    ImGui::SliderFloat("Noise", &noise, 0.0f, 1.0f);
    ImGui::SliderFloat("Anisotropy", &anisotropy, 0.0f, 0.95f);
    ImGui::SliderFloat("Sun shafts", &sunShafts, 0.0f, 4.0f);
    ImGui::SliderFloat("Ambient", &ambient, 0.0f, 3.0f);
    ImGui::SliderFloat("Point light glow", &pointLightGlow, 0.0f, 5.0f);
    ImGui::SliderFloat("Max distance", &maxDistance, 50.0f, 3000.0f);
    ImGui::SliderFloat("Surface distance", &surfaceDistance, 0.0f, 10000.0f);
    ImGui::Checkbox("Temporal (accumulate over frames)", &temporal);
    if (temporal) ImGui::SliderInt("Steps per frame", &temporalSteps, 2, 64);
    else ImGui::SliderInt("Steps", &steps, 4, 96);
    ImGui::ColorEdit3("Albedo", &albedo.x);
}

} // namespace vfx
