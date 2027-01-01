#include "ve/gfx/Device.hpp"

#include "ve/core/Log.hpp"
#include "ve/core/Window.hpp"
#include "ve/gfx/Pipeline.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <iterator>
#include <string>
#include <type_traits>
#include <vector>

namespace ve {

namespace {

constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";
std::atomic<uint32_t> s_validationErrors{0}; // (the layers call back on whichever thread made the call)

VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data, void*)
{
    // Every mesh pipeline uses the fixed ve::Vertex layout, so shaders that
    // ignore some attributes (e.g. shadow or water shaders) are expected.
    // That's by design; don't spam the log about it.
    if (data->pMessageIdName && std::strstr(data->pMessageIdName, "Shader-OutputNotConsumed")) return VK_FALSE;
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        ++s_validationErrors;
        log::error("[vulkan] {}", data->pMessage);
    } else {
        log::warn("[vulkan] {}", data->pMessage);
    }
    return VK_FALSE;
}

VkDebugUtilsMessengerCreateInfoEXT debugMessengerInfo()
{
    VkDebugUtilsMessengerCreateInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    info.pfnUserCallback = debugCallback;
    return info;
}

bool hasLayer(const char* name)
{
    uint32_t count = 0;
    vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> layers(count);
    vkEnumerateInstanceLayerProperties(&count, layers.data());
    return std::any_of(layers.begin(), layers.end(),
                       [&](const VkLayerProperties& l) { return std::strcmp(l.layerName, name) == 0; });
}

bool hasDeviceExtension(VkPhysicalDevice gpu, const char* name)
{
    uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> exts(count);
    vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, exts.data());
    return std::any_of(exts.begin(), exts.end(),
                       [&](const VkExtensionProperties& e) { return std::strcmp(e.extensionName, name) == 0; });
}

// Feature structs chained together, used both to query and to enable.
struct FeatureChain {
    VkPhysicalDeviceFeatures2 core{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan13Features v13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    // Ray tracing (only chained when the extensions exist: see withRayTracing).
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
    VkPhysicalDeviceRayQueryFeaturesKHR rq{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    VkPhysicalDeviceOpacityMicromapFeaturesEXT omm{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPACITY_MICROMAP_FEATURES_EXT};

    FeatureChain()
    {
        core.pNext = &v12;
        v12.pNext = &v13;
    }
    void withRayTracing()
    {
        v13.pNext = &as;
        as.pNext = &rq;
    }
    void withOpacityMicromaps() { rq.pNext = &omm; } // (after withRayTracing)
    FeatureChain(const FeatureChain&) = delete;
};

// Features the engine cannot run without.
bool supportsRequired(const FeatureChain& f)
{
    return f.v13.dynamicRendering && f.v13.synchronization2 &&
           f.v13.shaderDemoteToHelperInvocation && // glslc (vulkan1.3) compiles `discard` to a demote
           f.v12.descriptorIndexing && f.v12.runtimeDescriptorArray &&
           f.v12.descriptorBindingPartiallyBound &&
           f.v12.descriptorBindingSampledImageUpdateAfterBind &&
           f.v12.descriptorBindingStorageImageUpdateAfterBind &&
           f.v12.descriptorBindingUpdateUnusedWhilePending &&
           f.v12.shaderSampledImageArrayNonUniformIndexing &&
           f.core.features.imageCubeArray && // point shadow cube arrays
           f.core.features.drawIndirectFirstInstance && // GPU-driven instancing
           f.core.features.independentBlend; // SceneColor blends while SceneNormal doesn't
}

// Extensions hardware ray tracing (ray queries) needs.
constexpr const char* kRayTracingExtensions[] = {
    VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
    VK_KHR_RAY_QUERY_EXTENSION_NAME,
    VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME, // required by acceleration_structure
};

bool rayTracingWanted()
{
    const char* v = std::getenv("VE_RAY_TRACING");
    return !(v && std::string(v) == "0");
}

} // namespace

const char* vk::resultToString(VkResult r)
{
    switch (r) {
#define VE_CASE(x) case x: return #x
        VE_CASE(VK_SUCCESS); VE_CASE(VK_NOT_READY); VE_CASE(VK_TIMEOUT); VE_CASE(VK_INCOMPLETE);
        VE_CASE(VK_SUBOPTIMAL_KHR); VE_CASE(VK_ERROR_OUT_OF_HOST_MEMORY);
        VE_CASE(VK_ERROR_OUT_OF_DEVICE_MEMORY); VE_CASE(VK_ERROR_INITIALIZATION_FAILED);
        VE_CASE(VK_ERROR_DEVICE_LOST); VE_CASE(VK_ERROR_MEMORY_MAP_FAILED);
        VE_CASE(VK_ERROR_LAYER_NOT_PRESENT); VE_CASE(VK_ERROR_EXTENSION_NOT_PRESENT);
        VE_CASE(VK_ERROR_FEATURE_NOT_PRESENT); VE_CASE(VK_ERROR_INCOMPATIBLE_DRIVER);
        VE_CASE(VK_ERROR_TOO_MANY_OBJECTS); VE_CASE(VK_ERROR_FORMAT_NOT_SUPPORTED);
        VE_CASE(VK_ERROR_FRAGMENTED_POOL); VE_CASE(VK_ERROR_OUT_OF_POOL_MEMORY);
        VE_CASE(VK_ERROR_SURFACE_LOST_KHR); VE_CASE(VK_ERROR_NATIVE_WINDOW_IN_USE_KHR);
        VE_CASE(VK_ERROR_OUT_OF_DATE_KHR);
#undef VE_CASE
    default: return "VK_RESULT_UNKNOWN";
    }
}

bool vk::isDepthFormat(VkFormat f)
{
    return f == VK_FORMAT_D32_SFLOAT || f == VK_FORMAT_D16_UNORM || f == VK_FORMAT_D24_UNORM_S8_UINT ||
           f == VK_FORMAT_D32_SFLOAT_S8_UINT || f == VK_FORMAT_X8_D24_UNORM_PACK32;
}

void vk::imageBarrier(VkCommandBuffer cmd, VkImage image, const VkImageSubresourceRange& range, VkImageLayout from,
                      VkImageLayout to, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                      VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = srcStage;
    b.srcAccessMask = srcAccess;
    b.dstStageMask = dstStage;
    b.dstAccessMask = dstAccess;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = range;
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &dep);
}

