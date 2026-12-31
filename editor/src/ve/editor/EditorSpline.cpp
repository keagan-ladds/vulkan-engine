// Editor: spline editing (part of Editor; see Editor.hpp).
//
// Select an object with a Spline and edit its points (EditorTools::splinePoints,
// or Tab in the view). While editing:
//   click a point          select it; drag it along the ground (Shift: up / down)
//   Ctrl + click           add a point: on the curve = inserted there, else after
//                          the selected point (or at the end)
//   Alt + click            add / remove a point to the selection (width and
//                          channel edits apply to all of them)
//   Delete                 remove the selected point
//   Esc / Tab              stop editing (the move gizmo comes back)
// "Snap to ground" keeps dragged / added points on the terrain or colliders.
// Every change is one undo step.
//
// Rivers and lakes (docs/11-rivers.md, "Editor"): the wet edge (with its
// noise), the bank falloff and the mesh overlap are drawn, flow arrows, rapids
// in white and joins as rings; while editing, the other rivers and lakes show
// thinly. Dragging a river's first or last point onto other water snaps it
// there and joins it (River::branchesFrom / joinsInto); dragging it away
// undoes that. RiverProfile shows the river unrolled.

#include "ve/editor/Editor.hpp"

#include "ve/core/Engine.hpp"
#include "ve/editor/EditorInternal.hpp"
#include "ve/physics/Physics.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/Spline.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/TerrainSpline.hpp"
#include "ve/world/Vegetation.hpp"
#include "ve/world/WaterBody.hpp"
#include "ve/world/WaterSurface.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace ve {

namespace {

constexpr uint32_t kCurveColor = IM_COL32(80, 220, 255, 230);
constexpr uint32_t kPointColor = IM_COL32(80, 220, 255, 255);
constexpr uint32_t kSelectedColor = IM_COL32(255, 220, 40, 255);
constexpr uint32_t kMoreColor = IM_COL32(255, 140, 40, 255); ///< also selected (Alt+click)

/// Ray march + bisection onto the terrain's height function.
std::optional<glm::vec3> rayToTerrain(const Terrain& terrain, const glm::vec3& o, const glm::vec3& d)
{
    auto below = [&](const glm::vec3& p) { return terrain.inBounds(p.x, p.z) && p.y < terrain.height(p.x, p.z); };
    float t0 = 0.0f;
    for (float t = 0.5f; t < 6000.0f; t += std::max(0.5f, t * 0.01f)) {
        if (below(o + d * t)) {
            float a = t0, b = t;
            for (int k = 0; k < 16; ++k) {
                const float m = 0.5f * (a + b);
                (below(o + d * m) ? b : a) = m;
            }
            return o + d * b;
        }
        t0 = t;
    }
    return std::nullopt;
}

/// A small ring lying on the water at p (a join).
void ring(DebugDraw& dd, const ViewProjector& view, const glm::vec3& p, uint32_t color)
{
    dd.circle(p, {0.0f, 1.0f, 0.0f}, view.worldSize(p, 11.0f), color, 20);
    dd.circle(p, {0.0f, 1.0f, 0.0f}, view.worldSize(p, 7.0f), color, 16);
}

} // namespace

std::optional<glm::vec3> Editor::groundUnder(const ViewProjector& view, glm::vec2 mouse) const
{
    glm::vec3 o, d;
    view.ray(mouse, o, d);
    std::optional<glm::vec3> best;
    if (Terrain* terrain = Terrain::find(m_engine->scene())) best = rayToTerrain(*terrain, o, d);
    // Colliders too (roads over bridges, fences along walls), whichever is nearer.
    if (auto hit = m_engine->physics().raycast(o, d, 6000.0f)) {
        const bool terrainBody = hit->surface == "Terrain";
        if (!terrainBody && (!best || hit->distance < glm::length(*best - o))) best = hit->point;
    }
    return best;
}

