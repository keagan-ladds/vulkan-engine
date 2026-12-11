#pragma once

// =============================================================================
// Fsr - AMD FSR upscaling (FSR 3.1 and newer; FSR 4 where the GPU has it)
// through the AMD FSR SDK's API (RendererSettings::upscaler = Upscaler::Fsr;
// docs/01-architecture.md, "Upscaling"). Runs on any vendor's GPU.
//
// The SDK isn't redistributed with the engine: configure with
// -DVE_FSR_SDK_DIR=<AMD FSR SDK (FidelityFX-SDK) checkout> to compile it in
// (VE_HAS_FSR); the build copies its signed runtime (amd_fidelityfx_loader_vk
// + amd_fidelityfx_upscaler_vk .dll, Windows only) next to the executable,
// where it is loaded at startup of the feature. Without the SDK or the
// runtime, available() is false and the renderer upscales with temporal AA.
// =============================================================================

#include "ve/render/VendorUpscaler.hpp"

#include <memory>

namespace ve {

/// AMD FSR upscaling (see the top of this file). Owned by the Renderer.
class Fsr : public VendorUpscaler {
public:
    Fsr();
    ~Fsr() override;
    Fsr(const Fsr&) = delete;
    Fsr& operator=(const Fsr&) = delete;

    /// Whether the engine was built with the FSR SDK's headers (VE_FSR_SDK_DIR).
    static bool compiledIn();

    const char* name() const override { return "FSR"; }
    /// Loads the FSR runtime (from `libraryDir`, else the system search path)
    /// and creates nothing yet: the upscale context is made on first evaluate().
    bool init(Device& device, const RendererSettings& settings, const std::filesystem::path& libraryDir) override;
    void shutdown() override;
    bool available() const override;
    const std::string& status() const override;
    /// FSR's size for the mode when it's running, else scaledExtent().
    VkExtent2D renderExtent(VkExtent2D output, UpscaleQuality quality) const override;
    bool evaluate(VkCommandBuffer cmd, const UpscaleInputs& in) override;

private:
    struct State;
    std::unique_ptr<State> m;
};

} // namespace ve