void vk::memoryBarrier(VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                       VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
    VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    b.srcStageMask = srcStage;
    b.srcAccessMask = srcAccess;
    b.dstStageMask = dstStage;
    b.dstAccessMask = dstAccess;
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &dep);
}

void recordMipChain(VkCommandBuffer cmd, const Image& image, VkImageLayout mip0Layout, VkPipelineStageFlags2 mip0Stage,
                    VkAccessFlags2 mip0Access)
{
    auto range = [&](uint32_t mip, uint32_t count) {
        return VkImageSubresourceRange{image.aspect, mip, count, 0, image.layers};
    };
    vk::imageBarrier(cmd, image.handle, range(0, 1), mip0Layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, mip0Stage,
                     mip0Access, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    if (image.mipLevels > 1) {
        vk::imageBarrier(cmd, image.handle, range(1, image.mipLevels - 1), VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                         VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    }
    // Each level is a half-size linear blit of the previous one.
    int32_t w = static_cast<int32_t>(image.extent.width);
    int32_t h = static_cast<int32_t>(image.extent.height);
    int32_t d = static_cast<int32_t>(image.extent.depth);
    for (uint32_t mip = 1; mip < image.mipLevels; ++mip) {
        const int32_t nw = std::max(1, w / 2), nh = std::max(1, h / 2), nd = std::max(1, d / 2);
        VkImageBlit blit{};
        blit.srcSubresource = {image.aspect, mip - 1, 0, image.layers};
        blit.srcOffsets[1] = {w, h, d};
        blit.dstSubresource = {image.aspect, mip, 0, image.layers};
        blit.dstOffsets[1] = {nw, nh, nd};
        vkCmdBlitImage(cmd, image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.handle,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        vk::imageBarrier(cmd, image.handle, range(mip, 1), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        w = nw;
        h = nh;
        d = nd;
    }
    vk::imageBarrier(cmd, image.handle, range(0, image.mipLevels), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                     VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

// -----------------------------------------------------------------------------
// Init / shutdown
// -----------------------------------------------------------------------------

void Device::init(const Window& window, bool enableValidation, const OptionalExtensions& optional)
{
    m_validation = enableValidation;
    if (m_validation && !hasLayer(kValidationLayer)) {
        log::warn("Validation requested but {} is not installed; continuing without it", kValidationLayer);
        m_validation = false;
    }

    createInstance(window, optional.instance);
    m_surface = window.createSurface(m_instance);
    pickPhysicalDevice();
    createLogicalDevice(optional);
    createAllocator();

    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.queueFamilyIndex = m_graphicsFamily;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    VK_CHECK(vkCreateCommandPool(m_device, &poolInfo, nullptr, &m_uploadPool));
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VK_CHECK(vkCreateFence(m_device, &fenceInfo, nullptr, &m_uploadFence));
    createPipelineCache();
}

// -----------------------------------------------------------------------------
// Pipeline cache
// -----------------------------------------------------------------------------
// The driver compiles SPIR-V to GPU code when a pipeline is created, which is
// slow (hundreds of pipelines at startup). A VkPipelineCache keeps the results;
// saved to disk at shutdown (and by the renderer after slow compiles), the next
// start reuses them. The file is only a
// hint: data from another GPU or driver version is rejected (by our header
// check and by the driver itself), and any I/O error just means an empty cache.

namespace {
std::filesystem::path pipelineCachePath()
{
    return executableDirectory() / "pipeline_cache.bin";
}
} // namespace

void Device::createPipelineCache()
{
    std::vector<char> data;
    if (std::ifstream in(pipelineCachePath(), std::ios::binary); in) {
        data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    // Header (VkPipelineCacheHeaderVersionOne): size, version, vendor, device, UUID.
    // Only hand the driver data that was written by this very GPU + driver.
    bool valid = data.size() >= 16 + VK_UUID_SIZE;
    if (valid) {
        uint32_t header[4];
        std::memcpy(header, data.data(), sizeof(header));
        valid = header[1] == VK_PIPELINE_CACHE_HEADER_VERSION_ONE && header[2] == m_properties.vendorID &&
                header[3] == m_properties.deviceID &&
                std::memcmp(data.data() + 16, m_properties.pipelineCacheUUID, VK_UUID_SIZE) == 0;
    }
    VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    if (valid) {
        info.initialDataSize = data.size();
        info.pInitialData = data.data();
    }
    if (vkCreatePipelineCache(m_device, &info, nullptr, &m_pipelineCache) != VK_SUCCESS && valid) {
        info.initialDataSize = 0; // the driver didn't like the data: start empty
        info.pInitialData = nullptr;
        if (vkCreatePipelineCache(m_device, &info, nullptr, &m_pipelineCache) != VK_SUCCESS) m_pipelineCache = VK_NULL_HANDLE;
    }
    setPipelineCache(m_pipelineCache);
}

void Device::savePipelineCache()
{
    if (!m_pipelineCache) return;
    size_t size = 0;
    if (vkGetPipelineCacheData(m_device, m_pipelineCache, &size, nullptr) != VK_SUCCESS || size == 0) return;
    std::vector<char> data(size);
    // (VK_INCOMPLETE: it grew meanwhile; what fitted is still a valid cache.)
    if (vkGetPipelineCacheData(m_device, m_pipelineCache, &size, data.data()) < 0) return;
    // Written next to the old file, then swapped in: killed half way, the old one stays.
    const std::filesystem::path path = pipelineCachePath();
    std::filesystem::path partial = path;
    partial += ".tmp";
    std::ofstream out(partial, std::ios::binary | std::ios::trunc);
    if (!out) return;
    out.write(data.data(), std::streamsize(size));
    out.close();
    std::error_code ec;
    if (out) std::filesystem::rename(partial, path, ec);
    if (!out || ec) std::filesystem::remove(partial, ec);
}

void Device::shutdown()
{
    if (!m_device) return;
    vkDeviceWaitIdle(m_device);

    flushDeletions();

    // Uploads nobody rendered any more are dropped with their staging.
    m_pendingCopies.clear();
    destroyBuffer(m_staging);
    m_stagingUsed = 0;
    for (Buffer& b : m_dedicatedStaging) destroyBuffer(b);
    m_dedicatedStaging.clear();
    for (RetiredStaging& r : m_stagingRetired) destroyBuffer(r.buffer);
    m_stagingRetired.clear();
    for (Buffer& b : m_stagingFree) destroyBuffer(b);
    m_stagingFree.clear();

    savePipelineCache();
    setPipelineCache(VK_NULL_HANDLE);
    if (m_pipelineCache) vkDestroyPipelineCache(m_device, m_pipelineCache, nullptr);
    m_pipelineCache = VK_NULL_HANDLE;
    vkDestroyFence(m_device, m_uploadFence, nullptr);
    vkDestroyCommandPool(m_device, m_uploadPool, nullptr);
    vmaDestroyAllocator(m_allocator);
    vkDestroyDevice(m_device, nullptr);
    vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
    if (m_debugMessenger) {
        auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(m_instance, "vkDestroyDebugUtilsMessengerEXT"));
        if (destroy) destroy(m_instance, m_debugMessenger, nullptr);
    }
    vkDestroyInstance(m_instance, nullptr);
    m_device = VK_NULL_HANDLE;
}

bool Device::hasExtension(const std::string& name) const
{
    return std::find(m_extensions.begin(), m_extensions.end(), name) != m_extensions.end();
}

void Device::createInstance(const Window& window, const std::vector<std::string>& optional)
{
    uint32_t loaderVersion = 0;
    vkEnumerateInstanceVersion(&loaderVersion);
    if (loaderVersion < VK_API_VERSION_1_3) {
        throw std::runtime_error("A Vulkan 1.3 loader/driver is required");
    }

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "vulkan-engine";
    app.pEngineName = "ve";
    app.apiVersion = VK_API_VERSION_1_3;

    std::vector<const char*> extensions = window.requiredVulkanExtensions();
    if (m_validation) extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (!optional.empty()) {
        uint32_t n = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> available(n);
        vkEnumerateInstanceExtensionProperties(nullptr, &n, available.data());
        for (const std::string& want : optional) {
            const bool has = std::any_of(available.begin(), available.end(),
                                         [&](const VkExtensionProperties& e) { return want == e.extensionName; });
            const bool dup = std::any_of(extensions.begin(), extensions.end(), [&](const char* e) { return want == e; });
            if (has && !dup) extensions.push_back(want.c_str());
            else if (!has) log::info("Vulkan: optional instance extension {} not available", want);
        }
    }
    for (const char* e : extensions) m_extensions.emplace_back(e);

    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();

    VkDebugUtilsMessengerCreateInfoEXT dbg = debugMessengerInfo();
    if (m_validation) {
        info.enabledLayerCount = 1;
        info.ppEnabledLayerNames = &kValidationLayer;
        info.pNext = &dbg; // also report problems during vkCreate/DestroyInstance
    }
    VK_CHECK(vkCreateInstance(&info, nullptr, &m_instance));

    if (m_validation) {
        auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(m_instance, "vkCreateDebugUtilsMessengerEXT"));
        VK_CHECK(create(m_instance, &dbg, nullptr, &m_debugMessenger));
        m_setObjectName = reinterpret_cast<PFN_vkSetDebugUtilsObjectNameEXT>(
            vkGetInstanceProcAddr(m_instance, "vkSetDebugUtilsObjectNameEXT"));
    }
}

void Device::pickPhysicalDevice()
{
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(m_instance, &count, nullptr);
    std::vector<VkPhysicalDevice> gpus(count);
    vkEnumeratePhysicalDevices(m_instance, &count, gpus.data());

    int bestScore = -1;
    for (VkPhysicalDevice gpu : gpus) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu, &props);
        if (props.apiVersion < VK_API_VERSION_1_3) continue;
        if (!hasDeviceExtension(gpu, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;

        FeatureChain f;
        vkGetPhysicalDeviceFeatures2(gpu, &f.core);
        if (!supportsRequired(f)) continue;

        // We use a single queue for graphics, compute, transfer and present.
        // Every desktop GPU has such a queue family.
        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &familyCount, families.data());
        uint32_t family = UINT32_MAX;
        for (uint32_t i = 0; i < familyCount; ++i) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, m_surface, &present);
            const VkQueueFlags need = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
            if ((families[i].queueFlags & need) == need && present) {
                family = i;
                break;
            }
        }
        if (family == UINT32_MAX) continue;

        int score = 1;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score = 1000;
        else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score = 100;
        if (score > bestScore) {
            bestScore = score;
            m_physicalDevice = gpu;
            m_graphicsFamily = family;
            m_graphicsQueues = families[family].queueCount;
            m_properties = props;
        }
    }
    if (!m_physicalDevice) {
        throw std::runtime_error("No GPU supports Vulkan 1.3 with descriptor indexing + cube arrays");
    }
    log::info("GPU: {} (Vulkan {}.{})", m_properties.deviceName,
              VK_API_VERSION_MAJOR(m_properties.apiVersion), VK_API_VERSION_MINOR(m_properties.apiVersion));
}

void Device::createLogicalDevice(const OptionalExtensions& optional)
{
    FeatureChain supported;
    vkGetPhysicalDeviceFeatures2(m_physicalDevice, &supported.core);

    // Optional features: use them if present.
    m_features.samplerAnisotropy = supported.core.features.samplerAnisotropy;
    m_features.softwareRasterizer = m_properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
    m_features.maxAnisotropy = m_features.samplerAnisotropy ? m_properties.limits.maxSamplerAnisotropy : 1.0f;
    m_features.depthClamp = supported.core.features.depthClamp;
    m_features.fillModeNonSolid = supported.core.features.fillModeNonSolid;
    m_features.tessellation = supported.core.features.tessellationShader;
    if (const char* v = std::getenv("VE_TESSELLATION"); v && v[0] == '0') m_features.tessellation = false;
    m_features.textureCompressionBC = supported.core.features.textureCompressionBC;

    // Hardware ray tracing (ray queries from any shader stage): optional.
    std::vector<const char*> extensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    bool rtExtensions = optional.rayTracing && rayTracingWanted();
    for (const char* e : kRayTracingExtensions) rtExtensions = rtExtensions && hasDeviceExtension(m_physicalDevice, e);
    if (rtExtensions) {
        FeatureChain rt;
        rt.withRayTracing();
        const char* omm = std::getenv("VE_OPACITY_MICROMAPS");
        const bool micromaps = !(omm && omm[0] == '0') && hasDeviceExtension(m_physicalDevice, VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME);
        if (micromaps) rt.withOpacityMicromaps();
        vkGetPhysicalDeviceFeatures2(m_physicalDevice, &rt.core);
        m_features.rayTracing = rt.as.accelerationStructure && rt.rq.rayQuery && rt.v12.bufferDeviceAddress;
        m_features.opacityMicromaps = m_features.rayTracing && micromaps && rt.omm.micromap;
    }

    FeatureChain enable;
    if (m_features.rayTracing) {
        enable.withRayTracing();
        enable.as.accelerationStructure = VK_TRUE;
        enable.rq.rayQuery = VK_TRUE;
        enable.v12.bufferDeviceAddress = VK_TRUE;
        for (const char* e : kRayTracingExtensions) extensions.push_back(e);
        if (m_features.opacityMicromaps) {
            enable.withOpacityMicromaps();
            enable.omm.micromap = VK_TRUE;
            extensions.push_back(VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME);
        }
        VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
        VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        props2.pNext = &asProps;
        vkGetPhysicalDeviceProperties2(m_physicalDevice, &props2);
        m_features.asScratchAlignment = asProps.minAccelerationStructureScratchOffsetAlignment;
    }
    enable.core.features.samplerAnisotropy = m_features.samplerAnisotropy;
    enable.core.features.depthClamp = m_features.depthClamp;
    enable.core.features.fillModeNonSolid = m_features.fillModeNonSolid;
    enable.core.features.tessellationShader = m_features.tessellation;
    enable.core.features.textureCompressionBC = m_features.textureCompressionBC;
    enable.core.features.imageCubeArray = VK_TRUE;
    enable.core.features.drawIndirectFirstInstance = VK_TRUE;
    enable.core.features.independentBlend = VK_TRUE;
    enable.core.features.shaderStorageImageWriteWithoutFormat =
        supported.core.features.shaderStorageImageWriteWithoutFormat;
    enable.core.features.shaderStorageImageArrayDynamicIndexing =
        supported.core.features.shaderStorageImageArrayDynamicIndexing; // (an index from push constants: ve_storage.glsl)
    // Descriptor indexing = "bindless" textures (see gfx/Bindless.hpp).
    enable.v12.descriptorIndexing = VK_TRUE;
    enable.v12.runtimeDescriptorArray = VK_TRUE;
    enable.v12.descriptorBindingPartiallyBound = VK_TRUE;
    enable.v12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
    enable.v12.descriptorBindingStorageImageUpdateAfterBind = VK_TRUE;
    enable.v12.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
    enable.v12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    enable.v12.shaderStorageImageArrayNonUniformIndexing = supported.v12.shaderStorageImageArrayNonUniformIndexing;
    enable.v12.scalarBlockLayout = supported.v12.scalarBlockLayout;
    enable.v12.timelineSemaphore = VK_TRUE; // (every Vulkan 1.2 device has them)
    enable.v12.hostQueryReset = supported.v12.hostQueryReset;
    enable.v13.dynamicRendering = VK_TRUE;
    enable.v13.synchronization2 = VK_TRUE;
    // Shaders target vulkan1.3, where glslc emits `discard` as
    // OpDemoteToHelperInvocation; the capability needs this feature (core in 1.3).
    enable.v13.shaderDemoteToHelperInvocation = VK_TRUE;
    if (optional.bufferDeviceAddress) enable.v12.bufferDeviceAddress = supported.v12.bufferDeviceAddress;

    const float priorities[2] = {1.0f, 1.0f};
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueFamilyIndex = m_graphicsFamily;
    queueInfo.queueCount = std::min(m_graphicsQueues, 2u); // the second: presentQueue()
    queueInfo.pQueuePriorities = priorities;

    // Optional extensions / features asked for by plugins (DLSS, XeSS) when the GPU has them.
    std::vector<std::string> optionalDevice = optional.device;
    void* featureChain = &enable.core;
    VkPhysicalDevicePresentIdFeaturesKHR presentId{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR};
    const char* reflexWanted = std::getenv("VE_REFLEX");
    if (!(reflexWanted && reflexWanted[0] == '0') && hasDeviceExtension(m_physicalDevice, VK_NV_LOW_LATENCY_2_EXTENSION_NAME) &&
        hasDeviceExtension(m_physicalDevice, VK_KHR_PRESENT_ID_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        query.pNext = &presentId;
        vkGetPhysicalDeviceFeatures2(m_physicalDevice, &query);
        if (presentId.presentId) {
            m_features.reflex = true;
            extensions.push_back(VK_NV_LOW_LATENCY_2_EXTENSION_NAME);
            extensions.push_back(VK_KHR_PRESENT_ID_EXTENSION_NAME);
            presentId.pNext = featureChain;
            featureChain = &presentId;
        }
    }
    if (optional.beforeDeviceCreate) optional.beforeDeviceCreate(m_instance, m_physicalDevice, optionalDevice, &featureChain);
    if (!optionalDevice.empty()) {
        uint32_t n = 0;
        vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> available(n);
        vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &n, available.data());
        for (const std::string& want : optionalDevice) {
            // Buffer device addresses are core (Vulkan 1.2): with the core feature on, the
            // old extension names must not be enabled as well (DLSS asks for the EXT one).
            if (enable.v12.bufferDeviceAddress &&
                (want == VK_EXT_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME || want == VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME))
                continue;
            const bool has = std::any_of(available.begin(), available.end(),
                                         [&](const VkExtensionProperties& e) { return want == e.extensionName; });
            const bool dup = std::any_of(extensions.begin(), extensions.end(), [&](const char* e) { return want == e; });
            if (has && !dup) extensions.push_back(want.c_str());
            else if (!has) log::info("Vulkan: optional device extension {} not available", want);
        }
    }
    for (const char* e : extensions) m_extensions.emplace_back(e);

    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.pNext = featureChain;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queueInfo;
    info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    VK_CHECK(vkCreateDevice(m_physicalDevice, &info, nullptr, &m_device));
    vkGetDeviceQueue(m_device, m_graphicsFamily, 0, &m_graphicsQueue);
    if (queueInfo.queueCount > 1) vkGetDeviceQueue(m_device, m_graphicsFamily, 1, &m_presentQueue);

    if (m_features.rayTracing) {
        auto load = [&](auto& fn, const char* name) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(vkGetDeviceProcAddr(m_device, name));
            if (!fn) m_features.rayTracing = false;
        };
        load(m_rt.createAccelerationStructure, "vkCreateAccelerationStructureKHR");
        load(m_rt.destroyAccelerationStructure, "vkDestroyAccelerationStructureKHR");
        load(m_rt.getBuildSizes, "vkGetAccelerationStructureBuildSizesKHR");
        load(m_rt.getDeviceAddress, "vkGetAccelerationStructureDeviceAddressKHR");
        load(m_rt.cmdBuild, "vkCmdBuildAccelerationStructuresKHR");
        load(m_rt.cmdWriteProperties, "vkCmdWriteAccelerationStructuresPropertiesKHR");
        load(m_rt.cmdCopy, "vkCmdCopyAccelerationStructureKHR");
        if (m_features.opacityMicromaps) {
            load(m_rt.createMicromap, "vkCreateMicromapEXT");
            load(m_rt.destroyMicromap, "vkDestroyMicromapEXT");
            load(m_rt.getMicromapSizes, "vkGetMicromapBuildSizesEXT");
            load(m_rt.cmdBuildMicromaps, "vkCmdBuildMicromapsEXT");
        }
        if (!m_features.rayTracing) {
            m_rt = {};
            m_features.opacityMicromaps = false;
        }
    }
    setRayQueryMicromaps(m_features.opacityMicromaps);
    log::info("Ray tracing: {}", m_features.opacityMicromaps ? "available (ray queries, opacity micromaps)"
                                 : m_features.rayTracing ? "available (ray queries)"
                                 : optional.rayTracing && rayTracingWanted() ? "not supported by this GPU / driver"
                                                                                     : "off (RendererSettings::rayTracing / VE_RAY_TRACING=0)");
}

void Device::createAllocator()
{
    VmaAllocatorCreateInfo info{};
    info.physicalDevice = m_physicalDevice;
    info.device = m_device;
    info.instance = m_instance;
    info.vulkanApiVersion = VK_API_VERSION_1_3;
    // Buffer device addresses (ray tracing: acceleration structure inputs, hit shading).
    if (m_features.rayTracing) info.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    VK_CHECK(vmaCreateAllocator(&info, &m_allocator));
}

// -----------------------------------------------------------------------------
// Deferred deletion
// -----------------------------------------------------------------------------

void Device::deferDestroy(std::function<void()> fn)
{
    m_deletions.push_back({m_currentFrame, std::move(fn)});
}

void Device::collectGarbage(uint64_t frameNumber)
{
    m_currentFrame = frameNumber;
    // Something queued during frame F was possibly used by frame F's GPU work.
    // Once we're starting frame F + kFramesInFlight, the renderer has waited on
    // the fence of frame F, so it's safe to destroy.
    while (!m_deletions.empty() && m_deletions.front().frame + kFramesInFlight <= frameNumber) {
        m_deletions.front().fn();
        m_deletions.pop_front();
    }
    // Same rule for staging blocks whose copies frame F recorded.
    while (!m_stagingRetired.empty() && m_stagingRetired.front().frame + kFramesInFlight <= frameNumber) {
        recycleStaging(m_stagingRetired.front().buffer);
        m_stagingRetired.pop_front();
    }
}

void Device::flushDeletions()
{
    // A deletion may queue further deletions, so loop until empty.
    while (!m_deletions.empty()) {
        auto fn = std::move(m_deletions.front().fn);
        m_deletions.pop_front();
        fn();
    }
}

void Device::waitIdle() const
{
    if (beforeWaitIdle) beforeWaitIdle();
    vkDeviceWaitIdle(m_device);
}

// -----------------------------------------------------------------------------
// Buffers
// -----------------------------------------------------------------------------

Buffer Device::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, MemoryUsage memory,
                            const char* debugName)
{
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    if (memory == MemoryUsage::GpuOnly) info.usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    // Ray tracing: any mesh geometry may be built into an acceleration
    // structure and read by hit shading through its address.
    if (m_features.rayTracing && (usage & (VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT)))
        info.usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;

    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO;
    if (memory == MemoryUsage::CpuToGpu) {
        alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    } else if (memory == MemoryUsage::GpuToCpu) {
        alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    }
    // Coherent memory: CPU writes are visible to the GPU without explicit
    // flushes (we memcpy into mapped buffers every frame).
    if (memory != MemoryUsage::GpuOnly) alloc.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

    Buffer buffer;
    buffer.size = size;
    VmaAllocationInfo allocInfo{};
    VK_CHECK(vmaCreateBuffer(m_allocator, &info, &alloc, &buffer.handle, &buffer.allocation, &allocInfo));
    buffer.mapped = allocInfo.pMappedData;
    if (debugName) setDebugName(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<uint64_t>(buffer.handle), debugName);
    return buffer;
}

