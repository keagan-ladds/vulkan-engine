#include "vfx/Atmosphere.hpp"

#include "vfx/FoamSheet.hpp"
#include "vfx/Noise.hpp"
#include "vfx/Vfx.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/assets/GeneratedData.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/FileSystem.hpp>
#include <ve/core/Log.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/render/Texture.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>

#include <imgui.h>

#include <algorithm>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <cmath>

namespace vfx {

namespace {

// ---- CPU mirror of the atmosphere model in vfx.glsl ---------------------------
constexpr float kEarth = 6360e3f;
constexpr float kAtmos = 6460e3f;
const glm::vec3 kRayleigh(5.802e-6f, 13.558e-6f, 33.1e-6f);
constexpr float kRayleighH = 8000.0f;
constexpr float kMieScatter = 3.996e-6f;
constexpr float kMieExt = 4.440e-6f;
constexpr float kMieH = 1200.0f;
const glm::vec3 kOzone(0.650e-6f, 1.881e-6f, 0.085e-6f);
constexpr float kPi = 3.14159265f;

glm::vec2 raySphere(const glm::vec3& ro, const glm::vec3& rd, float r)
{
    const float b = glm::dot(ro, rd);
    const float c = glm::dot(ro, ro) - r * r;
    float d = b * b - c;
    if (d < 0.0f) return {1e9f, -1e9f};
    d = std::sqrt(d);
    return {-b - d, -b + d};
}

glm::vec3 extinction(float h, float mieScale)
{
    const float ozone = std::max(0.0f, 1.0f - std::abs(h - 25000.0f) / 15000.0f);
    return kRayleigh * std::exp(-h / kRayleighH) + glm::vec3(kMieExt * std::exp(-h / kMieH) * mieScale) + kOzone * ozone;
}

glm::vec3 transmittanceFrom(const glm::vec3& p, const glm::vec3& dir, float haze, int steps)
{
    const glm::vec2 g = raySphere(p, dir, kEarth);
    if (g.x > 0.0f && g.x <= g.y) return glm::vec3(0.0f);
    const float len = raySphere(p, dir, kAtmos).y;
    const float ds = len / static_cast<float>(steps);
    glm::vec3 od(0.0f);
    for (int i = 0; i < steps; ++i) {
        const glm::vec3 q = p + dir * ((static_cast<float>(i) + 0.5f) * ds);
        od += extinction(glm::length(q) - kEarth, haze) * ds;
    }
    return glm::exp(-od);
}

// Push-constant blocks; must match the shaders byte for byte.
struct LutPush {
    glm::vec4 sunDir;
    glm::vec4 params;
    glm::vec4 ground;
};
struct CloudPush {
    glm::vec4 layer;
    glm::vec4 shape;
    glm::vec4 sunColor;
    glm::vec4 ambient;
    glm::vec4 storm;
    glm::vec2 wind;
    glm::vec2 stormOffset;
    uint32_t noiseTex;
    uint32_t depthTex;
    uint32_t skyLut;
    uint32_t stormTex;
    float wisps;
    float clearFrom;
    float clearTo;
};
constexpr float kSunRadius = 0.27f;  // of the sun's disc in the sky (degrees)
constexpr uint32_t kNoiseSize = 64;  // the cloud noise volume's side
constexpr uint32_t kStormSize = 512; // the storm map's side
const std::string kNoiseName = "cloud_noise_v1_" + std::to_string(kNoiseSize);
const std::string kStormName = "storm_map_v1_" + std::to_string(kStormSize);
struct EnvironmentPush {
    glm::vec4 scale;
    glm::vec4 add;
    glm::vec4 size;
    uint32_t skyLut;
};
constexpr uint32_t kEnvironmentWidth = 64;  // ve_lighting.glsl (veSkyEnvironment) assumes these
constexpr uint32_t kEnvironmentRows = 32;   // per roughness band
struct SkyPush {
    glm::vec4 sunDisk;
    glm::vec4 moonDir;
    glm::vec4 night;
    uint32_t skyLut;
    uint32_t clouds;
};

} // namespace

glm::vec3 AtmospherePass::sunTransmittance(const glm::vec3& towardsSun, float haze, float altitude)
{
    const glm::vec3 p(0.0f, kEarth + altitude, 0.0f);
    glm::vec3 dir = glm::normalize(towardsSun);
    // Bent over the horizon by the air (0.7 degrees here), which from higher up lies lower. The disc goes behind it
    // bit by bit: the light fades over its last degree, and never pops to black.
    const float horizon = -std::sqrt(2.0f * altitude / kEarth);
    dir.y += 0.012f;
    const float above = dir.y - horizon;
    if (above <= 0.0f) return glm::vec3(0.0f);
    dir.y = std::max(dir.y, horizon + 2e-4f);
    return transmittanceFrom(p, glm::normalize(dir), haze, 24) * glm::smoothstep(0.0f, 0.017f, above);
}

glm::vec3 AtmospherePass::skyRadiance(const glm::vec3& dir, const glm::vec3& towardsSun, float haze, float mieG,
                                      float multiScatter)
{
    const glm::vec3 ro(0.0f, kEarth + 2.0f, 0.0f);
    const glm::vec2 atmo = raySphere(ro, dir, kAtmos);
    const glm::vec2 ground = raySphere(ro, dir, kEarth);
    float tMax = atmo.y;
    if (ground.x > 0.0f && ground.x <= ground.y) tMax = ground.x;
    const float c = glm::dot(dir, towardsSun);
    const float phaseR = 3.0f / (16.0f * kPi) * (1.0f + c * c);
    const float g2 = mieG * mieG;
    const float phaseM = 3.0f / (8.0f * kPi) * (1.0f - g2) / (2.0f + g2) * (1.0f + c * c) /
                         std::pow(std::max(1.0f + g2 - 2.0f * mieG * c, 1e-4f), 1.5f);
    const int N = 12;
    glm::vec3 radiance(0.0f), throughput(1.0f);
    float prevT = 0.0f;
    for (int i = 0; i < N; ++i) {
        const float t = tMax * std::pow((static_cast<float>(i) + 0.5f) / N, 2.0f);
        const float ds = t - prevT;
        prevT = t;
        const glm::vec3 p = ro + dir * t;
        const float h = glm::length(p) - kEarth;
        const glm::vec3 ext = extinction(h, haze);
        const glm::vec3 sR = kRayleigh * std::exp(-h / kRayleighH);
        const float sM = kMieScatter * std::exp(-h / kMieH) * haze;
        const glm::vec3 sunT = transmittanceFrom(p, towardsSun, haze, 4);
        const float sunVis = (sunT.r + sunT.g + sunT.b) / 3.0f;
        const glm::vec3 in = sunT * (sR * phaseR + glm::vec3(sM * phaseM)) + (sR + glm::vec3(sM)) * multiScatter * 0.08f * sunVis;
        const glm::vec3 stepT = glm::exp(-ext * ds);
        radiance += throughput * in * (glm::vec3(1.0f) - stepT) / glm::max(ext, glm::vec3(1e-9f));
        throughput *= stepT;
    }
    return radiance;
}

AtmospherePass::AtmospherePass() : RenderPass("Atmosphere", ve::RenderStage::Sky) {}

uint32_t AtmospherePass::noiseTextureIndex() const
{
    return m_noise ? m_noise->index() : ve::kInvalidIndex;
}

AtmospherePass::~AtmospherePass()
{
    renderer().destroyPipeline(m_lutPipeline);
    renderer().destroyPipeline(m_cloudPipeline);
    renderer().destroyPipeline(m_skyPipeline);
    renderer().destroyPipeline(m_environmentPipeline);
    // The map goes with the pass: back to the flat ambient colours.
    renderer().environment().skyEnvironmentTexture = ve::kInvalidIndex;
}

void AtmospherePass::setup(ve::RenderGraph& g)
{
    ve::Renderer& r = renderer();
    m_lut = g.createTexture("SkyViewLUT", {.format = VK_FORMAT_R16G16B16A16_SFLOAT, .width = 192, .height = 108});
    m_clouds = g.createTexture("CloudBuffer", {.format = VK_FORMAT_R16G16B16A16_SFLOAT, .scale = 0.5f});
    m_environment = g.createTexture("SkyEnvironment", {.format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                                       .width = kEnvironmentWidth,
                                                       .height = kEnvironmentRows * ve::kSkyEnvironmentLevels});
    m_cloudHistory.setup(r, g, "Cloud", 0.5f);
    m_cloudHistory.reprojection = TemporalAccumulator::Reprojection::Distant;
    m_cloudHistory.blend = 0.12f;
    m_cloudHistory.clipGamma = 1.25f;

    m_lutPipeline = r.createFullscreenPipeline({.fragment = "sky_lut.frag", .colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT}});
    m_environmentPipeline = r.createFullscreenPipeline({.fragment = "sky_env.frag", .colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT}});
    m_cloudPipeline = r.createFullscreenPipeline({.fragment = "clouds.frag", .colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT}});
    m_skyPipeline = r.createFullscreenPipeline({.fragment = "sky.frag",
                                                .colorFormats = {ve::Renderer::kSceneColorFormat},
                                                .depthFormat = ve::Renderer::kDepthFormat,
                                                .depthCompare = VK_COMPARE_OP_GREATER_OR_EQUAL});

    // The noise volume and the storm map never change: cooked with the game's assets (`<game> --cook`), and
    // computed here and written to the cook cache when they weren't.
    registerGeneratedData();
    const auto t0 = std::chrono::steady_clock::now();
    std::filesystem::path cache;
    if (ve::Engine::exists()) cache = ve::Engine::get().assets().cooking().cacheDir;
    bool computedNoise = false, computedStorms = false;
    const std::vector<uint8_t> noise = ve::loadGeneratedData(cache, kNoiseName, &computedNoise);
    const std::vector<uint8_t> stormMap = ve::loadGeneratedData(cache, kStormName, &computedStorms);
    m_noise = ve::Texture::create3D(r, kNoiseSize, kNoiseSize, kNoiseSize, VK_FORMAT_R8G8B8A8_UNORM, noise.data(), noise.size(),
                                    ve::SamplerType::LinearRepeat, "cloud noise");
    m_storms = ve::Texture::create3D(r, kStormSize, kStormSize, 2, VK_FORMAT_R16G16B16A16_UNORM, stormMap.data(), stormMap.size(),
                                     ve::SamplerType::LinearRepeat, "storm map");
    if (computedNoise || computedStorms)
        ve::log::info("Atmosphere: cloud noise and storm map computed in {:.0f} ms (cook the game to skip this: <game> --cook)",
                      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

void registerGeneratedData()
{
    ve::registerGeneratedData({kNoiseName, size_t(kNoiseSize) * kNoiseSize * kNoiseSize * 4, [] { return generateCloudNoise(kNoiseSize); }});
    ve::registerGeneratedData({kStormName, size_t(kStormSize) * kStormSize * 2 * 8, [] { return generateStormMap(kStormSize); }});
    ve::registerGeneratedData({kFoamSheetName, size_t(kFoamSheetSize) * kFoamSheetSize * 4, [] { return foamSheet(kFoamSheetSize); }});
}

void AtmospherePass::setSun(const ve::DirectionalLight* light) { sunObject = light ? &light->gameObject() : nullptr; }
void AtmospherePass::setMoon(const ve::DirectionalLight* light) { moonObject = light ? &light->gameObject() : nullptr; }

void AtmospherePass::prepare(ve::FrameData& frame)
{
    ve::Renderer& r = renderer();

    // The sun / moon lights, by id: deleted objects come back null (and are only
    // freed after the frame is rendered, so the pointers hold until execute()).
    auto light = [&](const ve::ObjectRef<>& ref) -> ve::DirectionalLight* {
        ve::GameObject* o = frame.scene ? ref.get(*frame.scene) : nullptr;
        return o ? o->getComponent<ve::DirectionalLight>() : nullptr;
    };
    m_sun = light(sunObject);
    m_moon = light(moonObject);

    // Which way is the sun?
    if (m_sun) {
        m_sunDir = -glm::normalize(m_sun->transform().forward());
    } else if (frame.globals.lightCounts.x > 0) {
        m_sunDir = -glm::vec3(frame.lights->directional[0].direction);
    }
    m_cameraHeight = std::max(1.0f, frame.camera.position.y + 2.0f);
    m_windOffset += windVelocity * frame.deltaTime;
    m_windOffset = glm::mod(m_windOffset, glm::vec2(baseScale * 40.0f));

    const glm::vec3 T = sunTransmittance(m_sunDir, haze);
    // Overcast skies block most direct sun and dim/grey the sky.
    m_sunRadiance = T * sunTint * sunIlluminance * (1.0f - 0.85f * overcast);
    const float night = glm::smoothstep(0.05f, -0.15f, m_sunDir.y);

    // Sky ambient: average radiance of a few sky directions.
    glm::vec3 sky = skyRadiance({0, 1, 0}, m_sunDir, haze, mieAnisotropy, multipleScattering) * 0.4f;
    for (int i = 0; i < 4; ++i) {
        const float a = static_cast<float>(i) * kPi * 0.5f;
        sky += skyRadiance(glm::normalize(glm::vec3(std::cos(a), 0.35f, std::sin(a))), m_sunDir, haze, mieAnisotropy,
                           multipleScattering) * 0.15f;
    }
    m_ambientSky = sky * sunIlluminance * (1.0f - 0.45f * overcast);
    const float grey = (m_ambientSky.r + m_ambientSky.g + m_ambientSky.b) / 3.0f;
    m_ambientSky = glm::mix(m_ambientSky, glm::vec3(grey), overcast * 0.6f);

    r.setGlobalParam(SlotSun, glm::vec4(m_sunDir, sunIlluminance));
    r.setGlobalParam(SlotSunColor, glm::vec4(m_sunRadiance, 0.0f));
    frame.globals.globalParams[SlotSun] = glm::vec4(m_sunDir, sunIlluminance);
    frame.globals.globalParams[SlotSunColor] = glm::vec4(m_sunRadiance, 0.0f);
    glm::vec4 weather = frame.globals.globalParams[SlotWeather];
    weather.z = coverage;
    frame.globals.globalParams[SlotWeather] = weather;

    // The sky environment map: rendered at the end of a frame, so the lit
    // passes read last frame's (the sky moves slowly), and only once it holds one.
    ve::Environment& environment = r.environment();
    environment.skyEnvironmentTexture = driveAmbient && m_environmentRendered ? graph().sampled(m_environment) : ve::kInvalidIndex;
    environment.skyEnvironmentAzimuth = std::atan2(m_sunDir.z, m_sunDir.x);
    frame.globals.builtinTextures.w = environment.skyEnvironmentTexture;
    frame.globals.ambientSky.w = environment.skyEnvironmentAzimuth;

    if (driveAmbient) {
        ve::Environment& env = r.environment();
        const glm::vec3 ambSky = m_ambientSky * ambientScale + nightAmbient * night;
        // Ground bounce = sunlit ground + skylit ground. The sunlit part is
        // reported separately so shaders can remove it where the sun is hidden.
        // (A matte ground's radiance is albedo * irradiance / pi; groundBounce scales it, see the header.)
        const glm::vec3 groundSun = groundAlbedo * m_sunRadiance * std::max(m_sunDir.y, 0.0f) * (groundBounce / kPi) * ambientScale;
        const glm::vec3 ambGround = groundSun + groundAlbedo * m_ambientSky * 0.5f * ambientScale + nightAmbient * 0.4f * night;
        auto lum = [](const glm::vec3& c) { return c.r * 0.2126f + c.g * 0.7152f + c.b * 0.0722f; };
        env.ambientSky = ambSky;
        env.ambientGround = ambGround;
        env.groundSunFraction = std::clamp(lum(groundSun) / std::max(lum(ambGround), 1e-6f), 0.0f, 1.0f);
        frame.globals.ambientSky = glm::vec4(ambSky * env.ambientIntensity, env.skyEnvironmentAzimuth);
        frame.globals.ambientGround = glm::vec4(ambGround * env.ambientIntensity, env.groundSunFraction);
    }
}

void AtmospherePass::declare(ve::PassBuilder& b)
{
    ve::Renderer& r = renderer();
    b.use(m_lut, ve::Access::ColorAttachment);
    b.use(m_environment, ve::Access::ColorAttachment);
    b.use(m_clouds, ve::Access::ColorAttachment);
    m_cloudHistory.enabled = temporalClouds && clouds;
    m_cloudHistory.declare(b);
    b.use(r.sceneDepth(), ve::Access::Sampled);
    b.use(r.sceneDepth(), ve::Access::DepthRead);
    b.use(r.sceneColor(), ve::Access::ColorAttachment);
}

void AtmospherePass::execute(ve::RenderContext& ctx)
{
    ve::Renderer& r = renderer();
    ve::RenderGraph& g = graph();
    const uint32_t lutIndex = g.sampled(m_lut);
    const float night = glm::smoothstep(0.05f, -0.15f, m_sunDir.y);

    // 1. Sky-view LUT.
    ctx.fullscreen({{m_lut}}, m_lutPipeline, LutPush{glm::vec4(m_sunDir, sunIlluminance * (1.0f - 0.5f * overcast)),
                     glm::vec4(m_cameraHeight, haze, mieAnisotropy, multipleScattering), glm::vec4(groundAlbedo, overcast)});
    g.transition(ctx.cmd, m_lut, ve::Access::Sampled);

    // 1b. The sky environment map from it, in the units of the ambient colours
    // prepare() derives (the LUT already holds the sun's illuminance and half
    // of the overcast dimming).
    {
        const float dim = (1.0f - 0.45f * overcast) / (1.0f - 0.5f * overcast);
        const float intensity = r.environment().ambientIntensity;
        EnvironmentPush p{};
        p.scale = glm::vec4(glm::vec3(dim * ambientScale * intensity), 0.0f);
        p.add = glm::vec4(nightAmbient * night * intensity, 0.0f);
        p.size = glm::vec4(float(kEnvironmentWidth), float(kEnvironmentRows), 0.0f, 0.0f);
        p.skyLut = lutIndex;
        ctx.fullscreen({{m_environment}}, m_environmentPipeline, p);
        g.transition(ctx.cmd, m_environment, ve::Access::Sampled);
        m_environmentRendered = true;
    }

    // 2. Clouds at reduced resolution.
    ctx.beginRendering({{m_clouds, true, glm::vec4(0, 0, 0, 1)}});
    if (clouds) {
        // (Up there the sun sets later: the clouds glow on for a while over a dark land.)
        glm::vec3 cloudLight = sunTransmittance(m_sunDir, haze, 0.5f * (cloudBottom + cloudTop)) * sunTint * sunIlluminance * (1.0f - 0.85f * overcast);
        if (m_moon && m_moon->isActive()) {
            cloudLight += m_moon->color * m_moon->intensity * 0.6f * std::max(0.0f, -m_moon->transform().forward().y);
        }
        CloudPush p{};
        p.layer = {cloudBottom, cloudTop, coverage, cloudDensity};
        p.shape = {baseScale, detailScale, detailStrength, static_cast<float>(temporalClouds ? temporalCloudSteps : cloudSteps)};
        p.sunColor = glm::vec4(cloudLight, static_cast<float>(cloudLightSteps));
        p.ambient = glm::vec4(m_ambientSky + nightAmbient * night * 2.0f, cloudForwardScattering);
        p.storm = {storms, std::max(stormTop, cloudBottom + 1000.0f), stormScale, static_cast<float>(stormSteps)};
        p.stormTex = m_storms->index();
        p.stormOffset = stormOffset;
        p.wind = m_windOffset + cloudOffset;
        p.noiseTex = m_noise->index();
        p.depthTex = g.sampled(r.sceneDepth());
        p.skyLut = lutIndex;
        p.wisps = std::clamp(cloudWisps, 0.0f, 1.0f);
        if (sunClearing > 0.0f) {
            p.clearFrom = glm::radians(kSunRadius * sunDiskSize + 0.25f * sunClearing);
            p.clearTo = glm::radians(kSunRadius * sunDiskSize + sunClearing);
        }
        ctx.bindPipeline(m_cloudPipeline);
        ctx.push(p);
        ctx.drawFullscreen();
    }
    ctx.endRendering();
    g.transition(ctx.cmd, m_clouds, ve::Access::Sampled);
    // Over frames: the noise of few steps averages out (the raw buffer when off).
    const ve::TextureId cloudTex = m_cloudHistory.resolve(ctx, m_clouds);

    // 3. Sky into SceneColor (only where depth == far plane).
    ve::DepthTarget depth;
    depth.texture = r.sceneDepth();
    depth.readOnly = true;
    ctx.beginRendering({{r.sceneColor()}}, depth);
    SkyPush p{};
    const float radius = glm::radians(kSunRadius * sunDiskSize);
    // What shows of the disc stays as bright as on the horizon until its upper edge is down too.
    const glm::vec3 seen = sunTransmittance({m_sunDir.x, std::max(m_sunDir.y, 0.0f), m_sunDir.z}, haze) *
                           glm::smoothstep(-0.012f, -0.002f, m_sunDir.y + std::sin(radius));
    p.sunDisk = glm::vec4(seen * sunTint * sunIlluminance * (1.0f - 0.85f * overcast) * sunDiskBrightness, std::cos(radius));
    if (m_moon && m_moon->isActive()) {
        const glm::vec3 md = -glm::normalize(m_moon->transform().forward());
        p.moonDir = glm::vec4(md, md.y > -0.05f ? 3.0f * night : 0.0f);
    }
    p.night = glm::vec4(starBrightness * night, night, 0, 0);
    p.skyLut = lutIndex;
    p.clouds = g.sampled(cloudTex);
    ctx.bindPipeline(m_skyPipeline);
    ctx.push(p);
    ctx.drawFullscreen();
    ctx.endRendering();
}

void AtmospherePass::onGui()
{
    ImGui::SeparatorText("Sky");
    ImGui::SliderFloat("Illuminance", &sunIlluminance, 0.1f, 40.0f);
    ImGui::SliderFloat("Haze", &haze, 0.0f, 10.0f);
    ImGui::SliderFloat("Mie anisotropy", &mieAnisotropy, 0.0f, 0.95f);
    ImGui::SliderFloat("Multiple scattering", &multipleScattering, 0.0f, 4.0f);
    ImGui::ColorEdit3("Sun tint", &sunTint.x);
    ImGui::SliderFloat("Sun disc size", &sunDiskSize, 0.5f, 6.0f);
    ImGui::SliderFloat("Stars", &starBrightness, 0.0f, 4.0f);
    ImGui::SliderFloat("Overcast", &overcast, 0.0f, 1.0f);
    ImGui::Checkbox("Drive ambient", &driveAmbient);
    ImGui::SliderFloat("Ambient scale", &ambientScale, 0.0f, 3.0f);
    ImGui::SliderFloat("Ground bounce", &groundBounce, 0.0f, 4.0f);
    ImGui::SeparatorText("Clouds");
    ImGui::Checkbox("Enabled", &clouds);
    ImGui::SliderFloat("Coverage", &coverage, 0.0f, 1.0f);
    ImGui::SliderFloat("Density", &cloudDensity, 0.0f, 3.0f);
    ImGui::SliderFloat("Bottom", &cloudBottom, 200.0f, 5000.0f);
    ImGui::SliderFloat("Top", &cloudTop, 500.0f, 8000.0f);
    ImGui::SliderFloat("Size", &baseScale, 1000.0f, 30000.0f);
    ImGui::SliderFloat("Detail strength", &detailStrength, 0.0f, 1.0f);
    ImGui::SliderFloat2("Wind", &windVelocity.x, -50.0f, 50.0f);
    ImGui::Checkbox("Temporal (accumulate over frames)", &temporalClouds);
    if (temporalClouds) ImGui::SliderInt("Steps per frame", &temporalCloudSteps, 4, 64);
    else ImGui::SliderInt("Steps", &cloudSteps, 8, 128);
    ImGui::SliderInt("Light steps", &cloudLightSteps, 1, 12);
    ImGui::SeparatorText("Storm cells");
    ImGui::SliderFloat("Storms", &storms, 0.0f, 1.0f);
    ImGui::SliderFloat("Anvil altitude", &stormTop, 4000.0f, 16000.0f);
    ImGui::SliderFloat("Cell spacing (map tile)", &stormScale, 30000.0f, 200000.0f);
    ImGui::SliderInt("Storm steps", &stormSteps, 8, 96);
}

} // namespace vfx
