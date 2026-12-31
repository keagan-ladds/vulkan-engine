#include "ve/render/FramePresenter.hpp"

#include "ve/gfx/Device.hpp"
#include "ve/gfx/Swapchain.hpp"
#include "ve/render/Latency.hpp"

#include <algorithm>

namespace ve {

namespace {

// The same format without the sRGB conversion: what DLSS reads and writes.
VkFormat unormOf(VkFormat f)
{
    switch (f) {
    case VK_FORMAT_B8G8R8A8_SRGB: return VK_FORMAT_B8G8R8A8_UNORM;
    case VK_FORMAT_R8G8B8A8_SRGB: return VK_FORMAT_R8G8B8A8_UNORM;
    default: return f;
    }
}

VkSemaphore createTimeline(VkDevice device)
{
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    info.pNext = &type;
    VkSemaphore s = VK_NULL_HANDLE;
    VK_CHECK(vkCreateSemaphore(device, &info, nullptr, &s));
    return s;
}

} // namespace

bool FramePresenter::supported(const Device& device)
{
    return device.presentQueue() != VK_NULL_HANDLE;
}

bool FramePresenter::ready(const Swapchain& swapchain, VkFormat format, uint32_t generated, bool present) const
{
    return m_device && m_generated == generated && m_present == present && m_format == format &&
           m_extent.width == swapchain.extent().width && m_extent.height == swapchain.extent().height;
}

void FramePresenter::start(Device& device, Swapchain& swapchain, const LatencyControl& latency, VkFormat format, uint32_t generated,
                           bool present)
{
    generated = std::clamp(generated, 1u, kMaxGenerated);
    if (ready(swapchain, format, generated, present)) return;
    stop();
    m_device = &device;
    m_swapchain = &swapchain;
    m_latency = &latency;
    m_generated = generated;
    m_present = present;
    m_extent = swapchain.extent();
    m_format = format;
    const VkFormat plain = unormOf(m_format);
    const VkExtent3D size{m_extent.width, m_extent.height, 1};
    for (Frame& f : m_frames) {
        f = {};
        f.rendered = device.createImage({.format = m_format,
                                         .extent = size,
                                         .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                         .secondFormat = plain,
                                         .debugName = "rendered frame"});
        f.hudless = device.createImage({.format = plain,
                                        .extent = size,
                                        .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                                        .debugName = "frame without interface"});
        for (uint32_t i = 0; i < generated; ++i)
            f.generated.push_back(device.createImage({.format = plain,
                                                      .extent = size,
                                                      .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                                      .debugName = "generated frame"}));
    }
    m_rendered = createTimeline(device.handle());
    m_copied = createTimeline(device.handle());
    m_value = m_copyValue = 0;
    for (Copy& c : m_copies) {
        c = {};
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.queueFamilyIndex = device.graphicsFamily();
        VK_CHECK(vkCreateCommandPool(device.handle(), &pool, nullptr, &c.pool));
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = c.pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(device.handle(), &alloc, &c.cmd));
        VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(vkCreateSemaphore(device.handle(), &sem, nullptr, &c.acquired));
    }
    m_quit = false;
    if (present) m_thread = std::thread([this] { run(); });
}

void FramePresenter::stop()
{
    if (!m_device) return;
    drain();
    if (m_thread.joinable()) {
        {
            std::lock_guard lock(m_mutex);
            m_quit = true;
        }
        m_changed.notify_all();
        m_thread.join();
    }
    if (m_present && m_device->presentQueue()) vkQueueWaitIdle(m_device->presentQueue());
    wait(m_rendered, m_value);
    for (Frame& f : m_frames) {
        m_device->destroyImage(f.rendered);
        m_device->destroyImage(f.hudless);
        for (Image& i : f.generated) m_device->destroyImage(i);
        f = {};
    }
    for (Copy& c : m_copies) {
        vkDestroySemaphore(m_device->handle(), c.acquired, nullptr);
        vkDestroyCommandPool(m_device->handle(), c.pool, nullptr);
        c = {};
    }
    vkDestroySemaphore(m_device->handle(), m_rendered, nullptr);
    vkDestroySemaphore(m_device->handle(), m_copied, nullptr);
    m_rendered = m_copied = VK_NULL_HANDLE;
    m_generated = 0;
    m_device = nullptr;
}

void FramePresenter::wait(VkSemaphore timeline, uint64_t value) const
{
    VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    info.semaphoreCount = 1;
    info.pSemaphores = &timeline;
    info.pValues = &value;
    VK_CHECK(vkWaitSemaphores(m_device->handle(), &info, UINT64_MAX));
}

FramePresenter::Frame& FramePresenter::acquire()
{
    Frame* free = nullptr;
    {
        std::unique_lock lock(m_mutex);
        m_changed.wait(lock, [&] {
            free = nullptr;
            for (Frame& f : m_frames)
                if (!f.queued && (!free || f.freeAt < free->freeAt)) free = &f;
            return free != nullptr;
        });
    }
    wait(m_present ? m_copied : m_rendered, free->freeAt);
    return *free;
}

void FramePresenter::submit(Frame& frame, uint32_t generated, uint64_t presentId)
{
    ++m_value;
    if (!m_present) {
        frame.freeAt = m_value;
        return;
    }
    {
        std::lock_guard lock(m_mutex);
        frame.queued = true;
        m_jobs.push_back({&frame, std::min(generated, m_generated), m_value, presentId});
    }
    m_changed.notify_all();
}

void FramePresenter::drain()
{
    std::unique_lock lock(m_mutex);
    m_changed.wait(lock, [&] { return m_jobs.empty() && !m_busy; });
}

