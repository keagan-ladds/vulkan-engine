#pragma once

// =============================================================================
// FramePresenter - shows rendered frames with made-up ones in between
// (RendererSettings::frameGeneration; part of Renderer).
//
// With frame generation the renderer doesn't draw into the swapchain. It draws
// each frame into a set of images of this class, DLSS makes the in-between
// frames next to it (FrameGenerationPass), and submit() hands the set over. A
// thread then waits for the GPU, and copies and presents the images one by one,
// spread evenly over the time a rendered frame takes: the made-up ones first,
// since they lie between the frame before and this one. That thread has a queue
// of its own (Device::presentQueue()), and alone touches the swapchain while it
// has frames (drain() waits until it has none).
//
// Without a window to present to (headless) the images are made all the same
// and nothing is shown: tests read them.
// =============================================================================

#include "ve/gfx/Resources.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace ve {

class Device;
class Swapchain;
class LatencyControl;

/// Paced presentation of rendered and generated frames (see the top of this file). Engine internal.
class FramePresenter {
public:
    /// Most frames made up between two rendered ones.
    static constexpr uint32_t kMaxGenerated = 5;

    /// The images of one rendered frame.
    struct Frame {
        Image rendered;  ///< The finished frame (the display's format; secondView = without the sRGB conversion).
        Image hudless;   ///< The same before the interface was drawn over it (UNORM).
        std::vector<Image> generated; ///< The frames before it, in the order they are shown (UNORM, storage).
        uint64_t freeAt = 0;  ///< Reusable once the copies' timeline (or, headless, the frames') is here.
        bool queued = false;  ///< With the thread.
    };

    ~FramePresenter() { stop(); }
    /// Whether this GPU can do it: it needs a second queue.
    static bool supported(const Device& device);
    /// Makes the images for the swapchain's size and starts the thread (again
    /// only what changed). The GPU must be idle if anything did.
    /// @param generated frames between two rendered ones, 1..kMaxGenerated
    /// @param present false = headless
    /// @param format the images' format: the swapchain's, or the one it would have when not presenting
    void start(Device& device, Swapchain& swapchain, const LatencyControl& latency, VkFormat format, uint32_t generated, bool present);
    /// Whether start() with these would change nothing.
    bool ready(const Swapchain& swapchain, VkFormat format, uint32_t generated, bool present) const;
    /// Stops the thread and destroys everything (GPU idle, or idle but for this class).
    void stop();

    /// The images to draw the next frame into; waits until some are free.
    Frame& acquire();
    /// What the frame's submission must signal when it is done: timeline() at this value.
    uint64_t nextValue() const { return m_value + 1; }
    /// The timeline semaphore of the frames' submissions.
    VkSemaphore timeline() const { return m_rendered; }
    /// Shows `frame`, whose commands have been submitted. Its images must be in TRANSFER_SRC_OPTIMAL.
    /// @param generated how many of its generated frames are good (0 = show only the rendered one)
    /// @param presentId the frame's present id for Reflex
    void submit(Frame& frame, uint32_t generated, uint64_t presentId);
    /// Waits until every frame handed over is presented and the thread leaves the queue and the swapchain alone.
    void drain();
    /// True once after a present found the swapchain out of date: recreate it.
    bool takeOutOfDate() { return m_outOfDate.exchange(false); }
    /// Frames presented so far, generated ones included.
    uint64_t presented() const { return m_presented; }

private:
    using Clock = std::chrono::steady_clock;
    struct Job {
        Frame* frame = nullptr;
        uint32_t generated = 0;
        uint64_t value = 0;     ///< of m_rendered
        uint64_t presentId = 0;
    };
    /// One copy into a swapchain image, reused in turn.
    struct Copy {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;
        uint64_t value = 0; ///< of m_copied when it was last used
    };
    void run();
    /// Copies it to the swapchain and presents it (presentId 0 = a generated frame; `value` of m_rendered: when it was drawn).
    void show(const Image& image, uint64_t value, uint64_t presentId);
    void wait(VkSemaphore timeline, uint64_t value) const;
    static void sleepUntil(Clock::time_point t);

    Device* m_device = nullptr;
    Swapchain* m_swapchain = nullptr;
    const LatencyControl* m_latency = nullptr;
    bool m_present = false;
    uint32_t m_generated = 0;
    VkExtent2D m_extent{};
    VkFormat m_format = VK_FORMAT_UNDEFINED;
    std::array<Frame, 4> m_frames;
    VkSemaphore m_rendered = VK_NULL_HANDLE, m_copied = VK_NULL_HANDLE;
    uint64_t m_value = 0;     ///< last submission's (main thread)
    std::array<Copy, 8> m_copies;
    uint64_t m_copyValue = 0; ///< last copy's (the thread's)

    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_changed;
    std::deque<Job> m_jobs;
    bool m_busy = false, m_quit = false;
    std::atomic<bool> m_outOfDate{false};
    std::atomic<uint64_t> m_presented{0};
};

} // namespace ve