VkDeviceAddress Device::bufferAddress(VkBuffer buffer) const
{
    VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    info.buffer = buffer;
    return vkGetBufferDeviceAddress(m_device, &info);
}

void Device::destroyBuffer(Buffer& buffer)
{
    // Queued uploads into it would copy into a dead (or, once the handle is
    // reused, an unrelated) buffer at the next flush: drop them.
    if (buffer.handle && !m_pendingCopies.empty()) {
        std::erase_if(m_pendingCopies, [&](const PendingCopy& c) { return c.dst == buffer.handle; });
    }
    if (buffer.handle) vmaDestroyBuffer(m_allocator, buffer.handle, buffer.allocation);
    buffer = Buffer{};
}

const void* Device::readBack(const Buffer& buffer) const
{
    vmaInvalidateAllocation(m_allocator, buffer.allocation, 0, VK_WHOLE_SIZE);
    return buffer.mapped;
}

void Device::uploadBuffer(const Buffer& dst, const void* data, VkDeviceSize size, VkDeviceSize dstOffset)
{
    const BufferUpload upload{&dst, data, size, dstOffset};
    uploadBuffers({&upload, 1});
}

namespace {
// Staging block sizes: blocks start small and double on demand; an upload
// bigger than kDedicatedStaging gets a buffer of its own instead (so one huge
// upload doesn't leave a huge block behind), and a block that grew past
// kMaxKeptStaging (e.g. a whole level loaded before the first frame) is freed
// instead of kept once the GPU is done with it.
constexpr VkDeviceSize kMinStaging = VkDeviceSize(1) << 20;
constexpr VkDeviceSize kDedicatedStaging = VkDeviceSize(8) << 20;
constexpr VkDeviceSize kMaxKeptStaging = VkDeviceSize(32) << 20;

VkDeviceSize paddedSize(VkDeviceSize size) { return (size + 15) & ~VkDeviceSize(15); }
} // namespace