bool Editor::splineViewport(Spline& spline, const ViewProjector& view, DebugDraw& dd, glm::vec2 mouse)
{
    // The curve (always, while selected) and its points.
    const auto path = spline.path();
    const auto& samples = path->samples();
    for (size_t i = 1; i < samples.size(); ++i) dd.line(samples[i - 1].position, samples[i].position, kCurveColor, 2.0f);
    // What follows the spline: a road's width and falloff, vegetation corridors.
    auto edges = [&](float halfWidth, uint32_t color) {
        if (halfWidth <= 0.0f || samples.size() < 2) return;
        const size_t stride = std::max<size_t>(1, samples.size() / 600); // (long roads: fewer lines)
        glm::vec3 prevL(0.0f), prevR(0.0f);
        for (size_t i = 0; i < samples.size(); i += stride) {
            const auto& s = samples[std::min(i, samples.size() - 1)];
            const glm::vec3 right = glm::normalize(glm::vec3(-s.tangent.z, 0.0f, s.tangent.x) + glm::vec3(1e-6f, 0, 0));
            const glm::vec3 l = s.position - right * halfWidth * s.width, r = s.position + right * halfWidth * s.width;
            if (i > 0) {
                dd.line(prevL, l, color);
                dd.line(prevR, r, color);
            }
            prevL = l;
            prevR = r;
        }
    };
    if (auto* road = dynamic_cast<TerrainSpline*>(&spline.gameObject())) {
        edges(road->width * 0.5f, IM_COL32(255, 170, 60, 220));
        edges(road->width * 0.5f + road->falloff, IM_COL32(255, 170, 60, 90));
    }
    Terrain* terrain = Terrain::find(m_engine->scene());
    const auto td = terrain ? terrain->data() : nullptr;
    const bool waterBody = dynamic_cast<River*>(&spline.gameObject()) || dynamic_cast<Lake*>(&spline.gameObject());
    if (waterBody && m_tools.splinePoints) {
        // The other rivers and lakes, thinly: what an end can snap to.
        m_engine->scene().forEachActive<River>([&](River& other) {
            Spline* os = &other == &spline.gameObject() ? nullptr : other.spline();
            if (!os) return;
            const auto& smp = os->path()->samples();
            const size_t stride = std::max<size_t>(1, smp.size() / 400);
            for (size_t i = stride; i < smp.size(); i += stride) dd.line(smp[i - stride].position, smp[i].position, IM_COL32(70, 150, 255, 110), 1.0f);
        });
        m_engine->scene().forEachActive<Lake>([&](Lake& other) {
            Spline* os = &other == &spline.gameObject() ? nullptr : other.spline();
            if (!os) return;
            const auto& smp = os->path()->samples();
            const float y = other.level();
            for (size_t i = 1; i < smp.size(); ++i)
                dd.line({smp[i - 1].position.x, y, smp[i - 1].position.z}, {smp[i].position.x, y, smp[i].position.z}, IM_COL32(70, 150, 255, 110), 1.0f);
        });
    }
    if (auto* river = dynamic_cast<River*>(&spline.gameObject())) {
        const int ri = td ? td->riverIndex(river->id()) : -1;
        const auto* ws = m_engine->scene().findFirst<WaterSurface>();
        const float overlap = ws ? ws->overlap : 1.5f;
        if (ri >= 0 && td->riverPath(size_t(ri)) == path.get()) {
            // The wet edge as the terrain has it (edge noise included) at the
            // water's height, the mesh's overlap past it (dim), rapids in white.
            const size_t i = size_t(ri);
            const float stepLen = std::max(1.0f, path->length() / 600.0f);
            glm::vec3 pl[2], po[2];
            for (float d = 0.0f;; d = std::min(d + stepLen, path->length())) {
                const auto c = path->at(d);
                const glm::vec3 right = glm::normalize(glm::vec3(-c.tangent.z, 0.0f, c.tangent.x) + glm::vec3(1e-6f, 0, 0));
                const float y = td->riverSurface(i, d);
                for (int k = 0; k < 2; ++k) {
                    const float side = k == 0 ? -1.0f : 1.0f, half = td->riverHalfWidth(i, d, side);
                    const glm::vec3 l = glm::vec3(c.position.x, y, c.position.z) + right * side * half;
                    const glm::vec3 o = l + right * side * overlap;
                    if (d > 0.0f) {
                        dd.line(pl[k], l, IM_COL32(70, 150, 255, 230));
                        dd.line(po[k], o, IM_COL32(70, 150, 255, 60), 1.0f);
                    }
                    pl[k] = l;
                    po[k] = o;
                }
                if (d >= path->length()) break;
            }
            const auto& prof = td->riverProfile(i);
            const float step = td->riverProfileStep(i);
            const int span = std::max(1, int(std::lround(5.0f / step)));
            for (size_t k = 1; k < prof.size(); ++k) {
                const size_t a = size_t(std::max(0, int(k) - span)), b = std::min(prof.size() - 1, k + size_t(span));
                const float grade = (prof[a] - prof[b]) / (float(b - a) * step);
                if (grade < RiverProfileView::kRapidsGrade) continue;
                const auto p0 = path->at(float(k - 1) * step), p1 = path->at(std::min(float(k) * step, path->length()));
                dd.line({p0.position.x, prof[k - 1], p0.position.z}, {p1.position.x, prof[k], p1.position.z}, IM_COL32(255, 255, 255, 240), 4.0f);
            }
        } else {
            edges(river->width * 0.5f, IM_COL32(70, 150, 255, 230)); // (not in the terrain yet: the plain water line)
        }
        edges(river->width * 0.5f + river->bankFalloff, IM_COL32(90, 220, 255, 90)); // where the banks end
        // Flow arrows every 20 m (point order is the direction of flow), longer where faster.
        for (float d = 10.0f; d < path->length(); d += 20.0f) {
            const auto s = path->at(d);
            const float speed = ri >= 0 ? td->riverSpeed(size_t(ri), d) : 1.0f;
            const glm::vec3 f = s.tangent * view.worldSize(s.position, std::clamp(10.0f + speed * 8.0f, 10.0f, 40.0f));
            const glm::vec3 side = glm::vec3(-s.tangent.z, 0.0f, s.tangent.x) * view.worldSize(s.position, 6.0f);
            dd.line(s.position, s.position + f, IM_COL32(70, 150, 255, 255), 2.0f);
            dd.line(s.position + f, s.position + f - s.tangent * view.worldSize(s.position, 7.0f) + side, IM_COL32(70, 150, 255, 255), 2.0f);
            dd.line(s.position + f, s.position + f - s.tangent * view.worldSize(s.position, 7.0f) - side, IM_COL32(70, 150, 255, 255), 2.0f);
        }
        // Joins: a ring at each end that flows into / leaves other water.
        if (samples.size() >= 2) {
            const auto links = ri >= 0 ? td->riverLinks(size_t(ri)) : TerrainData::RiverLinks{};
            const bool named[2] = {river->branchesFrom.id() != 0, river->joinsInto.id() != 0};
            const bool joined[2] = {links.sourceRiver >= 0 || links.sourceLake >= 0 || named[0], links.mouthRiver >= 0 || links.mouthLake >= 0 || named[1]};
            const glm::vec3 ends[2] = {samples.front().position, samples.back().position};
            for (int e = 0; e < 2; ++e)
                if (joined[e]) ring(dd, view, ends[e], named[e] ? IM_COL32(255, 255, 255, 240) : IM_COL32(160, 200, 255, 160));
        }
    }
    if (auto* lake = dynamic_cast<Lake*>(&spline.gameObject())) {
        // The shoreline is the curve; the water level and the banks around it.
        const glm::vec3 c = lake->transform().position();
        for (size_t i = 1; i < samples.size(); ++i) {
            const glm::vec3 a(samples[i - 1].position.x, c.y, samples[i - 1].position.z), b(samples[i].position.x, c.y, samples[i].position.z);
            dd.line(a, b, IM_COL32(70, 150, 255, 230), 2.0f);
        }
    }
    for (const auto& c : spline.gameObject().components())
        if (auto* fe = dynamic_cast<FoliageExclusion*>(c.get()); fe && fe->spline && !fe->isRemoved())
            edges(fe->width * 0.5f, fe->foliage ? IM_COL32(90, 230, 120, 120) : IM_COL32(170, 230, 90, 100));
        else if (auto* tm = dynamic_cast<TerrainMask*>(c.get()); tm && !tm->isRemoved()) {
            edges(tm->width * 0.5f, IM_COL32(200, 120, 255, 160));               // the sub-biome at full strength...
            edges(tm->width * 0.5f + tm->falloff, IM_COL32(200, 120, 255, 70)); // ...and where it fades out
        }
    if (samples.size() >= 2) {
        // Direction of travel at the start.
        const glm::vec3 a = samples[0].position;
        const glm::vec3 b = path->at(std::min(path->length(), view.worldSize(a, 30.0f))).position;
        dd.line(a, b, kSelectedColor, 3.0f);
    }
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    const auto& points = spline.points();
    int hover = -1;
    float hoverDist = 9.0f;
    for (size_t i = 0; i < points.size(); ++i) {
        const auto s = view.project(spline.toWorld(points[i].position));
        if (!s) continue;
        const bool sel = m_tools.splinePoints && int(i) == m_splinePoint;
        const bool more = m_tools.splinePoints && std::find(m_splineMore.begin(), m_splineMore.end(), int(i)) != m_splineMore.end();
        list->AddRectFilled(ImVec2(s->x - 4, s->y - 4), ImVec2(s->x + 4, s->y + 4), sel ? kSelectedColor : more ? kMoreColor : kPointColor);
        list->AddRect(ImVec2(s->x - 5, s->y - 5), ImVec2(s->x + 5, s->y + 5), IM_COL32(10, 10, 10, 200));
        const float dist = glm::length(*s - mouse);
        if (m_tools.splinePoints && dist < hoverDist) {
            hoverDist = dist;
            hover = int(i);
        }
    }
    if (!m_tools.splinePoints) return false;
    if (m_splinePoint >= int(points.size())) m_splinePoint = int(points.size()) - 1;

    const ImGuiIO& io = ImGui::GetIO();
    GameObject& obj = spline.gameObject();

    // --- Dragging the selected point ---
    if (m_splineDragging) {
        if (!ImGui::IsMouseDown(0)) {
            m_splineDragging = false;
            endEdit("Move spline point");
            return true;
        }
        if (m_splinePoint < 0) return true;
        SplinePoint p = points[size_t(m_splinePoint)];
        glm::vec3 world = spline.toWorld(p.position);
        if (io.KeyShift) {
            // Up / down: screen pixels -> metres at the point's distance.
            world.y = m_splineDragY - (mouse.y - m_splineDragMouse.y) * view.worldSize(world, 1.0f);
            p.position = spline.toLocal(world);
            spline.setPoint(size_t(m_splinePoint), p);
            return true;
        } else if (m_tools.splineSnap) {
            if (auto g = groundUnder(view, mouse)) world = *g;
        } else {
            // Along the horizontal plane through the point.
            glm::vec3 o, d;
            view.ray(mouse, o, d);
            if (std::abs(d.y) > 1e-4f) {
                const float t = (m_splineDragY - o.y) / d.y;
                if (t > 0.0f) world = o + d * t;
            }
        }
        // (A river's end snaps onto water within ~14 pixels and joins it.)
        placeSplinePoint(spline, size_t(m_splinePoint), world, view.worldSize(world, 14.0f));
        return true;
    }
    if (io.WantCaptureMouse) return true;

    if (ImGui::IsMouseClicked(0)) {
        if (hover >= 0 && io.KeyAlt) {
            // Alt+click: add / remove a point to the selection.
            if (m_splinePoint < 0) m_splinePoint = hover;
            else if (hover != m_splinePoint) {
                auto it = std::find(m_splineMore.begin(), m_splineMore.end(), hover);
                if (it == m_splineMore.end()) m_splineMore.push_back(hover);
                else m_splineMore.erase(it);
            }
        } else if (hover >= 0 && !io.KeyCtrl) {
            if (hover != m_splinePoint && std::find(m_splineMore.begin(), m_splineMore.end(), hover) == m_splineMore.end()) m_splineMore.clear();
            m_splinePoint = hover;
            beginEdit(obj); // the whole drag is one undo step
            m_splineDragging = true;
            m_splineDragMouse = mouse;
            m_splineDragY = spline.toWorld(points[size_t(hover)].position).y;
        } else if (io.KeyCtrl) {
            // Add a point: inserted into the segment under the mouse, else after
            // the selected one (or at the end).
            std::optional<glm::vec3> at = groundUnder(view, mouse);
            if (!at || !m_tools.splineSnap) {
                glm::vec3 o, d;
                view.ray(mouse, o, d);
                const float planeY = points.empty() ? (at ? at->y : 0.0f) : spline.toWorld(points.back().position).y;
                if (std::abs(d.y) > 1e-4f && (planeY - o.y) / d.y > 0.0f) at = o + d * ((planeY - o.y) / d.y);
            }
            if (at) {
                size_t index = points.size();
                if (path->samples().size() >= 2) {
                    const auto c = path->closest(*at, view.worldSize(*at, 10.0f), true);
                    if (std::isfinite(c.separation)) index = path->segmentAt(c.distance) + 1;
                    else if (m_splinePoint >= 0) index = size_t(m_splinePoint) + 1;
                }
                beginEdit(obj);
                SplinePoint p;
                p.position = spline.toLocal(*at);
                if (!points.empty()) p.width = points[std::min(index, points.size()) - (index > 0 ? 1 : 0)].width;
                spline.insertPoint(index, p);
                m_splinePoint = int(index);
                m_splineMore.clear();
                endEdit("Add spline point");
            }
        } else {
            m_splinePoint = -1;
            m_splineMore.clear();
        }
    }
    return true;
}

