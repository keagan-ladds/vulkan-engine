#include "ve/editor/RiverProfile.hpp"

#include "ve/core/Engine.hpp"
#include "ve/editor/Editor.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/Spline.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/WaterSurface.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace ve {

namespace {

constexpr float kLeft = 58.0f, kRight = 10.0f, kTop = 28.0f, kBottom = 18.0f; // room for the axes, and the legend above
constexpr uint32_t rgba(int r, int g, int b, int a) { return uint32_t(a) << 24 | uint32_t(b) << 16 | uint32_t(g) << 8 | uint32_t(r); }
constexpr uint32_t kAxis = rgba(170, 170, 170, 255);
constexpr uint32_t kGround = rgba(170, 130, 80, 255), kWater = rgba(90, 170, 255, 255), kRapids = rgba(255, 255, 255, 255), kLock = rgba(255, 200, 60, 255);
constexpr uint32_t kCut = rgba(200, 60, 50, 60); // over the whole height of the plot

void drawLock(Canvas& canvas, glm::vec2 at, uint32_t colour)
{
    canvas.fill({at - glm::vec2(0.0f, 6.0f), at + glm::vec2(6.0f, 0.0f), at + glm::vec2(0.0f, 6.0f), at - glm::vec2(6.0f, 0.0f)}, colour);
}

/// What the colours mean, in a row from `at`; names that don't fit before `end` are left out.
void drawLegend(Canvas& canvas, glm::vec2 at, float end)
{
    constexpr float kSwatch = 12.0f;
    const auto entry = [&](const char* name, const auto& swatch) {
        const glm::vec2 size = canvas.textSize(name);
        if (at.x + kSwatch + 6.0f + size.x > end) return;
        swatch(at, at + glm::vec2(kSwatch));
        canvas.text({at.x + kSwatch + 6.0f, at.y + 0.5f * (kSwatch - size.y)}, kAxis, name);
        at.x += kSwatch + 6.0f + size.x + 16.0f;
    };
    const auto filled = [&](uint32_t colour) { return [&canvas, colour](glm::vec2 from, glm::vec2 to) { canvas.rect(from, to, colour); }; };
    entry("Ground", filled(kGround));
    entry("Water", filled(kWater));
    entry("Rapids", filled(kRapids));
    entry("Lock", [&](glm::vec2 from, glm::vec2 to) { drawLock(canvas, 0.5f * (from + to), kLock); });
    entry("Deep cut", filled((kCut & 0x00ffffffu) | rgba(0, 0, 0, 150)));
}

/// A lock's height as its point has it now (live while it is dragged).
float pointHeight(const Spline& spline, size_t i) { return i < spline.points().size() ? spline.toWorld(spline.points()[i].position).y : 0.0f; }

} // namespace

const char* RiverProfile::help()
{
    return "Drag a lock to change its height. Double-click to select a point.";
}

bool RiverProfile::update(River& river)
{
    Terrain* terrain = Terrain::find(river.scene());
    const Spline* spline = river.spline();
    if (!terrain || !spline) {
        m_problem = "This river needs a terrain and a curve to follow.";
        return false;
    }
    const auto data = terrain->data();
    if (data != m_data || river.id() != m_river) {
        if (river.id() != m_river) m_drag = -1;
        m_view = riverProfileView(*data, river.id());
        m_data = data;
        m_river = river.id();
    }
    const RiverProfileView& v = m_view;
    const size_t n = v.surface.size();
    if (v.step <= 0.0f || n < 2) {
        m_problem = "This river isn't in the terrain yet. It has to be active and have at least two points.";
        return false;
    }
    m_problem.clear();
    m_length = v.distance(n - 1);
    if (m_drag < 0) {
        float low = 1e30f, high = -1e30f;
        for (size_t k = 0; k < n; ++k) {
            low = std::min({low, v.bed[k], v.surface[k], v.ground[k]});
            high = std::max({high, v.ground[k], v.surface[k]});
        }
        for (const auto& l : v.locks) {
            low = std::min(low, pointHeight(*spline, l.point));
            high = std::max(high, pointHeight(*spline, l.point));
        }
        const float pad = std::max(0.5f, (high - low) * 0.08f);
        m_range = {low - pad, high + pad};
    }
    m_warnings.clear();
    for (const auto& c : v.cuts)
        m_warnings.push_back(std::format("Deep cut ({:.1f} m) from {:.0f} to {:.0f} m. Move the river, or raise the water with a lock.", c.depth, c.from, c.to));
    for (const auto& l : v.locks)
        if (l.clamped())
            m_warnings.push_back(l.held < l.wanted ? std::format("Lock at point {} can't go up to {:.2f} m, because a lock upstream holds the water at {:.2f} m.", l.point, l.wanted, l.held)
                                                   : std::format("Lock at point {} can't go down to {:.2f} m, because the water it flows into is at {:.2f} m.", l.point, l.wanted, l.held));
    return true;
}

