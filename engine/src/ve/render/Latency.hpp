#pragma once

// =============================================================================
// LatencyControl - keeps the delay from input to picture short
// (RendererSettings::lowLatency; part of Renderer).
//
// Limited by the GPU, a game's frames queue up in front of it, and each shows
// input that is that much older. Low latency holds the next frame back, before
// it reads the input, until the GPU is about to need it:
//   - NVIDIA Reflex where the driver has it (VK_NV_low_latency2): the driver
//     says when to start, from the markers each frame leaves (when its
//     simulation, submission and presentation began and ended);
//   - elsewhere the engine waits for the GPU to finish the frame before. That
//     costs some frame rate: CPU and GPU no longer overlap.
// =============================================================================

#include "ve/gfx/Vk.hpp"
#include "ve/render/RendererSettings.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>

namespace ve {

class Device;

/// Low latency (see the top of this file). Engine internal: Renderer owns it.
class LatencyControl {
public:
    /// The moments of a frame Reflex wants to know.
    enum class Marker {
        SimulationStart, ///< The frame begins (after the wait).
        SimulationEnd,   ///< The game has moved on; drawing begins.
        SubmitStart,     ///< The first commands for the GPU are recorded.
        SubmitEnd,       ///< The last ones are submitted.
        PresentStart,    ///< Before the present call.
        PresentEnd,      ///< After it.
        InputSample,     ///< The input is read.
    };

    void init(Device& device);  ///< Looks for Reflex. Call once the device exists.
    void shutdown();            ///< Destroys what it made (GPU idle).
    /// Whether the driver has Reflex; without it only the fallback runs.
    bool reflex() const { return m_reflex; }
    /// Whether Reflex is running (set by the last frameStart()).
    bool active() const { return m_active; }
    /// Before a frame reads its input: waits until it should start.
    /// @param swapchain the window's (null when nothing is presented: does nothing)
    /// @param previousFrame fence of the frame submitted last, for the fallback (null = none)
    /// @param frame the frame's present id, 1 or more, growing
    void frameStart(VkSwapchainKHR swapchain, LowLatency mode, VkFence previousFrame, uint64_t frame);
    /// Call before the swapchain is destroyed: nothing is asked of it any more, and the next frameStart() begins anew.
    void swapchainGone();
    /// Leaves a marker for `frame` (does nothing without Reflex). Any thread.
    void mark(Marker marker, uint64_t frame) const;
    /// Reflex's calls use the swapchain, and Vulkan allows one thread at a time to: who acquires from it or presents to
    /// it on another thread holds this meanwhile (and never while waiting, or frames are held up).
    std::mutex& swapchainMutex() const { return m_swapchainMutex; }

private:
    Device* m_device = nullptr;
    mutable std::mutex m_swapchainMutex;
    bool m_reflex = false;
    std::atomic<bool> m_active{false}; ///< (the presenting thread asks)
    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE; ///< the one the mode below was set on
    LowLatency m_mode = LowLatency::Off;
    VkSemaphore m_wake = VK_NULL_HANDLE; ///< timeline: the driver signals it when a frame should start
    uint64_t m_wakeValue = 0;
    PFN_vkSetLatencySleepModeNV m_setMode = nullptr;
    PFN_vkLatencySleepNV m_sleep = nullptr;
    PFN_vkSetLatencyMarkerNV m_setMarker = nullptr;
};

} // namespace ve
