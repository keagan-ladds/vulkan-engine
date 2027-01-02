#include "Viewport.hpp"

#include <QCursor>
#include <QDropEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>

#include <SDL.h>

#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#include <vulkan/vulkan_win32.h>
#elif __has_include(<xcb/xcb.h>)
#include <qguiapplication_platform.h>
#include <xcb/xcb.h>
#include <vulkan/vulkan_xcb.h>
#define VE_VIEWPORT_XCB
#endif

namespace veditor {

namespace {

SDL_Scancode scancodeOf(int key, bool keypad)
{
    if (key >= Qt::Key_A && key <= Qt::Key_Z) return SDL_Scancode(SDL_SCANCODE_A + (key - Qt::Key_A));
    if (key >= Qt::Key_1 && key <= Qt::Key_9) return SDL_Scancode((keypad ? SDL_SCANCODE_KP_1 : SDL_SCANCODE_1) + (key - Qt::Key_1));
    if (key == Qt::Key_0) return keypad ? SDL_SCANCODE_KP_0 : SDL_SCANCODE_0;
    if (key >= Qt::Key_F1 && key <= Qt::Key_F12) return SDL_Scancode(SDL_SCANCODE_F1 + (key - Qt::Key_F1));
    switch (key) {
    case Qt::Key_Escape: return SDL_SCANCODE_ESCAPE;
    case Qt::Key_Tab:
    case Qt::Key_Backtab: return SDL_SCANCODE_TAB;
    case Qt::Key_Backspace: return SDL_SCANCODE_BACKSPACE;
    case Qt::Key_Return: return SDL_SCANCODE_RETURN;
    case Qt::Key_Enter: return SDL_SCANCODE_KP_ENTER;
    case Qt::Key_Insert: return SDL_SCANCODE_INSERT;
    case Qt::Key_Delete: return SDL_SCANCODE_DELETE;
    case Qt::Key_Home: return SDL_SCANCODE_HOME;
    case Qt::Key_End: return SDL_SCANCODE_END;
    case Qt::Key_PageUp: return SDL_SCANCODE_PAGEUP;
    case Qt::Key_PageDown: return SDL_SCANCODE_PAGEDOWN;
    case Qt::Key_Left: return SDL_SCANCODE_LEFT;
    case Qt::Key_Right: return SDL_SCANCODE_RIGHT;
    case Qt::Key_Up: return SDL_SCANCODE_UP;
    case Qt::Key_Down: return SDL_SCANCODE_DOWN;
    case Qt::Key_Shift: return SDL_SCANCODE_LSHIFT;
    case Qt::Key_Control: return SDL_SCANCODE_LCTRL;
    case Qt::Key_Alt: return SDL_SCANCODE_LALT;
    case Qt::Key_Meta: return SDL_SCANCODE_LGUI;
    case Qt::Key_Space: return SDL_SCANCODE_SPACE;
    case Qt::Key_Minus: return keypad ? SDL_SCANCODE_KP_MINUS : SDL_SCANCODE_MINUS;
    case Qt::Key_Plus: return SDL_SCANCODE_KP_PLUS;
    case Qt::Key_Equal: return SDL_SCANCODE_EQUALS;
    case Qt::Key_Comma: return SDL_SCANCODE_COMMA;
    case Qt::Key_Period: return SDL_SCANCODE_PERIOD;
    case Qt::Key_Slash: return SDL_SCANCODE_SLASH;
    case Qt::Key_Semicolon: return SDL_SCANCODE_SEMICOLON;
    case Qt::Key_Apostrophe: return SDL_SCANCODE_APOSTROPHE;
    case Qt::Key_BracketLeft: return SDL_SCANCODE_LEFTBRACKET;
    case Qt::Key_BracketRight: return SDL_SCANCODE_RIGHTBRACKET;
    case Qt::Key_Backslash: return SDL_SCANCODE_BACKSLASH;
    case Qt::Key_QuoteLeft: return SDL_SCANCODE_GRAVE;
    default: return SDL_SCANCODE_UNKNOWN;
    }
}

// (SDL's own table needs its video subsystem, which isn't running.)
SDL_Keycode keycodeOf(SDL_Scancode code, int key)
{
    switch (code) {
    case SDL_SCANCODE_ESCAPE: return SDLK_ESCAPE;
    case SDL_SCANCODE_TAB: return SDLK_TAB;
    case SDL_SCANCODE_BACKSPACE: return SDLK_BACKSPACE;
    case SDL_SCANCODE_RETURN: return SDLK_RETURN;
    case SDL_SCANCODE_DELETE: return SDLK_DELETE;
    default: break;
    }
    if (key >= Qt::Key_A && key <= Qt::Key_Z) return 'a' + (key - Qt::Key_A);
    if (key >= 0x20 && key < 0x7f && (code < SDL_SCANCODE_KP_DIVIDE || code > SDL_SCANCODE_KP_PERIOD)) return key;
    return SDL_SCANCODE_TO_KEYCODE(code);
}

Uint16 modifiersOf(Qt::KeyboardModifiers m)
{
    int out = KMOD_NONE;
    if (m & Qt::ShiftModifier) out |= KMOD_LSHIFT;
    if (m & Qt::ControlModifier) out |= KMOD_LCTRL;
    if (m & Qt::AltModifier) out |= KMOD_LALT;
    return Uint16(out);
}

} // namespace

Viewport::Viewport()
{
    setSurfaceType(QSurface::VulkanSurface);
    resize(1280, 720);
    create();
}

std::vector<const char*> Viewport::vulkanExtensions() const
{
#ifdef _WIN32
    return {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
#elif defined(VE_VIEWPORT_XCB)
    return {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_XCB_SURFACE_EXTENSION_NAME};
#else
    return {VK_KHR_SURFACE_EXTENSION_NAME};
#endif
}

VkSurfaceKHR Viewport::createSurface(VkInstance instance) const
{
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    [[maybe_unused]] auto function = [&](const char* name) { return vkGetInstanceProcAddr(instance, name); };
#ifdef _WIN32
    VkWin32SurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    info.hinstance = GetModuleHandleW(nullptr);
    info.hwnd = reinterpret_cast<HWND>(winId());
    const auto create = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(function("vkCreateWin32SurfaceKHR"));
    if (!create || create(instance, &info, nullptr, &surface) != VK_SUCCESS) surface = VK_NULL_HANDLE;
#elif defined(VE_VIEWPORT_XCB)
    if (const auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>()) {
        VkXcbSurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR};
        info.connection = x11->connection();
        info.window = xcb_window_t(winId());
        const auto create = reinterpret_cast<PFN_vkCreateXcbSurfaceKHR>(function("vkCreateXcbSurfaceKHR"));
        if (!create || create(instance, &info, nullptr, &surface) != VK_SUCCESS) surface = VK_NULL_HANDLE;
    }
#endif
    if (!surface) throw std::runtime_error("Vulkan can't draw into the editor's window on this system");
    return surface;
}

glm::ivec2 Viewport::pixels() const
{
    const qreal scale = devicePixelRatio();
    return {int(std::lround(width() * scale)), int(std::lround(height() * scale))};
}

bool Viewport::minimized() const
{
    const QWindow* top = this;
    while (top->parent()) top = top->parent();
    return (top->windowStates() & Qt::WindowMinimized) != 0;
}

void Viewport::setTitle(const std::string& title)
{
    if (onTitle) onTitle(title);
}

void Viewport::captureMouse(bool captured)
{
    if (captured == m_captured) return;
    m_captured = captured;
    if (m_quiet) return;
    if (captured) {
        requestActivate(); // (Play was pressed in the toolbar: the keys are the game's now)
        m_held = m_back = QCursor::pos();
        // Movements only come while the mouse is over this window.
        if (isExposed() && !QRect({}, size()).contains(mapFromGlobal(m_held))) QCursor::setPos(m_held = mapToGlobal(QRect({}, size()).center()));
        setCursor(Qt::BlankCursor);
    } else {
        QCursor::setPos(m_back);
        unsetCursor();
    }
}

void Viewport::playQuietly(bool quiet)
{
    if (quiet == m_quiet) return;
    // (What captureMouse() does goes by m_quiet: let go of the mouse in the old way, take it in the new one.)
    const bool captured = m_captured;
    if (captured) captureMouse(false);
    m_quiet = quiet;
    if (captured) captureMouse(true);
}

void Viewport::mousePressEvent(QMouseEvent* event)
{
    playQuietly(false); // (the user takes over)
    requestActivate(); // (keys go where the mouse was used)
    sendButton(*event, true);
}

void Viewport::mouseReleaseEvent(QMouseEvent* event) { sendButton(*event, false); }

void Viewport::sendButton(const QMouseEvent& event, bool down)
{
    int button = 0;
    switch (event.button()) {
    case Qt::LeftButton: button = SDL_BUTTON_LEFT; break;
    case Qt::MiddleButton: button = SDL_BUTTON_MIDDLE; break;
    case Qt::RightButton: button = SDL_BUTTON_RIGHT; break;
    case Qt::BackButton: button = SDL_BUTTON_X1; break;
    case Qt::ForwardButton: button = SDL_BUTTON_X2; break;
    default: return;
    }
    if (!m_captured) mouseMoveEvent(const_cast<QMouseEvent*>(&event)); // (a click where no movement was seen before)
    SDL_Event e{};
    e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    e.button.button = Uint8(button);
    e.button.state = down ? SDL_PRESSED : SDL_RELEASED;
    e.button.clicks = 1;
    e.button.x = int(m_last.x() * devicePixelRatio());
    e.button.y = int(m_last.y() * devicePixelRatio());
    SDL_PushEvent(&e);
}

void Viewport::mouseMoveEvent(QMouseEvent* event)
{
    if (m_captured && m_quiet) return;
    const qreal scale = devicePixelRatio();
    QPointF moved = event->position() - m_last;
    if (m_captured) {
        // Every movement counts from where the mouse is held, and it is put back there.
        const QPoint away = QCursor::pos() - m_held;
        if (away.isNull()) return;
        moved = away;
        QCursor::setPos(m_held);
    } else {
        m_last = event->position();
    }
    SDL_Event e{};
    e.type = SDL_MOUSEMOTION;
    e.motion.x = int(m_last.x() * scale);
    e.motion.y = int(m_last.y() * scale);
    e.motion.xrel = int(std::lround(moved.x() * scale));
    e.motion.yrel = int(std::lround(moved.y() * scale));
    SDL_PushEvent(&e);
}

void Viewport::wheelEvent(QWheelEvent* event)
{
    SDL_Event e{};
    e.type = SDL_MOUSEWHEEL;
    e.wheel.preciseX = float(event->angleDelta().x()) / 120.0f;
    e.wheel.preciseY = float(event->angleDelta().y()) / 120.0f;
    e.wheel.x = int(e.wheel.preciseX);
    e.wheel.y = int(e.wheel.preciseY);
    SDL_PushEvent(&e);
}

void Viewport::keyPressEvent(QKeyEvent* event) { sendKey(*event, true); }

void Viewport::keyReleaseEvent(QKeyEvent* event)
{
    if (!event->isAutoRepeat()) sendKey(*event, false);
}

void Viewport::sendKey(const QKeyEvent& event, bool down)
{
    SDL_Event e{};
    const SDL_Scancode code = scancodeOf(event.key(), (event.modifiers() & Qt::KeypadModifier) != 0);
    if (code != SDL_SCANCODE_UNKNOWN) {
        e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
        e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
        e.key.repeat = event.isAutoRepeat();
        e.key.keysym.scancode = code;
        e.key.keysym.sym = keycodeOf(code, event.key());
        e.key.keysym.mod = modifiersOf(event.modifiers());
        SDL_PushEvent(&e);
    }
    if (!down || (event.modifiers() & (Qt::ControlModifier | Qt::AltModifier)) == Qt::ControlModifier) return;
    const QString text = event.text();
    if (text.isEmpty() || !text.at(0).isPrint()) return;
    const QByteArray utf8 = text.toUtf8();
    if (size_t(utf8.size()) >= sizeof(e.text.text)) return;
    e = {};
    e.type = SDL_TEXTINPUT;
    SDL_strlcpy(e.text.text, utf8.constData(), sizeof(e.text.text));
    SDL_PushEvent(&e);
}

void Viewport::sendKey(int scancode, bool down)
{
    const auto code = SDL_Scancode(scancode);
    int key = 0; // (as Qt calls it, for what is a character)
    if (code >= SDL_SCANCODE_A && code <= SDL_SCANCODE_Z) key = Qt::Key_A + (code - SDL_SCANCODE_A);
    else if (code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_9) key = Qt::Key_1 + (code - SDL_SCANCODE_1);
    else if (code == SDL_SCANCODE_0) key = Qt::Key_0;
    else if (const char* name = SDL_GetScancodeName(code); name[0] && !name[1]) key = name[0];
    else if (code == SDL_SCANCODE_SPACE) key = Qt::Key_Space;
    SDL_Event e{};
    e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
    e.key.keysym.scancode = code;
    e.key.keysym.sym = keycodeOf(code, key);
    SDL_PushEvent(&e);
}

void Viewport::sendMouseButton(int button, bool down)
{
    SDL_Event e{};
    e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    e.button.button = Uint8(button);
    e.button.state = down ? SDL_PRESSED : SDL_RELEASED;
    e.button.clicks = 1;
    e.button.x = int(m_last.x() * devicePixelRatio());
    e.button.y = int(m_last.y() * devicePixelRatio());
    SDL_PushEvent(&e);
}

void Viewport::sendMouseMove(std::optional<glm::vec2> at, glm::vec2 by)
{
    const qreal scale = devicePixelRatio();
    if (at) m_last = QPointF(double(at->x) / scale, double(at->y) / scale);
    SDL_Event e{};
    e.type = SDL_MOUSEMOTION;
    e.motion.x = int(m_last.x() * scale);
    e.motion.y = int(m_last.y() * scale);
    e.motion.xrel = int(std::lround(by.x));
    e.motion.yrel = int(std::lround(by.y));
    SDL_PushEvent(&e);
}

void Viewport::sendWheel(float steps)
{
    SDL_Event e{};
    e.type = SDL_MOUSEWHEEL;
    e.wheel.preciseY = steps;
    e.wheel.y = int(std::lround(steps));
    SDL_PushEvent(&e);
}

void Viewport::sendText(const std::string& utf8)
{
    // (An event holds 31 bytes: a character at a time.)
    for (size_t at = 0; at < utf8.size();) {
        size_t end = at + 1;
        while (end < utf8.size() && (utf8[end] & 0xc0) == 0x80) ++end;
        SDL_Event e{};
        e.type = SDL_TEXTINPUT;
        SDL_strlcpy(e.text.text, utf8.substr(at, std::min<size_t>(end - at, 8)).c_str(), sizeof(e.text.text));
        SDL_PushEvent(&e);
        at = end;
    }
}

void Viewport::sendWindow(int what)
{
    SDL_Event e{};
    e.type = SDL_WINDOWEVENT;
    e.window.event = Uint8(what);
    SDL_PushEvent(&e);
}

void Viewport::focusInEvent(QFocusEvent*) { sendWindow(SDL_WINDOWEVENT_FOCUS_GAINED); }
void Viewport::focusOutEvent(QFocusEvent*)
{
    if (!m_quiet) sendWindow(SDL_WINDOWEVENT_FOCUS_LOST); // (it releases every key)
}

bool Viewport::event(QEvent* event)
{
    switch (event->type()) {
    case QEvent::DragEnter:
    case QEvent::DragMove:
    case QEvent::Drop: {
        auto* drop = static_cast<QDropEvent*>(event); // (QDragEnterEvent and QDragMoveEvent are QDropEvents)
        const QPointF at = drop->position() * devicePixelRatio();
        const bool can = onDrag && onDrag(event->type() == QEvent::Drop ? Drag::Drop : Drag::Over, drop->mimeData(), {float(at.x()), float(at.y())});
        if (can) drop->acceptProposedAction();
        else drop->ignore();
        return true;
    }
    case QEvent::DragLeave:
        if (onDrag) onDrag(Drag::Leave, nullptr, {});
        return true;
    default: break;
    }
    if (event->type() == QEvent::Leave && !m_captured) sendWindow(SDL_WINDOWEVENT_LEAVE);
    return QWindow::event(event);
}

} // namespace veditor