void Device::uploadBuffers(std::span<const BufferUpload> uploads)
{
    // Copy the data now (the caller's memory may go away), queue the GPU copies.
    for (const BufferUpload& u : uploads) {
        if (u.size == 0 || !u.dst || !u.dst->handle) continue;
        if (u.size > kDedicatedStaging) {
            Buffer staging = createBuffer(u.size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryUsage::CpuToGpu, "upload staging (large)");
            std::memcpy(staging.mapped, u.data, static_cast<size_t>(u.size));
            m_pendingCopies.push_back({staging.handle, 0, u.dst->handle, u.dstOffset, u.size});
            m_dedicatedStaging.push_back(staging);
            continue;
        }
        const VkDeviceSize offset = allocateStaging(u.size);
        std::memcpy(static_cast<char*>(m_staging.mapped) + offset, u.data, static_cast<size_t>(u.size));
        m_pendingCopies.push_back({VK_NULL_HANDLE, offset, u.dst->handle, u.dstOffset, u.size});
    }
}

void Device::uploadBuffersNow(std::span<const BufferUpload> uploads)
{
    uploadBuffers(uploads);
    immediateSubmit([](VkCommandBuffer) {}); // records the queued copies, waits for them
}

VkDeviceSize Device::allocateStaging(VkDeviceSize size)
{
    const VkDeviceSize need = m_stagingUsed + paddedSize(size);
    if (need > m_staging.size) {
        if (m_stagingUsed == 0) {
            // Nothing queued in the open block: swap it for a big enough free one.
            if (m_staging.handle) m_stagingFree.push_back(m_staging);
            m_staging = {};
            auto it = std::find_if(m_stagingFree.begin(), m_stagingFree.end(), [&](const Buffer& b) { return b.size >= need; });
            if (it != m_stagingFree.end()) {
                m_staging = *it;
                m_stagingFree.erase(it);
            }
        }
        if (need > m_staging.size) {
            // Grow: a bigger block with the queued bytes copied over. The old
            // block has no GPU work referencing it (the open block is only
            // used by copies recorded at the next flush), so it can go now.
            Buffer grown = createBuffer(std::max({need, m_staging.size * 2, kMinStaging}), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                        MemoryUsage::CpuToGpu, "upload staging");
            if (m_stagingUsed) std::memcpy(grown.mapped, m_staging.mapped, static_cast<size_t>(m_stagingUsed));
            destroyBuffer(m_staging);
            m_staging = grown;
        }
    }
    const VkDeviceSize offset = m_stagingUsed;
    m_stagingUsed = need;
    return offset;
}

