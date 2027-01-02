#pragma once

// =============================================================================
// FrameCapture - writes rendered frames to PNG files (part of Renderer).
//
// Three features share the "copy the finished image to a buffer, read it on
// the CPU" path:
//   - Photo capture (Renderer::beginPhotoCapture): the next frames render
//     offscreen at the photo's size with a sub-pixel jittered camera; their
//     linear colour is averaged and written as one anti-aliased PNG.
//   - Headless captures (Renderer::requestCapture, and the env vars
//     VE_CAPTURE=out.png [VE_CAPTURE_FRAME=N, default 150]
//     [VE_CAPTURE_COUNT=n: n frames, out_0.png ... out_<n-1>.png]):
//     the offscreen backbuffer of one frame is saved as is (tests / CI).
//   - Reading a frame (Renderer::readFrame): the pixels of the next frame, as
//     the window shows it, go to a function.
//
// The Renderer calls beginFrame() before preparing a frame, recordReadback()
// at the end of its command buffer and endFrame() after submitting it.
// =============================================================================

#include "ve/gfx/Resources.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ve {

class Device;
class Swapchain;
class RenderGraph;

/// A finished picture in memory.
struct FramePixels {
    uint32_t width = 0;        ///< Pixels across.
    uint32_t height = 0;       ///< Pixels down.
    std::vector<uint8_t> rgba; ///< Rows from the top, 4 bytes a pixel: sRGB red, green, blue, and 255. Empty = it couldn't be read.
};

/// A photo capture (Renderer::beginPhotoCapture).
struct PhotoCaptureSettings {
    uint32_t width = 0;          ///< Photo width in pixels (0 = the window's).
    uint32_t height = 0;         ///< Photo height in pixels (0 = the window's).
    uint32_t samples = 64;       ///< Jittered frames averaged (anti-aliasing, converges noisy effects).
    uint32_t warmupFrames = 12;  ///< Frames rendered first and thrown away (temporal effects settle).
    std::string path = "photo.png"; ///< Where the PNG is written.
    std::function<void(FramePixels)> done; ///< Gets the photo instead: no file is written.
};

/// Screenshots for tests (VE_CAPTURE) and high-quality photos (the Renderer's photo capture). Renderer internal.
class FrameCapture {
public:
    /// `headless`: VE_CAPTURE* are read (they only apply to headless runs).
    void init(Device& device, const Swapchain& swapchain, RenderGraph& graph, bool headless);
    void shutdown(); ///< Frees the capture images.

    /// Headless: writes the next rendered frame to `pngPath`.
    void requestCapture(const std::string& pngPath) { m_capturePath = pngPath; }

    void beginPhoto(const PhotoCaptureSettings& settings);         ///< Starts a photo capture.
    bool photoActive() const { return m_photo.active; }            ///< Whether a photo is being captured.
    float photoProgress() const;                                   ///< Its progress (0..1).
    const std::string& lastPhotoPath() const { return m_photo.lastPath; } ///< The last photo written ("" = none yet).
    /// A photo is being rendered: frames go to photoTarget() at its size.
    bool photoRendering() const { return m_photo.active && m_photo.started; }
    const Image& photoTarget() const { return m_photo.target; } ///< The offscreen photo image being rendered into.

    // --- Per frame (Renderer::render) -----------------------------------------------
    /// The next frame that is drawn goes to `done` (Renderer::readFrame).
    void requestFrame(std::function<void(FramePixels)> done, bool interface)
    {
        m_frameDone = std::move(done);
        m_frameInterface = interface;
    }
    bool frameWanted() const { return m_frameDone != nullptr; }                   ///< Whether requestFrame() waits for its frame.
    bool leavesOutInterface() const { return m_frameDone && !m_frameInterface; } ///< Whether that one goes without the interface.
    /// A finished image to read: the offscreen target, the swapchain's, or frame generation's.
    struct Source {
        VkImage image = VK_NULL_HANDLE;          ///< In layout TRANSFER_SRC; null = this frame has none that can be read.
        VkExtent2D extent{};                     ///< Its size.
        VkFormat format = VK_FORMAT_UNDEFINED;   ///< RGBA8, BGRA8, or HDR10.
    };
    /// Starts a requested photo (creates its target, resizes the graph).
    /// Returns whether this frame renders for the photo.
    bool beginFrame();
    /// Photo frames past the warm-up: 1, 2, ... (index of the jitter sample); 0 otherwise.
    uint32_t photoSample() const;
    /// After the backbuffer was transitioned to TRANSFER_SRC: copies it to the
    /// photo's readback buffer, or to the capture buffer if a headless capture
    /// is due this frame or the frame is wanted (`source` = the finished frame).
    /// @param hdrWhite for an HDR10 target: the light saved as white, in cd/m²; what is brighter is cut off
    void recordReadback(VkCommandBuffer cmd, bool headless, const Source& source, bool loadingFrame, float hdrWhite);
    /// After submitting with `fence`: waits for it if something was read back,
    /// then accumulates the photo sample (may write the photo) or saves the capture.
    void endFrame(VkFence fence, uint64_t frameNumber);

private:
    void photoBegin();
    void photoAccumulate();
    void photoFinish();
    void saveCapture(uint64_t frameNumber); ///< m_captureBuffer -> m_capturePath, m_frameDone

    Device* m_device = nullptr;
    const Swapchain* m_swapchain = nullptr;
    RenderGraph* m_graph = nullptr;

    struct PhotoState {
        bool active = false;
        bool started = false;
        PhotoCaptureSettings settings;
        uint32_t frame = 0;
        Image target;
        Buffer readback;
        std::vector<float> accum; ///< linear RGB sums
        std::string lastPath;
    };
    PhotoState m_photo;
    bool m_photoFrame = false; ///< this frame renders for the photo

    std::function<void(FramePixels)> m_frameDone; ///< requestFrame()
    bool m_frameInterface = true;

    /// Headless captures, and frames that are read.
    Source m_captureSource; ///< this frame's image being read back
    Buffer m_captureBuffer;
    float m_captureHdrWhite = 200.0f; ///< recordReadback()'s hdrWhite
    std::string m_capturePath; ///< non-empty: capture the next headless frame
    bool m_capturePending = false; ///< this frame is read back into m_captureBuffer
    std::string m_envCapturePath;
    uint64_t m_envCaptureFrame = 0; ///< counted in world frames (not loading screens)
    uint64_t m_envCaptureCount = 1;
    uint64_t m_worldFrames = 0;
};

} // namespace ve