void RiverProfile::place(glm::vec2 corner, glm::vec2 size)
{
    m_corner = corner;
    m_size = glm::max(size, glm::vec2(100.0f, 60.0f));
}

float RiverProfile::x(float distance) const { return m_corner.x + kLeft + distance / std::max(m_length, 1e-3f) * (m_size.x - kLeft - kRight); }
float RiverProfile::y(float height) const { return m_corner.y + kTop + (m_range.y - height) / std::max(m_range.y - m_range.x, 0.1f) * (m_size.y - kTop - kBottom); }
float RiverProfile::distanceAt(float at) const { return std::clamp((at - m_corner.x - kLeft) / (m_size.x - kLeft - kRight) * m_length, 0.0f, m_length); }
size_t RiverProfile::sampleAt(float at) const { return std::min(m_view.surface.size() - 1, size_t(std::lround(distanceAt(at) / m_view.step))); }

int RiverProfile::lockAt(River& river, glm::vec2 at) const
{
    int found = -1;
    for (const auto& l : m_view.locks)
        if (glm::distance(at, {x(l.distance), y(pointHeight(*river.spline(), l.point))}) < 9.0f) found = int(l.point);
    return found;
}

void RiverProfile::mouse(River& river, const Mouse& in)
{
    m_mouse = in.at;
    m_over = in.over;
    if (!m_problem.empty() || m_view.surface.empty()) return;
    Spline& spline = *river.spline();
    m_hot = lockAt(river, in.at);
    if (m_drag >= 0) {
        if (!in.down || size_t(m_drag) >= spline.points().size()) {
            m_drag = -1;
            m_editor.endChange("Move river lock");
            return;
        }
        SplinePoint p = spline.points()[size_t(m_drag)];
        glm::vec3 at = spline.toWorld(p.position);
        at.y = m_dragHeight - (in.at.y - m_dragFrom) * (m_range.y - m_range.x) / (m_size.y - kTop - kBottom);
        p.position = spline.toLocal(at);
        spline.setPoint(size_t(m_drag), p);
        return;
    }
    if (!in.over) return;
    if (m_hot >= 0 && in.pressed) {
        m_editor.beginChange();
        m_drag = m_hot;
        m_dragHeight = pointHeight(spline, size_t(m_hot));
        m_dragFrom = in.at.y;
    } else if (in.doubleClicked && !spline.points().empty()) {
        const float d = distanceAt(in.at.x);
        const auto path = spline.path();
        size_t best = 0;
        for (size_t i = 1; i < spline.points().size(); ++i)
            if (std::abs(path->pointDistance(i) - d) < std::abs(path->pointDistance(best) - d)) best = i;
        m_editor.selectSplinePoint(int(best));
    }
}

