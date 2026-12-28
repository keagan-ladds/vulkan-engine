#pragma once

// =============================================================================
// Dlss - NVIDIA DLSS Super Resolution through the NGX SDK
// (RendererSettings::upscaler = Upscaler::Dlss; docs/01-architecture.md,
// "Upscaling"), and DLSS Ray Reconstruction (RendererSettings::
// dlssRayReconstruction: one network that denoises the ray-traced effects and
// upscales, in place of their own temporal accumulation).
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

private:
    struct State;
    std::unique_ptr<State> m;
};

} // namespace ve
