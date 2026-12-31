#pragma once

// =============================================================================
// Device - owns the long-lived Vulkan objects and provides resource helpers.
//
//   instance, debug messenger, surface, physical device, logical device,
//   graphics(+present) queue, VMA allocator, immediate-submit context,
//   deferred deletion queue.
//
// Deferred deletion: the CPU runs up to kFramesInFlight frames ahead of the
// GPU, so a resource released on the CPU may still be in use by the GPU.
// deferDestroy() queues the destruction and runs it kFramesInFlight frames
// later, when it's guaranteed to be finished with.
// =============================================================================

#include "ve/gfx/Resources.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace ve {

class Window;

/// Optional GPU features the device was created with (Device::features()).
struct DeviceFeatures {
    bool samplerAnisotropy = false;  ///< Anisotropic filtering is available.
    /// The device is a CPU implementation of Vulkan (lavapipe, SwiftShader:
    /// headless captures, CI). See RendererSettings::softwareAnisotropy.
    bool softwareRasterizer = false;
    float maxAnisotropy = 1.0f;  ///< Highest anisotropy level supported.
    bool depthClamp = false;  ///< Depth clamping (shadow casters behind the near plane).
    bool fillModeNonSolid = false;  ///< Wireframe rendering.
    /// Tessellation shaders (ShaderDesc::tessControl / tessEvaluation; every
    /// desktop GPU). Without it such shaders draw their plain triangles.
    bool tessellation = false;
    /// BC1-7 block-compressed textures (every desktop GPU): cooked textures use
    /// BC4 / BC5 / BC7. Without it the asset manager loads the source images.
    bool textureCompressionBC = false;
    /// Hardware ray tracing through ray queries (VK_KHR_acceleration_structure
    /// + VK_KHR_ray_query + buffer device addresses): RTX / RDNA2 / Arc and
    /// newer. Off when the GPU lacks it or the env var VE_RAY_TRACING=0.
    bool rayTracing = false;
    /// Opacity micromaps (VK_EXT_opacity_micromap): the holes in leaves and
    /// fences built into ray tracing geometry, so rays pass them without a
    /// shader looking. RTX 40 series and newer in hardware. Off without
    /// rayTracing or with the env var VE_OPACITY_MICROMAPS=0.
    bool opacityMicromaps = false;
    /// NVIDIA Reflex through Vulkan (VK_NV_low_latency2 and present ids): see render/Latency.hpp. Off with the env var VE_REFLEX=0.
    bool reflex = false;
    /// Ray tracing: required alignment of acceleration-structure scratch
    /// memory, in bytes (0 without ray tracing).
    uint32_t asScratchAlignment = 0;
};

/// Entry points of VK_KHR_acceleration_structure (not exported by the Vulkan
/// loader, so fetched with vkGetDeviceProcAddr). All null without ray tracing.
struct RayTracingFunctions {
    PFN_vkCreateAccelerationStructureKHR createAccelerationStructure = nullptr;  ///< vkCreateAccelerationStructureKHR
    PFN_vkDestroyAccelerationStructureKHR destroyAccelerationStructure = nullptr;  ///< vkDestroyAccelerationStructureKHR
    PFN_vkGetAccelerationStructureBuildSizesKHR getBuildSizes = nullptr;  ///< vkGetAccelerationStructureBuildSizesKHR
    PFN_vkGetAccelerationStructureDeviceAddressKHR getDeviceAddress = nullptr;  ///< vkGetAccelerationStructureDeviceAddressKHR
    PFN_vkCmdBuildAccelerationStructuresKHR cmdBuild = nullptr;  ///< vkCmdBuildAccelerationStructuresKHR
    PFN_vkCmdWriteAccelerationStructuresPropertiesKHR cmdWriteProperties = nullptr;  ///< vkCmdWriteAccelerationStructuresPropertiesKHR (compacted sizes)
    PFN_vkCmdCopyAccelerationStructureKHR cmdCopy = nullptr;  ///< vkCmdCopyAccelerationStructureKHR (compaction)
    // Null unless DeviceFeatures::opacityMicromaps:
    PFN_vkCreateMicromapEXT createMicromap = nullptr;  ///< vkCreateMicromapEXT
    PFN_vkDestroyMicromapEXT destroyMicromap = nullptr;  ///< vkDestroyMicromapEXT
    PFN_vkGetMicromapBuildSizesEXT getMicromapSizes = nullptr;  ///< vkGetMicromapBuildSizesEXT
    PFN_vkCmdBuildMicromapsEXT cmdBuildMicromaps = nullptr;  ///< vkCmdBuildMicromapsEXT
};

