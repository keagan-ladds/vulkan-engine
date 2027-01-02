#include "ve/app/VideoSettings.hpp"

#include "ve/core/Window.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/scene/SaveGame.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace ve {

namespace {

constexpr const char* kFile = "video";

const std::vector<std::string> kModes = {"windowed", "borderless", "fullscreen"};

// The game's own options, before loadVideoSettings() put the player's over them.
std::optional<RendererSettings> s_own;

// (0.15f is 0.15 in the file, not 0.15000000596.)
double tidy(float v) { return std::round(double(v) * 1e5) / 1e5; }

std::vector<VideoSetting> describe()
{
    using S = RendererSettings;
    using Kind = VideoSetting::Kind;
    std::vector<VideoSetting> all;
    std::string group;
    auto add = [&](const char* key, const char* label, const char* tooltip, Kind kind) -> VideoSetting& {
        VideoSetting& s = all.emplace_back();
        s.key = key, s.label = label, s.group = group, s.tooltip = tooltip, s.kind = kind;
        return s;
    };
    auto toggle = [&]<class F>(const char* key, const char* label, F field, const char* tooltip) -> VideoSetting& {
        VideoSetting& s = add(key, label, tooltip, Kind::Bool);
        s.get = [field](const S& r) { return Json(field(const_cast<S&>(r))); };
        s.set = [field](S& r, const Json& j) { if (j.is_boolean()) field(r) = j.get<bool>(); };
        return s;
    };
    auto number = [&]<class F>(const char* key, const char* label, F field, float min, float max, const char* tooltip) -> VideoSetting& {
        using M = std::remove_reference_t<decltype(field(std::declval<S&>()))>;
        VideoSetting& s = add(key, label, tooltip, std::is_same_v<M, float> ? Kind::Float : Kind::Int);
        s.min = min, s.max = max;
        s.get = [field](const S& r) {
            if constexpr (std::is_same_v<M, float>) return Json(tidy(field(const_cast<S&>(r))));
            else return Json(field(const_cast<S&>(r)));
        };
        s.set = [field, min, max](S& r, const Json& j) { if (j.is_number()) field(r) = static_cast<M>(std::clamp(j.get<float>(), min, max)); };
        return s;
    };
    auto choice = [&]<class F>(const char* key, const char* label, F field, std::vector<std::string> names, const char* tooltip) -> VideoSetting& {
        using M = std::remove_reference_t<decltype(field(std::declval<S&>()))>;
        VideoSetting& s = add(key, label, tooltip, Kind::Choice);
        s.choices = names;
        s.get = [field, names](const S& r) { return Json(names[std::min(size_t(field(const_cast<S&>(r))), names.size() - 1)]); };
        s.set = [field, names](S& r, const Json& j) {
            if (!j.is_string()) return;
            const auto it = std::find(names.begin(), names.end(), j.get<std::string>());
            if (it != names.end()) field(r) = static_cast<M>(it - names.begin());
        };
        return s;
    };
    // Texture sizes: powers of two.
    auto pixels = [&]<class F>(const char* key, const char* label, F field, std::vector<std::string> sizes, const char* tooltip) -> VideoSetting& {
        VideoSetting& s = add(key, label, tooltip, Kind::Choice);
        s.choices = sizes;
        s.get = [field](const S& r) { return Json(std::to_string(field(const_cast<S&>(r)))); };
        s.set = [field, sizes](S& r, const Json& j) {
            const std::string v = j.is_string() ? j.get<std::string>() : j.is_number() ? std::to_string(j.get<int>()) : std::string();
            if (std::find(sizes.begin(), sizes.end(), v) != sizes.end()) field(r) = static_cast<uint32_t>(std::stoul(v));
        };
        return s;
    };
#define VE_FIELD(member) [](S& s) -> auto& { return s.member; }
    group = "Display";
    toggle("vsync", "Vertical sync", VE_FIELD(vsync), "Waits for the display's refresh: no tearing, and no more frames than it can show.").rebuild = true;
    toggle("hdrOutput", "HDR", VE_FIELD(hdrOutput), "Lamps, fire and the sun go past white on displays in HDR mode. The picture is the usual one elsewhere, and in the editor.");
    number("hdrPeak", "HDR peak brightness", VE_FIELD(hdrPeak), 0.0f, 10000.0f, "The brightest the display gets, in cd/m². 0 = as the system says.");
    number("hdrSceneWhite", "HDR scene brightness", VE_FIELD(hdrSceneWhite), 80.0f, 500.0f, "HDR only: how bright the scene's white is, in cd/m².");
    number("hdrInterfaceWhite", "HDR interface brightness", VE_FIELD(hdrInterfaceWhite), 80.0f, 500.0f, "HDR only: how bright white text and menus are, in cd/m².");

    group = "Anti-aliasing and upscaling";
    toggle("temporalAA", "Temporal anti-aliasing", VE_FIELD(temporalAA), "Smooths edges, leaves and noise over several frames. Always on while upscaling.");
    choice("upscaler", "Upscaler", VE_FIELD(upscaler), {"none", "temporal", "dlss", "fsr", "xess", "auto"},
           "Renders the scene smaller and scales it up. A vendor's upscaler that can't run on a computer falls back to temporal; auto takes the best each computer has.");
    choice("upscaleQuality", "Upscaling quality", VE_FIELD(upscaleQuality), {"native", "quality", "balanced", "performance", "ultra"},
           "DLSS, FSR and XeSS: how much smaller the scene is rendered.");
    number("renderScale", "Render scale", VE_FIELD(renderScale), 0.33f, 1.0f, "Temporal upscaler: the scene's size as a part of the output's, per axis.");
    number("upscaleSharpness", "FSR sharpening", VE_FIELD(upscaleSharpness), 0.0f, 1.0f, "FSR only: 0 = off.");
    toggle("dlssRayReconstruction", "DLSS Ray Reconstruction", VE_FIELD(dlssRayReconstruction), "With DLSS and ray tracing: cleans up ray-traced light. Needs an RTX GPU.");
    number("frameGeneration", "DLSS Frame Generation", VE_FIELD(frameGeneration), 0.0f, 5.0f, "Frames made up between every two rendered ones: 0 = off. Needs an RTX 40 (one) or RTX 50 (more).");
    choice("lowLatency", "Low latency", VE_FIELD(lowLatency), {"off", "on", "boost"}, "A shorter delay from input to picture: NVIDIA Reflex where the driver has it, a simpler wait elsewhere.");

    group = "Ray tracing";
    toggle("rayTracing", "Ray tracing", VE_FIELD(rayTracing), "Lets shadows, reflections and bounce light trace the scene, on GPUs that can.").restart = true;
    toggle("rayTracedShadows", "Ray-traced sun shadows", VE_FIELD(rayTracedShadows), "Exact at any distance and softer further from what casts them.");
    number("rayTracingDistance", "Ray-traced instances up to", VE_FIELD(rayTracingDistance), 50.0f, 5000.0f, "Metres from the camera: trees and rocks further away aren't in the traced scene.");

    group = "Shadows";
    number("sunShadowLights", "Sun and moon lights with shadows", VE_FIELD(maxShadowedDirectionalLights), 0.0f, 2.0f, "0 = no sun shadows.").rebuild = true;
    pixels("sunShadowResolution", "Sun shadow resolution", VE_FIELD(directionalShadowResolution), {"512", "1024", "2048", "4096"}, "Pixels across each cascade.").rebuild = true;
    number("shadowCascades", "Sun shadow cascades", VE_FIELD(cascadeCount), 1.0f, 4.0f, "More = sharper near the camera; each one draws the casters again.").rebuild = true;
    number("maxShadowDistance", "Shadow distance", VE_FIELD(maxShadowDistance), 10.0f, 2000.0f, "Metres from the camera.");
    number("lampShadowLights", "Lamps with shadows", VE_FIELD(maxShadowedPointLights), 0.0f, 8.0f, "Point and spot lights that cast shadows at once: the closest.").rebuild = true;
    pixels("lampShadowResolution", "Lamp shadow resolution", VE_FIELD(pointShadowResolution), {"128", "256", "512", "1024"}, "Pixels across each side of a lamp's cube.").rebuild = true;
    toggle("skyVisibility", "Shade under cover", VE_FIELD(skyVisibility), "Dims the sky's light under roofs, trees and vehicles.");

    group = "Detail";
    number("lodBias", "Detail distance", VE_FIELD(lodBias), 0.25f, 4.0f, "More than 1 keeps detailed models further away.");
    choice("effectsQuality", "Effects quality", VE_FIELD(effectsQuality), {"low", "medium", "high", "ultra"},
           "Smoke, fire and particles: how fine they are, and how much GPU time they may take when a lot goes on.");
    toggle("decals", "Decals", VE_FIELD(decals), "Projected dirt, cracks, signs.");
    toggle("translucency", "Light through leaves", VE_FIELD(translucency), "Materials with translucency glow when lit from behind.");
    toggle("reflectionProbes", "Reflection probes", VE_FIELD(reflectionProbes.enabled), "Surfaces reflect what is around the scene's probes; off: the sky only.");
    toggle("waterSimulation", "Water ripples", VE_FIELD(waterSim.enabled), "Ripples and foam that things make in rivers and lakes.");
    toggle("waterTessellation", "Water shapes", VE_FIELD(waterTessellation.enabled), "Ripples and waves raise the water's surface near the camera.");

    group = "Speed";
    toggle("occlusionCulling", "Skip hidden instances", VE_FIELD(occlusionCulling), "Trees and rocks behind something aren't drawn. The picture stays the same.");
    toggle("depthPrepass", "Depth first", VE_FIELD(depthPrepass), "Draws depth before shading: faster with leaves and furnished rooms, slower in plain scenes with a lot of geometry.");

    group = "Room for instances";
    number("maxInstances", "Instances at once", VE_FIELD(maxInstances), 1024.0f, 4194304.0f, "Trees, rocks and other repeated models in memory, 64 bytes each. A scene with more leaves some out.").restart = true;
    number("maxVisibleInstances", "Instances drawn per view", VE_FIELD(maxVisibleInstancesPerView), 1024.0f, 16777216.0f, "Room for every variant, detail level and material of them, 4 bytes each.").restart = true;
#undef VE_FIELD
    return all;
}

} // namespace

