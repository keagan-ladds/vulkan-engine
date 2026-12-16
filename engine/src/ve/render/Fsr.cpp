// AMD FSR upscaling through the AMD FSR SDK API (see Fsr.hpp). The runtime is
// loaded at init(); everything touching the SDK is inside VE_HAS_FSR, without
// it this reports "not compiled in".

#include "ve/render/Fsr.hpp"

#include "ve/core/DynamicLibrary.hpp"
#include "ve/core/Log.hpp"

#ifdef VE_HAS_FSR
#if !defined(_WIN32) && !defined(__declspec)
#define __declspec(x) // (the API headers are written for Windows; elsewhere they still compile)
#define VE_FSR_UNDEF_DECLSPEC
#endif
#include <ffx_api.h>
#include <ffx_api_types.h>
#include <ffx_upscale.h>
#include <vk/ffx_api_vk.h>
#ifdef VE_FSR_UNDEF_DECLSPEC
#undef __declspec
#endif
#endif

namespace ve {

struct Fsr::State {
    std::string status = "FSR not initialized";
    bool available = false;
#ifdef VE_HAS_FSR
    Device* device = nullptr;
    DynamicLibrary library;
    PfnFfxCreateContext createContext = nullptr;
    PfnFfxDestroyContext destroyContext = nullptr;
    PfnFfxQuery query = nullptr;
    PfnFfxDispatch dispatch = nullptr;
    ffxContext context = nullptr;
    VkExtent2D output{}; ///< what the context was made for
    bool failedOnce = false;
#endif
};

Fsr::Fsr() : m(std::make_unique<State>()) {}

Fsr::~Fsr()
{
    shutdown();
}

bool Fsr::compiledIn()
{
#ifdef VE_HAS_FSR
    return true;
#else
    return false;
#endif
}

bool Fsr::available() const
{
    return m->available;
}

const std::string& Fsr::status() const
{
    return m->status;
}

#ifndef VE_HAS_FSR

bool Fsr::init(Device&, const RendererSettings&, const std::filesystem::path&)
{
    m->status = "FSR not compiled in (configure with -DVE_FSR_SDK_DIR=<AMD FSR SDK>)";
    return false;
}

void Fsr::shutdown() {}

VkExtent2D Fsr::renderExtent(VkExtent2D output, UpscaleQuality quality) const
{
    return scaledExtent(output, quality);
}

bool Fsr::evaluate(VkCommandBuffer, const UpscaleInputs&)
{
    return false;
}

#else // VE_HAS_FSR

namespace {

// The API's entry points: AMD FSR SDK 2.x's loader, else FidelityFX SDK 1.1's single DLL.
#ifdef _WIN32
constexpr const char* kLoaders[] = {"amd_fidelityfx_loader_vk.dll", "amd_fidelityfx_vk.dll"};
#else
constexpr const char* kLoaders[] = {"libamd_fidelityfx_loader_vk.so"}; // (AMD ships none for Linux yet)
#endif

uint32_t ffxQuality(UpscaleQuality q)
{
    switch (q) {
    case UpscaleQuality::Native: return FFX_UPSCALE_QUALITY_MODE_NATIVEAA;
    case UpscaleQuality::Quality: return FFX_UPSCALE_QUALITY_MODE_QUALITY;
    case UpscaleQuality::Balanced: return FFX_UPSCALE_QUALITY_MODE_BALANCED;
    case UpscaleQuality::Performance: return FFX_UPSCALE_QUALITY_MODE_PERFORMANCE;
    case UpscaleQuality::UltraPerformance: return FFX_UPSCALE_QUALITY_MODE_ULTRA_PERFORMANCE;
    }
    return FFX_UPSCALE_QUALITY_MODE_QUALITY;
}

FfxApiResource resource(const UpscaleImage& img, bool write)
{
    FfxApiResourceDescription d{};
    d.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
    d.format = ffxApiGetSurfaceFormatVK(img.format);
    d.width = img.extent.width;
    d.height = img.extent.height;
    d.depth = 1;
    d.mipCount = 1;
    d.flags = FFX_API_RESOURCE_FLAGS_NONE;
    d.usage = write ? FFX_API_RESOURCE_USAGE_UAV
                    : img.aspect == VK_IMAGE_ASPECT_DEPTH_BIT ? FFX_API_RESOURCE_USAGE_DEPTHTARGET : FFX_API_RESOURCE_USAGE_READ_ONLY;
    return ffxApiGetResourceVK(reinterpret_cast<void*>(img.image), d,
                               write ? FFX_API_RESOURCE_STATE_UNORDERED_ACCESS : FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
}

void ffxLog(uint32_t type, const wchar_t* message)
{
    std::string line;
    for (const wchar_t* c = message; c && *c; ++c) line += *c < 128 ? char(*c) : '?';
    if (type == FFX_API_MESSAGE_TYPE_ERROR) log::error("FSR: {}", line);
    else log::warn("FSR: {}", line);
}

} // namespace

bool Fsr::init(Device& device, const RendererSettings&, const std::filesystem::path& libraryDir)
{
    shutdown();
    m->device = &device;
    for (const char* name : kLoaders)
        if (m->library.openNextTo(libraryDir, name)) break;
    if (!m->library.loaded()) {
        m->status = std::string("FSR unavailable: runtime ") + kLoaders[0] + " not found (" + m->library.error() + ")";
        return false;
    }
    m->createContext = m->library.function<PfnFfxCreateContext>("ffxCreateContext");
    m->destroyContext = m->library.function<PfnFfxDestroyContext>("ffxDestroyContext");
    m->query = m->library.function<PfnFfxQuery>("ffxQuery");
    m->dispatch = m->library.function<PfnFfxDispatch>("ffxDispatch");
    if (!m->createContext || !m->destroyContext || !m->query || !m->dispatch) {
        m->status = "FSR unavailable: the runtime lacks the FSR API (ffxCreateContext...)";
        m->library.close();
        return false;
    }
    m->available = true;
    m->status = "FSR ready";
    log::info("Renderer: AMD FSR upscaling available");
    return true;
}

void Fsr::shutdown()
{
    if (!m) return;
    if (m->context && m->destroyContext) m->destroyContext(&m->context, nullptr);
    m->context = nullptr;
    m->output = {};
    m->library.close();
    if (m->available) m->status = "FSR shut down";
    m->available = false;
}

VkExtent2D Fsr::renderExtent(VkExtent2D output, UpscaleQuality quality) const
{
    if (m->available) {
        uint32_t w = 0, h = 0;
        ffxQueryDescUpscaleGetRenderResolutionFromQualityMode q{};
        q.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETRENDERRESOLUTIONFROMQUALITYMODE;
        q.displayWidth = output.width;
        q.displayHeight = output.height;
        q.qualityMode = ffxQuality(quality);
        q.pOutRenderWidth = &w;
        q.pOutRenderHeight = &h;
        // (Answered without a context.)
        if (m->query(nullptr, &q.header) == FFX_API_RETURN_OK && w > 0 && h > 0) return {w, h};
    }
    return scaledExtent(output, quality);
}

bool Fsr::evaluate(VkCommandBuffer cmd, const UpscaleInputs& in)
{
    if (!m->available) return false;
    const VkExtent2D output = in.output.extent, render = in.color.extent;
    bool reset = in.reset;
    if (!m->context || output.width != m->output.width || output.height != m->output.height) {
        if (m->context) m->destroyContext(&m->context, nullptr); // (the renderer waited for the GPU: resize)
        m->context = nullptr;
        ffxCreateBackendVKDesc backend{};
        backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
        backend.deviceContext.vkDevice = m->device->handle();
        backend.deviceContext.vkPhysicalDevice = m->device->physicalDevice();
        backend.deviceContext.vkDeviceProcAddr = vkGetDeviceProcAddr;
        ffxCreateContextDescUpscale create{};
        create.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        create.header.pNext = &backend.header;
        // HDR scene colour, reversed-Z, exposure worked out by FSR; the
        // render size changes with the mode without a new context.
        create.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_DEPTH_INVERTED |
                       FFX_UPSCALE_ENABLE_AUTO_EXPOSURE | FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION;
        create.maxRenderSize = {output.width, output.height};
        create.maxUpscaleSize = {output.width, output.height};
        create.fpMessage = &ffxLog;
        const ffxReturnCode_t r = m->createContext(&m->context, &create.header, nullptr);
        if (r != FFX_API_RETURN_OK || !m->context) {
            if (!m->failedOnce) log::error("FSR: creating the upscale context failed ({})", uint32_t(r));
            m->failedOnce = true;
            m->context = nullptr;
            return false;
        }
        m->output = output;
        reset = true;
    }

    ffxDispatchDescUpscale d{};
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    d.commandList = reinterpret_cast<void*>(cmd);
    d.color = resource(in.color, false);
    d.depth = resource(in.depth, false);
    d.motionVectors = resource(in.motion, false);
    d.output = resource(in.output, true);
    d.jitterOffset = {in.jitter.x, in.jitter.y};
    d.motionVectorScale = {float(render.width), float(render.height)}; // UV -> render pixels
    d.renderSize = {render.width, render.height};
    d.upscaleSize = {output.width, output.height};
    d.enableSharpening = in.sharpness > 0.0f;
    d.sharpness = in.sharpness;
    d.frameTimeDelta = in.frameTimeMs;
    d.preExposure = 1.0f;
    d.reset = reset;
    d.cameraNear = in.cameraNear; // (FSR orders the two itself; DEPTH_INVERTED says the buffer is reversed)
    d.cameraFar = in.cameraFar;
    d.cameraFovAngleVertical = in.fovY;
    d.viewSpaceToMetersFactor = 1.0f;
    const ffxReturnCode_t r = m->dispatch(&m->context, &d.header);
    if (r != FFX_API_RETURN_OK) {
        if (!m->failedOnce) log::error("FSR: dispatch failed ({})", uint32_t(r));
        m->failedOnce = true;
        return false;
    }
    return true;
}

#endif // VE_HAS_FSR

} // namespace ve
