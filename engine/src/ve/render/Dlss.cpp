// DLSS Super Resolution through NVIDIA NGX (see Dlss.hpp). Everything that
// touches the SDK is inside VE_HAS_DLSS; without it this is a stub that
// reports "not available".

#include "ve/render/Dlss.hpp"

#include "ve/core/Log.hpp"
#include "ve/core/Window.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#ifdef VE_HAS_DLSS
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_vk.h>
// (after helpers_vk.h, which defines what it uses)
#include <nvsdk_ngx_helpers_dlssd_vk.h>
#include <nvsdk_ngx_helpers_dlssg_vk.h>
#endif

namespace ve {

struct Dlss::State {
    std::string status = "DLSS not initialized";
    std::string rrStatus = "Ray Reconstruction: DLSS not initialized";
    bool available = false;
    bool rrAvailable = false;
    std::string fgStatus = "Frame Generation: DLSS not initialized";
    uint32_t maxGenerated = 0;
#ifdef VE_HAS_DLSS
    Device* device = nullptr;
    bool ngxInitialized = false;
    NVSDK_NGX_Parameter* params = nullptr;
    NVSDK_NGX_Handle* feature = nullptr;
    // What the current feature was created for.
    VkExtent2D render{}, output{};
    UpscaleQuality quality = UpscaleQuality::Quality;
    uint32_t preset = ~0u;
    bool rayReconstruction = false; // the feature is Ray Reconstruction (not Super Resolution)
    bool failedOnce = false;
    // Frame Generation: parameters of its own (the features share some names).
    NVSDK_NGX_Parameter* fgParams = nullptr;
    NVSDK_NGX_Handle* fg = nullptr;
    VkExtent2D fgOutput{}, fgRender{};
    VkFormat fgFormat = VK_FORMAT_UNDEFINED;
    bool fgFailedOnce = false;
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

bool Dlss::init(Device& device, const RendererSettings& settings, const std::filesystem::path& libraryDir)
{
    return init(device, settings.dlssProjectId, libraryDir);
}

bool Dlss::available() const
{
    return m->available;
}

const std::string& Dlss::status() const
{
    return m->status;
}

bool Dlss::supportsRayReconstruction() const
{
    return m->available && m->rrAvailable;
}

const std::string& Dlss::rayReconstructionStatus() const
{
    return m->rrStatus;
}

uint32_t Dlss::maxGeneratedFrames() const
{
    return m->available ? m->maxGenerated : 0;
}

const std::string& Dlss::frameGenerationStatus() const
{
    return m->fgStatus;
}

#ifndef VE_HAS_DLSS

Device::OptionalExtensions Dlss::requiredExtensions()
{
    return {};
}

bool Dlss::init(Device&, const std::string&, const std::filesystem::path&)
{
    m->status = "DLSS not compiled in (configure with -DVE_DLSS_SDK_DIR=<DLSS SDK>)";
    m->rrStatus = "Ray Reconstruction: DLSS not compiled in";
    m->fgStatus = "Frame Generation: DLSS not compiled in";
    return false;
}

void Dlss::shutdown() {}

VkExtent2D Dlss::renderExtent(VkExtent2D output, UpscaleQuality quality) const
{
    return scaledExtent(output, quality);
}

bool Dlss::evaluate(VkCommandBuffer, const UpscaleInputs&)
{
    return false;
}

bool Dlss::generateFrame(VkCommandBuffer, const FrameGenerationInputs&)
{
    return false;
}

void Dlss::releaseFrameGeneration() {}

#else // VE_HAS_DLSS

namespace {

// The engine's NGX project id (applications pass their own through
// RendererSettings::dlssProjectId).
constexpr const char* kEngineProjectId = "6f3a2c1e-8b54-4d0e-9a7c-2b1e5f9d4c30";

NVSDK_NGX_PerfQuality_Value perfQuality(UpscaleQuality q)
{
    switch (q) {
    case UpscaleQuality::Native: return NVSDK_NGX_PerfQuality_Value_DLAA;
    case UpscaleQuality::Quality: return NVSDK_NGX_PerfQuality_Value_MaxQuality;
    case UpscaleQuality::Balanced: return NVSDK_NGX_PerfQuality_Value_Balanced;
    case UpscaleQuality::Performance: return NVSDK_NGX_PerfQuality_Value_MaxPerf;
    case UpscaleQuality::UltraPerformance: return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
    }
    return NVSDK_NGX_PerfQuality_Value_MaxQuality;
}

void NVSDK_CONV ngxLog(const char* message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature)
{
    std::string line(message ? message : "");
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
    if (!line.empty()) log::info("NGX: {}", line);
}

NVSDK_NGX_Resource_VK resource(const UpscaleImage& img, bool readWrite)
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
    // Frame Generation says itself what it needs, once the GPU is known.
    out.beforeDeviceCreate = [](VkInstance instance, VkPhysicalDevice gpu, std::vector<std::string>& extensions, void**) {
        const std::wstring dir = executableDirectory().wstring();
        const wchar_t* paths[] = {dir.c_str()};
        NVSDK_NGX_FeatureCommonInfo common{};
        common.PathListInfo.Path = paths;
        common.PathListInfo.Length = 1;
        NVSDK_NGX_FeatureDiscoveryInfo info{};
        info.SDKVersion = NVSDK_NGX_Version_API;
        info.FeatureID = NVSDK_NGX_Feature_FrameGeneration;
        info.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
        info.Identifier.v.ProjectDesc = {kEngineProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0"};
        info.ApplicationDataPath = dir.c_str();
        info.FeatureInfo = &common;
        uint32_t n = 0;
        VkExtensionProperties* props = nullptr;
        if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(instance, gpu, &info, &n, &props))) return;
        for (uint32_t i = 0; i < n && props; ++i) extensions.emplace_back(props[i].extensionName);
    };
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
    int rrNeedsDriver = 0, rrAvailable = 0;
    NVSDK_NGX_Parameter_GetI(m->params, NVSDK_NGX_Parameter_SuperSamplingDenoising_NeedsUpdatedDriver, &rrNeedsDriver);
    NVSDK_NGX_Parameter_GetI(m->params, NVSDK_NGX_Parameter_SuperSamplingDenoising_Available, &rrAvailable);
    m->rrAvailable = rrAvailable && !rrNeedsDriver;
    if (m->rrAvailable) {
        m->rrStatus = "Ray Reconstruction ready";
        log::info("Renderer: DLSS Ray Reconstruction available");
    } else if (rrNeedsDriver) {
        unsigned int major = 0, minor = 0;
        NVSDK_NGX_Parameter_GetUI(m->params, NVSDK_NGX_Parameter_SuperSamplingDenoising_MinDriverVersionMajor, &major);
        NVSDK_NGX_Parameter_GetUI(m->params, NVSDK_NGX_Parameter_SuperSamplingDenoising_MinDriverVersionMinor, &minor);
        m->rrStatus = "Ray Reconstruction unavailable: needs NVIDIA driver " + std::to_string(major) + "." +
                      std::to_string(minor) + " or newer";
    } else {
        m->rrStatus = "Ray Reconstruction unavailable on this GPU (or nvngx_dlssd wasn't found next to the executable)";
    }
    log::info("Renderer: DLSS Super Resolution available");

