// =============================================================================
// ve_null_vulkan - a Vulkan driver (ICD) with no GPU behind it, for dedicated
// servers (docs/01-architecture.md, "Dedicated server").
//
// The Vulkan loader loads it like any GPU driver when the engine points
// VK_DRIVER_FILES at ve_null_vulkan.json (server mode does). It reports one
// "GPU" with everything the engine requires and accepts every call: objects
// get handles, host-visible memory is real (so mapped writes work and the CPU
// can read back what it wrote), device-local memory and images take no RAM,
// command buffers record nothing, submits and fences complete at once and
// presents go nowhere. So the whole engine - renderer, assets, UI - runs
// unchanged with no GPU, no display and no GPU driver installed (only the
// loader, libvulkan). Nothing is ever drawn.
//
// This is the engine's "null RHI": its render backend is Vulkan itself, so
// the null backend is a Vulkan implementation that does nothing. Functions
// that return data are implemented below; every other device function
// (vkCmd*, vkDestroy*, vkUpdate*, vkQueue*, ...) is one no-op returning
// VK_SUCCESS. It follows the loader-ICD interface (version 5): dispatchable
// objects start with the loader's dispatch slot.
// =============================================================================

// Types only: vk_icd.h's own prototypes of the loader's entry points have no
// dllexport, and MSVC rejects defining them with it afterwards (C2375).
#define VK_NO_PROTOTYPES
#include <vulkan/vk_icd.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#define VE_NULL_EXPORT extern "C" __declspec(dllexport)
#else
#define VE_NULL_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace {

// --- Objects -------------------------------------------------------------------

// Dispatchable objects (instance, physical device, device, queue, command
// buffer): the loader writes its dispatch table pointer into the first slot.
struct Dispatchable {
    VK_LOADER_DATA loader;
    Dispatchable() { set_loader_magic_value(this); }
};
struct Instance : Dispatchable {};
struct PhysicalDevice : Dispatchable {};
struct Device : Dispatchable {};
struct Queue : Dispatchable {};
struct CommandBuffer : Dispatchable {};

PhysicalDevice g_gpu;
Queue g_queue;

// Non-dispatchable objects are 64-bit handles: pointers to these where the
// driver needs to remember something, else a counter.
struct Buffer {
    VkDeviceSize size;
};
struct Image {
    VkDeviceSize size;
};
struct Memory {
    void* host; // null for device-local memory (nothing to map)
    VkDeviceSize size;
};
struct Swapchain {
    uint32_t imageCount;
    uint32_t next = 0;
    std::vector<uint64_t> images;
};

std::atomic<uint64_t> g_nextHandle{0x1000};
uint64_t newHandle() { return g_nextHandle.fetch_add(16); }

template <typename T> uint64_t toHandle(T* p) { return uint64_t(reinterpret_cast<uintptr_t>(p)); }
template <typename T> T* fromHandle(uint64_t h) { return reinterpret_cast<T*>(uintptr_t(h)); }

// Memory: type 0 device-local (no RAM), type 1 host-visible + coherent +
// cached (real), type 2 device-local + host-visible (real; "ReBAR").
constexpr uint32_t kMemoryTypes = 3;
constexpr uint32_t kAllMemoryTypes = (1u << kMemoryTypes) - 1;
bool hostVisible(uint32_t type) { return type != 0; }

// A size for images: generous (4 bytes per texel, a full mip chain, every
// layer); it only counts against the (large) device-local heap.
VkDeviceSize imageSize(const VkImageCreateInfo& info)
{
    const VkDeviceSize texels = VkDeviceSize(std::max(1u, info.extent.width)) * std::max(1u, info.extent.height) *
                                std::max(1u, info.extent.depth) * std::max(1u, info.arrayLayers);
    return std::max<VkDeviceSize>(256, (texels * 4 * 4 / 3 + 255) & ~VkDeviceSize(255));
}

template <typename T> VkResult fillArray(uint32_t* count, T* out, const T* items, uint32_t n)
{
    if (!out) {
        *count = n;
        return VK_SUCCESS;
    }
    const uint32_t copied = std::min(*count, n);
    std::copy(items, items + copied, out);
    *count = copied;
    return copied < n ? VK_INCOMPLETE : VK_SUCCESS;
}

/// Copies `text` into a fixed-size name field, cut to fit and always zero-terminated.
template <size_t N>
void copyText(char (&field)[N], std::string_view text)
{
    const size_t n = std::min(text.size(), N - 1);
    std::copy_n(text.data(), n, field);
    std::fill(field + n, field + N, '\0');
}

VkExtensionProperties extension(const char* name, uint32_t version)
{
    VkExtensionProperties e{};
    copyText(e.extensionName, name);
    e.specVersion = version;
    return e;
}

// --- Global and instance functions -------------------------------------------------

VKAPI_ATTR VkResult VKAPI_CALL EnumerateInstanceVersion(uint32_t* version)
{
    *version = VK_API_VERSION_1_3;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL EnumerateInstanceExtensionProperties(const char* layer, uint32_t* count, VkExtensionProperties* props)
{
    if (layer) return VK_ERROR_LAYER_NOT_PRESENT;
    const VkExtensionProperties exts[] = {
        extension(VK_KHR_SURFACE_EXTENSION_NAME, 25),
        extension(VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME, 1),
        extension(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME, 2),
        extension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME, 2),
    };
    return fillArray(count, props, exts, uint32_t(std::size(exts)));
}

