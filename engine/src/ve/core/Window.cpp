#include "ve/core/Window.hpp"

#include <SDL.h>
#include <SDL_vulkan.h>

#include <algorithm>
#include <stdexcept>

namespace ve {

Window::Window(const std::string& title, int width, int height, bool hidden, bool windowless)
{
    // The game has its own main() (SDL_MAIN_HANDLED, no SDL2main): tell SDL
    // the platform setup SDL_main would have done isn't needed.
    SDL_SetMainReady();
    if (windowless) {
        // Events only (quit signals, timers): no display, no window.
        m_windowless = true;
        m_size = {uint32_t(std::max(1, width)), uint32_t(std::max(1, height))};
        if (SDL_Init(SDL_INIT_EVENTS) != 0) throw std::runtime_error(std::string("SDL_Init failed: ") + SDL_GetError());
        return;
    }
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMECONTROLLER) != 0) {
        throw std::runtime_error(std::string("SDL_Init failed: ") + SDL_GetError());
    }

    Uint32 flags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
    if (hidden) flags |= SDL_WINDOW_HIDDEN; // headless runs (tests): nothing appears on screen
    m_window = SDL_CreateWindow(title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                width, height, flags);
    if (!m_window) {
        const std::string error = SDL_GetError();
        SDL_Quit();
        throw std::runtime_error("SDL_CreateWindow failed: " + error);
    }
}

Window::~Window()
{
    if (m_window) {
        SDL_DestroyWindow(m_window);
    }
    SDL_Quit();
}

void Window::show()
{
    if (!m_window) return;
    SDL_ShowWindow(m_window);
    SDL_RaiseWindow(m_window);
}

void Window::processEvent(const SDL_Event& event)
{
    if (event.type == SDL_QUIT) {
        m_shouldClose = true;
    } else if (event.type == SDL_WINDOWEVENT) {
        switch (event.window.event) {
        case SDL_WINDOWEVENT_SIZE_CHANGED: m_resized = true; break;
        case SDL_WINDOWEVENT_MINIMIZED: m_minimized = true; break;
        case SDL_WINDOWEVENT_RESTORED:
        case SDL_WINDOWEVENT_MAXIMIZED:
            m_minimized = false;
            m_resized = true;
            break;
        default: break;
        }
    }
}

bool Window::consumeResized()
{
    const bool r = m_resized;
    m_resized = false;
    return r;
}

void Window::waitForEvent() const
{
    SDL_WaitEventTimeout(nullptr, 100);
}

void Window::setTitle(const std::string& title)
{
    if (m_window) SDL_SetWindowTitle(m_window, title.c_str());
}

VkExtent2D Window::drawableSize() const
{
    if (m_windowless) return m_size;
    int w = 0, h = 0;
    SDL_Vulkan_GetDrawableSize(m_window, &w, &h);
    return {static_cast<uint32_t>(w), static_cast<uint32_t>(h)};
}

std::vector<const char*> Window::requiredVulkanExtensions() const
{
    if (m_windowless) return {VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME};
    unsigned int count = 0;
    if (!SDL_Vulkan_GetInstanceExtensions(m_window, &count, nullptr)) {
        throw std::runtime_error(std::string("SDL_Vulkan_GetInstanceExtensions: ") + SDL_GetError());
    }
    std::vector<const char*> exts(count);
    SDL_Vulkan_GetInstanceExtensions(m_window, &count, exts.data());
    return exts;
}

VkSurfaceKHR Window::createSurface(VkInstance instance) const
{
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (m_windowless) {
        auto create = reinterpret_cast<PFN_vkCreateHeadlessSurfaceEXT>(vkGetInstanceProcAddr(instance, "vkCreateHeadlessSurfaceEXT"));
        VkHeadlessSurfaceCreateInfoEXT info{VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT};
        if (!create || create(instance, &info, nullptr, &surface) != VK_SUCCESS)
            throw std::runtime_error("vkCreateHeadlessSurfaceEXT failed");
        return surface;
    }
    if (!SDL_Vulkan_CreateSurface(m_window, instance, &surface)) {
        throw std::runtime_error(std::string("SDL_Vulkan_CreateSurface: ") + SDL_GetError());
    }
    return surface;
}

std::filesystem::path executableDirectory()
{
    char* base = SDL_GetBasePath();
    if (!base) {
        return std::filesystem::current_path();
    }
    std::filesystem::path p(base);
    SDL_free(base);
    return p;
}

} // namespace ve