void Editor::placeSplinePoint(Spline& spline, size_t index, glm::vec3 world, float slack)
{
    if (index >= spline.points().size()) return;
    auto* river = dynamic_cast<River*>(&spline.gameObject());
    const bool end = spline.points().size() >= 2 && (index == 0 || index + 1 == spline.points().size());
    if (river && end) {
        // Snap onto the water there (or none: the join is undone).
        const WaterJoin j = findWaterJoin(m_engine->scene(), *river, world, slack);
        if (j.body) world = j.point;
        (index == 0 ? river->branchesFrom : river->joinsInto) = j.body;
    }
    SplinePoint p = spline.points()[index];
    p.position = spline.toLocal(world);
    spline.setPoint(index, p);
}

void Editor::moveSplinePoint(Spline& spline, size_t index, const glm::vec3& world, float slack)
{
    if (index >= spline.points().size()) return;
    beginEdit(spline.gameObject());
    placeSplinePoint(spline, index, world, slack);
    endEdit("Move spline point");
}

std::vector<int> Editor::selectedSplinePoints(const Spline& spline) const
{
    std::vector<int> out;
    const int n = int(spline.points().size());
    if (m_splinePoint >= 0 && m_splinePoint < n) out.push_back(m_splinePoint);
    for (int i : m_splineMore)
        if (i >= 0 && i < n && std::find(out.begin(), out.end(), i) == out.end()) out.push_back(i);
    return out;
}

