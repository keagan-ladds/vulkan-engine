#pragma once

// How the editor looks: colours, fonts, icons.

#include <QColor>
#include <QIcon>
#include <QString>

class QApplication;

namespace veditor {

/// The colours widgets that draw themselves use (the rest is in the style sheet).
namespace colors {
inline const QColor kText(0xd4, 0xd4, 0xd4), kDim(0x8a, 0x8a, 0x8a), kAccent(0x2f, 0x7d, 0xd1), kPrefab(0x7f, 0xb8, 0xff), kInactive(0xb0, 0x80, 0x80),
    kMixed(0xe8, 0xb0, 0x48), kError(0xff, 0x73, 0x66), kWarning(0xff, 0xd1, 0x66), kGood(0x8c, 0xd9, 0x8c);
} // namespace colors

/// Dark, flat, small text: for the whole program.
void applyTheme(QApplication& app);
/// The style sheet of the docking library's parts.
QString dockStyle();
/// An icon by name ("play", "playWindow", "pause", "stop", "save", "move", "rotate", "scale", "undo", "redo", "world", "snap",
/// "cube", "light", "camera", "close", "pin", "folder", "reset", "empty"); an empty one if there is none.
/// @param color of its lines
QIcon icon(const QString& name, const QColor& color = colors::kText);

} // namespace veditor
