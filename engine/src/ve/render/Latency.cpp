#include "ve/render/Latency.hpp"

#include "ve/core/Log.hpp"
#include "ve/gfx/Device.hpp"

namespace ve {

void LatencyControl::init(Device& device)
{
    m_device = &device;
    if (!device.features().reflex) return;
    auto load = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(vkGetDeviceProcAddr(device.handle(), name));
        return fn != nullptr;
    };
    m_reflex = load(m_setMode, "vkSetLatencySleepModeNV") && load(m_sleep, "vkLatencySleepNV") && load(m_setMarker, "vkSetLatencyMarkerNV");
    if (!m_reflex) return;
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    info.pNext = &type;
    VK_CHECK(vkCreateSemaphore(device.handle(), &info, nullptr, &m_wake));
    log::info("Renderer: NVIDIA Reflex available");
}

void LatencyControl::shutdown()
{
    if (m_wake) vkDestroySemaphore(m_device->handle(), m_wake, nullptr);
    m_wake = VK_NULL_HANDLE;
    m_reflex = false;
    m_active = false;
}

void LatencyControl::frameStart(VkSwapchainKHR swapchain, LowLatency mode, VkFence previousFrame, uint64_t frame)
{
    if (!swapchain) {
        m_active = false;
        return;
    }
    if (!m_reflex) {
        if (mode != LowLatency::Off && previousFrame) vkWaitForFences(m_device->handle(), 1, &previousFrame, VK_TRUE, UINT64_MAX);
        return;
    }
    if (swapchain != m_swapchain || mode != m_mode) {
        // (A new swapchain starts with Reflex off.)
        if (mode != LowLatency::Off || swapchain == m_swapchain) {
            VkLatencySleepModeInfoNV info{VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV};
            info.lowLatencyMode = mode != LowLatency::Off;
            info.lowLatencyBoost = mode == LowLatency::Boost;
            std::lock_guard lock(m_swapchainMutex);
            const VkResult r = m_setMode(m_device->handle(), swapchain, &info);
            m_active = r == VK_SUCCESS && mode != LowLatency::Off;
            if (r != VK_SUCCESS) log::warn("Renderer: Reflex can't be set ({})", int(r));
        } else {
            m_active = false;
        }
        m_swapchain = swapchain;
        m_mode = mode;
    }
    if (m_active) {
        VkLatencySleepInfoNV sleep{VK_STRUCTURE_TYPE_LATENCY_SLEEP_INFO_NV};
        sleep.signalSemaphore = m_wake;
        sleep.value = ++m_wakeValue;
        VkResult slept = VK_SUCCESS;
        {
            std::lock_guard lock(m_swapchainMutex); // (returns at once: the wait is for the semaphore)
            slept = m_sleep(m_device->handle(), swapchain, &sleep);
        }
        if (slept == VK_SUCCESS) {
            VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
            wait.semaphoreCount = 1;
            wait.pSemaphores = &m_wake;
            wait.pValues = &m_wakeValue;
            vkWaitSemaphores(m_device->handle(), &wait, 200'000'000); // (0.2 s at most: never hang on a driver's say-so)
        }
    }
    mark(Marker::SimulationStart, frame);
    mark(Marker::InputSample, frame);
}

void LatencyControl::swapchainGone()
{
    m_active = false;
    m_swapchain = VK_NULL_HANDLE;
    m_mode = LowLatency::Off;
}

void LatencyControl::mark(Marker marker, uint64_t frame) const
{
    if (!m_active) return;
    VkSetLatencyMarkerInfoNV info{VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV};
    info.presentID = frame;
    switch (marker) {
    case Marker::SimulationStart: info.marker = VK_LATENCY_MARKER_SIMULATION_START_NV; break;
    case Marker::SimulationEnd: info.marker = VK_LATENCY_MARKER_SIMULATION_END_NV; break;
    case Marker::SubmitStart: info.marker = VK_LATENCY_MARKER_RENDERSUBMIT_START_NV; break;
    case Marker::SubmitEnd: info.marker = VK_LATENCY_MARKER_RENDERSUBMIT_END_NV; break;
    case Marker::PresentStart: info.marker = VK_LATENCY_MARKER_PRESENT_START_NV; break;
    case Marker::PresentEnd: info.marker = VK_LATENCY_MARKER_PRESENT_END_NV; break;
    case Marker::InputSample: info.marker = VK_LATENCY_MARKER_INPUT_SAMPLE_NV; break;
    }
    std::lock_guard lock(m_swapchainMutex);
    m_setMarker(m_device->handle(), m_swapchain, &info);
}

} // namespace ve