    int fgNeedsDriver = 0, fgAvailable = 0;
    unsigned int fgMax = 0;
    NVSDK_NGX_Parameter_GetI(m->params, NVSDK_NGX_Parameter_FrameGeneration_NeedsUpdatedDriver, &fgNeedsDriver);
    NVSDK_NGX_Parameter_GetI(m->params, NVSDK_NGX_Parameter_FrameGeneration_Available, &fgAvailable);
    NVSDK_NGX_Parameter_GetUI(m->params, NVSDK_NGX_DLSSG_Parameter_MultiFrameCountMax, &fgMax);
    if (fgAvailable && !fgNeedsDriver && NVSDK_NGX_SUCCEED(NVSDK_NGX_VULKAN_GetCapabilityParameters(&m->fgParams)) && m->fgParams) {
        m->maxGenerated = std::max(fgMax, 1u);
        m->fgStatus = "Frame Generation ready (up to " + std::to_string(m->maxGenerated + 1) + "x)";
        log::info("Renderer: DLSS Frame Generation available, up to {} frames between two", m->maxGenerated);
    } else {
        int why = 0;
        NVSDK_NGX_Parameter_GetI(m->params, NVSDK_NGX_Parameter_FrameGeneration_FeatureInitResult, &why);
        char code[16];
        std::snprintf(code, sizeof(code), "0x%08x", unsigned(why));
        m->fgStatus = fgNeedsDriver ? "Frame Generation unavailable: needs a newer NVIDIA driver"
                                    : std::string("Frame Generation unavailable: needs an RTX 40 or newer, hardware GPU scheduling "
                                                  "and nvngx_dlssg next to the executable (") + code + ")";
        log::info("Renderer: {}", m->fgStatus);
    }
    return true;
}

void Dlss::shutdown()
{
    if (!m) return;
    if (m->feature) {
        NVSDK_NGX_VULKAN_ReleaseFeature(m->feature);
        m->feature = nullptr;
    }
    releaseFrameGeneration();
    if (m->fgParams) {
        NVSDK_NGX_VULKAN_DestroyParameters(m->fgParams);
        m->fgParams = nullptr;
    }
    m->maxGenerated = 0;
    if (m->params) {
        NVSDK_NGX_VULKAN_DestroyParameters(m->params);
        m->params = nullptr;
    }
    if (m->ngxInitialized && m->device) NVSDK_NGX_VULKAN_Shutdown1(m->device->handle());
    m->ngxInitialized = false;
    if (m->available) m->status = "DLSS shut down";
    m->available = false;
    m->rrAvailable = false;
}

VkExtent2D Dlss::renderExtent(VkExtent2D output, UpscaleQuality quality) const
{
    if (m->available) {
        unsigned int w = 0, h = 0, maxW = 0, maxH = 0, minW = 0, minH = 0;
        float sharpness = 0.0f;
        if (NVSDK_NGX_SUCCEED(NGX_DLSS_GET_OPTIMAL_SETTINGS(m->params, output.width, output.height, perfQuality(quality),
                                                           &w, &h, &maxW, &maxH, &minW, &minH, &sharpness)) &&
            w > 0 && h > 0)
            return {w, h};
    }
    return scaledExtent(output, quality);
}

bool Dlss::evaluate(VkCommandBuffer cmd, const UpscaleInputs& in)
{
    if (!m->available) return false;
    const VkExtent2D render = in.color.extent, output = in.output.extent;
    const bool rr = in.rayReconstruction && m->rrAvailable;
    const bool changed = !m->feature || render.width != m->render.width || render.height != m->render.height ||
                         output.width != m->output.width || output.height != m->output.height ||
                         in.quality != m->quality || in.preset != m->preset || rr != m->rayReconstruction;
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
        const int flags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                          NVSDK_NGX_DLSS_Feature_Flags_DepthInverted | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
        NVSDK_NGX_Result r = NVSDK_NGX_Result_Fail;
        if (rr) {
            for (const char* p : {NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_DLAA,
                                  NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Quality,
                                  NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Balanced,
                                  NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Performance,
                                  NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_UltraPerformance})
                NVSDK_NGX_Parameter_SetUI(m->params, p, in.preset);
            // Ray Reconstruction: roughness
            // rides in normals.w (rr_guides.frag), depth is the hardware buffer.
            NVSDK_NGX_DLSSD_Create_Params create{};
            create.InDenoiseMode = NVSDK_NGX_DLSS_Denoise_Mode_DLUnified;
            create.InRoughnessMode = NVSDK_NGX_DLSS_Roughness_Mode_Packed;
            create.InUseHWDepth = NVSDK_NGX_DLSS_Depth_Type_HW;
            create.InWidth = render.width;
            create.InHeight = render.height;
            create.InTargetWidth = output.width;
            create.InTargetHeight = output.height;
            create.InPerfQualityValue = perfQuality(in.quality);
            create.InFeatureCreateFlags = flags;
            r = NGX_VULKAN_CREATE_DLSSD_EXT1(m->device->handle(), cmd, 1, 1, &m->feature, m->params, &create);
        } else {
            for (const char* p : presetParams) NVSDK_NGX_Parameter_SetUI(m->params, p, in.preset);
            NVSDK_NGX_DLSS_Create_Params create{};
            create.Feature.InWidth = render.width;
            create.Feature.InHeight = render.height;
            create.Feature.InTargetWidth = output.width;
            create.Feature.InTargetHeight = output.height;
            create.Feature.InPerfQualityValue = perfQuality(in.quality);
            create.InFeatureCreateFlags = flags;
            r = NGX_VULKAN_CREATE_DLSS_EXT(cmd, 1, 1, &m->feature, m->params, &create);
        }
        if (NVSDK_NGX_FAILED(r) || !m->feature) {
            if (!m->failedOnce)
                log::error("DLSS: creating the {} feature failed (0x{:x})", rr ? "Ray Reconstruction" : "Super Resolution",
                           uint32_t(r));
            m->failedOnce = true;
            m->feature = nullptr;
            return false;
        }
        m->render = render;
        m->output = output;
        m->quality = in.quality;
        m->preset = in.preset;
        m->rayReconstruction = rr;
        reset = true;
    }

