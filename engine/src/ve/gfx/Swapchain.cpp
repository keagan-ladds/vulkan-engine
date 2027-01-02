#include "ve/gfx/Swapchain.hpp"

#include "ve/gfx/Device.hpp"

#include <algorithm>

namespace ve {

void Swapchain::create(const Device& device, VkExtent2D windowExtent, bool vsync, bool hdr)
{
    VkPhysicalDevice gpu = device.physicalDevice();
    VkSurfaceKHR surface = device.surface();

    VkSurfaceCapabilitiesKHR caps{};
    VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps));

    uint32_t count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, formats.data());

    // sRGB swapchain: we output linear colour from the composite pass and the
    // hardware encodes it to sRGB for the display.
    VkSurfaceFormatKHR chosen = formats.front();
    for (const auto& f : formats) {
        if ((f.format == VK_FORMAT_B8G8R8A8_SRGB || f.format == VK_FORMAT_R8G8B8A8_SRGB) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = f;
            break;
        }
    }
    m_sdrFormat = chosen.format;
    // HDR10 first: DLSS Frame Generation takes no scRGB.
    const VkSurfaceFormatKHR hdrFormats[] = {{VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT},
                                             {VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT}};
    for (const VkSurfaceFormatKHR& want : hdrFormats) {
        const bool offered = std::any_of(formats.begin(), formats.end(), [&](const VkSurfaceFormatKHR& f) {
            return f.format == want.format && f.colorSpace == want.colorSpace;
        });
        if (!hdr || !offered) continue;
        chosen = want;
        break;
    }

    // FIFO = vsync (always available). Without vsync prefer MAILBOX (no
    // tearing, low latency) then IMMEDIATE (may tear).
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync) {
        vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, nullptr);
        std::vector<VkPresentModeKHR> modes(count);
        vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, modes.data());
        if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end()) {
            presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
        } else if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_IMMEDIATE_KHR) != modes.end()) {
            presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
        }
    }

    m_extent = caps.currentExtent;
    if (m_extent.width == UINT32_MAX) {
        m_extent.width = std::clamp(windowExtent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        m_extent.height = std::clamp(windowExtent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }

    m_minImageCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0) m_minImageCount = std::min(m_minImageCount, caps.maxImageCount);

    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = surface;
    info.minImageCount = m_minImageCount;
    info.imageFormat = chosen.format;
    info.imageColorSpace = chosen.colorSpace;
    info.imageExtent = m_extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    m_readable = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    if (m_readable) info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT; // (Renderer::readFrame)
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE; // single queue for everything
    info.preTransform = caps.currentTransform;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode = presentMode;
    info.clipped = VK_TRUE;
    VkSwapchainLatencyCreateInfoNV latency{VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV};
    latency.latencyModeEnable = VK_TRUE; // (allows Reflex: render/Latency.hpp switches it)
    if (device.features().reflex) info.pNext = &latency;
    VK_CHECK(vkCreateSwapchainKHR(device.handle(), &info, nullptr, &m_swapchain));
    m_format = chosen.format;
    m_colorSpace = chosen.colorSpace;

    vkGetSwapchainImagesKHR(device.handle(), m_swapchain, &count, nullptr);
    m_images.resize(count);
    vkGetSwapchainImagesKHR(device.handle(), m_swapchain, &count, m_images.data());

    m_views.resize(count);
    m_renderFinished.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        m_views[i] = device.createImageView(
            m_images[i], m_format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1);
        VkSemaphoreCreateInfo semInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(vkCreateSemaphore(device.handle(), &semInfo, nullptr, &m_renderFinished[i]));
    }
}

void Swapchain::setPeak(const Device& device, float peak) const
{
    if (!hdr() || !device.hasExtension(VK_EXT_HDR_METADATA_EXTENSION_NAME)) return;
    const auto set = reinterpret_cast<PFN_vkSetHdrMetadataEXT>(vkGetDeviceProcAddr(device.handle(), "vkSetHdrMetadataEXT"));
    if (!set) return;
    VkHdrMetadataEXT data{VK_STRUCTURE_TYPE_HDR_METADATA_EXT};
    // Rec.2020 and D65, the space the signal is in.
    data.displayPrimaryRed = {0.708f, 0.292f};
    data.displayPrimaryGreen = {0.170f, 0.797f};
    data.displayPrimaryBlue = {0.131f, 0.046f};
    data.whitePoint = {0.3127f, 0.3290f};
    data.maxLuminance = peak;
    data.maxContentLightLevel = peak;
    data.maxFrameAverageLightLevel = 0.0f; // (0 = not known)
    set(device.handle(), 1, &m_swapchain, &data);
}

void Swapchain::destroy(const Device& device)
{
    for (VkSemaphore s : m_renderFinished) vkDestroySemaphore(device.handle(), s, nullptr);
    for (VkImageView v : m_views) vkDestroyImageView(device.handle(), v, nullptr);
    if (m_swapchain) vkDestroySwapchainKHR(device.handle(), m_swapchain, nullptr);
    m_renderFinished.clear();
    m_views.clear();
    m_images.clear();
    m_swapchain = VK_NULL_HANDLE;
}

} // namespace ve
