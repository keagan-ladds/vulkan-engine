#pragma once

// =============================================================================
// Dlss - NVIDIA DLSS Super Resolution through the NGX SDK
// (RendererSettings::upscaler = Upscaler::Dlss; docs/01-architecture.md,
// "Upscaling").
//
// The SDK isn't redistributed with the engine: configure with
// -DVE_DLSS_SDK_DIR=<path to NVIDIA's DLSS repository> to compile it in
// (VE_HAS_DLSS). Without it, or on a GPU / driver without DLSS, available() is
// false and the renderer falls back to temporal upscaling. The NGX headers stay
// in Dlss.cpp; nothing here needs them.
// =============================================================================

#include "ve/gfx/Device.hpp"
#include "ve/gfx/Vk.hpp"
#include "ve/render/RendererSettings.hpp"

#include <glm/glm.hpp>

#include <filesystem>
#include <memory>
#include <string>

namespace ve {

/// DLSS Super Resolution (see the top of this file). Owned by the Renderer.
class Dlss {
public:
    Dlss();
    ~Dlss();
    Dlss(const Dlss&) = delete;
    Dlss& operator=(const Dlss&) = delete;

    /// Whether the engine was built with the DLSS SDK (VE_DLSS_SDK_DIR).
    static bool compiledIn();
    /// The Vulkan instance / device extensions NGX needs, to pass to
    /// Device::init (empty when not compiled in). Call before the device exists.
    static Device::OptionalExtensions requiredExtensions();
    /// The render size per axis as a fraction of the output for `quality`
    /// when NGX can't be asked (DLAA 1, Quality 0.667, Balanced 0.58,
    /// Performance 0.5, Ultra Performance 0.333).
    static float defaultScale(DlssQuality quality);

    /// Initializes NGX on `device` and checks that DLSS runs on this GPU and
    /// driver; false (with status() saying why) if not.
    /// @param projectId NGX project id (RendererSettings::dlssProjectId; empty = the engine's)
    /// @param libraryDir where to look for the DLSS runtime library first (next to the executable)
    bool init(Device& device, const std::string& projectId, const std::filesystem::path& libraryDir);
    /// Releases the feature and shuts NGX down (the GPU must be idle).
    void shutdown();
    /// Whether init() succeeded: DLSS can be evaluated.
    bool available() const;
    /// Human-readable state ("DLSS ready", or why it isn't available).
    const std::string& status() const;

    /// The size to render at for an `output`-sized image in `quality` mode
    /// (NGX's optimal size when available, else defaultScale()).
    VkExtent2D renderExtent(VkExtent2D output, DlssQuality quality) const;

    /// An image DLSS reads or writes (in the layout evaluate() documents).
    struct ImageRef {
        VkImage image = VK_NULL_HANDLE;   ///< The image.
        VkImageView view = VK_NULL_HANDLE; ///< A view of mip 0, layer 0.
        VkFormat format = VK_FORMAT_UNDEFINED; ///< Its format.
        VkExtent2D extent{};              ///< Its size in pixels.
        VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT; ///< DEPTH for the depth buffer.
    };
    /// What one evaluation needs.
    struct Inputs {
        ImageRef color;  ///< The jittered HDR scene (render size), SHADER_READ_ONLY_OPTIMAL.
        ImageRef depth;  ///< Reversed-Z depth (render size), SHADER_READ_ONLY_OPTIMAL.
        ImageRef motion; ///< RG16F motion (render size; last frame's UV minus this frame's), SHADER_READ_ONLY_OPTIMAL.
        ImageRef output; ///< Output (output size, storage usage), GENERAL.
        /// Where this frame's sample sits in its pixel, in render pixels (x right,
        /// y down, -0.5..0.5): the projection jitter.
        glm::vec2 jitter{0.0f};
        bool reset = false;      ///< Drop the history (first frame, after a gap or a cut).
        DlssQuality quality = DlssQuality::Quality; ///< The mode (the feature is recreated when it changes).
        uint32_t preset = 0;     ///< NGX render preset hint (0 = default, 10..13 = J..M).
    };
    /// Records the upscale into `cmd`, (re)creating the DLSS feature when the
    /// sizes, mode or preset changed. False if it failed (logged once).
    bool evaluate(VkCommandBuffer cmd, const Inputs& in);

private:
    struct State;
    std::unique_ptr<State> m;
};

} // namespace ve
