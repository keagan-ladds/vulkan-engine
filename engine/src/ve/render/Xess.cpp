// Intel XeSS Super Resolution through the XeSS SDK (see Xess.hpp). The
// runtime library is loaded dynamically; everything touching the SDK is
// inside VE_HAS_XESS, without it this reports "not compiled in".

#include "ve/render/Xess.hpp"

#include "ve/core/DynamicLibrary.hpp"
#include "ve/core/Log.hpp"

#ifdef VE_HAS_XESS
#include <xess/xess.h>
#include <xess/xess_vk.h>
#endif

namespace ve {

#ifdef VE_HAS_XESS
namespace {

#ifdef _WIN32
constexpr const char* kRuntime = "libxess.dll";
#else
constexpr const char* kRuntime = "libxess.so"; // (Intel ships none for Linux yet)
#endif

// The runtime and its entry points: loaded once, before the device exists
// (requiredExtensions) or at init(), shared by every Xess.
struct Runtime {
    DynamicLibrary library;
    bool tried = false;
    std::string error;
    decltype(&xessVKGetRequiredInstanceExtensions) instanceExtensions = nullptr;
    decltype(&xessVKGetRequiredDeviceExtensions) deviceExtensions = nullptr;
    decltype(&xessVKGetRequiredDeviceFeatures) deviceFeatures = nullptr;
    decltype(&xessVKCreateContext) createContext = nullptr;
    decltype(&xessVKInit) init = nullptr;
    decltype(&xessVKExecute) execute = nullptr;
    decltype(&xessGetOptimalInputResolution) optimalInput = nullptr;
    decltype(&xessSetVelocityScale) setVelocityScale = nullptr;
    decltype(&xessDestroyContext) destroyContext = nullptr;

