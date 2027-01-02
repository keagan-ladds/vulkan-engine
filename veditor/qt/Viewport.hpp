#pragma once

// The part of the editor's window the engine draws into: a native window of its
// own inside the Qt one, whose keyboard and mouse go to the engine as SDL events.

#include <ve/core/WindowHost.hpp>

#include <QPoint>
#include <QWindow>

#include <functional>
#include <optional>
#include <string>

class QMimeData;

namespace veditor {

/// The engine's window inside the editor's.
class Viewport : public QWindow, public ve::WindowHost {
public:
    Viewport(); ///< A native window, not shown until it is put into a widget.

    std::function<void(const std::string&)> onTitle; ///< The engine names what is open.
    /// Something is dragged over the view, or away from it.
    enum class Drag { Over, Drop, Leave };
    /// Called with what it is (null: Leave) and the pixel of the engine's window it is at.
    /// @return whether it can be dropped there
    std::function<bool(Drag what, const QMimeData* data, glm::vec2 pixel)> onDrag;

    /// The game is played by a program and not by the user: when it takes the mouse, the real one and
    /// the keyboard stay where they are. Until this is turned off, or the user clicks into the view.
    void playQuietly(bool quiet);
    bool quiet() const { return m_quiet; } ///< See playQuietly().
    /// Presses or releases a key for the game, as if on the keyboard.
    void sendKey(int scancode, bool down);
    /// Presses or releases a mouse button (SDL_BUTTON_LEFT...) where the pointer was put last.
    void sendMouseButton(int button, bool down);
    /// Moves the pointer.
    /// @param at the pixel of the engine's window; nothing: where it is
    /// @param by how far the mouse was moved, in pixels, for a game that holds the pointer
    void sendMouseMove(std::optional<glm::vec2> at, glm::vec2 by);
    /// Turns the wheel; away from the user is positive.
    void sendWheel(float steps);
    /// Types text.
    void sendText(const std::string& utf8);

    std::vector<const char*> vulkanExtensions() const override;
    VkSurfaceKHR createSurface(VkInstance instance) const override;
    glm::ivec2 pixels() const override;
    bool minimized() const override;
    float displayScale() const override { return float(devicePixelRatio()); }
    void setTitle(const std::string& title) override;
    void captureMouse(bool captured) override;

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    bool event(QEvent* event) override;

private:
    void sendButton(const QMouseEvent& event, bool down);
    void sendKey(const QKeyEvent& event, bool down);
    void sendWindow(int what);

    bool m_captured = false;
    bool m_quiet = false; ///< playQuietly()
    QPoint m_held;       ///< captured: where the mouse was on the screen, and is put back to
    QPoint m_back;       ///< captured: where it was before, and goes when it is let go
    QPointF m_last;      ///< the mouse, in this window
};

} // namespace veditor
