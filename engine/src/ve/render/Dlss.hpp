#pragma once

// =============================================================================
// Dlss - NVIDIA DLSS Super Resolution through the NGX SDK
// (RendererSettings::upscaler = Upscaler::Dlss; docs/01-architecture.md,
// "Upscaling"), and DLSS Ray Reconstruction (RendererSettings::
// dlssRayReconstruction: one network that denoises the ray-traced effects and
// upscales, in place of their own temporal accumulation), and DLSS Frame
// Generation (RendererSettings::frameGeneration: frames made up between the
// rendered ones; FramePresenter shows them).
//
// The SDK isn't redistributed with the engine: configure with
// -DVE_DLSS_SDK_DIR=<path to NVIDIA's DLSS repository> to compile it in
// (VE_HAS_DLSS). Without it, or on a GPU / driver without DLSS, available() is
// false and the renderer falls back to temporal upscaling. The NGX headers stay
// in Dlss.cpp; nothing here needs them.
// =============================================================================

#include "ve/render/VendorUpscaler.hpp"

#include <memory>

namespace ve {

/// What DLSS needs to make up one frame between the last rendered frame and this one.
struct FrameGenerationInputs {
    UpscaleImage frame;    ///< The finished frame as it goes to the display (UNORM view), SHADER_READ_ONLY_OPTIMAL.
    UpscaleImage hudless;  ///< The same before the interface was drawn over it, SHADER_READ_ONLY_OPTIMAL.
    UpscaleImage depth;    ///< Reversed-Z depth (render size), SHADER_READ_ONLY_OPTIMAL.
    UpscaleImage motion;   ///< RG16F motion (render size; last frame's UV minus this frame's), SHADER_READ_ONLY_OPTIMAL.
    UpscaleImage output;   ///< The made-up frame (frame's size and format, storage usage), GENERAL.
    bool hdr = false;      ///< The images hold an HDR10 signal (Rec.2020, PQ) instead of sRGB.
    uint32_t count = 1;    ///< Frames made up between the two, 1..maxGeneratedFrames().
    uint32_t index = 1;    ///< Which of them this is, 1..count, in time order. Ask for all, in order.
    glm::vec2 jitter{0.0f}; ///< As UpscaleInputs::jitter.
    glm::mat4 viewToClip{1.0f};     ///< This frame's projection (reversed Z, unjittered).
    glm::mat4 clipToPrevClip{1.0f}; ///< From this frame's clip space to the last one's (unjittered).
    glm::vec3 position{0.0f};       ///< The camera's position (world).
    glm::vec3 up{0.0f, 1.0f, 0.0f}; ///< Its up direction (world, unit).
    glm::vec3 right{1.0f, 0.0f, 0.0f};    ///< Its right direction (world, unit).
    glm::vec3 forward{0.0f, 0.0f, -1.0f}; ///< Its view direction (world, unit).
    float nearPlane = 0.1f;    ///< Near plane (m).
    float farPlane = 1000.0f;  ///< Far plane (m).
    float fovY = 1.0f;         ///< Vertical field of view (radians).
    float aspect = 1.0f;       ///< Width / height.
    bool reset = false;        ///< The last frame has nothing to do with this one (a cut, a gap).
};

/// DLSS Super Resolution (see the top of this file). Owned by the Renderer.
class Dlss : public VendorUpscaler {
public:
    Dlss();
    ~Dlss() override;
    Dlss(const Dlss&) = delete;
    Dlss& operator=(const Dlss&) = delete;

    using ImageRef = UpscaleImage; ///< (older name)
    using Inputs = UpscaleInputs;  ///< (older name)

    /// Whether the engine was built with the DLSS SDK (VE_DLSS_SDK_DIR).
    static bool compiledIn();
    /// The Vulkan instance / device extensions NGX needs, to pass to
    /// Device::init (empty when not compiled in). Call before the device exists.
    static Device::OptionalExtensions requiredExtensions();

    const char* name() const override { return "DLSS"; }
    /// Starts NGX with settings.dlssProjectId (see the overload below).
    bool init(Device& device, const RendererSettings& settings, const std::filesystem::path& libraryDir) override;
    /// Initializes NGX on `device` and checks that DLSS runs on this GPU and
    /// driver; false (with status() saying why) if not.
    /// @param projectId NGX project id (RendererSettings::dlssProjectId; empty = the engine's)
    /// @param libraryDir where to look for the DLSS runtime library first (next to the executable)
    bool init(Device& device, const std::string& projectId, const std::filesystem::path& libraryDir);
    /// Releases the feature and shuts NGX down (the GPU must be idle).
    void shutdown() override;
    bool available() const override;
    const std::string& status() const override;
    /// NGX's optimal size when available, else scaledExtent().
    VkExtent2D renderExtent(VkExtent2D output, UpscaleQuality quality) const override;
    /// Records the upscale into `cmd`, (re)creating the DLSS feature when the
    /// sizes, mode or preset changed. False if it failed (logged once).
    /// With UpscaleInputs::rayReconstruction (and supportsRayReconstruction())
    /// it runs Ray Reconstruction instead (its own feature, recreated likewise).
    bool evaluate(VkCommandBuffer cmd, const UpscaleInputs& in) override;
    /// Whether NGX reports Ray Reconstruction on this GPU and driver (its runtime
    /// library, nvngx_dlssd, next to the executable).
    bool supportsRayReconstruction() const override;
    /// Why Ray Reconstruction is or isn't available.
    const std::string& rayReconstructionStatus() const;
    /// The most frames Frame Generation can make up between two rendered ones here: 1 on
    /// an RTX 40, 3 or more on an RTX 50, 0 where it doesn't run (needs init(); its runtime
    /// library is nvngx_dlssg, next to the executable).
    uint32_t maxGeneratedFrames() const;
    /// Why Frame Generation is or isn't available.
    const std::string& frameGenerationStatus() const;
    /// Records making up one frame into `cmd`, (re)creating the feature when
    /// sizes or formats changed (the GPU must then be done with the frames before).
    /// False if it failed (logged once): don't show that frame.
    bool generateFrame(VkCommandBuffer cmd, const FrameGenerationInputs& in);
    /// Frees Frame Generation's memory (GPU idle); the next generateFrame() starts it again.
    void releaseFrameGeneration();

private:
    struct State;
    std::unique_ptr<State> m;
};

} // namespace ve