const std::vector<VideoSetting>& videoSettings()
{
    static const std::vector<VideoSetting> all = describe();
    return all;
}

Json rendererToJson(const RendererSettings& settings)
{
    Json j = Json::object();
    for (const VideoSetting& s : videoSettings()) j[s.key] = s.get(settings);
    return j;
}

void rendererFromJson(const Json& json, RendererSettings& settings)
{
    if (!json.is_object()) return;
    for (const VideoSetting& s : videoSettings())
        if (const auto it = json.find(s.key); it != json.end()) s.set(settings, *it);
}

void applyRendererSettings(Renderer& renderer, const RendererSettings& settings)
{
    RendererSettings& now = renderer.settings();
    bool rebuild = false;
    for (const VideoSetting& s : videoSettings()) {
        const Json value = s.get(settings);
        if (s.restart || value == s.get(now)) continue;
        s.set(now, value);
        rebuild |= s.rebuild;
    }
    if (rebuild) renderer.applySettings();
}

bool saveVideoSettings(Engine& engine)
{
    const DisplaySettings d = engine.window().display();
    const RendererSettings& now = engine.renderer().settings();
    const RendererSettings& own = s_own ? *s_own : engine.config().renderer;
    Json changed = Json::object();
    for (const VideoSetting& s : videoSettings())
        if (Json value = s.get(now); value != s.get(own)) changed[s.key] = std::move(value);
    return save::writeConfig(kFile, {{"window", {{"mode", kModes[size_t(d.mode)]}, {"width", d.width}, {"height", d.height}, {"display", d.display}}},
                                     {"renderer", std::move(changed)}});
}

bool loadVideoSettings(EngineConfig& config)
{
    s_own = config.renderer;
    const std::optional<Json> j = save::readConfig(kFile, config);
    if (!j || !j->is_object()) return false;
    if (const auto w = j->find("window"); w != j->end() && w->is_object()) {
        auto whole = [&](const char* key, int otherwise) {
            const auto it = w->find(key);
            return it != w->end() && it->is_number_integer() ? it->get<int>() : otherwise;
        };
        config.width = std::clamp(whole("width", config.width), 0, 16384);
        config.height = std::clamp(whole("height", config.height), 0, 16384);
        config.display = whole("display", config.display);
        if (const auto m = w->find("mode"); m != w->end() && m->is_string())
            if (const auto it = std::find(kModes.begin(), kModes.end(), m->get<std::string>()); it != kModes.end()) config.windowMode = WindowMode(it - kModes.begin());
    }
    if (const auto r = j->find("renderer"); r != j->end()) rendererFromJson(*r, config.renderer);
    return true;
}

} // namespace ve
