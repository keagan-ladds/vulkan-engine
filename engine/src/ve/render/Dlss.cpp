// DLSS Super Resolution through NVIDIA NGX (see Dlss.hpp). Everything that
// touches the SDK is inside VE_HAS_DLSS; without it this is a stub that
// reports "not available".

#include "ve/render/Dlss.hpp"

#include "ve/core/Log.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#ifdef VE_HAS_DLSS
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_vk.h>
#endif

namespace ve {

struct Dlss::State {
    std::string status = "DLSS not initialized";
    bool available = false;
#ifdef VE_HAS_DLSS
    Device* device = nullptr;
    bool ngxInitialized = false;
    NVSDK_NGX_Parameter* params = nullptr;
    NVSDK_NGX_Handle* feature = nullptr;
    // What the current feature was created for.
    VkExtent2D render{}, output{};
    DlssQuality quality = DlssQuality::Quality;
    uint32_t preset = ~0u;
    bool failedOnce = false;
#endif
};

Dlss::Dlss() : m(std::make_unique<State>()) {}

Dlss::~Dlss()
{
    shutdown();
}

bool Dlss::compiledIn()
{
#ifdef VE_HAS_DLSS
    return true;
#else
    return false;
#endif
}

float Dlss::defaultScale(DlssQuality quality)
{
    switch (quality) {
    case DlssQuality::Dlaa: return 1.0f;
    case DlssQuality::Quality: return 0.667f;
    case DlssQuality::Balanced: return 0.58f;
    case DlssQuality::Performance: return 0.5f;
    case DlssQuality::UltraPerformance: return 0.333f;
    }
    return 1.0f;
}

bool Dlss::available() const
{
    return m->available;
}

const std::string& Dlss::status() const
{
    return m->status;
}

#ifndef VE_HAS_DLSS

Device::OptionalExtensions Dlss::requiredExtensions()
{
    return {};
}

bool Dlss::init(Device&, const std::string&, const std::filesystem::path&)
{
    m->status = "DLSS not compiled in (configure with -DVE_DLSS_SDK_DIR=<DLSS SDK>)";
    return false;
}

void Dlss::shutdown() {}

VkExtent2D Dlss::renderExtent(VkExtent2D output, DlssQuality quality) const
{
    const float s = defaultScale(quality);
    return {std::max(1u, uint32_t(std::lround(float(output.width) * s))),
            std::max(1u, uint32_t(std::lround(float(output.height) * s)))};
}

bool Dlss::evaluate(VkCommandBuffer, const Inputs&)
{
    return false;
}

#else // VE_HAS_DLSS

namespace {

// The engine's NGX project id (applications pass their own through
// RendererSettings::dlssProjectId).
constexpr const char* kEngineProjectId = "6f3a2c1e-8b54-4d0e-9a7c-2b1e5f9d4c30";

NVSDK_NGX_PerfQuality_Value perfQuality(DlssQuality q)
{
    switch (q) {
    case DlssQuality::Dlaa: return NVSDK_NGX_PerfQuality_Value_DLAA;
    case DlssQuality::Quality: return NVSDK_NGX_PerfQuality_Value_MaxQuality;
    case DlssQuality::Balanced: return NVSDK_NGX_PerfQuality_Value_Balanced;
    case DlssQuality::Performance: return NVSDK_NGX_PerfQuality_Value_MaxPerf;
    case DlssQuality::UltraPerformance: return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
    }
    return NVSDK_NGX_PerfQuality_Value_MaxQuality;
}

void NVSDK_CONV ngxLog(const char* message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature)
{
    std::string line(message ? message : "");
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
    if (!line.empty()) log::info("NGX: {}", line);
}

NVSDK_NGX_Resource_VK resource(const Dlss::ImageRef& img, bool readWrite)
{
    const VkImageSubresourceRange range{img.aspect, 0, 1, 0, 1};
    return NVSDK_NGX_Create_ImageView_Resource_VK(img.view, img.image, range, img.format, img.extent.width,
                                                  img.extent.height, readWrite);
}

} // namespace

Device::OptionalExtensions Dlss::requiredExtensions()
{
    Device::OptionalExtensions out;
    unsigned int instanceCount = 0, deviceCount = 0;
    const char** instanceExts = nullptr;
    const char** deviceExts = nullptr;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_RequiredExtensions(&instanceCount, &instanceExts, &deviceCount, &deviceExts)))
        return out;
    for (unsigned int i = 0; i < instanceCount; ++i) out.instance.emplace_back(instanceExts[i]);
    for (unsigned int i = 0; i < deviceCount; ++i) out.device.emplace_back(deviceExts[i]);
    out.bufferDeviceAddress = true;
    return out;
}

