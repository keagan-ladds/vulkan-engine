#pragma once

// =============================================================================
// EditorHook - what the engine knows about an editor running on top of it. The
// editor itself is a library of its own (editor/, ve_editor) that only programs
// for making games link: it installs itself with Engine::setEditor.
// =============================================================================

namespace ve {

/// An editor, as the engine's frame loop calls it.
class EditorHook {
public:
    virtual ~EditorHook() = default;
    /// The engine ends: let go of the scene and the GPU. Nothing is called after it.
    virtual void shutdown() = 0;
    /// At the start of a frame, before anything updates.
    /// @param realDt seconds since the last one, also while the game is paused
    virtual void beginFrame(float realDt) = 0;
    /// Inside the frame's ImGui part: draws over the view.
    virtual void onGui() = 0;
    /// Whether the world stands still for editing.
    virtual bool paused() const = 0;
    /// paused(), or about to be: loading then shows no loading screen of the game's.
    virtual bool editing() const = 0;
    /// Every object was destroyed and made again with the same ids (the game's code was replaced).
    virtual void sceneReplaced() = 0;
};

} // namespace ve
