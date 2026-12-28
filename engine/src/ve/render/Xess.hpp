#pragma once

// =============================================================================
// Xess - Intel XeSS Super Resolution (XeSS 2) through the XeSS SDK
// (RendererSettings::upscaler = Upscaler::Xess; docs/01-architecture.md,
// "Upscaling"). Runs on any GPU with shader model 6.4-class features (Intel
// Arc fastest, through its XMX units).
//
// The SDK isn't redistributed with the engine: configure with
// -DVE_XESS_SDK_DIR=<Intel XeSS SDK> to compile it in (VE_HAS_XESS); the
// build copies its runtime (libxess.dll, Windows only) next to the
// executable. The runtime is loaded before the Vulkan device is created
// (requiredExtensions()), so the device gets the extensions and features XeSS
// asks for. Without the SDK or the runtime, available() is false and the
// renderer upscales with temporal AA.
// =============================================================================

#include "ve/render/VendorUpscaler.hpp"

#include <memory>

namespace ve {

/// Intel XeSS Super Resolution (see the top of this file). Owned by the Renderer.
class Xess : public VendorUpscaler {
public:
    Xess();
    ~Xess() override;
    Xess(const Xess&) = delete;
    Xess& operator=(const Xess&) = delete;

    /// Whether the engine was built with the XeSS SDK's headers (VE_XESS_SDK_DIR).
    static bool compiledIn();
    /// Loads the XeSS runtime (from `libraryDir`, else the system search path)
    /// and returns the instance extensions plus a hook adding the device
    /// extensions / features it needs, to pass to Device::init. Empty when
    /// not compiled in or the runtime isn't there.
    static Device::OptionalExtensions requiredExtensions(const std::filesystem::path& libraryDir);

    const char* name() const override { return "XeSS"; }
    /// Creates the XeSS context on `device` (the runtime loaded by
    /// requiredExtensions(), else now: then the device may lack what XeSS needs).
    bool init(Device& device, const RendererSettings& settings, const std::filesystem::path& libraryDir) override;
    void shutdown() override;
    bool available() const override;
    const std::string& status() const override;
    /// XeSS's optimal size for the mode when it's running, else scaledExtent().
    VkExtent2D renderExtent(VkExtent2D output, UpscaleQuality quality) const override;
    bool evaluate(VkCommandBuffer cmd, const UpscaleInputs& in) override;

private:
    struct State;
    std::unique_ptr<State> m;
};

} // namespace ve