void FramePresenter::sleepUntil(Clock::time_point t)
{
    // The system wakes a thread up to a millisecond or two late: sleep most of the way, then watch the clock.
    const auto rough = t - std::chrono::microseconds(1500);
    if (Clock::now() < rough) std::this_thread::sleep_until(rough);
    while (Clock::now() < t) std::this_thread::yield();
}

void FramePresenter::run()
{
    using Seconds = std::chrono::duration<double>;
    double interval = 1.0 / 60.0; // a rendered frame's time, smoothed (s)
    Clock::time_point finished{}, shown{}; // when the last frame was done, and when it was shown
    for (;;) {
        Job job;
        bool behind = false;
        {
            std::unique_lock lock(m_mutex);
            m_changed.wait(lock, [&] { return m_quit || !m_jobs.empty(); });
            if (m_jobs.empty()) return;
            job = m_jobs.front();
            m_jobs.pop_front();
            behind = m_jobs.size() > 1;
            m_busy = true;
        }
        wait(m_rendered, job.value);
        const Clock::time_point now = Clock::now();
        const double took = Seconds(now - finished).count();
        // (A pause isn't a frame time: start from what it was.)
        if (took < 0.25) interval += (took - interval) * 0.2;
        finished = now;
        // The frames of one interval are spread over it. The first follows the
        // last one shown by one step, but never waits for longer than a step: a
        // frame that came early must not push all the later ones back.
        const auto step = std::chrono::duration_cast<Clock::duration>(Seconds(interval / (job.generated + 1)));
        Clock::time_point next = std::clamp(shown + step, now, now + step);
        if (behind) next = now;
        for (uint32_t i = 0; i <= job.generated; ++i) {
            if (!behind) sleepUntil(next);
            shown = std::max(next, Clock::now() - step / 2);
            if (i < job.generated) show(job.frame->generated[i], job.value, 0);
            else show(job.frame->rendered, job.value, job.presentId);
            next += step;
        }
        {
            std::lock_guard lock(m_mutex);
            job.frame->freeAt = m_copyValue;
            job.frame->queued = false;
            m_busy = false;
        }
        m_changed.notify_all();
    }
}

void FramePresenter::show(const Image& image, uint64_t value, uint64_t presentId)
{
    if (m_outOfDate) return; // (until the main thread has made a new swapchain)
    VkDevice dev = m_device->handle();
    Copy& c = m_copies[(m_copyValue + 1) % m_copies.size()];
    wait(m_copied, c.value);
    uint32_t index = 0;
    // (Asked again and again rather than waiting inside: Reflex's calls on the main thread need the swapchain too.)
    VkResult acquired = VK_NOT_READY;
    for (;;) {
        {
            std::lock_guard lock(m_latency->swapchainMutex());
            acquired = vkAcquireNextImageKHR(dev, m_swapchain->handle(), 0, c.acquired, VK_NULL_HANDLE, &index);
        }
        if (acquired != VK_NOT_READY && acquired != VK_TIMEOUT) break;
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
        m_outOfDate = true;
        return;
    }
    if (acquired != VK_SUBOPTIMAL_KHR) VK_CHECK(acquired);

    VK_CHECK(vkResetCommandPool(dev, c.pool, 0));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(c.cmd, &begin));
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    const VkImage target = m_swapchain->image(index);
    vk::imageBarrier(c.cmd, target, range, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy region{}; // (bit for bit: the images hold sRGB values, whatever the format calls them)
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {std::min(m_extent.width, m_swapchain->extent().width), std::min(m_extent.height, m_swapchain->extent().height), 1};
    vkCmdCopyImage(c.cmd, image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    vk::imageBarrier(c.cmd, target, range, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);
    VK_CHECK(vkEndCommandBuffer(c.cmd));

    c.value = ++m_copyValue;
    VkSemaphoreSubmitInfo waits[2] = {{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
    waits[0].semaphore = c.acquired;
    waits[0].stageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    waits[1].semaphore = m_rendered; // (signalled already: this makes the other queue's writes visible here)
    waits[1].value = value;
    waits[1].stageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    const VkSemaphore finished = m_swapchain->renderFinished(index);
    VkSemaphoreSubmitInfo signals[2] = {{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
    signals[0].semaphore = finished;
    signals[0].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    signals[1].semaphore = m_copied;
    signals[1].value = c.value;
    signals[1].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo cmdInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cmdInfo.commandBuffer = c.cmd;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.waitSemaphoreInfoCount = 2;
    submit.pWaitSemaphoreInfos = waits;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &cmdInfo;
    submit.signalSemaphoreInfoCount = 2;
    submit.pSignalSemaphoreInfos = signals;
    VK_CHECK(vkQueueSubmit2(m_device->presentQueue(), 1, &submit, VK_NULL_HANDLE));

    const VkSwapchainKHR sc = m_swapchain->handle();
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &finished;
    present.swapchainCount = 1;
    present.pSwapchains = &sc;
    present.pImageIndices = &index;
    VkPresentIdKHR id{VK_STRUCTURE_TYPE_PRESENT_ID_KHR};
    id.swapchainCount = 1;
    id.pPresentIds = &presentId;
    const bool tell = presentId != 0 && m_latency->active();
    if (tell) {
        present.pNext = &id;
        m_latency->mark(LatencyControl::Marker::PresentStart, presentId);
    }
    VkResult r = VK_SUCCESS;
    {
        std::lock_guard lock(m_latency->swapchainMutex());
        r = vkQueuePresentKHR(m_device->presentQueue(), &present);
    }
    if (tell) m_latency->mark(LatencyControl::Marker::PresentEnd, presentId);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR || acquired == VK_SUBOPTIMAL_KHR) m_outOfDate = true;
    else VK_CHECK(r);
    ++m_presented;
}

} // namespace ve