    bool load(const std::filesystem::path& dir)
    {
        if (tried) return library.loaded();
        tried = true;
        if (!library.openNextTo(dir, kRuntime)) {
            error = std::string("runtime ") + kRuntime + " not found (" + library.error() + ")";
            return false;
        }
        instanceExtensions = library.function<decltype(instanceExtensions)>("xessVKGetRequiredInstanceExtensions");
        deviceExtensions = library.function<decltype(deviceExtensions)>("xessVKGetRequiredDeviceExtensions");
        deviceFeatures = library.function<decltype(deviceFeatures)>("xessVKGetRequiredDeviceFeatures");
        createContext = library.function<decltype(createContext)>("xessVKCreateContext");
        init = library.function<decltype(init)>("xessVKInit");
        execute = library.function<decltype(execute)>("xessVKExecute");
        optimalInput = library.function<decltype(optimalInput)>("xessGetOptimalInputResolution");
        setVelocityScale = library.function<decltype(setVelocityScale)>("xessSetVelocityScale");
        destroyContext = library.function<decltype(destroyContext)>("xessDestroyContext");
        if (!instanceExtensions || !deviceExtensions || !deviceFeatures || !createContext || !init || !execute ||
            !optimalInput || !setVelocityScale || !destroyContext) {
            error = std::string(kRuntime) + " lacks the XeSS Vulkan API (XeSS 1.3 or newer needed)";
            library.close();
            return false;
        }
        return true;
    }
};

Runtime& runtime()
{
    static Runtime r;
    return r;
}

xess_quality_settings_t xessQuality(UpscaleQuality q)
{
    switch (q) {
    case UpscaleQuality::Native: return XESS_QUALITY_SETTING_AA;
    case UpscaleQuality::Quality: return XESS_QUALITY_SETTING_QUALITY;
    case UpscaleQuality::Balanced: return XESS_QUALITY_SETTING_BALANCED;
    case UpscaleQuality::Performance: return XESS_QUALITY_SETTING_PERFORMANCE;
    case UpscaleQuality::UltraPerformance: return XESS_QUALITY_SETTING_ULTRA_PERFORMANCE;
    }
    return XESS_QUALITY_SETTING_QUALITY;
}

xess_vk_image_view_info view(const UpscaleImage& img)
{
    xess_vk_image_view_info v{};
    v.imageView = img.view;
    v.image = img.image;
    v.subresourceRange = {img.aspect, 0, 1, 0, 1};
    v.format = img.format;
    v.width = img.extent.width;
    v.height = img.extent.height;
    return v;
}

} // namespace
#endif // VE_HAS_XESS

struct Xess::State {
    std::string status = "XeSS not initialized";
    bool available = false;
#ifdef VE_HAS_XESS
    xess_context_handle_t context = nullptr;
    VkExtent2D output{};          ///< what xessVKInit was called for
    UpscaleQuality quality = UpscaleQuality::Quality;
    bool initialized = false;
    bool failedOnce = false;
#endif
};

Xess::Xess() : m(std::make_unique<State>()) {}

Xess::~Xess()
{
    shutdown();
}

bool Xess::compiledIn()
{
#ifdef VE_HAS_XESS
    return true;
#else
    return false;
#endif
}

bool Xess::available() const
{
    return m->available;
}

const std::string& Xess::status() const
{
    return m->status;
}

#ifndef VE_HAS_XESS

Device::OptionalExtensions Xess::requiredExtensions(const std::filesystem::path&)
{
    return {};
}

bool Xess::init(Device&, const RendererSettings&, const std::filesystem::path&)
{
    m->status = "XeSS not compiled in (configure with -DVE_XESS_SDK_DIR=<Intel XeSS SDK>)";
    return false;
}

void Xess::shutdown() {}

VkExtent2D Xess::renderExtent(VkExtent2D output, UpscaleQuality quality) const
{
    return scaledExtent(output, quality);
}

bool Xess::evaluate(VkCommandBuffer, const UpscaleInputs&)
{
    return false;
}

#else // VE_HAS_XESS

Device::OptionalExtensions Xess::requiredExtensions(const std::filesystem::path& libraryDir)
{
    Device::OptionalExtensions out;
    Runtime& rt = runtime();
    if (!rt.load(libraryDir)) return out;
    uint32_t count = 0, apiVersion = 0;
    const char* const* names = nullptr;
    if (rt.instanceExtensions(&count, &names, &apiVersion) == XESS_RESULT_SUCCESS)
        for (uint32_t i = 0; i < count; ++i) out.instance.emplace_back(names[i]);
    out.beforeDeviceCreate = [](VkInstance instance, VkPhysicalDevice gpu, std::vector<std::string>& extensions, void** features) {
        Runtime& r = runtime();
        uint32_t n = 0;
        const char* const* deviceNames = nullptr;
        if (r.deviceExtensions(instance, gpu, &n, &deviceNames) == XESS_RESULT_SUCCESS)
            for (uint32_t i = 0; i < n; ++i) extensions.emplace_back(deviceNames[i]);
        // Patches the engine's feature chain in place (and chains what it adds).
        if (r.deviceFeatures(instance, gpu, features) != XESS_RESULT_SUCCESS)
            log::warn("XeSS: couldn't get the device features it needs");
    };
    return out;
}

bool Xess::init(Device& device, const RendererSettings&, const std::filesystem::path& libraryDir)
{
    shutdown();
    Runtime& rt = runtime();
    if (!rt.load(libraryDir)) {
        m->status = "XeSS unavailable: " + rt.error;
        return false;
    }
    const xess_result_t r = rt.createContext(device.instance(), device.physicalDevice(), device.handle(), &m->context);
    if (r != XESS_RESULT_SUCCESS || !m->context) {
        m->status = "XeSS unavailable: creating the context failed (" + std::to_string(int(r)) + "; GPU / driver unsupported?)";
        m->context = nullptr;
        return false;
    }
    m->available = true;
    m->status = "XeSS ready";
    log::info("Renderer: Intel XeSS Super Resolution available");
    return true;
}

void Xess::shutdown()
{
    if (!m) return;
    if (m->context) runtime().destroyContext(m->context);
    m->context = nullptr;
    m->initialized = false;
    m->output = {};
    if (m->available) m->status = "XeSS shut down";
    m->available = false;
}

VkExtent2D Xess::renderExtent(VkExtent2D output, UpscaleQuality quality) const
{
    if (m->available) {
        const xess_2d_t out{output.width, output.height};
        xess_2d_t optimal{}, minimum{}, maximum{};
        if (runtime().optimalInput(m->context, &out, xessQuality(quality), &optimal, &minimum, &maximum) == XESS_RESULT_SUCCESS &&
            optimal.x > 0 && optimal.y > 0)
            return {optimal.x, optimal.y};
    }
    return scaledExtent(output, quality);
}

bool Xess::evaluate(VkCommandBuffer cmd, const UpscaleInputs& in)
{
    if (!m->available) return false;
    Runtime& rt = runtime();
    const VkExtent2D output = in.output.extent, render = in.color.extent;
    bool reset = in.reset;
    if (!m->initialized || output.width != m->output.width || output.height != m->output.height || in.quality != m->quality) {
        xess_vk_init_params_t params{};
        params.outputResolution = {output.width, output.height};
        params.qualitySetting = xessQuality(in.quality);
        // Low-res motion vectors in UV (scaled to pixels below), reversed-Z, HDR colour.
        params.initFlags = XESS_INIT_FLAG_INVERTED_DEPTH | XESS_INIT_FLAG_ENABLE_AUTOEXPOSURE;
        const xess_result_t r = rt.init(m->context, &params); // (the renderer waited for the GPU: resize / mode)
        if (r != XESS_RESULT_SUCCESS) {
            if (!m->failedOnce) log::error("XeSS: initialization failed ({})", int(r));
            m->failedOnce = true;
            m->initialized = false;
            return false;
        }
        m->initialized = true;
        m->output = output;
        m->quality = in.quality;
        reset = true;
    }
    rt.setVelocityScale(m->context, float(render.width), float(render.height)); // UV -> render pixels

    xess_vk_execute_params_t exec{};
    exec.colorTexture = view(in.color);
    exec.velocityTexture = view(in.motion);
    exec.depthTexture = view(in.depth);
    exec.outputTexture = view(in.output);
    exec.jitterOffsetX = in.jitter.x;
    exec.jitterOffsetY = in.jitter.y;
    exec.exposureScale = 1.0f;
    exec.resetHistory = reset ? 1u : 0u;
    exec.inputWidth = render.width;
    exec.inputHeight = render.height;
    const xess_result_t r = rt.execute(m->context, cmd, &exec);
    if (r != XESS_RESULT_SUCCESS) {
        if (!m->failedOnce) log::error("XeSS: execution failed ({})", int(r));
        m->failedOnce = true;
        return false;
    }
    return true;
}

#endif // VE_HAS_XESS

} // namespace ve
