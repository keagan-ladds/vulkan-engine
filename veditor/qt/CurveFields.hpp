#pragma once

// Widgets for values that change along 0..1 (ve/core/Curve.hpp). makeFieldWidget (Fields.hpp) gives them to fields.

#include "Fields.hpp"

namespace veditor {

/// A curve whose points can be dragged, added and taken away.
/// @param field its min and max are those of the curve's values
FieldWidget* makeCurveWidget(const ve::FieldInfo& field);
/// A bar of colour with marks: drag them, and change the chosen one's colour, brightness and opacity.
FieldWidget* makeGradientWidget();

} // namespace veditor
