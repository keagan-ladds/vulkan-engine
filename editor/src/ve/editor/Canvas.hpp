#pragma once

// =============================================================================
// Canvas - what a map or a plot of the editor is drawn on. The drawing code
// (the World Builder's map, a river's profile) knows only this, not
// what draws it (veditor/qt/QtCanvas.hpp).
//
//   void MyPlot::draw(ve::Canvas& canvas) { canvas.line(points, 0xff40c0ff, 2.0f); }
//
// Places are in the interface's units; colours are ImGui's packed ABGR.
// =============================================================================

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ve {

/// A picture to draw on a canvas. Make another one to change it.
struct CanvasImage {
    int width = 0, height = 0;           ///< Pixels.
    std::vector<uint8_t> pixels;         ///< RGBA, sRGB, rows from the top.
    mutable std::shared_ptr<void> made;  ///< The canvas's own: what it made of the pixels.
};

/// Something to draw on.
class Canvas {
public:
    virtual ~Canvas() = default;
    /// A filled rectangle.
    virtual void rect(glm::vec2 from, glm::vec2 to, uint32_t colour, float rounding = 0.0f) = 0;
    /// A line through points.
    virtual void line(const std::vector<glm::vec2>& points, uint32_t colour, float thickness = 1.0f, bool closed = false) = 0;
    /// A filled convex shape.
    virtual void fill(const std::vector<glm::vec2>& points, uint32_t colour) = 0;
    /// A circle.
    /// @param thickness of its line; 0 = filled
    virtual void circle(glm::vec2 centre, float radius, uint32_t colour, float thickness = 0.0f) = 0;
    /// The size a text takes.
    /// @param wrap the width at which lines break; 0 = they don't
    virtual glm::vec2 textSize(const std::string& text, float wrap = 0.0f) = 0;
    /// A text, from its upper left corner.
    virtual void text(glm::vec2 at, uint32_t colour, const std::string& text, float wrap = 0.0f) = 0;
    /// A picture, stretched over a rectangle.
    virtual void image(const CanvasImage& image, glm::vec2 from, glm::vec2 to) = 0;
};

} // namespace ve