VKAPI_ATTR VkResult VKAPI_CALL EnumerateInstanceLayerProperties(uint32_t* count, VkLayerProperties*)
{
    *count = 0;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo*, const VkAllocationCallbacks*, VkInstance* out)
{
    *out = reinterpret_cast<VkInstance>(new Instance());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance instance, const VkAllocationCallbacks*)
{
    delete reinterpret_cast<Instance*>(instance);
}

VKAPI_ATTR VkResult VKAPI_CALL EnumeratePhysicalDevices(VkInstance, uint32_t* count, VkPhysicalDevice* out)
{
    const VkPhysicalDevice gpu = reinterpret_cast<VkPhysicalDevice>(&g_gpu);
    return fillArray(count, out, &gpu, 1);
}

void fillProperties(VkPhysicalDeviceProperties& p)
{
    p = {};
    p.apiVersion = VK_API_VERSION_1_3;
    p.driverVersion = 1;
    p.vendorID = 0;
    p.deviceID = 0;
    p.deviceType = VK_PHYSICAL_DEVICE_TYPE_CPU;
    copyText(p.deviceName, "ve null GPU (no rendering)");
    VkPhysicalDeviceLimits& l = p.limits;
    l.maxImageDimension1D = l.maxImageDimension2D = l.maxImageDimensionCube = 16384;
    l.maxImageDimension3D = 2048;
    l.maxImageArrayLayers = 2048;
    l.maxTexelBufferElements = 1u << 27;
    l.maxUniformBufferRange = 65536;
    l.maxStorageBufferRange = 1u << 30;
    l.maxPushConstantsSize = 256;
    l.maxMemoryAllocationCount = 1u << 20;
    l.maxSamplerAllocationCount = 1u << 20;
    l.bufferImageGranularity = 1;
    l.sparseAddressSpaceSize = 1ull << 40;
    l.maxBoundDescriptorSets = 32;
    l.maxPerStageDescriptorSamplers = l.maxPerStageDescriptorUniformBuffers = l.maxPerStageDescriptorStorageBuffers =
        l.maxPerStageDescriptorSampledImages = l.maxPerStageDescriptorStorageImages =
            l.maxPerStageDescriptorInputAttachments = l.maxPerStageResources = 1u << 20;
    l.maxDescriptorSetSamplers = l.maxDescriptorSetUniformBuffers = l.maxDescriptorSetStorageBuffers =
        l.maxDescriptorSetSampledImages = l.maxDescriptorSetStorageImages = l.maxDescriptorSetInputAttachments = 1u << 20;
    l.maxDescriptorSetUniformBuffersDynamic = l.maxDescriptorSetStorageBuffersDynamic = 64;
    l.maxVertexInputAttributes = l.maxVertexInputBindings = 32;
    l.maxVertexInputAttributeOffset = 2047;
    l.maxVertexInputBindingStride = 2048;
    l.maxVertexOutputComponents = l.maxFragmentInputComponents = 128;
    l.maxTessellationGenerationLevel = 64;
    l.maxTessellationPatchSize = 32;
    l.maxGeometryShaderInvocations = 32;
    l.maxGeometryInputComponents = l.maxGeometryOutputComponents = 128;
    l.maxGeometryOutputVertices = 256;
    l.maxGeometryTotalOutputComponents = 1024;
    l.maxFragmentOutputAttachments = 8;
    l.maxFragmentDualSrcAttachments = 1;
    l.maxFragmentCombinedOutputResources = 1u << 20;
    l.maxComputeSharedMemorySize = 65536;
    l.maxComputeWorkGroupCount[0] = l.maxComputeWorkGroupCount[1] = l.maxComputeWorkGroupCount[2] = 65535;
    l.maxComputeWorkGroupInvocations = 1024;
    l.maxComputeWorkGroupSize[0] = l.maxComputeWorkGroupSize[1] = 1024;
    l.maxComputeWorkGroupSize[2] = 64;
    l.subPixelPrecisionBits = l.subTexelPrecisionBits = l.mipmapPrecisionBits = 8;
    l.maxDrawIndexedIndexValue = 0xFFFFFFFFu;
    l.maxDrawIndirectCount = 0xFFFFFFFFu;
    l.maxSamplerLodBias = 16.0f;
    l.maxSamplerAnisotropy = 16.0f;
    l.maxViewports = 16;
    l.maxViewportDimensions[0] = l.maxViewportDimensions[1] = 16384;
    l.viewportBoundsRange[0] = -32768.0f;
    l.viewportBoundsRange[1] = 32767.0f;
    l.viewportSubPixelBits = 8;
    l.minMemoryMapAlignment = 64;
    l.minTexelBufferOffsetAlignment = 16;
    l.minUniformBufferOffsetAlignment = 256;
    l.minStorageBufferOffsetAlignment = 16;
    l.minTexelOffset = -8;
    l.maxTexelOffset = 7;
    l.minTexelGatherOffset = -32;
    l.maxTexelGatherOffset = 31;
    l.minInterpolationOffset = -0.5f;
    l.maxInterpolationOffset = 0.4375f;
    l.subPixelInterpolationOffsetBits = 4;
    l.maxFramebufferWidth = l.maxFramebufferHeight = 16384;
    l.maxFramebufferLayers = 2048;
    l.framebufferColorSampleCounts = l.framebufferDepthSampleCounts = l.framebufferStencilSampleCounts =
        l.framebufferNoAttachmentsSampleCounts = VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_4_BIT;
    l.maxColorAttachments = 8;
    l.sampledImageColorSampleCounts = l.sampledImageIntegerSampleCounts = l.sampledImageDepthSampleCounts =
        l.sampledImageStencilSampleCounts = l.storageImageSampleCounts = VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_4_BIT;
    l.maxSampleMaskWords = 1;
    l.timestampComputeAndGraphics = VK_TRUE;
    l.timestampPeriod = 1.0f;
    l.maxClipDistances = l.maxCullDistances = l.maxCombinedClipAndCullDistances = 8;
    l.discreteQueuePriorities = 2;
    l.pointSizeRange[0] = 1.0f;
    l.pointSizeRange[1] = 64.0f;
    l.lineWidthRange[0] = 1.0f;
    l.lineWidthRange[1] = 1.0f;
    l.pointSizeGranularity = 1.0f;
    l.lineWidthGranularity = 1.0f;
    l.standardSampleLocations = VK_TRUE;
    l.optimalBufferCopyOffsetAlignment = 16;
    l.optimalBufferCopyRowPitchAlignment = 16;
    l.nonCoherentAtomSize = 64;
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceProperties(VkPhysicalDevice, VkPhysicalDeviceProperties* p)
{
    fillProperties(*p);
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2* p)
{
    fillProperties(p->properties);
    for (auto* s = static_cast<VkBaseOutStructure*>(p->pNext); s; s = s->pNext) {
        switch (s->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES: {
            auto* v = reinterpret_cast<VkPhysicalDeviceVulkan11Properties*>(s);
            v->subgroupSize = 32;
            v->subgroupSupportedStages = VK_SHADER_STAGE_ALL;
            v->subgroupSupportedOperations = 0xFF;
            v->maxMultiviewViewCount = 6;
            v->maxMultiviewInstanceIndex = 1u << 27;
            v->maxPerSetDescriptors = 1u << 20;
            v->maxMemoryAllocationSize = 1ull << 34;
            break;
        }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES: {
            auto* v = reinterpret_cast<VkPhysicalDeviceVulkan12Properties*>(s);
            v->driverID = VK_DRIVER_ID_MESA_LLVMPIPE; // (no id for "none"; a CPU driver)
            copyText(v->driverName, "ve null");
            copyText(v->driverInfo, "no GPU: nothing is drawn");
            v->maxUpdateAfterBindDescriptorsInAllPools = 1u << 20;
            v->shaderSampledImageArrayNonUniformIndexingNative = VK_TRUE;
            v->maxPerStageDescriptorUpdateAfterBindSamplers = v->maxPerStageDescriptorUpdateAfterBindUniformBuffers =
                v->maxPerStageDescriptorUpdateAfterBindStorageBuffers = v->maxPerStageDescriptorUpdateAfterBindSampledImages =
                    v->maxPerStageDescriptorUpdateAfterBindStorageImages = v->maxPerStageDescriptorUpdateAfterBindInputAttachments =
                        v->maxPerStageUpdateAfterBindResources = 1u << 20;
            v->maxDescriptorSetUpdateAfterBindSamplers = v->maxDescriptorSetUpdateAfterBindUniformBuffers =
                v->maxDescriptorSetUpdateAfterBindStorageBuffers = v->maxDescriptorSetUpdateAfterBindSampledImages =
                    v->maxDescriptorSetUpdateAfterBindStorageImages = v->maxDescriptorSetUpdateAfterBindInputAttachments = 1u << 20;
            v->maxDescriptorSetUpdateAfterBindUniformBuffersDynamic = v->maxDescriptorSetUpdateAfterBindStorageBuffersDynamic = 64;
            v->supportedDepthResolveModes = v->supportedStencilResolveModes = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
            v->maxTimelineSemaphoreValueDifference = ~0ull;
            v->framebufferIntegerColorSampleCounts = VK_SAMPLE_COUNT_1_BIT;
            break;
        }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES: {
            auto* v = reinterpret_cast<VkPhysicalDeviceVulkan13Properties*>(s);
            v->minSubgroupSize = v->maxSubgroupSize = 32;
            v->maxComputeWorkgroupSubgroups = 32;
            v->requiredSubgroupSizeStages = VK_SHADER_STAGE_COMPUTE_BIT;
            v->maxInlineUniformBlockSize = v->maxInlineUniformTotalSize = 4096;
            v->maxPerStageDescriptorInlineUniformBlocks = v->maxDescriptorSetInlineUniformBlocks = 4;
            v->storageTexelBufferOffsetAlignmentBytes = v->uniformTexelBufferOffsetAlignmentBytes = 16;
            v->maxBufferSize = 1ull << 34;
            break;
        }
        default: break; // (left as the caller initialised it)
        }
    }
}

// Every core 1.0-1.3 feature on (ray tracing and other extension features
// stay as the caller set them: off).
void allTrue(VkBool32* first, VkBool32* end)
{
    for (VkBool32* b = first; b < end; ++b) *b = VK_TRUE;
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFeatures(VkPhysicalDevice, VkPhysicalDeviceFeatures* f)
{
    allTrue(reinterpret_cast<VkBool32*>(f), reinterpret_cast<VkBool32*>(f + 1));
    f->sparseBinding = f->sparseResidencyBuffer = f->sparseResidencyImage2D = f->sparseResidencyImage3D = VK_FALSE;
    f->sparseResidency2Samples = f->sparseResidency4Samples = f->sparseResidency8Samples = f->sparseResidency16Samples = VK_FALSE;
    f->sparseResidencyAliased = f->variableMultisampleRate = f->inheritedQueries = VK_FALSE;
}

template <typename T> void allFeatures(VkBaseOutStructure* s)
{
    auto* t = reinterpret_cast<T*>(s);
    // (sType, pNext, then only VkBool32 members)
    allTrue(reinterpret_cast<VkBool32*>(reinterpret_cast<char*>(t) + offsetof(VkBaseOutStructure, pNext) + sizeof(void*)),
            reinterpret_cast<VkBool32*>(t + 1));
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFeatures2(VkPhysicalDevice gpu, VkPhysicalDeviceFeatures2* f)
{
    GetPhysicalDeviceFeatures(gpu, &f->features);
    for (auto* s = static_cast<VkBaseOutStructure*>(f->pNext); s; s = s->pNext) {
        switch (s->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES: allFeatures<VkPhysicalDeviceVulkan11Features>(s); break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES: allFeatures<VkPhysicalDeviceVulkan12Features>(s); break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES: allFeatures<VkPhysicalDeviceVulkan13Features>(s); break;
        default: break;
        }
    }
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice, uint32_t* count, VkQueueFamilyProperties* out)
{
    VkQueueFamilyProperties q{};
    q.queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
    q.queueCount = 1;
    q.timestampValidBits = 64;
    q.minImageTransferGranularity = {1, 1, 1};
    fillArray(count, out, &q, 1);
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceQueueFamilyProperties2(VkPhysicalDevice gpu, uint32_t* count, VkQueueFamilyProperties2* out)
{
    if (!out) {
        *count = 1;
        return;
    }
    if (*count == 0) return;
    uint32_t one = 1;
    GetPhysicalDeviceQueueFamilyProperties(gpu, &one, &out[0].queueFamilyProperties);
    *count = 1;
}

void fillMemoryProperties(VkPhysicalDeviceMemoryProperties& m)
{
    m = {};
    m.memoryHeapCount = 2;
    m.memoryHeaps[0] = {1ull << 36, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT}; // 64 GB: textures and meshes cost nothing here
    m.memoryHeaps[1] = {1ull << 34, 0};
    m.memoryTypeCount = kMemoryTypes;
    m.memoryTypes[0] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0};
    m.memoryTypes[1] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 1};
    m.memoryTypes[2] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0};
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceMemoryProperties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties* m)
{
    fillMemoryProperties(*m);
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceMemoryProperties2(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties2* m)
{
    fillMemoryProperties(m->memoryProperties);
}

constexpr VkFormatFeatureFlags kAllFormatFeatures =
    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT |
    VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT | VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT | VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT |
    VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
    VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
    VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat, VkFormatProperties* p)
{
    p->linearTilingFeatures = p->optimalTilingFeatures = p->bufferFeatures = kAllFormatFeatures;
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFormatProperties2(VkPhysicalDevice gpu, VkFormat format, VkFormatProperties2* p)
{
    GetPhysicalDeviceFormatProperties(gpu, format, &p->formatProperties);
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceImageFormatProperties(VkPhysicalDevice, VkFormat, VkImageType, VkImageTiling,
                                                                     VkImageUsageFlags, VkImageCreateFlags, VkImageFormatProperties* p)
{
    p->maxExtent = {16384, 16384, 2048};
    p->maxMipLevels = 15;
    p->maxArrayLayers = 2048;
    p->sampleCounts = VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_4_BIT;
    p->maxResourceSize = 1ull << 34;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice gpu, const VkPhysicalDeviceImageFormatInfo2* info,
                                                                      VkImageFormatProperties2* p)
{
    return GetPhysicalDeviceImageFormatProperties(gpu, info->format, info->type, info->tiling, info->usage, info->flags,
                                                  &p->imageFormatProperties);
}

VKAPI_ATTR VkResult VKAPI_CALL EnumerateDeviceExtensionProperties(VkPhysicalDevice, const char* layer, uint32_t* count,
                                                                 VkExtensionProperties* props)
{
    if (layer) return VK_ERROR_LAYER_NOT_PRESENT;
    const VkExtensionProperties exts[] = {extension(VK_KHR_SWAPCHAIN_EXTENSION_NAME, 70)};
    return fillArray(count, props, exts, uint32_t(std::size(exts)));
}

VKAPI_ATTR VkResult VKAPI_CALL EnumerateDeviceLayerProperties(VkPhysicalDevice, uint32_t* count, VkLayerProperties*)
{
    *count = 0;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceSparseImageFormatProperties(VkPhysicalDevice, VkFormat, VkImageType, VkSampleCountFlagBits,
                                                                         VkImageUsageFlags, VkImageTiling, uint32_t* count,
                                                                         VkSparseImageFormatProperties*)
{
    *count = 0; // no sparse images
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceSparseImageFormatProperties2(VkPhysicalDevice, const VkPhysicalDeviceSparseImageFormatInfo2*,
                                                                          uint32_t* count, VkSparseImageFormatProperties2*)
{
    *count = 0;
}

VKAPI_ATTR VkResult VKAPI_CALL EnumeratePhysicalDeviceGroups(VkInstance, uint32_t* count, VkPhysicalDeviceGroupProperties* out)
{
    if (!out) {
        *count = 1;
        return VK_SUCCESS;
    }
    if (*count == 0) return VK_INCOMPLETE;
    out[0].physicalDeviceCount = 1;
    out[0].physicalDevices[0] = reinterpret_cast<VkPhysicalDevice>(&g_gpu);
    out[0].subsetAllocation = VK_FALSE;
    *count = 1;
    return VK_SUCCESS;
}

// --- Surfaces (the loader owns the surface objects; any is presentable) ----------

VKAPI_ATTR void VKAPI_CALL DestroySurfaceKHR(VkInstance, VkSurfaceKHR, const VkAllocationCallbacks*) {}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice, uint32_t, VkSurfaceKHR, VkBool32* supported)
{
    *supported = VK_TRUE;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR* c)
{
    *c = {};
    c->minImageCount = 2;
    c->maxImageCount = 4;
    c->currentExtent = {0xFFFFFFFFu, 0xFFFFFFFFu}; // the swapchain decides (the window's size)
    c->minImageExtent = {1, 1};
    c->maxImageExtent = {16384, 16384};
    c->maxImageArrayLayers = 1;
    c->supportedTransforms = c->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    c->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    c->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                             VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice, VkSurfaceKHR, uint32_t* count, VkSurfaceFormatKHR* out)
{
    const VkSurfaceFormatKHR formats[] = {{VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
                                          {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}};
    return fillArray(count, out, formats, uint32_t(std::size(formats)));
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice, VkSurfaceKHR, uint32_t* count, VkPresentModeKHR* out)
{
    const VkPresentModeKHR modes[] = {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR};
    return fillArray(count, out, modes, uint32_t(std::size(modes)));
}

// --- Device ---------------------------------------------------------------------

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo*, const VkAllocationCallbacks*, VkDevice* out)
{
    *out = reinterpret_cast<VkDevice>(new Device());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice device, const VkAllocationCallbacks*)
{
    delete reinterpret_cast<Device*>(device);
}

VKAPI_ATTR void VKAPI_CALL GetDeviceQueue(VkDevice, uint32_t, uint32_t, VkQueue* out)
{
    *out = reinterpret_cast<VkQueue>(&g_queue);
}

VKAPI_ATTR void VKAPI_CALL GetDeviceQueue2(VkDevice, const VkDeviceQueueInfo2*, VkQueue* out)
{
    *out = reinterpret_cast<VkQueue>(&g_queue);
}

// The common shape of vkCreate<NonDispatchable>(device, info, allocator, out).
VKAPI_ATTR VkResult VKAPI_CALL CreateHandle(VkDevice, const void*, const VkAllocationCallbacks*, uint64_t* out)
{
    *out = newHandle();
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateBuffer(VkDevice, const VkBufferCreateInfo* info, const VkAllocationCallbacks*, VkBuffer* out)
{
    *out = VkBuffer(toHandle(new Buffer{info->size}));
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroyBuffer(VkDevice, VkBuffer buffer, const VkAllocationCallbacks*)
{
    delete fromHandle<Buffer>(uint64_t(buffer));
}

VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice, const VkImageCreateInfo* info, const VkAllocationCallbacks*, VkImage* out)
{
    *out = VkImage(toHandle(new Image{imageSize(*info)}));
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice, VkImage image, const VkAllocationCallbacks*)
{
    delete fromHandle<Image>(uint64_t(image));
}

void requirements(VkDeviceSize size, VkMemoryRequirements& r)
{
    r.size = (size + 255) & ~VkDeviceSize(255);
    r.alignment = 256;
    r.memoryTypeBits = kAllMemoryTypes;
}

VKAPI_ATTR void VKAPI_CALL GetBufferMemoryRequirements(VkDevice, VkBuffer buffer, VkMemoryRequirements* r)
{
    requirements(buffer ? fromHandle<Buffer>(uint64_t(buffer))->size : 256, *r);
}

VKAPI_ATTR void VKAPI_CALL GetBufferMemoryRequirements2(VkDevice d, const VkBufferMemoryRequirementsInfo2* info, VkMemoryRequirements2* r)
{
    GetBufferMemoryRequirements(d, info->buffer, &r->memoryRequirements);
}

VKAPI_ATTR void VKAPI_CALL GetDeviceBufferMemoryRequirements(VkDevice, const VkDeviceBufferMemoryRequirements* info, VkMemoryRequirements2* r)
{
    requirements(info->pCreateInfo->size, r->memoryRequirements);
}

VKAPI_ATTR void VKAPI_CALL GetImageMemoryRequirements(VkDevice, VkImage image, VkMemoryRequirements* r)
{
    requirements(image ? fromHandle<Image>(uint64_t(image))->size : 256, *r);
    r->memoryTypeBits = 1u; // images are device-local only: no RAM behind them
}

VKAPI_ATTR void VKAPI_CALL GetImageMemoryRequirements2(VkDevice d, const VkImageMemoryRequirementsInfo2* info, VkMemoryRequirements2* r)
{
    GetImageMemoryRequirements(d, info->image, &r->memoryRequirements);
}

VKAPI_ATTR void VKAPI_CALL GetDeviceImageMemoryRequirements(VkDevice, const VkDeviceImageMemoryRequirements* info, VkMemoryRequirements2* r)
{
    requirements(imageSize(*info->pCreateInfo), r->memoryRequirements);
    r->memoryRequirements.memoryTypeBits = 1u;
}

VKAPI_ATTR void VKAPI_CALL GetImageSubresourceLayout(VkDevice, VkImage, const VkImageSubresource*, VkSubresourceLayout* l)
{
    *l = {};
}

VKAPI_ATTR VkResult VKAPI_CALL AllocateMemory(VkDevice, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks*, VkDeviceMemory* out)
{
    void* host = nullptr;
    if (hostVisible(info->memoryTypeIndex)) {
        host = std::calloc(1, size_t(info->allocationSize)); // (untouched pages cost nothing)
        if (!host) return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    *out = VkDeviceMemory(toHandle(new Memory{host, info->allocationSize}));
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL FreeMemory(VkDevice, VkDeviceMemory memory, const VkAllocationCallbacks*)
{
    if (!memory) return;
    Memory* m = fromHandle<Memory>(uint64_t(memory));
    std::free(m->host);
    delete m;
}

VKAPI_ATTR VkResult VKAPI_CALL MapMemory(VkDevice, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize, VkMemoryMapFlags, void** data)
{
    Memory* m = fromHandle<Memory>(uint64_t(memory));
    if (!m->host) return VK_ERROR_MEMORY_MAP_FAILED;
    *data = static_cast<char*>(m->host) + offset;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchainKHR(VkDevice, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks*, VkSwapchainKHR* out)
{
    auto* s = new Swapchain{std::max(1u, info->minImageCount)};
    for (uint32_t i = 0; i < s->imageCount; ++i) s->images.push_back(newHandle());
    *out = VkSwapchainKHR(toHandle(s));
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroySwapchainKHR(VkDevice, VkSwapchainKHR swapchain, const VkAllocationCallbacks*)
{
    delete fromHandle<Swapchain>(uint64_t(swapchain));
}

VKAPI_ATTR VkResult VKAPI_CALL GetSwapchainImagesKHR(VkDevice, VkSwapchainKHR swapchain, uint32_t* count, VkImage* out)
{
    const Swapchain* s = fromHandle<Swapchain>(uint64_t(swapchain));
    std::vector<VkImage> images;
    for (uint64_t h : s->images) images.push_back(VkImage(h));
    return fillArray(count, out, images.data(), uint32_t(images.size()));
}

VKAPI_ATTR VkResult VKAPI_CALL AcquireNextImageKHR(VkDevice, VkSwapchainKHR swapchain, uint64_t, VkSemaphore, VkFence, uint32_t* index)
{
    Swapchain* s = fromHandle<Swapchain>(uint64_t(swapchain));
    *index = s->next;
    s->next = (s->next + 1) % s->imageCount;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL AllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo* info, VkCommandBuffer* out)
{
    for (uint32_t i = 0; i < info->commandBufferCount; ++i) out[i] = reinterpret_cast<VkCommandBuffer>(new CommandBuffer());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL FreeCommandBuffers(VkDevice, VkCommandPool, uint32_t count, const VkCommandBuffer* buffers)
{
    for (uint32_t i = 0; i < count; ++i) delete reinterpret_cast<CommandBuffer*>(buffers[i]);
}

// (Command buffers still allocated from a pool when it's destroyed leak a few
// bytes each; the engine frees its own first.)

VKAPI_ATTR VkResult VKAPI_CALL AllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* out)
{
    for (uint32_t i = 0; i < info->descriptorSetCount; ++i) out[i] = VkDescriptorSet(newHandle());
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL CreatePipelines(VkDevice, VkPipelineCache, uint32_t count, const void*, const VkAllocationCallbacks*,
                                               VkPipeline* out)
{
    for (uint32_t i = 0; i < count; ++i) out[i] = VkPipeline(newHandle());
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL GetPipelineCacheData(VkDevice, VkPipelineCache, size_t* size, void*)
{
    *size = 0;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL GetQueryPoolResults(VkDevice, VkQueryPool, uint32_t, uint32_t, size_t size, void* data, VkDeviceSize,
                                                   VkQueryResultFlags)
{
    if (data) std::memset(data, 0, size);
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL GetSemaphoreCounterValue(VkDevice, VkSemaphore, uint64_t* value)
{
    *value = ~0ull >> 1; // every wait is already satisfied
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL GetDescriptorSetLayoutSupport(VkDevice, const VkDescriptorSetLayoutCreateInfo*, VkDescriptorSetLayoutSupport* s)
{
    s->supported = VK_TRUE;
}

VKAPI_ATTR VkDeviceAddress VKAPI_CALL GetBufferDeviceAddress(VkDevice, const VkBufferDeviceAddressInfo*)
{
    return 0;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDebugUtilsMessengerEXT(VkInstance, const VkDebugUtilsMessengerCreateInfoEXT*,
                                                           const VkAllocationCallbacks*, VkDebugUtilsMessengerEXT* out)
{
    *out = VkDebugUtilsMessengerEXT(newHandle());
    return VK_SUCCESS;
}

// Everything else: accepted, does nothing. (Callers pass arguments this
// ignores; returning 0 is VK_SUCCESS for VkResult functions and harmless for
// void ones.)
VKAPI_ATTR VkResult VKAPI_CALL Nothing()
{
    return VK_SUCCESS;
}

// --- Lookup -----------------------------------------------------------------------

using Table = std::unordered_map<std::string_view, PFN_vkVoidFunction>;
template <typename F> PFN_vkVoidFunction fn(F f) { return reinterpret_cast<PFN_vkVoidFunction>(f); }

const Table& instanceFunctions()
{
    static const Table t = {
        {"vkCreateInstance", fn(CreateInstance)},
        {"vkDestroyInstance", fn(DestroyInstance)},
        {"vkEnumerateInstanceVersion", fn(EnumerateInstanceVersion)},
        {"vkEnumerateInstanceExtensionProperties", fn(EnumerateInstanceExtensionProperties)},
        {"vkEnumerateInstanceLayerProperties", fn(EnumerateInstanceLayerProperties)},
        {"vkEnumeratePhysicalDevices", fn(EnumeratePhysicalDevices)},
        {"vkEnumeratePhysicalDeviceGroups", fn(EnumeratePhysicalDeviceGroups)},
        {"vkEnumeratePhysicalDeviceGroupsKHR", fn(EnumeratePhysicalDeviceGroups)},
        {"vkCreateDevice", fn(CreateDevice)},
        {"vkEnumerateDeviceExtensionProperties", fn(EnumerateDeviceExtensionProperties)},
        {"vkEnumerateDeviceLayerProperties", fn(EnumerateDeviceLayerProperties)},
        {"vkDestroySurfaceKHR", fn(DestroySurfaceKHR)},
        {"vkCreateDebugUtilsMessengerEXT", fn(CreateDebugUtilsMessengerEXT)},
        {"vkDestroyDebugUtilsMessengerEXT", fn(Nothing)},
        {"vkSubmitDebugUtilsMessageEXT", fn(Nothing)},
    };
    return t;
}

const Table& physicalDeviceFunctions()
{
    static const Table t = {
        {"vkGetPhysicalDeviceProperties", fn(GetPhysicalDeviceProperties)},
        {"vkGetPhysicalDeviceProperties2", fn(GetPhysicalDeviceProperties2)},
        {"vkGetPhysicalDeviceProperties2KHR", fn(GetPhysicalDeviceProperties2)},
        {"vkGetPhysicalDeviceFeatures", fn(GetPhysicalDeviceFeatures)},
        {"vkGetPhysicalDeviceFeatures2", fn(GetPhysicalDeviceFeatures2)},
        {"vkGetPhysicalDeviceFeatures2KHR", fn(GetPhysicalDeviceFeatures2)},
        {"vkGetPhysicalDeviceQueueFamilyProperties", fn(GetPhysicalDeviceQueueFamilyProperties)},
        {"vkGetPhysicalDeviceQueueFamilyProperties2", fn(GetPhysicalDeviceQueueFamilyProperties2)},
        {"vkGetPhysicalDeviceQueueFamilyProperties2KHR", fn(GetPhysicalDeviceQueueFamilyProperties2)},
        {"vkGetPhysicalDeviceMemoryProperties", fn(GetPhysicalDeviceMemoryProperties)},
        {"vkGetPhysicalDeviceMemoryProperties2", fn(GetPhysicalDeviceMemoryProperties2)},
        {"vkGetPhysicalDeviceMemoryProperties2KHR", fn(GetPhysicalDeviceMemoryProperties2)},
        {"vkGetPhysicalDeviceFormatProperties", fn(GetPhysicalDeviceFormatProperties)},
        {"vkGetPhysicalDeviceFormatProperties2", fn(GetPhysicalDeviceFormatProperties2)},
        {"vkGetPhysicalDeviceFormatProperties2KHR", fn(GetPhysicalDeviceFormatProperties2)},
        {"vkGetPhysicalDeviceImageFormatProperties", fn(GetPhysicalDeviceImageFormatProperties)},
        {"vkGetPhysicalDeviceImageFormatProperties2", fn(GetPhysicalDeviceImageFormatProperties2)},
        {"vkGetPhysicalDeviceImageFormatProperties2KHR", fn(GetPhysicalDeviceImageFormatProperties2)},
        {"vkGetPhysicalDeviceSparseImageFormatProperties", fn(GetPhysicalDeviceSparseImageFormatProperties)},
        {"vkGetPhysicalDeviceSparseImageFormatProperties2", fn(GetPhysicalDeviceSparseImageFormatProperties2)},
        {"vkGetPhysicalDeviceSparseImageFormatProperties2KHR", fn(GetPhysicalDeviceSparseImageFormatProperties2)},
        {"vkGetPhysicalDeviceSurfaceSupportKHR", fn(GetPhysicalDeviceSurfaceSupportKHR)},
        {"vkGetPhysicalDeviceSurfaceCapabilitiesKHR", fn(GetPhysicalDeviceSurfaceCapabilitiesKHR)},
        {"vkGetPhysicalDeviceSurfaceFormatsKHR", fn(GetPhysicalDeviceSurfaceFormatsKHR)},
        {"vkGetPhysicalDeviceSurfacePresentModesKHR", fn(GetPhysicalDeviceSurfacePresentModesKHR)},
    };
    return t;
}

const Table& deviceFunctions()
{
    static const Table t = {
        {"vkDestroyDevice", fn(DestroyDevice)},
        {"vkGetDeviceQueue", fn(GetDeviceQueue)},
        {"vkGetDeviceQueue2", fn(GetDeviceQueue2)},
        {"vkCreateBuffer", fn(CreateBuffer)},
        {"vkDestroyBuffer", fn(DestroyBuffer)},
        {"vkCreateImage", fn(CreateImage)},
        {"vkDestroyImage", fn(DestroyImage)},
        {"vkGetBufferMemoryRequirements", fn(GetBufferMemoryRequirements)},
        {"vkGetBufferMemoryRequirements2", fn(GetBufferMemoryRequirements2)},
        {"vkGetBufferMemoryRequirements2KHR", fn(GetBufferMemoryRequirements2)},
        {"vkGetDeviceBufferMemoryRequirements", fn(GetDeviceBufferMemoryRequirements)},
        {"vkGetDeviceBufferMemoryRequirementsKHR", fn(GetDeviceBufferMemoryRequirements)},
        {"vkGetImageMemoryRequirements", fn(GetImageMemoryRequirements)},
        {"vkGetImageMemoryRequirements2", fn(GetImageMemoryRequirements2)},
        {"vkGetImageMemoryRequirements2KHR", fn(GetImageMemoryRequirements2)},
        {"vkGetDeviceImageMemoryRequirements", fn(GetDeviceImageMemoryRequirements)},
        {"vkGetDeviceImageMemoryRequirementsKHR", fn(GetDeviceImageMemoryRequirements)},
        {"vkGetImageSubresourceLayout", fn(GetImageSubresourceLayout)},
        {"vkAllocateMemory", fn(AllocateMemory)},
        {"vkFreeMemory", fn(FreeMemory)},
        {"vkMapMemory", fn(MapMemory)},
        {"vkCreateSwapchainKHR", fn(CreateSwapchainKHR)},
        {"vkDestroySwapchainKHR", fn(DestroySwapchainKHR)},
        {"vkGetSwapchainImagesKHR", fn(GetSwapchainImagesKHR)},
        {"vkAcquireNextImageKHR", fn(AcquireNextImageKHR)},
        {"vkAllocateCommandBuffers", fn(AllocateCommandBuffers)},
        {"vkFreeCommandBuffers", fn(FreeCommandBuffers)},
        {"vkAllocateDescriptorSets", fn(AllocateDescriptorSets)},
        {"vkCreateGraphicsPipelines", fn(CreatePipelines)},
        {"vkCreateComputePipelines", fn(CreatePipelines)},
        {"vkGetPipelineCacheData", fn(GetPipelineCacheData)},
        {"vkGetQueryPoolResults", fn(GetQueryPoolResults)},
        {"vkGetSemaphoreCounterValue", fn(GetSemaphoreCounterValue)},
        {"vkGetSemaphoreCounterValueKHR", fn(GetSemaphoreCounterValue)},
        {"vkGetDescriptorSetLayoutSupport", fn(GetDescriptorSetLayoutSupport)},
        {"vkGetBufferDeviceAddress", fn(GetBufferDeviceAddress)},
        {"vkGetBufferDeviceAddressKHR", fn(GetBufferDeviceAddress)},
        // Every other vkCreate* has the (device, info, allocator, out) shape.
        {"vkCreateImageView", fn(CreateHandle)},
        {"vkCreateBufferView", fn(CreateHandle)},
        {"vkCreateSampler", fn(CreateHandle)},
        {"vkCreateShaderModule", fn(CreateHandle)},
        {"vkCreatePipelineLayout", fn(CreateHandle)},
        {"vkCreatePipelineCache", fn(CreateHandle)},
        {"vkCreateDescriptorSetLayout", fn(CreateHandle)},
        {"vkCreateDescriptorPool", fn(CreateHandle)},
        {"vkCreateCommandPool", fn(CreateHandle)},
        {"vkCreateFence", fn(CreateHandle)},
        {"vkCreateSemaphore", fn(CreateHandle)},
        {"vkCreateEvent", fn(CreateHandle)},
        {"vkCreateQueryPool", fn(CreateHandle)},
        {"vkCreateRenderPass", fn(CreateHandle)},
        {"vkCreateRenderPass2", fn(CreateHandle)},
        {"vkCreateFramebuffer", fn(CreateHandle)},
        {"vkCreateSamplerYcbcrConversion", fn(CreateHandle)},
        {"vkCreateDescriptorUpdateTemplate", fn(CreateHandle)},
        {"vkCreatePrivateDataSlot", fn(CreateHandle)},
    };
    return t;
}

// Names of instance-level functions this driver doesn't have: the loader must
// see null for these (it checks which ICD implements what).
bool instanceLevel(std::string_view name)
{
    for (std::string_view prefix : {"vkGetPhysicalDevice", "vkEnumeratePhysicalDevice", "vkEnumerateInstance", "vkCreateInstance",
                                    "vkDestroyInstance", "vkEnumerateDevice", "vkCreateDevice", "vkDestroySurface", "vkGetDisplay",
                                    "vkCreateDisplay", "vkReleaseDisplay", "vkAcquireDrm", "vkGetDrm", "vkAcquireXlib",
                                    "vkGetRandROutput", "vkAcquireWinrt", "vkGetWinrt", "vkCreateDebug", "vkDestroyDebug",
                                    "vkSubmitDebug", "vkDebugReport"})
        if (name.starts_with(prefix)) return true;
    return name.starts_with("vkCreate") && (name.ends_with("SurfaceKHR") || name.ends_with("SurfaceEXT") ||
                                             name.ends_with("SurfaceNN") || name.ends_with("SurfaceMVK") ||
                                             name.ends_with("SurfaceGGP") || name.ends_with("SurfaceQNX") ||
                                             name.ends_with("SurfaceFUCHSIA"));
}

PFN_vkVoidFunction lookup(const Table& t, std::string_view name)
{
    const auto it = t.find(name);
    return it == t.end() ? nullptr : it->second;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice, const char* pName)
{
    const std::string_view name = pName;
    if (name == "vkGetDeviceProcAddr") return fn(GetDeviceProcAddr);
    if (PFN_vkVoidFunction f = lookup(deviceFunctions(), name)) return f;
    if (instanceLevel(name)) return nullptr;
    return fn(Nothing);
}

} // namespace

// --- The loader's entry points --------------------------------------------------------

VE_NULL_EXPORT VKAPI_ATTR VkResult VKAPI_CALL vk_icdNegotiateLoaderICDInterfaceVersion(uint32_t* version)
{
    *version = std::min(*version, 5u);
    return VK_SUCCESS;
}

VE_NULL_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance, const char* pName)
{
    const std::string_view name = pName;
    if (name == "vkGetInstanceProcAddr") return fn(vk_icdGetInstanceProcAddr);
    if (name == "vkGetDeviceProcAddr") return fn(GetDeviceProcAddr);
    if (PFN_vkVoidFunction f = lookup(instanceFunctions(), name)) return f;
    if (PFN_vkVoidFunction f = lookup(physicalDeviceFunctions(), name)) return f;
    if (instanceLevel(name)) return nullptr; // (e.g. vkCreateHeadlessSurfaceEXT: the loader makes the surface)
    return GetDeviceProcAddr(VK_NULL_HANDLE, pName);
}

VE_NULL_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetPhysicalDeviceProcAddr(VkInstance, const char* pName)
{
    return lookup(physicalDeviceFunctions(), pName);
}