bool Dlss::init(Device& device, const std::string& projectId, const std::filesystem::path& libraryDir)
{
    shutdown();
    m->device = &device;
    const std::wstring dir = libraryDir.wstring();
    const wchar_t* paths[] = {dir.c_str()};
    NVSDK_NGX_FeatureCommonInfo info{};
    info.PathListInfo.Path = paths;
    info.PathListInfo.Length = 1;
    info.LoggingInfo.LoggingCallback = &ngxLog;
    info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_OFF;
    info.LoggingInfo.DisableOtherLoggingSinks = true;

    const std::string id = projectId.empty() ? kEngineProjectId : projectId;
    NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_Init_with_ProjectID(
        id.c_str(), NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", dir.c_str(), device.instance(), device.physicalDevice(),
        device.handle(), vkGetInstanceProcAddr, vkGetDeviceProcAddr, &info, NVSDK_NGX_Version_API);
    if (NVSDK_NGX_FAILED(r)) {
        char code[16];
        std::snprintf(code, sizeof(code), "0x%08x", unsigned(r));
        m->status = std::string("DLSS unavailable: NGX init failed (") + code + "; not an NVIDIA RTX GPU / driver?)";
        return false;
    }
    m->ngxInitialized = true;
    r = NVSDK_NGX_VULKAN_GetCapabilityParameters(&m->params);
    if (NVSDK_NGX_FAILED(r) || !m->params) {
        m->status = "DLSS unavailable: no NGX capability parameters";
        shutdown();
        return false;
    }
    int needsDriver = 0, available = 0;
    NVSDK_NGX_Parameter_GetI(m->params, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needsDriver);
    NVSDK_NGX_Parameter_GetI(m->params, NVSDK_NGX_Parameter_SuperSampling_Available, &available);
    if (needsDriver) {
        unsigned int major = 0, minor = 0;
        NVSDK_NGX_Parameter_GetUI(m->params, NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &major);
        NVSDK_NGX_Parameter_GetUI(m->params, NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &minor);
        m->status = "DLSS unavailable: needs NVIDIA driver " + std::to_string(major) + "." + std::to_string(minor) + " or newer";
        shutdown();
        return false;
    }
    if (!available) {
        m->status = "DLSS unavailable on this GPU (or the DLSS runtime library wasn't found next to the executable)";
        shutdown();
        return false;
    }
    m->available = true;
    m->status = "DLSS ready";
    log::info("Renderer: DLSS Super Resolution available");
    return true;
}

void Dlss::shutdown()
{
    if (!m) return;
    if (m->feature) {
        NVSDK_NGX_VULKAN_ReleaseFeature(m->feature);
        m->feature = nullptr;
    }
    if (m->params) {
        NVSDK_NGX_VULKAN_DestroyParameters(m->params);
        m->params = nullptr;
    }
    if (m->ngxInitialized && m->device) NVSDK_NGX_VULKAN_Shutdown1(m->device->handle());
    m->ngxInitialized = false;
    if (m->available) m->status = "DLSS shut down";
    m->available = false;
}

VkExtent2D Dlss::renderExtent(VkExtent2D output, DlssQuality quality) const
{
    if (m->available) {
        unsigned int w = 0, h = 0, maxW = 0, maxH = 0, minW = 0, minH = 0;
        float sharpness = 0.0f;
        if (NVSDK_NGX_SUCCEED(NGX_DLSS_GET_OPTIMAL_SETTINGS(m->params, output.width, output.height, perfQuality(quality),
                                                           &w, &h, &maxW, &maxH, &minW, &minH, &sharpness)) &&
            w > 0 && h > 0)
            return {w, h};
    }
    const float s = defaultScale(quality);
    return {std::max(1u, uint32_t(std::lround(float(output.width) * s))),
            std::max(1u, uint32_t(std::lround(float(output.height) * s)))};
}

bool Dlss::evaluate(VkCommandBuffer cmd, const Inputs& in)
{
    if (!m->available) return false;
    const VkExtent2D render = in.color.extent, output = in.output.extent;
    const bool changed = !m->feature || render.width != m->render.width || render.height != m->render.height ||
                         output.width != m->output.width || output.height != m->output.height ||
                         in.quality != m->quality || in.preset != m->preset;
    bool reset = in.reset;
    if (changed) {
        if (m->feature) {
            NVSDK_NGX_VULKAN_ReleaseFeature(m->feature); // the renderer waited for the GPU (resize / settings)
            m->feature = nullptr;
        }
        const char* presetParams[] = {NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA,
                                      NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
                                      NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced,
                                      NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
                                      NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance};
        for (const char* p : presetParams) NVSDK_NGX_Parameter_SetUI(m->params, p, in.preset);
        NVSDK_NGX_DLSS_Create_Params create{};
        create.Feature.InWidth = render.width;
        create.Feature.InHeight = render.height;
        create.Feature.InTargetWidth = output.width;
        create.Feature.InTargetHeight = output.height;
        create.Feature.InPerfQualityValue = perfQuality(in.quality);
        create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                                      NVSDK_NGX_DLSS_Feature_Flags_DepthInverted | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
        const NVSDK_NGX_Result r = NGX_VULKAN_CREATE_DLSS_EXT(cmd, 1, 1, &m->feature, m->params, &create);
        if (NVSDK_NGX_FAILED(r) || !m->feature) {
            if (!m->failedOnce) log::error("DLSS: creating the feature failed (0x{:x})", uint32_t(r));
            m->failedOnce = true;
            m->feature = nullptr;
            return false;
        }
        m->render = render;
        m->output = output;
        m->quality = in.quality;
        m->preset = in.preset;
        reset = true;
    }

    NVSDK_NGX_Resource_VK color = resource(in.color, false), depth = resource(in.depth, false),
                          motion = resource(in.motion, false), out = resource(in.output, true);
    NVSDK_NGX_VK_DLSS_Eval_Params eval{};
    eval.Feature.pInColor = &color;
    eval.Feature.pInOutput = &out;
    eval.pInDepth = &depth;
    eval.pInMotionVectors = &motion;
    eval.InJitterOffsetX = in.jitter.x;
    eval.InJitterOffsetY = in.jitter.y;
    eval.InRenderSubrectDimensions = {render.width, render.height};
    eval.InReset = reset ? 1 : 0;
    eval.InMVScaleX = float(render.width); // UV -> render pixels
    eval.InMVScaleY = float(render.height);
    const NVSDK_NGX_Result r = NGX_VULKAN_EVALUATE_DLSS_EXT(cmd, m->feature, m->params, &eval);
    if (NVSDK_NGX_FAILED(r)) {
        if (!m->failedOnce) log::error("DLSS: evaluation failed (0x{:x})", uint32_t(r));
        m->failedOnce = true;
        return false;
    }
    return true;
}

#endif // VE_HAS_DLSS

} // namespace ve