/// Fills mips 1..n of `image` by successive half-size blits of mip 0 (which is
/// in `mip0Layout`, last written at mip0Stage/mip0Access); leaves every level
/// READ_ONLY_OPTIMAL.
void recordMipChain(VkCommandBuffer cmd, const Image& image, VkImageLayout mip0Layout, VkPipelineStageFlags2 mip0Stage,
                    VkAccessFlags2 mip0Access);

/// Extensions Device::init enables where the loader / GPU has them, on top of
/// what the engine always needs (e.g. what NVIDIA NGX / DLSS asks for). A
/// missing one is skipped; Device::hasExtension() tells which were enabled.
struct DeviceOptionalExtensions {
    std::vector<std::string> instance; ///< Instance extension names.
    std::vector<std::string> device;   ///< Device extension names.
    /// Also enable the bufferDeviceAddress feature (when supported).
    bool bufferDeviceAddress = false;
    /// Enable hardware ray tracing when the GPU has it (false: never, as with
    /// VE_RAY_TRACING=0). RendererSettings::rayTracing at startup sets it.
    bool rayTracing = true;
    /// Called once the GPU is picked, just before the device is created (Intel
    /// XeSS asks its SDK here): may add device extension names (enabled when
    /// available) and patch the feature chain `*features` (a
    /// VkPhysicalDeviceFeatures2 with the engine's 1.1-1.3 feature structs
    /// chained) or chain more feature structs onto it. Empty = nothing.
    std::function<void(VkInstance instance, VkPhysicalDevice gpu, std::vector<std::string>& deviceExtensions, void** features)>
        beforeDeviceCreate;
};

/// The Vulkan instance, physical / logical device, queue and memory
/// allocator (VMA), plus deferred destruction and uploads. Owned by the Renderer.
class Device {
public:
    /// Frames the CPU may record ahead of the GPU (per-frame resources are doubled).
    static constexpr uint32_t kFramesInFlight = 2;

    Device() = default;
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    using OptionalExtensions = DeviceOptionalExtensions; ///< see DeviceOptionalExtensions

    /// Creates the instance (with validation layers if asked), picks a GPU, creates the device.
    /// @param optional extensions enabled only if available (see OptionalExtensions)
    void init(const Window& window, bool enableValidation, const OptionalExtensions& optional = {});
    /// Whether instance or device extension `name` was enabled.
    bool hasExtension(const std::string& name) const;
    /// Destroys everything (the GPU must be idle).
    void shutdown();

    // --- Handles ---------------------------------------------------------------
    /// The Vulkan instance.
    VkInstance instance() const { return m_instance; }
    /// The GPU in use.
    VkPhysicalDevice physicalDevice() const { return m_physicalDevice; }
    /// The logical device.
    VkDevice handle() const { return m_device; }
    /// The window's surface.
    VkSurfaceKHR surface() const { return m_surface; }
    /// The graphics (and present) queue.
    VkQueue graphicsQueue() const { return m_graphicsQueue; }
    /// A second queue of the same family, for a thread that presents while the
    /// main one submits (render/FramePresenter.hpp); null if the GPU has only one.
    VkQueue presentQueue() const { return m_presentQueue; }
    /// Its queue family index.
    uint32_t graphicsFamily() const { return m_graphicsFamily; }
    /// The VMA allocator.
    VmaAllocator allocator() const { return m_allocator; }
    /// The GPU's properties and limits.
    const VkPhysicalDeviceProperties& properties() const { return m_properties; }
    /// The optional features enabled.
    const DeviceFeatures& features() const { return m_features; }
    /// Ray tracing entry points (all null unless features().rayTracing).
    const RayTracingFunctions& rt() const { return m_rt; }
    /// GPU address of a buffer created with VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT
    /// (vertex and index buffers get it automatically when ray tracing is on).
    VkDeviceAddress bufferAddress(VkBuffer buffer) const;
    /// Whether validation layers are on.
    bool validationEnabled() const { return m_validation; }
    /// How many errors the validation layers have reported since the program
    /// started (always 0 while they are off). The layers stop repeating a
    /// message after ten reports of it, so this says whether, not how often.
    static uint32_t validationErrors();
    /// Shared by every pipeline (see setPipelineCache in Pipeline.hpp); loaded
    /// from / saved to "pipeline_cache.bin" next to the executable.
    VkPipelineCache pipelineCache() const { return m_pipelineCache; }
    /// Writes the pipeline cache to disk now (shutdown() does so too): after
    /// slow compiles, so they aren't lost if the process is killed or crashes.
    /// Can take a fraction of a second (the file reaches 100 MB and more).
    /// Any thread, one call at a time, never while shutdown() runs. I/O
    /// errors are ignored: the next start just compiles more.
    void savePipelineCache();