Editor::SplineChannel Editor::splineChannel(const Spline& spline, size_t index)
{
    SplineChannel c;
    if (index >= spline.channels().size()) return c;
    c.name = spline.channels()[index];
    const auto* river = dynamic_cast<const River*>(&spline.gameObject());
    const auto* lake = dynamic_cast<const Lake*>(&spline.gameObject());
    if (!river && !lake) return c;
    if (c.name == "depth") {
        c.max = 10.0f;
        c.tooltip = "Water depth here, times the river's depth (0.2 = a ford).";
        if (river) c.base = river->depth;
    } else if (c.name == "bank") {
        c.max = 20.0f;
        c.tooltip = "How far the banks blend into the land here, times bankFalloff (2 = a wide, gentle valley).";
        c.base = river ? river->bankFalloff : lake->bankFalloff;
    } else if (c.name == "noise") {
        c.max = 10.0f;
        c.tooltip = "How far the shoreline wanders here, times edgeNoise (0 = a clean edge: a weir, a bridge).";
        c.base = river ? river->edgeNoise : lake->edgeNoise;
    } else if (c.name == "speed") {
        c.max = 10.0f;
        c.tooltip = "Surface speed here, times the speed from depth and slope (or flowSpeed).";
        c.unit = "m/s";
        if (river && river->flowSpeed > 0.0f) c.base = river->flowSpeed;
    } else if (c.name == "lock" && river) {
        c.toggle = true;
        c.tooltip = "Hold the water at this point's height: a weir, or a level to keep. Drag it up / down in the profile window.";
    }
    return c;
}

