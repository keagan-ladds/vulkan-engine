#pragma once

// =============================================================================
// Window - SDL2 window wrapper (the platform layer).
//
// The Engine polls SDL events and hands each one to processEvent(); the window
// keeps track of resize/minimize/close. The renderer only needs the Vulkan
// helpers at the bottom.
// =============================================================================

#include "ve/core/Display.hpp"

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include <filesystem>
#include <string>
#include <vector>

struct SDL_Window;
union SDL_Event;

namespace ve {

class WindowHost;

/// The OS window (SDL): events, size, title, the Vulkan surface. Owned by the Engine.
class Window {
public:
    /// Opens the window (and initialises SDL).
    /// @param width, height initial size in screen pixels.
    /// @param hidden create it hidden (headless runs; the Engine shows it with the first frame).
    /// @param windowless no OS window at all, and no display needed (dedicated
    ///        servers on the null GPU): SDL runs without its video subsystem, the
    ///        size stays `width` x `height`, and the Vulkan surface is a headless
    ///        one (VK_EXT_headless_surface). handle() is null.
    Window(const std::string& title, int width, int height, bool hidden = false, bool windowless = false);
    /// Uses a window that belongs to the program around the engine (EngineConfig::windowHost):
    /// handle() is null, and mode, size and visibility are the host's business.
    explicit Window(WindowHost& host);
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    /// Engine-internal: handles window events (close, resize, minimise).
    void processEvent(const SDL_Event& event);

    /// The user asked to close the window (or requestClose() was called).
    bool shouldClose() const { return m_shouldClose; }
    /// Makes shouldClose() true: the Engine's loop ends after this frame.
    void requestClose() { m_shouldClose = true; }
    /// Takes a close request back (the user chose to go on: Engine::onCloseRequested).
    void cancelClose() { m_shouldClose = false; }

    /// Whether the window was resized since the last call (and clears the flag).
    bool consumeResized();
    /// Whether the window got the keyboard or moved to another display since the last call (and clears the flag).
    bool consumeRefocused();
    /// Whether the window is minimised (the Engine stops rendering meanwhile).
    bool isMinimized() const;
    void waitForEvent() const; ///< sleep until something happens (used while minimized)

    /// Changes the window title.
    void setTitle(const std::string& title);
    void show(); ///< (created hidden: shown once there is something to see)

    /// Changes the mode and the resolution, at once and while running (an options menu; ve/app/VideoSettings.hpp
    /// saves the choice). The picture follows from the next frame. A Fullscreen resolution the display doesn't
    /// have becomes the closest one it has.
    /// @return false if the system refused (the window stays usable, maybe in another mode: see display()) or there
    ///         is no window
    bool setDisplay(const DisplaySettings& settings);
    /// The mode, size and display the window has now, whoever changed it (also the user, dragging its edge).
    DisplaySettings display() const;
    /// The resolutions a display can switch to in Fullscreen, smallest first, each once. Empty without a window.
    /// @param display 0 = the first; -1 = the one the window is on
    std::vector<glm::ivec2> resolutions(int display = -1) const;
    /// A display's resolution on the desktop: what to offer a player who hasn't chosen one. (0, 0) without a window.
    /// @param display 0 = the first; -1 = the one the window is on
    glm::ivec2 desktopResolution(int display = -1) const;
    /// The names of the displays there are, in the order DisplaySettings::display counts them.
    std::vector<std::string> displayNames() const;

    VkExtent2D drawableSize() const; ///< pixels (HiDPI aware)
    /// The window's size in the units mouse positions come in: pixels on Windows
    /// and X11, the system's scaled units on macOS and Wayland.
    glm::vec2 size() const;
    /// How much larger than at 100 % the system asks interfaces to be on this
    /// window's display (1.5 = 150 %; at least 1).
    float displayScale() const;
    /// Instance extensions Vulkan needs to present to this window.
    std::vector<const char*> requiredVulkanExtensions() const;
    /// Creates the Vulkan surface for this window (the caller owns it).
    VkSurfaceKHR createSurface(VkInstance instance) const;

    /// The program's window this one stands for, or null (an SDL window, or none).
    WindowHost* host() const { return m_host; }
    /// The underlying SDL window (null when windowless() or with a host()).
    SDL_Window* handle() const { return m_window; }
    /// Whether there is no OS window (see the constructor).
    bool windowless() const { return m_windowless; }

private:
    int displayIndex(int display) const; ///< a display that exists: `display`, or the window's for -1

    SDL_Window* m_window = nullptr;
    WindowHost* m_host = nullptr;
    bool m_windowless = false;
    VkExtent2D m_size{}; ///< windowless: the size; with a host: its size when last asked (consumeResized)
    bool m_shouldClose = false;
    bool m_resized = false;
    bool m_refocused = false;
    bool m_minimized = false;
};

/// Folder that contains the running executable (assets/shaders live next to it).
std::filesystem::path executableDirectory();

} // namespace ve
