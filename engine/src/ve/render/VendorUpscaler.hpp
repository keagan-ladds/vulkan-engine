#pragma once

// =============================================================================
// VendorUpscaler - what the renderer needs from a GPU vendor's temporal
// upscaler (NVIDIA DLSS, AMD FSR, Intel XeSS; RendererSettings::upscaler and
// docs/01-architecture.md, "Upscaling"). The Renderer owns one of each, starts
// the selected one on first use and falls back to its own temporal upscaling
// when it's unavailable (not compiled in, runtime library missing, GPU or
// driver unsupported). UpscalePass feeds it the jittered scene, depth and
// motion each frame. The vendor SDKs stay inside the .cpp files.
// =============================================================================

#include "ve/gfx/Device.hpp"
#include "ve/gfx/Vk.hpp"
#include "ve/render/RendererSettings.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <filesystem>
#include <string>

namespace ve {

/// An image a vendor upscaler reads or writes (in the layout UpscaleInputs says).
struct UpscaleImage {
    VkImage image = VK_NULL_HANDLE;    ///< The image.
    VkImageView view = VK_NULL_HANDLE; ///< A view of mip 0, layer 0.
    VkFormat format = VK_FORMAT_UNDEFINED; ///< Its format.
    VkExtent2D extent{};               ///< Its size in pixels.
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT; ///< DEPTH for the depth buffer.
};

/// What one upscale needs.
struct UpscaleInputs {
    UpscaleImage color;  ///< The jittered HDR scene (render size), SHADER_READ_ONLY_OPTIMAL.
    UpscaleImage depth;  ///< Reversed-Z depth (render size; 1 near, 0 far), SHADER_READ_ONLY_OPTIMAL.
    UpscaleImage motion; ///< RG16F motion (render size; last frame's UV minus this frame's), SHADER_READ_ONLY_OPTIMAL.
    UpscaleImage output; ///< Output (output size, storage usage), GENERAL.
    /// Where this frame's sample sits in its pixel, in render pixels (x right,
    /// y down, -0.5..0.5): the projection jitter.
    glm::vec2 jitter{0.0f};
    bool reset = false;      ///< Drop the history (first frame, after a gap or a cut).
    UpscaleQuality quality = UpscaleQuality::Quality; ///< The mode (vendor state is recreated when it changes).
    uint32_t preset = 0;     ///< DLSS: NGX render preset hint (0 = default, 10..13 = J..M; with rayReconstruction 4..6 = D..F).
    float sharpness = 0.0f;  ///< FSR: RCAS sharpening 0..1 (0 = off).
    float frameTimeMs = 16.7f; ///< Time since the last frame in milliseconds (FSR).
    float cameraNear = 0.1f; ///< Camera near plane in metres (FSR).
    float cameraFar = 1000.0f; ///< Camera far plane in metres (FSR).
    float fovY = 1.0f;       ///< Vertical field of view in radians (FSR).

    // --- DLSS Ray Reconstruction (supportsRayReconstruction(); Renderer::rayReconstructionActive()) ---
    /// Denoise as well as upscale: `color` holds the ray-traced effects' raw,
    /// unaccumulated signal, and the guides below are set.
    bool rayReconstruction = false;
    UpscaleImage diffuseAlbedo;  ///< Diffuse albedo guide (render size, linear rgb), SHADER_READ_ONLY_OPTIMAL.
    UpscaleImage specularAlbedo; ///< Specular albedo guide (render size; F0 * A + B of the environment BRDF), SHADER_READ_ONLY_OPTIMAL.
    UpscaleImage normals;        ///< World normal xyz + roughness w (0..1; all 0 for the sky), SHADER_READ_ONLY_OPTIMAL.
    /// Metres from each surface to what it reflects (render size; 65504 = the sky, 0 = no reflection traced),
    /// SHADER_READ_ONLY_OPTIMAL. A null view: not available, reflections then move with their surface.
    UpscaleImage specularHitDistance;
    /// The scene before transparent things (particles, glass, water) were drawn over it (render size and format of
    /// `color`), SHADER_READ_ONLY_OPTIMAL. A null view: not available, thin transparent things then smear more.
    UpscaleImage colorBeforeTransparency;
    glm::mat4 worldToView{1.0f}; ///< This frame's view matrix.
    glm::mat4 viewToClip{1.0f};  ///< This frame's projection (reversed Z, unjittered).
};

/// A vendor upscaler (see the top of this file).
class VendorUpscaler {
public:
    virtual ~VendorUpscaler() = default;

    /// "DLSS", "FSR", "XeSS".
    virtual const char* name() const = 0;
    /// Starts it on `device` and checks it runs here; false (with status()
    /// saying why) if not.
    /// @param libraryDir where to look for its runtime library first (next to the executable)
    virtual bool init(Device& device, const RendererSettings& settings, const std::filesystem::path& libraryDir) = 0;
    /// Releases everything (the GPU must be idle).
    virtual void shutdown() = 0;
    /// Whether init() succeeded: evaluate() can run.
    virtual bool available() const = 0;
    /// Human-readable state ("FSR ready", or why it isn't available).
    virtual const std::string& status() const = 0;
    /// The size to render at for an `output`-sized image in `quality` mode
    /// (the vendor's when it's running, else scaledExtent()).
    virtual VkExtent2D renderExtent(VkExtent2D output, UpscaleQuality quality) const { return scaledExtent(output, quality); }
    /// Records the upscale into `cmd`, (re)creating vendor state when sizes or
    /// the mode changed. False if it failed (logged once).
    virtual bool evaluate(VkCommandBuffer cmd, const UpscaleInputs& in) = 0;
    /// Whether it can also denoise ray-traced effects (DLSS Ray Reconstruction
    /// on a GPU and driver that have it); evaluate() then honours
    /// UpscaleInputs::rayReconstruction.
    virtual bool supportsRayReconstruction() const { return false; }

    /// The usual render size per axis for `quality`: Native 1, Quality 0.667,
    /// Balanced 0.58, Performance 0.5, Ultra Performance 0.333.
    static float defaultScale(UpscaleQuality quality)
    {
        switch (quality) {
        case UpscaleQuality::Native: return 1.0f;
        case UpscaleQuality::Quality: return 0.667f;
        case UpscaleQuality::Balanced: return 0.58f;
        case UpscaleQuality::Performance: return 0.5f;
        case UpscaleQuality::UltraPerformance: return 0.333f;
        }
        return 1.0f;
    }
    /// `output` scaled by defaultScale(quality) (at least 1x1).
    static VkExtent2D scaledExtent(VkExtent2D output, UpscaleQuality quality)
    {
        const float s = defaultScale(quality);
        auto axis = [s](uint32_t v) { return std::max(1u, uint32_t(float(v) * s + 0.5f)); };
        return {axis(output.width), axis(output.height)};
    }
};

} // namespace ve