void Editor::setSelectedSplinePoints(Spline& spline, const SplinePoint& point, int channel)
{
    const std::vector<int> all = selectedSplinePoints(spline);
    if (all.empty()) return;
    spline.setPoint(size_t(all[0]), point);
    for (size_t k = 1; k < all.size() && channel > kSplinePosition; ++k) {
        SplinePoint other = spline.points()[size_t(all[k])];
        if (channel == kSplineWidth) {
            other.width = point.width;
        } else {
            other.channels.resize(spline.channels().size(), 1.0f);
            other.channels[size_t(channel)] = point.channels[size_t(channel)];
        }
        spline.setPoint(size_t(all[k]), other);
    }
}

void Editor::selectSplinePoint(int index)
{
    m_tools.splinePoints = true;
    m_splinePoint = index;
    m_splineMore.clear();
}

void Editor::selectAllSplinePoints(const Spline& spline)
{
    selectSplinePoint(spline.points().empty() ? -1 : 0);
    for (int i = 1; i < int(spline.points().size()); ++i) m_splineMore.push_back(i);
}

void Editor::reverseSpline(Spline& spline)
{
    beginEdit(spline.gameObject());
    spline.reverse();
    if (m_splinePoint >= 0) m_splinePoint = int(spline.points().size()) - 1 - m_splinePoint;
    for (int& i : m_splineMore) i = int(spline.points().size()) - 1 - i;
    endEdit("Reverse spline");
}

