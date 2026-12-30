#include "vfx/SceneEnvironment.hpp"

#include "vfx/Atmosphere.hpp"
#include "vfx/Bloom.hpp"
#include "vfx/DayNight.hpp"
#include "vfx/VolumetricFog.hpp"
#include "vfx/Weather.hpp"

#include <ve/render/Renderer.hpp>
#include <ve/render/passes/BuiltinPasses.hpp>
#include <ve/scene/Scene.hpp>

#include <cmath>
#include <functional>
#include <tuple>
#include <vector>

namespace vfx {

namespace {

// The passes' values as the program had them, while any scene has an environment of its own (a scene that opens
// starts its objects before the last one's are gone, so they are counted).
struct Own {
    int holders = 0;
    std::vector<std::function<void(ve::RenderGraph&)>> back;
    float contrast = 1.0f, saturation = 1.0f;           ///< CompositePass
    float gradeContrast = 1.0f, gradeSaturation = 1.0f; ///< ColorGradingPass
} s_own;

template <class Pass, class... M>
void keep(ve::RenderGraph& graph, M Pass::*... member)
{
    if (const auto* pass = graph.findPass<Pass>())
        s_own.back.push_back([values = std::make_tuple((pass->*member)...), member...](ve::RenderGraph& g) {
            if (auto* p = g.findPass<Pass>()) std::apply([&](const M&... value) { ((p->*member = value), ...); }, values);
        });
}

} // namespace

SceneEnvironment::SceneEnvironment() : GameObject("Environment")
{
    runInEditor = true; // the view follows the inspector
}

void SceneEnvironment::start()
{
    m_holds = true;
    if (s_own.holders++ > 0) return;
    ve::RenderGraph& g = renderer().graph();
    using Sky = AtmospherePass;
    using Fog = VolumetricFogPass;
    using Out = ve::CompositePass;
    s_own.back.clear();
    keep(g, &Sky::sunIlluminance, &Sky::haze, &Sky::sunTint, &Sky::sunDiskSize, &Sky::starBrightness, &Sky::groundAlbedo, &Sky::ambientScale, &Sky::nightAmbient,
         &Sky::clouds, &Sky::coverage, &Sky::cloudDensity, &Sky::cloudBottom, &Sky::cloudTop, &Sky::baseScale, &Sky::cloudWisps, &Sky::windVelocity, &Sky::storms,
         &Sky::overcast);
    keep(g, &Fog::density, &Fog::baseHeight, &Fog::heightFalloff, &Fog::albedo, &Fog::noise, &Fog::ambient, &Fog::sunShafts, &Fog::pointLightGlow, &Fog::surfaceDistance,
         &Fog::windVelocity);
    keep(g, &BloomPass::intensity, &BloomPass::threshold);
    keep(g, &Out::exposure, &Out::contrast, &Out::saturation, &Out::tint, &Out::vignette);
    keep(g, &ColorGradingPass::settings);
    if (const auto* out = g.findPass<Out>()) s_own.contrast = out->contrast, s_own.saturation = out->saturation;
    if (const auto* grade = g.findPass<ColorGradingPass>()) s_own.gradeContrast = grade->settings.contrast, s_own.gradeSaturation = grade->settings.saturation;
}

void SceneEnvironment::onDestroy()
{
    if (!std::exchange(m_holds, false) || --s_own.holders > 0) return;
    for (const auto& f : s_own.back) f(renderer().graph());
    s_own.back.clear();
}

bool SceneEnvironment::first() const { return scene().findFirst<SceneEnvironment>() == this; }

void SceneEnvironment::update(float)
{
    if (!first()) return;
    ve::RenderGraph& g = renderer().graph();
    if (auto* sky = g.findPass<AtmospherePass>()) {
        sky->sunIlluminance = skyBrightness;
        sky->sunTint = sunTint;
        sky->sunDiskSize = sunSize;
        sky->starBrightness = stars;
        sky->groundAlbedo = groundColor;
        sky->ambientScale = ambient;
        sky->nightAmbient = nightAmbient;
        sky->clouds = clouds;
        sky->cloudBottom = cloudBottom;
        sky->cloudTop = std::max(cloudTop, cloudBottom + 50.0f);
        sky->baseScale = std::max(cloudSize, 100.0f);
        sky->cloudWisps = cloudWisps;
        sky->windVelocity = cloudWind;
        if (!scene().findFirst<Weather>()) {
            sky->haze = haze;
            sky->coverage = cloudCover;
            sky->cloudDensity = cloudDensity;
            sky->storms = storms;
            sky->overcast = clouds ? std::clamp((cloudCover - 0.5f) * 2.0f, 0.0f, 1.0f) : 0.0f; // (as Weather does)
        }
    }
    if (auto* f = g.findPass<VolumetricFogPass>()) {
        f->density = fog ? fogDensity : 0.0f;
        f->baseHeight = fogHeight;
        f->heightFalloff = fogFalloff;
        f->albedo = fogColor;
        f->noise = fogPatchiness;
        f->ambient = fogAmbient;
        f->sunShafts = sunShafts;
        f->pointLightGlow = lampGlow;
        f->surfaceDistance = fogDistance;
        f->windVelocity = fogWind;
    }
    if (auto* b = g.findPass<BloomPass>()) {
        b->intensity = bloom;
        b->threshold = bloomThreshold;
    }
    if (auto* out = g.findPass<ve::CompositePass>()) {
        out->contrast = s_own.contrast * contrast;
        out->saturation = s_own.saturation * saturation;
        out->tint = tint;
        out->vignette = vignette;
    }
    if (auto* grade = g.findPass<ColorGradingPass>()) {
        grade->settings.contrast = s_own.gradeContrast * contrast;
        grade->settings.saturation = s_own.gradeSaturation * saturation;
        grade->settings.colorFilter = tint;
        grade->settings.temperature = temperature;
        grade->settings.tonemapper = tonemapper;
    }
}

void SceneEnvironment::lateUpdate(float)
{
    if (!first()) return;
    // After DayNightCycle::update, which sets it anew each frame.
    if (auto* out = renderer().graph().findPass<ve::CompositePass>())
        out->exposure = (scene().findFirst<DayNightCycle>() ? out->exposure : 1.0f) * std::exp2(exposure);
}

} // namespace vfx
