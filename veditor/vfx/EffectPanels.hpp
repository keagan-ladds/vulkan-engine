#pragma once

class QWidget;

namespace veditor {

class EffectWindow;

/// The open effect's layers, one under the other, and when each plays.
QWidget* makeEffectTimeline(EffectWindow& window);
/// The values of the selected layer, its modules, and the effect itself with its controls.
QWidget* makeEffectValues(EffectWindow& window);

} // namespace veditor
