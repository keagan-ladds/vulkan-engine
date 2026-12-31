#pragma once

// =============================================================================
// UiLayer - Dear ImGui integration.
//
// Any GameObject/Component can draw UI in its onGui() hook with plain ImGui
// calls (#include <imgui.h>). The UI is rendered on top of the final image by
// UiPass. F1 toggles the engine's debug overlay (stats, renderer settings,
// every render pass with an enable toggle and its own settings).
// =============================================================================

#include "ve/render/RenderGraph.hpp"

#include <glm/glm.hpp>

#include <functional>
#include <string>
#include <utility>
#include <vector>

union SDL_Event;

namespace ve {

class Engine;

/// ImGui integration: input, frames, fonts, and the F1 debug overlay (Engine::ui()).
class UiLayer {
public:
    /// Engine: sets up ImGui for the window and renderer.
    void init(Engine& engine);
    /// Engine: tears ImGui down.
    void shutdown();

    /// Engine: feeds an SDL event to ImGui.
    void processEvent(const SDL_Event& event);
    /// Engine: starts the ImGui frame (before gameplay's onGui).
    void beginFrame();
    /// Draws the F1 overlay (stats, settings, profiler) when debugOverlay is on.
    void drawDebugOverlay();
    /// Ends the ImGui frame if the renderer skipped drawing (e.g. minimized).
    void endFrameIfNotRendered();

    bool debugOverlay = false;  ///< Show the F1 overlay.
    /// Adds a collapsible section to the F1 overlay (after the built-in ones):
    /// `draw` makes ImGui calls. Modules the ui module can't see (network...)
    /// add theirs this way.
    void addOverlaySection(const std::string& title, std::function<void()> draw);
    /// Sets how large the interface is drawn, from the next frame on.
    /// @param scale 1 = 100 %, 1.5 = half as large again (clamped to 0.5..4); 0 (the default) follows the
    ///        display's scaling in steps of 25 %, less in a small window so that at least 1600 x 900 units
    ///        fit, and is 1 in headless runs.
    ///
    /// Everything ImGui draws grows together: its coordinates (io.DisplaySize, mouse positions, window
    /// sizes) are units of `scale()` pixels, and fonts are drawn at the size they have on screen. Game UI
    /// (ve::ui) is laid out against its reference size and looks the same at any scale.
    void setScale(float scale) { m_wantedScale = scale; }
    /// Screen pixels per interface unit this frame.
    float scale() const { return m_scale; }
    /// A position in the window as input reports it (Input::mousePosition()), in interface units.
    glm::vec2 fromWindow(glm::vec2 position) const { return position * m_unitsPerWindow; }
    /// ImGui wants the keyboard (a text field is active): gameplay shouldn't read keys.
    bool wantsKeyboard() const;
    /// ImGui wants the mouse (pointer over a window): gameplay shouldn't read the mouse.
    bool wantsMouse() const;

private:
    friend class UiPass;
    Engine* m_engine = nullptr;
    bool m_initialized = false;
    /// ImGui's keyboard and mouse from a WindowHost's events (the SDL backend needs an SDL window).
    void processHostedEvent(const SDL_Event& event);
    bool m_windowless = false; ///< no SDL window (null-GPU server, or a WindowHost's): no SDL platform backend
    bool m_rendered = false;
    void applyScale(); ///< picks m_scale for this frame and rebuilds the font for a new one
    float m_wantedScale = 0.0f; ///< setScale
    float m_scale = 1.0f;
    glm::vec2 m_unitsPerWindow{1.0f}; ///< interface units per unit of a mouse position
    std::vector<std::pair<std::string, std::function<void()>>> m_sections; ///< addOverlaySection
    float m_frameTimes[120]{};
    int m_frameTimeIndex = 0;
};

/// The render pass that draws ImGui (and the game UI) over the frame.
class UiPass : public RenderPass {
public:
    /// Draws `layer`'s ImGui frame; also runs during loading screens.
    explicit UiPass(UiLayer& layer) : RenderPass("UI", RenderStage::Overlay), m_layer(layer) { runsWhileLoading = true; }
    ~UiPass() override;
    void declare(PassBuilder& builder) override;
    void execute(RenderContext& ctx) override;

private:
    void createHdrPipeline();

    UiLayer& m_layer;
    // For the backbuffer of HDR displays (made when first drawn; the backend has one for SDR).
    VkPipeline m_hdrPipeline = VK_NULL_HANDLE;
    VkPipelineLayout m_hdrLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_hdrSetLayout = VK_NULL_HANDLE;
};

} // namespace ve
