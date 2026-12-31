#pragma once

// =============================================================================
// WindowHost - a window the engine draws into without owning it.
//
// A program with its own user interface (the editor) gives the engine a part
// of its window: it implements this, puts it in EngineConfig::windowHost, and
// calls Engine::step() from its own event loop instead of Engine::run().
// Keyboard and mouse reach the engine as SDL events the host pushes
// (SDL_PushEvent), with mouse positions in pixels from the top left.
// =============================================================================

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include <string>
#include <vector>

namespace ve {

/// A window made by the program around the engine. It must outlive the Engine.
class WindowHost {
public:
    virtual ~WindowHost() = default;

    /// Instance extensions Vulkan needs to present to this window.
    virtual std::vector<const char*> vulkanExtensions() const = 0;
    /// Creates the Vulkan surface for this window (the engine destroys it). Throws std::runtime_error if it can't.
    virtual VkSurfaceKHR createSurface(VkInstance instance) const = 0;
    /// The window's size in pixels; (0, 0) = nothing to draw into now.
    virtual glm::ivec2 pixels() const = 0;
    /// Whether drawing would be wasted (minimised): the engine then runs no frames.
    virtual bool minimized() const { return false; }
    /// How much larger than at 100 % interfaces are on this window's display (1.5 = 150 %).
    virtual float displayScale() const { return 1.0f; }
    /// The engine names what it shows (the scene, the game).
    virtual void setTitle(const std::string& title) { (void)title; }
    /// Hides the mouse and keeps it in the window (true), or lets it go. While captured,
    /// the host sends motion events whose relative part keeps counting at the window's edge.
    virtual void captureMouse(bool captured) { (void)captured; }
};

} // namespace ve