    NVSDK_NGX_Resource_VK color = resource(in.color, false), depth = resource(in.depth, false),
                          motion = resource(in.motion, false), out = resource(in.output, true);
    if (rr) {
        NVSDK_NGX_Resource_VK diffuse = resource(in.diffuseAlbedo, false), specular = resource(in.specularAlbedo, false),
                              normals = resource(in.normals, false), hitDistance{}, opaque{};
        if (in.specularHitDistance.view) hitDistance = resource(in.specularHitDistance, false);
        if (in.colorBeforeTransparency.view) opaque = resource(in.colorBeforeTransparency, false);
        // GLM's column-major memory is the row-vector, translation-in-the-4th-row
        // layout NGX documents for these.
        glm::mat4 worldToView = in.worldToView, viewToClip = in.viewToClip;
        NVSDK_NGX_VK_DLSSD_Eval_Params eval{};
        eval.pInDiffuseAlbedo = &diffuse;
        eval.pInSpecularAlbedo = &specular;
        eval.pInNormals = &normals;
        if (in.specularHitDistance.view) eval.pInSpecularHitDistance = &hitDistance; // (with the two matrices)
        if (in.colorBeforeTransparency.view) eval.pInColorBeforeTransparency = &opaque;
        eval.pInColor = &color;
        eval.pInOutput = &out;
        eval.pInDepth = &depth;
        eval.pInMotionVectors = &motion;
        eval.InJitterOffsetX = in.jitter.x;
        eval.InJitterOffsetY = in.jitter.y;
        eval.InRenderSubrectDimensions = {render.width, render.height};
        eval.InReset = reset ? 1 : 0;
        eval.InMVScaleX = float(render.width);
        eval.InMVScaleY = float(render.height);
        eval.pInWorldToViewMatrix = &worldToView[0][0];
        eval.pInViewToClipMatrix = &viewToClip[0][0];
        eval.InFrameTimeDeltaInMsec = in.frameTimeMs;
        const NVSDK_NGX_Result r = NGX_VULKAN_EVALUATE_DLSSD_EXT(cmd, m->feature, m->params, &eval);
        if (NVSDK_NGX_FAILED(r)) {
            if (!m->failedOnce) log::error("DLSS: Ray Reconstruction evaluation failed (0x{:x})", uint32_t(r));
            m->failedOnce = true;
            return false;
        }
        return true;
    }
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

void Dlss::releaseFrameGeneration()
{
    if (m->fg) NVSDK_NGX_VULKAN_ReleaseFeature(m->fg);
    m->fg = nullptr;
}

bool Dlss::generateFrame(VkCommandBuffer cmd, const FrameGenerationInputs& in)
{
    if (maxGeneratedFrames() == 0 || !m->fgParams) return false;
    const VkExtent2D output = in.frame.extent, render = in.depth.extent;
    bool reset = in.reset;
    if (!m->fg || output.width != m->fgOutput.width || output.height != m->fgOutput.height || render.width != m->fgRender.width ||
        render.height != m->fgRender.height || in.frame.format != m->fgFormat) {
        releaseFrameGeneration(); // (sizes change behind a wait for the GPU)
        NVSDK_NGX_DLSSG_Create_Params create{};
        create.Width = output.width;
        create.Height = output.height;
        create.NativeBackbufferFormat = in.frame.format;
        create.RenderWidth = render.width;
        create.RenderHeight = render.height;
        const NVSDK_NGX_Result r = NGX_VK_CREATE_DLSSG(cmd, 1, 1, &m->fg, m->fgParams, &create);
        if (NVSDK_NGX_FAILED(r) || !m->fg) {
            if (!m->fgFailedOnce) log::error("DLSS: creating the Frame Generation feature failed (0x{:x})", uint32_t(r));
            m->fgFailedOnce = true;
            m->fg = nullptr;
            return false;
        }
        m->fgOutput = output;
        m->fgRender = render;
        m->fgFormat = in.frame.format;
        reset = true;
    }
    NVSDK_NGX_Resource_VK frame = resource(in.frame, false), hudless = resource(in.hudless, false), depth = resource(in.depth, false),
                          motion = resource(in.motion, false), out = resource(in.output, true);
    NVSDK_NGX_VK_DLSSG_Eval_Params eval{};
    eval.pBackbuffer = &frame;
    eval.pDepth = &depth;
    eval.pMVecs = &motion;
    if (in.hudless.view) eval.pHudless = &hudless;
    eval.pOutputInterpFrame = &out;

    NVSDK_NGX_DLSSG_Opt_Eval_Params opt{};
    opt.colorBuffersHDR = in.hdr;
    opt.multiFrameCount = in.count;
    opt.multiFrameIndex = in.index;
    // (GLM's memory is the row-vector layout NGX documents: see evaluate().)
    auto store = [](float (&to)[4][4], const glm::mat4& from) { std::memcpy(to, &from[0][0], sizeof(to)); };
    store(opt.cameraViewToClip, in.viewToClip);
    store(opt.clipToCameraView, glm::inverse(in.viewToClip));
    store(opt.clipToLensClip, glm::mat4(1.0f));
    store(opt.clipToPrevClip, in.clipToPrevClip);
    store(opt.prevClipToClip, glm::inverse(in.clipToPrevClip));
    opt.jitterOffset[0] = in.jitter.x;
    opt.jitterOffset[1] = in.jitter.y;
    opt.mvecScale[0] = opt.mvecScale[1] = 1.0f; // (UVs: 1 = the whole screen)
    for (int i = 0; i < 3; ++i) {
        opt.cameraPos[i] = in.position[i];
        opt.cameraUp[i] = in.up[i];
        opt.cameraRight[i] = in.right[i];
        opt.cameraFwd[i] = in.forward[i];
    }
    opt.cameraNear = in.nearPlane;
    opt.cameraFar = in.farPlane;
    opt.cameraFOV = in.fovY;
    opt.cameraAspectRatio = in.aspect;
    opt.depthInverted = true;
    opt.cameraMotionIncluded = true;
    opt.reset = reset;
    opt.motionVectorsInvalidValue = -10.0f; // (never written)
    opt.mvecsSubrectSize = opt.depthSubrectSize = {render.width, render.height};
    opt.hudLessSubrectSize = opt.backbufferSubrectSize = opt.outputInterpSubrectSize = {output.width, output.height};
    const NVSDK_NGX_Result r = NGX_VK_EVALUATE_DLSSG(cmd, m->fg, m->fgParams, &eval, &opt);
    if (NVSDK_NGX_FAILED(r)) {
        if (!m->fgFailedOnce) log::error("DLSS: Frame Generation failed (0x{:x})", uint32_t(r));
        m->fgFailedOnce = true;
        return false;
    }
    return true;
}

#endif // VE_HAS_DLSS

} // namespace ve
