#pragma once

// =============================================================================
// Display - how the game's window sits on the screen, as plain data
// (EngineConfig holds one, Window::setDisplay changes it while running).
// =============================================================================

namespace ve {

/// How the window sits on its display.
enum class WindowMode {
    Windowed,   ///< A window with a title bar.
    Borderless, ///< Covers the display at the desktop's own resolution; switching to other programs is instant.
    Fullscreen, ///< Has the display to itself and switches it to the chosen resolution.
};

/// A window mode and resolution (Window::setDisplay, Window::display).
struct DisplaySettings {
    WindowMode mode = WindowMode::Windowed; ///< See WindowMode.
    /// Width in pixels. 0 (or height 0): Fullscreen takes the display's current resolution, Windowed three
    /// quarters of it. Borderless always has the display's own; for fewer pixels there use
    /// RendererSettings::renderScale or an upscaler.
    int width = 0;
    int height = 0;   ///< Height in pixels (see width).
    int display = -1; ///< Which display, 0 = the first (Window::displayNames); -1 = the one the window is on.
    bool operator==(const DisplaySettings&) const = default; ///< Field-wise equality.
};

} // namespace ve
