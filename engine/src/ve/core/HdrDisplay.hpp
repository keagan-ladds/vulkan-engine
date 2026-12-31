#pragma once

// =============================================================================
// HdrDisplay - what the system says of the display a window is on: whether it
// shows high dynamic range now, and how bright it gets. Vulkan offers HDR
// formats but not the display's brightness; on Windows DXGI knows both.
// =============================================================================

namespace ve {

class Window;

/// The display's high dynamic range, as far as the system tells (see queryHdrDisplay()).
struct HdrDisplay {
    bool known = false; ///< The system told: the fields below mean something. Always false outside Windows.
    bool on = false;    ///< It shows HDR now (Windows: "Use HDR" is on for this display).
    /// The brightest it gets, on a small part of the screen, in cd/m²; 0 = it doesn't say.
    float peak = 0.0f;
};

/// Asks the system about the display `window` is on. Takes some milliseconds:
/// call it when the window or display changes, not every frame.
/// @return known = false without an SDL window, or where the system can't tell
HdrDisplay queryHdrDisplay(const Window& window);

} // namespace ve