void Editor::dropSplineToGround(Spline& spline)
{
    Terrain* terrain = Terrain::find(m_engine->scene());
    if (!terrain) return;
    beginEdit(spline.gameObject());
    std::vector<SplinePoint> pts = spline.points();
    for (SplinePoint& p : pts) {
        glm::vec3 w = spline.toWorld(p.position);
        if (terrain->inBounds(w.x, w.z)) w.y = terrain->height(w.x, w.z);
        p.position = spline.toLocal(w);
    }
    spline.setPoints(std::move(pts));
    endEdit("Drop spline to ground");
}

Editor::RiverJoin Editor::riverJoin(const River& river, bool mouth) const
{
    // Named by snapping an end onto other water, else found by position.
    if (GameObject* o = (mouth ? river.joinsInto : river.branchesFrom).get(m_engine->scene())) return {o->name(), true};
    Terrain* terrain = Terrain::find(m_engine->scene());
    const auto td = terrain ? terrain->data() : nullptr;
    const int ri = td ? td->riverIndex(river.id()) : -1;
    if (ri < 0) return {};
    const auto links = td->riverLinks(size_t(ri));
    const int r = mouth ? links.mouthRiver : links.sourceRiver, l = mouth ? links.mouthLake : links.sourceLake;
    const uint64_t id = r >= 0 ? td->riverId(size_t(r)) : l >= 0 ? td->lakeId(size_t(l)) : 0;
    const GameObject* o = id ? m_engine->scene().findById(id) : nullptr;
    return {o ? o->name() : std::string(), false};
}

void Editor::unjoinRiver(River& river, bool mouth)
{
    beginEdit(river);
    (mouth ? river.joinsInto : river.branchesFrom) = ObjectRef<>();
    endEdit("Unjoin river");
}

void Editor::removeSelectedSplinePoint(Spline& spline)
{
    if (m_splinePoint < 0 || m_splinePoint >= int(spline.points().size())) return;
    beginEdit(spline.gameObject());
    spline.removePoint(size_t(m_splinePoint));
    m_splinePoint = std::min(m_splinePoint, int(spline.points().size()) - 1);
    m_splineMore.clear();
    endEdit("Remove spline point");
}

} // namespace ve
