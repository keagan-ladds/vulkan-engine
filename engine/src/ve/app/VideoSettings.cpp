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
    auto choice = [&]<class F>(const char* key, const char* label, F field, std::vector<std::string> names, std::vector<std::string> shown, const char* tooltip) -> VideoSetting& {
        using M = std::remove_reference_t<decltype(field(std::declval<S&>()))>;
        VideoSetting& s = add(key, label, tooltip, Kind::Choice);
        s.choices = names;
        s.names = std::move(shown);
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
        s.choices = s.names = sizes;
        s.get = [field](const S& r) { return Json(std::to_string(field(const_cast<S&>(r)))); };
        s.set = [field, sizes](S& r, const Json& j) {
            const std::string v = j.is_string() ? j.get<std::string>() : j.is_number() ? std::to_string(j.get<int>()) : std::string();
            if (std::find(sizes.begin(), sizes.end(), v) != sizes.end()) field(r) = static_cast<uint32_t>(std::stoul(v));
        };
        return s;
    };
#define VE_FIELD(member) [](S& s) -> auto& { return s.member; }
    group = "Display";
    toggle("vsync", "Vertical sync", VE_FIELD(vsync), "Matches the frame rate to the display to prevent tearing.").rebuild = true;
    toggle("hdrOutput", "HDR", VE_FIELD(hdrOutput), "Shows brighter highlights on displays in HDR mode. Has no effect in the editor.");
    {
        VideoSetting& v = number("hdrPeak", "HDR peak brightness", VE_FIELD(hdrPeak), 0.0f, 10000.0f, "Peak brightness of the display. Automatic uses the value the system reports.");
        v.unit = "cd/m²";
        v.zero = "Automatic";
        v.usable = [](const S& s) { return s.hdrOutput; };
    }
    {
        VideoSetting& v = number("hdrSceneWhite", "HDR scene brightness", VE_FIELD(hdrSceneWhite), 80.0f, 500.0f, "Brightness of white in the scene.");
        v.unit = "cd/m²";
        v.usable = [](const S& s) { return s.hdrOutput; };
    }
    {
        VideoSetting& v = number("hdrInterfaceWhite", "HDR interface brightness", VE_FIELD(hdrInterfaceWhite), 80.0f, 500.0f, "Brightness of white text and menus.");
        v.unit = "cd/m²";
        v.usable = [](const S& s) { return s.hdrOutput; };
    }

    group = "Anti-aliasing and upscaling";
    toggle("temporalAA", "Temporal anti-aliasing", VE_FIELD(temporalAA), "Smooths edges and noise over several frames. Always on while upscaling.");
    choice("upscaler", "Upscaler", VE_FIELD(upscaler), {"none", "temporal", "dlss", "fsr", "xess", "auto"}, {"None", "Temporal", "DLSS", "FSR", "XeSS", "Automatic"},
           "Renders at a lower resolution and scales the picture up. Automatic picks the best one this computer supports.");
    {
        VideoSetting& v = choice("upscaleQuality", "Upscaling quality", VE_FIELD(upscaleQuality), {"native", "quality", "balanced", "performance", "ultra"}, {"Native", "Quality", "Balanced", "Performance", "Ultra performance"},
           "How far the render resolution is lowered.");
        v.usable = [](const S& s) { return s.upscaler != Upscaler::None && s.upscaler != Upscaler::Temporal; };
    }
    {
        VideoSetting& v = number("renderScale", "Render scale", VE_FIELD(renderScale), 0.33f, 1.0f, "Render resolution as a fraction of the output, per axis.");
        v.usable = [](const S& s) { return s.upscaler == Upscaler::Temporal; };
    }
    {
        VideoSetting& v = number("upscaleSharpness", "FSR sharpening", VE_FIELD(upscaleSharpness), 0.0f, 1.0f, "Strength of the sharpening.");
        v.zero = "Off";
        v.usable = [](const S& s) { return s.upscaler == Upscaler::Fsr || s.upscaler == Upscaler::Auto; };
    }
    {
        VideoSetting& v = toggle("dlssRayReconstruction", "DLSS Ray Reconstruction", VE_FIELD(dlssRayReconstruction), "Reduces noise in ray-traced light. Needs DLSS, ray tracing and an RTX GPU.");
        v.usable = [](const S& s) { return s.rayTracing && (s.upscaler == Upscaler::Dlss || s.upscaler == Upscaler::Auto); };
    }
    {
        VideoSetting& v = number("frameGeneration", "DLSS Frame Generation", VE_FIELD(frameGeneration), 0.0f, 5.0f, "Generated frames between two rendered ones. One needs an RTX 40 GPU, more need an RTX 50.");
        v.zero = "Off";
    }
    choice("lowLatency", "Low latency", VE_FIELD(lowLatency), {"off", "on", "boost"}, {"Off", "On", "On + boost"}, "Reduces the delay between input and picture. Uses NVIDIA Reflex where available.");

    group = "Ray tracing";
    toggle("rayTracing", "Ray tracing", VE_FIELD(rayTracing), "Uses ray tracing for shadows, reflections and indirect light on supported GPUs.").restart = true;
    {
        VideoSetting& v = toggle("rayTracedShadows", "Ray-traced sun shadows", VE_FIELD(rayTracedShadows), "Sun shadows that stay accurate at any distance and soften naturally.");
        v.usable = [](const S& s) { return s.rayTracing; };
    }
    {
        VideoSetting& v = number("rayTracingDistance", "Ray tracing distance", VE_FIELD(rayTracingDistance), 50.0f, 5000.0f, "Distance up to which plants and rocks are ray traced.");
        v.unit = "m";
        v.usable = [](const S& s) { return s.rayTracing; };
    }

    group = "Shadows";
    {
        VideoSetting& v = number("sunShadowLights", "Sun and moon shadows", VE_FIELD(maxShadowedDirectionalLights), 0.0f, 2.0f, "Number of directional lights that cast shadows.");
        v.rebuild = true;
        v.zero = "Off";
    }
    pixels("sunShadowResolution", "Sun shadow resolution", VE_FIELD(directionalShadowResolution), {"512", "1024", "2048", "4096"}, "Size of each shadow cascade, in pixels.").rebuild = true;
    number("shadowCascades", "Sun shadow cascades", VE_FIELD(cascadeCount), 1.0f, 4.0f, "More cascades sharpen shadows near the camera but cost performance.").rebuild = true;
    {
        VideoSetting& v = number("maxShadowDistance", "Shadow distance", VE_FIELD(maxShadowDistance), 10.0f, 2000.0f, "Distance from the camera up to which shadows are drawn.");
        v.unit = "m";
    }
    {
        VideoSetting& v = number("lampShadowLights", "Lamp shadows", VE_FIELD(maxShadowedPointLights), 0.0f, 8.0f, "Number of point and spot lights that cast shadows at once. The closest ones are used.");
        v.rebuild = true;
        v.zero = "Off";
    }
    pixels("lampShadowResolution", "Lamp shadow resolution", VE_FIELD(pointShadowResolution), {"128", "256", "512", "1024"}, "Size of each lamp shadow, in pixels.").rebuild = true;
    toggle("skyVisibility", "Sky occlusion", VE_FIELD(skyVisibility), "Darkens areas under roofs, trees and vehicles.");

    group = "Detail";
    number("lodBias", "Detail distance", VE_FIELD(lodBias), 0.25f, 4.0f, "Scales the distance at which models lose detail. Higher values keep more detail.");
    choice("effectsQuality", "Effects quality", VE_FIELD(effectsQuality), {"low", "medium", "high", "ultra"}, {"Low", "Medium", "High", "Ultra"},
           "Detail of smoke, fire and particles, and how much GPU time they may use.");
    toggle("decals", "Decals", VE_FIELD(decals), "Shows images projected onto surfaces, such as dirt, cracks and signs.");
    toggle("translucency", "Light through leaves", VE_FIELD(translucency), "Lets translucent materials glow when lit from behind.");
    toggle("reflectionProbes", "Reflection probes", VE_FIELD(reflectionProbes.enabled), "Reflects the surroundings captured by the scene's probes. When off, only the sky is reflected.");
    toggle("waterSimulation", "Water ripples", VE_FIELD(waterSim.enabled), "Shows ripples and foam around objects in water.");
    toggle("waterTessellation", "Water waves", VE_FIELD(waterTessellation.enabled), "Gives waves and ripples real height near the camera.");

    group = "Performance";
    toggle("occlusionCulling", "Occlusion culling", VE_FIELD(occlusionCulling), "Skips plants and rocks hidden behind other objects. The picture stays the same.");
    toggle("depthPrepass", "Depth prepass", VE_FIELD(depthPrepass), "Draws depth before shading. Faster in dense scenes, slower in simple scenes with a lot of geometry.");

    group = "Memory limits";
    number("maxInstances", "Maximum instances", VE_FIELD(maxInstances), 1024.0f, 4194304.0f, "Repeated models, such as plants and rocks, kept in memory. Scenes with more leave some out. Uses 64 bytes each.").restart = true;
    number("maxVisibleInstances", "Maximum instances per view", VE_FIELD(maxVisibleInstancesPerView), 1024.0f, 16777216.0f, "Repeated models drawn in one view, counting each detail level and material. Uses 4 bytes each.").restart = true;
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