    // --- Frame bookkeeping (called by the Renderer) ------------------------------
    /// After the CPU waited for frame `frameNumber - kFramesInFlight`, call this
    /// to run deletions that are now safe.
    void collectGarbage(uint64_t frameNumber);
    /// Runs `fn` once the GPU can no longer use what it destroys (kFramesInFlight frames later).
    void deferDestroy(std::function<void()> fn);
    /// Runs every pending deletion now (GPU must be idle).
    void flushDeletions();
    /// Called first by every waitIdle(): whoever uses a queue from another
    /// thread stops there (Vulkan wants all queues still). Empty = nothing.
    std::function<void()> beforeWaitIdle;
    /// Waits until the GPU is idle (slow: shutdown, resizes).
    void waitIdle() const;

    // --- Resources ---------------------------------------------------------------
    /// Creates a buffer. With ray tracing on, vertex and index buffers also get
    /// SHADER_DEVICE_ADDRESS + ACCELERATION_STRUCTURE_BUILD_INPUT usage (so
    /// meshes can go into acceleration structures and be read by hit shading).
    /// @param memory where it lives (GPU only, CPU-visible for uploads / readback...).
    /// @param debugName shown in validation messages and GPU debuggers.
    Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, MemoryUsage memory,
                        const char* debugName = nullptr);
    /// Destroys a buffer now (only when the GPU no longer uses it; else deferDestroy).
    void destroyBuffer(Buffer& buffer);
    /// What the GPU wrote into a MemoryUsage::GpuToCpu buffer. Call it once the frame that wrote it has finished.
    /// @return buffer.mapped, with the CPU's caches brought up to date
    const void* readBack(const Buffer& buffer) const;

    /// Creates an image (and its default view) from `desc`.
    Image createImage(const ImageDesc& desc);
    /// Destroys an image now (only when the GPU no longer uses it; else deferDestroy).
    void destroyImage(Image& image);
    /// Creates a view of part of an image (mips, layers, swizzle); the caller destroys it.
    VkImageView createImageView(VkImage image, VkFormat format, VkImageViewType type,
                                VkImageAspectFlags aspect, uint32_t baseMip, uint32_t mipCount,
                                uint32_t baseLayer, uint32_t layerCount, VkComponentMapping swizzle = {}) const;

    /// Asynchronous buffer uploads. The data is copied into staging memory right
    /// away (the caller may free it on return); the GPU copy is recorded at the
    /// start of the next frame's command buffer (flushUploads), or into the next
    /// immediateSubmit if that comes first, so it lands before any later use on
    /// the queue without stalling the CPU. The destination must stay alive until
    /// then: destroyBuffer() drops copies into a buffer destroyed before they
    /// were recorded, and a buffer released with deferDestroy() is kept alive
    /// until the frame that flushed its copies has finished.
    struct BufferUpload {
        const Buffer* dst = nullptr;  ///< The buffer to write.
        const void* data = nullptr;  ///< The bytes (copied right away).
        VkDeviceSize size = 0;  ///< How many bytes.
        VkDeviceSize dstOffset = 0;  ///< Where in the buffer.
    };
    /// Queues one upload (see above).
    void uploadBuffer(const Buffer& dst, const void* data, VkDeviceSize size, VkDeviceSize dstOffset = 0);
    /// Queues several uploads (see above).
    void uploadBuffers(std::span<const BufferUpload> uploads);
    /// Same, but blocks until the data is on the GPU (one immediateSubmit), for
    /// code that reads it outside a frame without an immediateSubmit of its own.
    void uploadBuffersNow(std::span<const BufferUpload> uploads);
    /// Renderer: records every queued buffer copy into the frame's command
    /// buffer, between barriers against earlier GPU use of the destinations and
    /// later reads of the new data. Call right after vkBeginCommandBuffer.
    void flushUploads(VkCommandBuffer cmd);
    /// Uploads pixel data into mip 0 of all layers (tightly packed, layer after
    /// layer), optionally generates the remaining mips with linear blits, and
    /// leaves the image in VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL.
    void uploadImage(const Image& image, const void* pixels, VkDeviceSize size, bool generateMips);
    /// Uploads every mip level of a 2D image from one buffer (levelOffsets[i] =
    /// where level i starts; any format, block-compressed included), then
    /// leaves it READ_ONLY_OPTIMAL. For prebuilt mip chains (cooked textures).
    void uploadImageLevels(const Image& image, const void* data, VkDeviceSize size, std::span<const VkDeviceSize> levelOffsets);

    /// Records commands with `fn`, submits them and waits for completion.
    /// Convenient for one-off uploads at load time; never use it per frame.
    /// Queued buffer uploads are recorded first, so `fn` may use their data.
    void immediateSubmit(const std::function<void(VkCommandBuffer)>& fn);

    /// Attaches a readable name to a Vulkan object (shows up in validation
    /// messages and in RenderDoc). No-op when validation is off.
    void setDebugName(VkObjectType type, uint64_t handle, const char* name) const;