void Device::recycleStaging(Buffer buffer)
{
    if (buffer.size > kMaxKeptStaging) destroyBuffer(buffer);
    else m_stagingFree.push_back(buffer);
}

bool Device::recordPendingCopies(VkCommandBuffer cmd)
{
    if (m_pendingCopies.empty()) return false;

    // Before: the destinations (often sub-ranges of shared buffers: skinning,
    // instancing, terrain) may still be read or written by earlier submissions
    // on this queue (the previous frame in flight). A pipeline barrier's first
    // scope includes everything submitted earlier, so this orders the copies
    // after those reads (WAR) and writes (WAW).
    VkMemoryBarrier2 before{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    before.srcStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT |
                          VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                          VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    before.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    before.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    before.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &before;
    vkCmdPipelineBarrier2(cmd, &dep);

    // Consecutive copies between the same two buffers share one command
    // (a mesh's uploads are usually one region per buffer anyway).
    std::vector<VkBufferCopy> regions;
    for (size_t i = 0; i < m_pendingCopies.size();) {
        const PendingCopy& first = m_pendingCopies[i];
        const VkBuffer src = first.src ? first.src : m_staging.handle;
        regions.clear();
        size_t j = i;
        for (; j < m_pendingCopies.size() && m_pendingCopies[j].src == first.src && m_pendingCopies[j].dst == first.dst; ++j) {
            const PendingCopy& c = m_pendingCopies[j];
            regions.push_back({c.srcOffset, c.dstOffset, c.size});
        }
        vkCmdCopyBuffer(cmd, src, first.dst, static_cast<uint32_t>(regions.size()), regions.data());
        i = j;
    }
    m_pendingCopies.clear();

    // After: the new data is read as vertices / indices / indirect commands /
    // by any shader stage (compute included), or written again (skinning
    // writes over the rest pose it was given).
    VkMemoryBarrier2 after{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    after.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    after.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    after.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT |
                         VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                         VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    after.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT |
                          VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT |
                          VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT |
                          VK_ACCESS_2_TRANSFER_WRITE_BIT;
    dep.pMemoryBarriers = &after;
    vkCmdPipelineBarrier2(cmd, &dep);
    return true;
}

void Device::flushUploads(VkCommandBuffer cmd)
{
    if (!recordPendingCopies(cmd)) return;
    // This frame's command buffer reads the open block and the dedicated
    // buffers: retire them until its fence has passed (collectGarbage).
    if (m_staging.handle) m_stagingRetired.push_back({m_currentFrame, m_staging});
    m_staging = {};
    m_stagingUsed = 0;
    for (Buffer& b : m_dedicatedStaging) {
        deferDestroy([this, b]() mutable { destroyBuffer(b); });
    }
    m_dedicatedStaging.clear();
    // A destination released with deferDestroy() before this flush was tagged
    // with an earlier frame (e.g. queued between the previous frame's submit
    // and this frame's collectGarbage) and could be destroyed while this
    // frame's copy into it still runs: keep it until this frame is done too.
    // (The queue stays sorted: everything older becomes the current frame.)
    for (PendingDeletion& d : m_deletions) {
        if (d.frame >= m_currentFrame) break;
        d.frame = m_currentFrame;
    }
}

// -----------------------------------------------------------------------------
// Images
// -----------------------------------------------------------------------------

VkImageView Device::createImageView(VkImage image, VkFormat format, VkImageViewType type,
                                    VkImageAspectFlags aspect, uint32_t baseMip, uint32_t mipCount,
                                    uint32_t baseLayer, uint32_t layerCount, VkComponentMapping swizzle) const
{
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = image;
    info.viewType = type;
    info.format = format;
    info.components = swizzle;
    info.subresourceRange = {aspect, baseMip, mipCount, baseLayer, layerCount};
    VkImageView view = VK_NULL_HANDLE;
    VK_CHECK(vkCreateImageView(m_device, &info, nullptr, &view));
    return view;
}

Image Device::createImage(const ImageDesc& desc)
{
    Image img;
    img.format = desc.format;
    img.extent = desc.extent;
    img.mipLevels = desc.mipLevels;
    img.layers = desc.layers;
    img.viewType = desc.viewType;
    img.aspect = vk::isDepthFormat(desc.format) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;

    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = desc.viewType == VK_IMAGE_VIEW_TYPE_3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.format = desc.format;
    info.extent = desc.extent;
    info.mipLevels = desc.mipLevels;
    info.arrayLayers = desc.layers;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = desc.usage;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (desc.viewType == VK_IMAGE_VIEW_TYPE_CUBE || desc.viewType == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) {
        info.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    }

    if (desc.secondFormat != VK_FORMAT_UNDEFINED) info.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;

    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO; // VMA picks device-local memory for optimal-tiling images
    VK_CHECK(vmaCreateImage(m_allocator, &info, &alloc, &img.handle, &img.allocation, nullptr));

    img.view = createImageView(img.handle, desc.format, desc.viewType, img.aspect, 0, desc.mipLevels, 0, desc.layers, desc.swizzle);
    if (desc.secondFormat != VK_FORMAT_UNDEFINED)
        img.secondView = createImageView(img.handle, desc.secondFormat, desc.viewType, img.aspect, 0, desc.mipLevels, 0, desc.layers);
    if (desc.perLayerViews) {
        img.layerViews.resize(desc.layers);
        for (uint32_t i = 0; i < desc.layers; ++i) {
            img.layerViews[i] = createImageView(img.handle, desc.format, VK_IMAGE_VIEW_TYPE_2D, img.aspect, 0, 1, i, 1);
        }
    }
    if (desc.debugName) {
        setDebugName(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<uint64_t>(img.handle), desc.debugName);
    }
    return img;
}

void Device::destroyImage(Image& image)
{
    for (VkImageView v : image.layerViews) vkDestroyImageView(m_device, v, nullptr);
    if (image.view) vkDestroyImageView(m_device, image.view, nullptr);
    if (image.secondView) vkDestroyImageView(m_device, image.secondView, nullptr);
    if (image.handle) vmaDestroyImage(m_allocator, image.handle, image.allocation);
    image = Image{};
}

void Device::uploadImage(const Image& image, const void* pixels, VkDeviceSize size, bool generateMips)
{
    Buffer staging = createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryUsage::CpuToGpu);
    std::memcpy(staging.mapped, pixels, static_cast<size_t>(size));

    immediateSubmit([&](VkCommandBuffer cmd) {
        // Whole image -> TRANSFER_DST, copy mip 0.
        vk::imageBarrier(cmd, image.handle, {image.aspect, 0, image.mipLevels, 0, image.layers}, VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                         VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {image.aspect, 0, 0, image.layers};
        copy.imageExtent = image.extent;
        vkCmdCopyBufferToImage(cmd, staging.handle, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

        if (generateMips) {
            recordMipChain(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                           VK_ACCESS_2_TRANSFER_WRITE_BIT);
        } else {
            vk::imageBarrier(cmd, image.handle, {image.aspect, 0, image.mipLevels, 0, image.layers},
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL,
                             VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                             VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }
    });
    destroyBuffer(staging);
}

void Device::uploadImageLevels(const Image& image, const void* data, VkDeviceSize size,
                               std::span<const VkDeviceSize> levelOffsets)
{
    Buffer staging = createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryUsage::CpuToGpu);
    std::memcpy(staging.mapped, data, static_cast<size_t>(size));
    immediateSubmit([&](VkCommandBuffer cmd) {
        vk::imageBarrier(cmd, image.handle, {image.aspect, 0, image.mipLevels, 0, image.layers}, VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                         VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        std::vector<VkBufferImageCopy> copies;
        for (uint32_t level = 0; level < image.mipLevels && level < levelOffsets.size(); ++level) {
            VkBufferImageCopy c{};
            c.bufferOffset = levelOffsets[level];
            c.imageSubresource = {image.aspect, level, 0, image.layers};
            // (Block-compressed levels smaller than a block are still given in texels.)
            c.imageExtent = {std::max(1u, image.extent.width >> level), std::max(1u, image.extent.height >> level), 1};
            copies.push_back(c);
        }
        vkCmdCopyBufferToImage(cmd, staging.handle, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               static_cast<uint32_t>(copies.size()), copies.data());
        vk::imageBarrier(cmd, image.handle, {image.aspect, 0, image.mipLevels, 0, image.layers},
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL,
                         VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    });
    destroyBuffer(staging);
}

void Device::immediateSubmit(const std::function<void(VkCommandBuffer)>& fn)
{
    VkCommandBufferAllocateInfo allocInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocInfo.commandPool = m_uploadPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VK_CHECK(vkAllocateCommandBuffers(m_device, &allocInfo, &cmd));

    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cmd, &begin));
    // Queued buffer uploads first: `fn` may use them (an icon bake drawing a
    // mesh created this frame), and so may the next frame, which would only
    // flush them after this submit. Their staging is free once we've waited.
    Buffer flushedStaging;
    std::vector<Buffer> flushedDedicated;
    if (recordPendingCopies(cmd)) {
        flushedStaging = m_staging;
        flushedDedicated.swap(m_dedicatedStaging);
        m_staging = {};
        m_stagingUsed = 0;
    }
    fn(cmd);
    VK_CHECK(vkEndCommandBuffer(cmd));

    VkCommandBufferSubmitInfo cmdInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cmdInfo.commandBuffer = cmd;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &cmdInfo;
    VK_CHECK(vkQueueSubmit2(m_graphicsQueue, 1, &submit, m_uploadFence));
    VK_CHECK(vkWaitForFences(m_device, 1, &m_uploadFence, VK_TRUE, UINT64_MAX));
    VK_CHECK(vkResetFences(m_device, 1, &m_uploadFence));
    vkFreeCommandBuffers(m_device, m_uploadPool, 1, &cmd);

    if (flushedStaging.handle) recycleStaging(flushedStaging);
    for (Buffer& b : flushedDedicated) destroyBuffer(b);
    // A fence covers everything submitted before it on the queue, so frames
    // that retired staging blocks are done as well - if they were submitted:
    // the current frame may still be recording (an immediateSubmit from a
    // pass), so only earlier frames count.
    while (!m_stagingRetired.empty() && m_stagingRetired.front().frame < m_currentFrame) {
        recycleStaging(m_stagingRetired.front().buffer);
        m_stagingRetired.pop_front();
    }
}

uint32_t Device::validationErrors() { return s_validationErrors; }

void Device::setDebugName(VkObjectType type, uint64_t handle, const char* name) const
{
    if (!m_setObjectName || !name) return;
    VkDebugUtilsObjectNameInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
    info.objectType = type;
    info.objectHandle = handle;
    info.pObjectName = name;
    m_setObjectName(m_device, &info);
}

} // namespace ve
