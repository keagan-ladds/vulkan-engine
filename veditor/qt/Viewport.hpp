#pragma once

// The part of the editor's window the engine draws into: a native window of its
// own inside the Qt one, whose keyboard and mouse go to the engine as SDL events.

#include <ve/core/WindowHost.hpp>

#include <QPoint>
#include <QWindow>

#include <functional>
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
    QPoint m_held;       ///< captured: where the mouse was on the screen, and is put back to
    QPoint m_back;       ///< captured: where it was before, and goes when it is let go
    QPointF m_last;      ///< the mouse, in this window
};

} // namespace veditor