std::string RiverProfile::tip() const
{
    if (!m_over || m_drag >= 0 || !m_problem.empty() || m_view.surface.empty()) return {};
    if (m_hot >= 0) return std::format("Lock at point {}. Drag it up or down.", m_hot);
    const RiverProfileView& v = m_view;
    const size_t k = sampleAt(m_mouse.x);
    return std::format("{:.0f} m from the source\nWater at {:.2f} m, {:.2f} m deep\nGround before carving at {:.2f} m\nSpeed {:.2f} m/s{}", v.distance(k), v.surface[k], v.surface[k] - v.bed[k],
                       v.ground[k], v.speed[k], v.grade[k] >= RiverProfileView::kRapidsGrade ? "\nRapids" : "");
}

void RiverProfile::paint(River& river, Canvas& canvas) const
{
    if (!m_problem.empty() || !river.spline()) return;
    const RiverProfileView& v = m_view;
    Spline& spline = *river.spline();
    const size_t n = v.surface.size();
    const float top = m_corner.y + kTop, floor = m_corner.y + m_size.y - kBottom;
    canvas.rect(m_corner, m_corner + m_size, rgba(24, 26, 30, 255));
    drawLegend(canvas, m_corner + glm::vec2(10.0f, 8.0f), m_corner.x + m_size.x - kRight);
    for (const auto& c : v.cuts) canvas.rect({x(c.from) - 1.0f, top}, {x(c.to) + 1.0f, floor}, kCut);
    // Water between the bed and the surface, then the lines.
    const size_t stride = std::max<size_t>(1, n / size_t(std::max(1.0f, m_size.x)));
    const auto at = [&](const std::vector<float>& heights, size_t k) { return glm::vec2(x(v.distance(k)), y(heights[k])); };
    for (size_t k = stride; k < n; k += stride) {
        const size_t a = k - stride;
        canvas.fill({at(v.surface, a), at(v.surface, k), {x(v.distance(k)), y(std::min(v.bed[k], v.surface[k]))}, {x(v.distance(a)), y(std::min(v.bed[a], v.surface[a]))}}, rgba(50, 110, 200, 110));
    }
    const auto curve = [&](const std::vector<float>& heights, uint32_t colour, float thickness) {
        std::vector<glm::vec2> line;
        for (size_t k = 0; k < n; k += stride) line.push_back(at(heights, k));
        canvas.line(line, colour, thickness);
    };
    curve(v.ground, kGround, 1.5f);
    curve(v.bed, rgba(110, 90, 70, 255), 1.0f);
    curve(v.surface, kWater, 2.0f);
    for (size_t k = stride; k < n; k += stride)
        if (v.grade[k] >= RiverProfileView::kRapidsGrade) canvas.line({at(v.surface, k - stride), at(v.surface, k)}, kRapids, 3.0f);
    // The spline's points along the bottom.
    const auto path = spline.path();
    for (size_t i = 0; i < spline.points().size(); ++i) {
        const float px = x(std::min(path->pointDistance(i), m_length));
        canvas.line({{px, floor}, {px, floor + 5.0f}}, rgba(80, 220, 255, 200));
    }
    const float row = canvas.textSize("0").y;
    const std::string length = std::format("{:.0f} m", m_length);
    canvas.text({m_corner.x + 2.0f, top}, kAxis, std::format("{:.1f} m", m_range.y));
    canvas.text({m_corner.x + 2.0f, floor - row}, kAxis, std::format("{:.1f} m", m_range.x));
    canvas.text({m_corner.x + m_size.x - kRight - canvas.textSize(length).x, m_corner.y + m_size.y - row}, kAxis, length);
    canvas.text({x(0.0f), m_corner.y + m_size.y - row}, kAxis, "Source");
    // Locks: a diamond at the height the point asks for, a line to the water held there.
    for (const auto& l : v.locks) {
        const glm::vec2 c(x(l.distance), y(pointHeight(spline, l.point)));
        const uint32_t colour = l.clamped() ? rgba(255, 90, 70, 255) : kLock;
        canvas.line({c, {c.x, y(l.held)}}, colour);
        drawLock(canvas, c, colour);
    }
    if (m_over && m_drag < 0) {
        const float px = x(v.distance(sampleAt(m_mouse.x)));
        canvas.line({{px, top}, {px, floor}}, rgba(255, 255, 255, 60));
    }
}

} // namespace ve
