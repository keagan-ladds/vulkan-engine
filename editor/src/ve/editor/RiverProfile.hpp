#pragma once

// =============================================================================
// RiverProfile - a river unrolled from its source (left) to its mouth (right):
// the ground before carving (brown), the bed, the water (blue; rapids white),
// deep cuts (red) and the locks (diamonds, dragged up and down). A panel gives
// it a place, the mouse and a Canvas (veditor/qt/RiverPanel.cpp).
// =============================================================================

#include "ve/editor/Canvas.hpp"
#include "ve/world/WaterBody.hpp"

#include <glm/glm.hpp>

#include <memory>
#include <string>
#include <vector>

namespace ve {

class Editor;
class TerrainData;

/// The plot of the selected river's heights.
class RiverProfile {
public:
    /// @param editor what it changes the river through (undo)
    explicit RiverProfile(Editor& editor) : m_editor(editor) {}

    /// Takes the river as it is now: call it before the others. It has to be the selected object.
    /// @return false when there is nothing to show: problem() says why
    bool update(River& river);
    /// Why update() failed.
    const std::string& problem() const { return m_problem; }
    /// What is wrong with the river: deep cuts, locks that can't be held.
    const std::vector<std::string>& warnings() const { return m_warnings; }
    /// What the plot shows and how it is used, in a line.
    static const char* help();

    /// Where the plot is.
    void place(glm::vec2 corner, glm::vec2 size);
    /// The mouse, at each of its events or every frame.
    struct Mouse {
        glm::vec2 at{0.0f};         ///< Where it is (interface units).
        bool over = false;          ///< Over the plot.
        bool pressed = false;       ///< The left button just went down.
        bool down = false;          ///< It is down.
        bool doubleClicked = false; ///< It just went down for the second time: selects the nearest point.
    };
    /// Drags locks, selects points.
    void mouse(River& river, const Mouse& mouse);
    /// Whether a lock is being dragged.
    bool dragging() const { return m_drag >= 0; }
    /// What is under the mouse, for a tooltip ("" = nothing).
    std::string tip() const;
    /// Draws the plot where place() put it.
    void paint(River& river, Canvas& canvas) const;

private:
    float x(float distance) const;
    float y(float height) const;
    float distanceAt(float x) const;
    int lockAt(River& river, glm::vec2 at) const;
    size_t sampleAt(float x) const;

    Editor& m_editor;
    std::shared_ptr<const TerrainData> m_data; // the snapshot m_view was made from
    uint64_t m_river = 0;                      // the river it is of
    RiverProfileView m_view;                   // (kept: sampling the ground is not free)
    std::string m_problem;
    std::vector<std::string> m_warnings;
    glm::vec2 m_corner{0.0f}, m_size{1.0f};
    glm::vec2 m_range{0.0f};                   // heights from bottom to top, left alone during a drag
    float m_length = 0.0f;
    glm::vec2 m_mouse{0.0f};
    bool m_over = false;
    int m_hot = -1;                            // lock point under the mouse
    int m_drag = -1;                           // ... being dragged
    float m_dragHeight = 0.0f, m_dragFrom = 0.0f; // its height, and the mouse's y, when it was grabbed
};

} // namespace ve
