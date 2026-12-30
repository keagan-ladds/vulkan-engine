#pragma once

// ve::Canvas on a widget: what the maps and plots the editor's code draws look
// like in a native panel. Used in a paintEvent.

#include <ve/editor/Canvas.hpp>

class QPainter;

namespace veditor {

/// Draws with a QPainter.
class QtCanvas : public ve::Canvas {
public:
    /// @param painter has to outlive it
    explicit QtCanvas(QPainter& painter);
    void rect(glm::vec2 from, glm::vec2 to, uint32_t colour, float rounding) override;
    void line(const std::vector<glm::vec2>& points, uint32_t colour, float thickness, bool closed) override;
    void fill(const std::vector<glm::vec2>& points, uint32_t colour) override;
    void circle(glm::vec2 centre, float radius, uint32_t colour, float thickness) override;
    glm::vec2 textSize(const std::string& text, float wrap) override;
    void text(glm::vec2 at, uint32_t colour, const std::string& text, float wrap) override;
    void image(const ve::CanvasImage& image, glm::vec2 from, glm::vec2 to) override;

private:
    QPainter& m_painter;
};

} // namespace veditor
