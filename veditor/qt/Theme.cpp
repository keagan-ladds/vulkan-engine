#include "Theme.hpp"

#include <QApplication>
#include <QFont>
#include <QHash>
#include <QPainter>
#include <QPalette>
#include <QStyleFactory>
#include <QSvgRenderer>

namespace veditor {

void applyTheme(QApplication& app)
{
    app.setStyle(QStyleFactory::create("Fusion"));
    QPalette p;
    const QColor window(0x24, 0x24, 0x24), base(0x1a, 0x1a, 0x1a), button(0x33, 0x33, 0x33);
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, colors::kText);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, QColor(0x1f, 0x1f, 0x1f));
    p.setColor(QPalette::Text, colors::kText);
    p.setColor(QPalette::PlaceholderText, QColor(0x70, 0x70, 0x70));
    p.setColor(QPalette::Button, button);
    p.setColor(QPalette::ButtonText, colors::kText);
    p.setColor(QPalette::Highlight, colors::kAccent);
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::ToolTipBase, QColor(0x3a, 0x3a, 0x3a));
    p.setColor(QPalette::ToolTipText, colors::kText);
    p.setColor(QPalette::Link, colors::kPrefab);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) p.setColor(QPalette::Disabled, role, QColor(0x68, 0x68, 0x68));
    p.setColor(QPalette::Disabled, QPalette::Base, QColor(0x26, 0x26, 0x26));
    app.setPalette(p);
    QFont font = app.font();
    font.setPointSizeF(9.0);
    app.setFont(font);
    app.setStyleSheet(R"(
QMainWindow, QDialog { background: #181818; }
QToolTip { border: 1px solid #505050; padding: 4px; color: #d4d4d4; background: #3a3a3a; }
QMenuBar { background: #181818; padding: 2px 6px; }
QMenuBar::item { padding: 5px 10px; border-radius: 4px; background: transparent; }
QMenuBar::item:selected { background: #353535; }
QMenu { background: #2a2a2a; border: 1px solid #454545; padding: 5px; }
QMenu::item { padding: 5px 28px 5px 24px; border-radius: 4px; }
QMenu::item:selected { background: #2f7dd1; color: white; }
QMenu::item:disabled { color: #686868; background: transparent; }
QMenu::separator { height: 1px; background: #404040; margin: 5px 8px; }
QToolBar { background: #1f1f1f; border: none; border-top: 1px solid #111; border-bottom: 1px solid #111; padding: 4px 8px; spacing: 3px; }
QToolBar::separator { width: 1px; background: #3a3a3a; margin: 4px 6px; }
QToolButton { border: none; border-radius: 4px; padding: 5px; background: transparent; }
QToolButton:hover { background: #383838; }
QToolButton:checked { background: #2f7dd1; }
QPushButton#listFile { background: #151515; border: 1px solid #383838; padding: 3px 6px; text-align: left; }
QPushButton#listFile:hover { border-color: #505050; }
QToolButton#listUp, QToolButton#listDown, QToolButton#listRemove, QToolButton#listBrowse { padding: 3px 1px; color: #a8a8a8; }
QToolButton#listUp:disabled, QToolButton#listDown:disabled { color: #4a4a4a; }
QToolButton#listAdd { color: #a8a8a8; padding: 3px 6px; }
QStatusBar { background: #181818; color: #8a8a8a; }
QStatusBar::item { border: none; }
QStatusBar QLabel { padding: 2px 8px; color: #a0a0a0; }
QLineEdit, QAbstractSpinBox, QComboBox, QPlainTextEdit { background: #151515; border: 1px solid #383838; border-radius: 4px; padding: 3px 6px; selection-background-color: #2f7dd1; }
QAbstractSpinBox { padding: 0; }
QAbstractSpinBox QLineEdit, QAbstractSpinBox QLineEdit:hover, QAbstractSpinBox QLineEdit:focus { border: none; background: transparent; padding: 3px 5px; }
QLineEdit:hover, QAbstractSpinBox:hover, QComboBox:hover { border-color: #505050; }
QLineEdit:focus, QAbstractSpinBox:focus, QComboBox:focus, QPlainTextEdit:focus { border-color: #2f7dd1; }
QLineEdit:disabled, QAbstractSpinBox:disabled, QComboBox:disabled { color: #686868; background: #202020; }
QPushButton { background: #353535; border: 1px solid #454545; border-radius: 4px; padding: 5px 14px; }
QPushButton:hover { background: #404040; }
QPushButton:pressed { background: #2b2b2b; }
QPushButton:checked { background: #2f7dd1; border-color: #2f7dd1; color: white; }
QPushButton:default { background: #2f7dd1; border-color: #2f7dd1; color: white; }
QPushButton:disabled { color: #686868; background: #2a2a2a; }
QTreeWidget, QListWidget { background: #1a1a1a; border: none; outline: none; }
QTreeWidget::item, QListWidget::item { padding: 3px 2px; }
QTreeWidget::item:hover, QListWidget::item:hover { background: #2a2a2a; }
QTreeWidget::item:selected, QListWidget::item:selected { background: #28527c; color: white; }
QScrollArea { border: none; background: #242424; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
QScrollBar::handle { background: #454545; border-radius: 4px; margin: 1px; min-height: 24px; min-width: 24px; }
QScrollBar::handle:hover { background: #5a5a5a; }
QScrollBar::add-line, QScrollBar::sub-line, QScrollBar::add-page, QScrollBar::sub-page { background: none; border: none; width: 0; height: 0; }
QTabWidget::pane { border: none; }
QTabWidget > QTabBar { background: transparent; }
QTabBar::tab { background: transparent; color: #8a8a8a; padding: 5px 12px; border: none; border-bottom: 2px solid transparent; }
QTabBar::tab:hover { color: #d4d4d4; }
QTabBar::tab:selected { color: #e4e4e4; border-bottom-color: #2f7dd1; }
QSplitter::handle { background: #181818; }
QHeaderView::section { background: #242424; color: #8a8a8a; border: none; padding: 4px 6px; }
#log { background: #1a1a1a; border: none; border-radius: 0; }
#notice { color: #ffd166; }
#problem { color: #ff7366; }
#sectionHeader { background: #2f2f2f; border: none; border-top: 1px solid #1a1a1a; }
#sectionTitle { font-weight: 600; text-align: left; border: none; background: transparent; padding: 6px 4px; }
#fieldGroup { color: #c4c4c4; font-weight: 600; text-align: left; border: none; border-top: 1px solid #333333; border-radius: 0; background: transparent; padding: 6px 0 3px 0; }
#fieldGroup:hover { color: #e4e4e4; background: transparent; }
#dim { color: #8a8a8a; }
#rangeEnd { border-top-left-radius: 4px; border-bottom-left-radius: 4px; background: #3a3a3a; color: #b0b0b0; }
#axisX, #axisY, #axisZ, #axisW { border-top-left-radius: 4px; border-bottom-left-radius: 4px; color: white; font-weight: 600; }
#axisX { background: #a8363d; } #axisY { background: #4c8a35; } #axisZ { background: #2d62ad; } #axisW { background: #666666; }
#axisX:disabled, #axisY:disabled, #axisZ:disabled, #axisW:disabled { background: #333333; color: #686868; }
#axisValue { border-top-left-radius: 0; border-bottom-left-radius: 0; }
)");
}

QString dockStyle()
{
    return R"(
ads--CDockContainerWidget, ads--CDockSplitter { background: #111111; }
ads--CDockSplitter::handle { background: #111111; }
ads--CDockAreaWidget { background: #242424; border: none; }
ads--CDockAreaTitleBar { background: #181818; border: none; padding: 0; }
ads--CDockWidgetTab { background: #181818; border: none; border-top-left-radius: 5px; border-top-right-radius: 5px; padding: 3px 8px; margin-right: 2px; }
ads--CDockWidgetTab QLabel { color: #8a8a8a; }
ads--CDockWidgetTab[activeTab="true"] { background: #242424; border-top: 2px solid #2f7dd1; }
ads--CDockWidgetTab[activeTab="true"] QLabel { color: #e4e4e4; }
ads--CDockWidget { background: #242424; border: none; }
ads--CFloatingDockContainer { background: #181818; }
ads--CTitleBarButton { padding: 2px; border: none; background: transparent; }
ads--CTitleBarButton:hover { background: #383838; border-radius: 3px; }
#tabCloseButton { border: none; background: transparent; padding: 0; margin-left: 4px; }
#tabCloseButton:hover { background: #505050; border-radius: 3px; }
#layerAdd::menu-indicator { image: none; }
)";
}

QIcon icon(const QString& name, const QColor& color)
{
    static const QHash<QString, QString> shapes{
        {"play", R"(<path d="M7 4l13 8-13 8z" fill="COLOR"/>)"},
        {"playWindow", R"(<path d="M3 4h18v16H3zM3 8h18"/><path d="M10 10.5l5 3.5-5 3.5z" fill="COLOR"/>)"},
        {"pause", R"(<rect x="6" y="5" width="4" height="14" fill="COLOR"/><rect x="14" y="5" width="4" height="14" fill="COLOR"/>)"},
        {"stop", R"(<rect x="5" y="5" width="14" height="14" rx="2" fill="COLOR"/>)"},
        {"save", R"(<path d="M4 4h13l3 3v13H4zM8 4v5h8V4M8 20v-7h8v7"/>)"},
        {"undo", R"(<path d="M9 14L4 9l5-5M4 9h10a6 6 0 010 12h-3"/>)"},
        {"redo", R"(<path d="M15 14l5-5-5-5M20 9H10a6 6 0 000 12h3"/>)"},
        {"move", R"(<path d="M12 3v18M3 12h18M9 6l3-3 3 3M9 18l3 3 3-3M6 9l-3 3 3 3M18 9l3 3-3 3"/>)"},
        {"rotate", R"(<path d="M20 12a8 8 0 11-2.5-5.8M20 3v5h-5"/>)"},
        {"scale", R"(<path d="M4 13v7h7M20 11V4h-7M4 20L20 4"/>)"},
        {"world", R"(<circle cx="12" cy="12" r="8.5"/><path d="M3.5 12h17M12 3.5c5 5 5 12 0 17c-5-5-5-12 0-17"/>)"},
        {"snap", R"(<path d="M6 4v8a6 6 0 0012 0V4h-4v8a2 2 0 01-4 0V4zM6 8h4M14 8h4"/>)"},
        {"cube", R"(<path d="M12 3l8 4.5v9L12 21l-8-4.5v-9zM4 7.5l8 4.5 8-4.5M12 12v9"/>)"},
        {"light", R"(<path d="M9 18h6M10 21h4M12 3a6 6 0 00-3.5 10.9V16h7v-2.1A6 6 0 0012 3z"/>)"},
        {"camera", R"(<path d="M3 7h12v10H3zM15 11l6-3v8l-6-3z"/>)"},
        {"close", R"(<path d="M7 7l10 10M17 7L7 17"/>)"},
        {"pin", R"(<path d="M9 4h6v7l3 3H6l3-3zM12 14v7"/>)"},
        {"folder", R"(<path d="M3 6h6l2 2h10v11H3z"/>)"},
        {"reset", R"(<path d="M4 12a8 8 0 102.5-5.8M4 3v5h5"/>)"},
        {"open", R"(<path d="M10 5H5v14h14v-5M14 4h6v6M20 4l-9 9"/>)"},
        {"more", R"(<circle cx="12" cy="5" r="1.5" fill="COLOR"/><circle cx="12" cy="12" r="1.5" fill="COLOR"/><circle cx="12" cy="19" r="1.5" fill="COLOR"/>)"},
        {"terrain", R"(<path d="M3 19l6-10 4 6 2-3 6 7z"/>)"},
        {"water", R"(<path d="M3 9c3-3 6 3 9 0s6 3 9 0M3 15c3-3 6 3 9 0s6 3 9 0"/>)"},
        {"spline", R"(<path d="M5 19C5 8 19 16 19 5"/><circle cx="5" cy="19" r="2"/><circle cx="19" cy="5" r="2"/>)"},
        {"sound", R"(<path d="M4 9h4l5-4v14l-5-4H4zM16 9a4 4 0 010 6M18.5 6.5a8 8 0 010 11"/>)"},
        {"effect", R"(<path d="M12 3l2 6.5L20 12l-6 2.5L12 21l-2-6.5L4 12l6-2.5z"/>)"},
        {"probe", R"(<circle cx="12" cy="12" r="8.5"/><path d="M8 9a5 5 0 014-2.5"/>)"},
        {"environment", R"(<circle cx="12" cy="12" r="4"/><path d="M12 3v2M12 19v2M3 12h2M19 12h2M5.6 5.6L7 7M17 17l1.4 1.4M5.6 18.4L7 17M17 7l1.4-1.4"/>)"},
        {"plant", R"(<path d="M12 21v-9M12 12C12 7 8 5 4 5c0 4 3 7 8 7zM12 14c0-4 4-6 8-6 0 4-3 6-8 6z"/>)"},
        {"empty", R"(<circle cx="12" cy="12" r="3"/>)"},
    };
    static QHash<QString, QIcon> made;
    const QString key = name + color.name();
    if (const auto it = made.constFind(key); it != made.constEnd()) return *it;
    const auto shape = shapes.constFind(name);
    if (shape == shapes.constEnd()) return {};
    QIcon out;
    for (const auto& [mode, tint] : {std::pair{QIcon::Normal, color}, std::pair{QIcon::Disabled, QColor(0x58, 0x58, 0x58)}}) {
        const QString svg = QString(R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="COLOR" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">%1</svg>)")
                                .arg(*shape)
                                .replace("COLOR", tint.name());
        QSvgRenderer renderer(svg.toUtf8());
        for (const int size : {16, 20, 32, 48}) {
            QPixmap map(size, size);
            map.fill(Qt::transparent);
            QPainter painter(&map);
            renderer.render(&painter);
            painter.end();
            out.addPixmap(map, mode);
        }
    }
    return made[key] = out;
}

} // namespace veditor
