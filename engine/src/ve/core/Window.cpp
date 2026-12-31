#include "ve/core/Window.hpp"

#include "ve/core/WindowHost.hpp"

#include <SDL.h>
#include <SDL_vulkan.h>

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace ve {

Window::Window(const std::string& title, int width, int height, bool hidden, bool windowless)
{
    // The game has its own main() (SDL_MAIN_HANDLED, no SDL2main): tell SDL
    // the platform setup SDL_main would have done isn't needed.
    SDL_SetMainReady();
    // Windows: every pixel is ours, on any monitor. Without it Windows draws the
    // window smaller by the display's scaling and stretches it (soft at 150 %).
    // (The environment's SDL_WINDOWS_DPI_AWARENESS goes first.)
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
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

Window::Window(WindowHost& host) : m_host(&host)
{
    SDL_SetMainReady();
    // No video: the host has the window, and sends its keyboard and mouse as events.
    if (SDL_Init(SDL_INIT_EVENTS | SDL_INIT_GAMECONTROLLER) != 0) {
        throw std::runtime_error(std::string("SDL_Init failed: ") + SDL_GetError());
    }
    m_size = drawableSize();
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
    } else if (event.type == SDL_WINDOWEVENT && m_window) {
        switch (event.window.event) {
        case SDL_WINDOWEVENT_SIZE_CHANGED: m_resized = true; break;
#if SDL_VERSION_ATLEAST(2, 0, 18)
        case SDL_WINDOWEVENT_DISPLAY_CHANGED: m_refocused = true; break;
#endif
        case SDL_WINDOWEVENT_FOCUS_GAINED: m_refocused = true; break;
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

bool Window::consumeRefocused()
{
    return std::exchange(m_refocused, false);
}

bool Window::consumeResized()
{
    if (m_host) {
        const VkExtent2D now = drawableSize();
        m_resized |= now.width != m_size.width || now.height != m_size.height;
        m_size = now;
    }
    const bool r = m_resized;
    m_resized = false;
    return r;
}

bool Window::isMinimized() const
{
    if (!m_host) return m_minimized;
    const glm::ivec2 size = m_host->pixels();
    return m_host->minimized() || size.x <= 0 || size.y <= 0;
}

void Window::waitForEvent() const
{
    SDL_WaitEventTimeout(nullptr, 100);
}

void Window::setTitle(const std::string& title)
{
    if (m_host) m_host->setTitle(title);
    if (m_window) SDL_SetWindowTitle(m_window, title.c_str());
}

int Window::displayIndex(int display) const
{
    if (display < 0 || display >= SDL_GetNumVideoDisplays()) display = SDL_GetWindowDisplayIndex(m_window);
    return std::max(0, display);
}

bool Window::setDisplay(const DisplaySettings& settings)
{
    if (!m_window) return false;
    const int screen = displayIndex(settings.display);
    glm::ivec2 size(settings.width, settings.height);
    if (size.x <= 0 || size.y <= 0) {
        size = desktopResolution(screen);
        if (settings.mode == WindowMode::Windowed) size = size * 3 / 4;
    }
    // Back to a plain window first: a window is moved to another display, and changes its size, only as one.
    bool ok = SDL_SetWindowFullscreen(m_window, 0) == 0;
    const bool move = screen != SDL_GetWindowDisplayIndex(m_window);
    if (settings.mode == WindowMode::Windowed) {
        SDL_RestoreWindow(m_window); // (a maximised one keeps its size otherwise)
        SDL_SetWindowSize(m_window, size.x, size.y);
        SDL_SetWindowPosition(m_window, SDL_WINDOWPOS_CENTERED_DISPLAY(screen), SDL_WINDOWPOS_CENTERED_DISPLAY(screen));
    } else {
        if (move) SDL_SetWindowPosition(m_window, SDL_WINDOWPOS_CENTERED_DISPLAY(screen), SDL_WINDOWPOS_CENTERED_DISPLAY(screen));
        if (settings.mode == WindowMode::Fullscreen) {
            SDL_DisplayMode wanted{}, closest{};
            wanted.w = size.x;
            wanted.h = size.y;
            if (!SDL_GetClosestDisplayMode(screen, &wanted, &closest)) SDL_GetDesktopDisplayMode(screen, &closest); // (larger than any)
            ok &= SDL_SetWindowDisplayMode(m_window, &closest) == 0;
        }
        ok &= SDL_SetWindowFullscreen(m_window, settings.mode == WindowMode::Fullscreen ? SDL_WINDOW_FULLSCREEN : SDL_WINDOW_FULLSCREEN_DESKTOP) == 0;
    }
    m_resized = true;
    return ok;
}

DisplaySettings Window::display() const
{
    DisplaySettings now;
    if (!m_window) {
        now.width = int(drawableSize().width);
        now.height = int(drawableSize().height);
        return now;
    }
    const Uint32 full = SDL_GetWindowFlags(m_window) & SDL_WINDOW_FULLSCREEN_DESKTOP; // (contains the bit of SDL_WINDOW_FULLSCREEN)
    now.mode = full == SDL_WINDOW_FULLSCREEN_DESKTOP ? WindowMode::Borderless : full != 0 ? WindowMode::Fullscreen : WindowMode::Windowed;
    now.display = displayIndex(-1);
    SDL_DisplayMode mode{};
    if (now.mode == WindowMode::Fullscreen && SDL_GetWindowDisplayMode(m_window, &mode) == 0) {
        now.width = mode.w;
        now.height = mode.h;
    } else {
        SDL_GetWindowSize(m_window, &now.width, &now.height);
    }
    return now;
}

std::vector<glm::ivec2> Window::resolutions(int display) const
{
    std::vector<glm::ivec2> all;
    if (!m_window) return all;
    const int screen = displayIndex(display);
    for (int i = 0; i < SDL_GetNumDisplayModes(screen); ++i) { // (one for each refresh rate and format)
        SDL_DisplayMode mode{};
        if (SDL_GetDisplayMode(screen, i, &mode) == 0) all.emplace_back(mode.w, mode.h);
    }
    std::sort(all.begin(), all.end(), [](glm::ivec2 a, glm::ivec2 b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
    all.erase(std::unique(all.begin(), all.end()), all.end());
    return all;
}

glm::ivec2 Window::desktopResolution(int display) const
{
    SDL_DisplayMode mode{};
    if (!m_window || SDL_GetDesktopDisplayMode(displayIndex(display), &mode) != 0) return {0, 0};
    return {mode.w, mode.h};
}

std::vector<std::string> Window::displayNames() const
{
    std::vector<std::string> names;
    for (int i = 0; m_window && i < SDL_GetNumVideoDisplays(); ++i) {
        const char* name = SDL_GetDisplayName(i);
        names.emplace_back(name ? name : "Display " + std::to_string(i + 1));
    }
    return names;
}

VkExtent2D Window::drawableSize() const
{
    if (m_host) {
        const glm::ivec2 size = glm::max(m_host->pixels(), glm::ivec2(0));
        return {uint32_t(size.x), uint32_t(size.y)};
    }
    if (m_windowless) return m_size;
    int w = 0, h = 0;
    SDL_Vulkan_GetDrawableSize(m_window, &w, &h);
    return {static_cast<uint32_t>(w), static_cast<uint32_t>(h)};
}

glm::vec2 Window::size() const
{
    if (!m_window) return {float(drawableSize().width), float(drawableSize().height)};
    int w = 0, h = 0;
    SDL_GetWindowSize(m_window, &w, &h);
    return {float(w), float(h)};
}

float Window::displayScale() const
{
    if (m_host) return std::max(1.0f, m_host->displayScale());
    if (m_windowless) return 1.0f;
#ifdef _WIN32
    float dpi = 0.0f;
    const int display = SDL_GetWindowDisplayIndex(m_window);
    if (display < 0 || SDL_GetDisplayDPI(display, nullptr, &dpi, nullptr) != 0 || dpi <= 0.0f) return 1.0f;
    return std::max(1.0f, dpi / 96.0f);
#else
    // Elsewhere the system scales the window's units itself (macOS, Wayland).
    const float w = size().x;
    return w > 0.0f ? std::max(1.0f, float(drawableSize().width) / w) : 1.0f;
#endif
}

std::vector<const char*> Window::requiredVulkanExtensions() const
{
    if (m_host) return m_host->vulkanExtensions();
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
    if (m_host) return m_host->createSurface(instance);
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