private:
    void createInstance(const Window& window, const std::vector<std::string>& optional);
    void pickPhysicalDevice();
    void createLogicalDevice(const OptionalExtensions& optional);
    void createAllocator();
    void createPipelineCache();

    bool m_validation = false;
    std::vector<std::string> m_extensions; ///< enabled instance + device extensions
    VkInstance m_instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_debugMessenger = VK_NULL_HANDLE;
    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties m_properties{};
    DeviceFeatures m_features{};
    RayTracingFunctions m_rt{};
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_graphicsQueue = VK_NULL_HANDLE;
    VkQueue m_presentQueue = VK_NULL_HANDLE;
    uint32_t m_graphicsQueues = 1; ///< queues its family has
    uint32_t m_graphicsFamily = UINT32_MAX;
    VmaAllocator m_allocator = nullptr;

    VkCommandPool m_uploadPool = VK_NULL_HANDLE;
    VkFence m_uploadFence = VK_NULL_HANDLE;
    VkPipelineCache m_pipelineCache = VK_NULL_HANDLE;

    // --- Asynchronous uploads (see uploadBuffers) ---------------------------------
    /// Staging memory comes in blocks: the open block takes the uploads until the
    /// next flush; the flush retires it, tagged with the frame whose command
    /// buffer copies from it, and it's reused once that frame's fence has passed
    /// (collectGarbage, same rule as deferred deletion): in effect one block per
    /// frame in flight, grown on demand.
    struct PendingCopy {
        VkBuffer src; ///< VK_NULL_HANDLE: the open staging block (it may still be regrown)
        VkDeviceSize srcOffset;
        VkBuffer dst;
        VkDeviceSize dstOffset;
        VkDeviceSize size;
    };
    struct RetiredStaging {
        uint64_t frame;
        Buffer buffer;
    };
    VkDeviceSize allocateStaging(VkDeviceSize size); ///< offset in the open block
    /// Records the queued copies between their barriers; false if there were none.
    bool recordPendingCopies(VkCommandBuffer cmd);
    void recycleStaging(Buffer buffer);

    Buffer m_staging; ///< the open block
    VkDeviceSize m_stagingUsed = 0;
    std::vector<Buffer> m_stagingFree;
    std::deque<RetiredStaging> m_stagingRetired;
    std::vector<Buffer> m_dedicatedStaging; ///< very large uploads, released after their flush
    std::vector<PendingCopy> m_pendingCopies;

    struct PendingDeletion {
        uint64_t frame;
        std::function<void()> fn;
    };
    std::deque<PendingDeletion> m_deletions;
    uint64_t m_currentFrame = 0;

    PFN_vkSetDebugUtilsObjectNameEXT m_setObjectName = nullptr;
};

} // namespace ve
