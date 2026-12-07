// Editor: spline editing (part of Editor; see Editor.hpp).
//
// Select an object with a Spline, then Spline > "Edit points" (or Tab in the
// viewport). While editing:
//   click a point          select it; drag it along the ground (Shift: up / down)
//   Ctrl + click           add a point: on the curve = inserted there, else after
//                          the selected point (or at the end)
//   Alt + click            add / remove a point to the selection (width and
//                          channel edits in the inspector apply to all of them)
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
// undoes that. The River profile window shows the river unrolled.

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

/// One per-point channel's inspector settings (rivers' and lakes' channels).
struct ChannelInfo {
    const char* name;
    float min, max;
    const char* tooltip;
};
constexpr ChannelInfo kWaterChannels[] = {
    {"depth", 0.0f, 10.0f, "Water depth here, times the river's depth (0.2 = a ford)."},
    {"bank", 0.0f, 20.0f, "How far the banks blend into the land here, times bankFalloff (2 = a wide, gentle valley)."},
    {"noise", 0.0f, 10.0f, "How far the shoreline wanders here, times edgeNoise (0 = a clean edge: a weir, a bridge)."},
    {"speed", 0.0f, 10.0f, "Surface speed here, times the speed from depth and slope (or flowSpeed)."},
};

const ChannelInfo* waterChannel(const std::string& name)
{
    for (const ChannelInfo& c : kWaterChannels)
        if (name == c.name) return &c;
    return nullptr;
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
    if (waterBody && m_splineEdit) {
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
        const bool sel = m_splineEdit && int(i) == m_splinePoint;
        const bool more = m_splineEdit && std::find(m_splineMore.begin(), m_splineMore.end(), int(i)) != m_splineMore.end();
        list->AddRectFilled(ImVec2(s->x - 4, s->y - 4), ImVec2(s->x + 4, s->y + 4), sel ? kSelectedColor : more ? kMoreColor : kPointColor);
        list->AddRect(ImVec2(s->x - 5, s->y - 5), ImVec2(s->x + 5, s->y + 5), IM_COL32(10, 10, 10, 200));
        const float dist = glm::length(*s - mouse);
        if (m_splineEdit && dist < hoverDist) {
            hoverDist = dist;
            hover = int(i);
        }
    }
    if (!m_splineEdit) return false;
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
        } else if (m_splineSnap) {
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
            if (!at || !m_splineSnap) {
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

void Editor::removeSelectedSplinePoint(Spline& spline)
{
    if (m_splinePoint < 0 || m_splinePoint >= int(spline.points().size())) return;
    beginEdit(spline.gameObject());
    spline.removePoint(size_t(m_splinePoint));
    m_splinePoint = std::min(m_splinePoint, int(spline.points().size()) - 1);
    m_splineMore.clear();
    endEdit("Remove spline point");
}

void Editor::drawSplineTools(Spline& spline)
{
    ImGui::PushID(&spline);
    if (ImGui::Button(m_splineEdit ? "Stop editing points (Tab)" : "Edit points (Tab)", ImVec2(-1.0f, 0.0f))) {
        m_splineEdit = !m_splineEdit;
        m_splineDragging = false;
    }
    ImGui::Checkbox("Snap to ground", &m_splineSnap);
    if (m_splineEdit)
        ImGui::TextDisabled("Click: select / drag (Shift: height)\nCtrl+click: add (on the curve: insert)\nAlt+click: select more\nDelete: remove point");
    ImGui::Text("%zu points, %.1f m", spline.points().size(), spline.path()->length());
    auto* river = dynamic_cast<River*>(&spline.gameObject());
    auto* lake = dynamic_cast<Lake*>(&spline.gameObject());

    const std::vector<int> sel = selectedSplinePoints(spline);
    if (!sel.empty()) {
        SplinePoint p = spline.points()[size_t(sel[0])];
        const std::string title = sel.size() == 1 ? "Point " + std::to_string(sel[0])
                                                  : "Point " + std::to_string(sel[0]) + " and " + std::to_string(sel.size() - 1) + " more";
        ImGui::SeparatorText(title.c_str());
        // Each widget: undo snapshot when grabbed, one undo step when released.
        // Width and channels are set on every selected point, the position on the first.
        auto edited = [&](bool changed, int channel = -2) {
            if (ImGui::IsItemActivated()) beginEdit(spline.gameObject());
            if (changed) {
                spline.setPoint(size_t(sel[0]), p);
                for (size_t k = 1; k < sel.size() && channel > -2; ++k) {
                    SplinePoint q = spline.points()[size_t(sel[k])];
                    if (channel == -1) q.width = p.width;
                    else {
                        q.channels.resize(spline.channels().size(), 1.0f);
                        q.channels[size_t(channel)] = p.channels[size_t(channel)];
                    }
                    spline.setPoint(size_t(sel[k]), q);
                }
            }
            if (ImGui::IsItemDeactivatedAfterEdit() || (changed && !ImGui::IsItemActive())) endEdit("Edit spline point");
        };
        edited(ImGui::DragFloat3("Position (local)", &p.position.x, 0.05f));
        edited(ImGui::DragFloat("Width", &p.width, 0.01f, 0.0f, 100.0f), -1);
        if (river || lake) {
            ImGui::SetItemTooltip("%s", river ? "Wet width here, times the river's width." : "Not used by lakes.");
            if (river) {
                ImGui::SameLine();
                ImGui::TextDisabled("= %.1f m", river->width * p.width);
            }
        }
        // Named channels (a river's depth, bank, noise, speed, lock: factors of the body's own values).
        p.channels.resize(spline.channels().size(), 1.0f);
        for (size_t c = 0; c < spline.channels().size(); ++c) {
            const std::string& name = spline.channels()[c];
            const ChannelInfo* info = (river || lake) ? waterChannel(name) : nullptr;
            if (river && name == "lock") {
                bool on = p.channels[c] >= 0.5f;
                const bool changed = ImGui::Checkbox("lock", &on);
                if (changed) {
                    beginEdit(spline.gameObject());
                    p.channels[c] = on ? 1.0f : 0.0f;
                }
                edited(changed, int(c));
                ImGui::SetItemTooltip("Hold the water at this point's height: a weir, or a level to keep. Drag it up / down in the profile window.");
                continue;
            }
            edited(ImGui::DragFloat(name.c_str(), &p.channels[c], 0.01f, info ? info->min : 0.0f, info ? info->max : 100.0f), int(c));
            if (!info) continue;
            ImGui::SetItemTooltip("%s", info->tooltip);
            float base = -1.0f;
            const char* unit = "m";
            if (name == "depth" && river) base = river->depth;
            else if (name == "bank") base = river ? river->bankFalloff : lake->bankFalloff;
            else if (name == "noise") base = river ? river->edgeNoise : lake->edgeNoise;
            else if (name == "speed" && river && river->flowSpeed > 0.0f) {
                base = river->flowSpeed;
                unit = "m/s";
            }
            if (base >= 0.0f) {
                ImGui::SameLine();
                ImGui::TextDisabled("= %.2f %s", base * p.channels[c], unit);
            }
        }
        if (ImGui::SmallButton("Remove point")) removeSelectedSplinePoint(spline);
        ImGui::SameLine();
    }
    if (ImGui::SmallButton("Select all")) {
        m_splineEdit = true;
        m_splinePoint = spline.points().empty() ? -1 : 0;
        m_splineMore.clear();
        for (int i = 1; i < int(spline.points().size()); ++i) m_splineMore.push_back(i);
    }
    if (river) {
        // Joins: named by snapping an end onto other water, else found by position.
        ImGui::SeparatorText("Joins");
        Terrain* terrain = Terrain::find(m_engine->scene());
        const auto td = terrain ? terrain->data() : nullptr;
        const int ri = td ? td->riverIndex(river->id()) : -1;
        const auto links = ri >= 0 ? td->riverLinks(size_t(ri)) : TerrainData::RiverLinks{};
        auto bodyName = [&](int r, int l) -> std::string {
            const uint64_t id = r >= 0 ? td->riverId(size_t(r)) : l >= 0 ? td->lakeId(size_t(l)) : 0;
            GameObject* o = id ? m_engine->scene().findById(id) : nullptr;
            return o ? o->name() : std::string("nothing");
        };
        auto join = [&](const char* label, ObjectRef<>& ref, int r, int l, const char* how) {
            ImGui::PushID(label);
            if (GameObject* o = ref.get(m_engine->scene())) {
                ImGui::Text("%s %s", label, o->name().c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("Unjoin")) {
                    beginEdit(*river);
                    ref = ObjectRef<>();
                    endEdit("Unjoin river");
                }
            } else {
                ImGui::TextDisabled("%s %s (by position)", label, bodyName(r, l).c_str());
                ImGui::SetItemTooltip("%s", how);
            }
            ImGui::PopID();
        };
        join("Leaves:", river->branchesFrom, links.sourceRiver, links.sourceLake, "Drag the first point onto a river or into a lake to join it.");
        join("Flows into:", river->joinsInto, links.mouthRiver, links.mouthLake, "Drag the last point onto a river or into a lake to join it.");
        if (ImGui::Button(m_riverProfile ? "Close the profile" : "Profile...", ImVec2(-1.0f, 0.0f))) m_riverProfile = !m_riverProfile;
    }
    ImGui::Separator();
    if (ImGui::SmallButton("Reverse")) {
        beginEdit(spline.gameObject());
        spline.reverse();
        if (m_splinePoint >= 0) m_splinePoint = int(spline.points().size()) - 1 - m_splinePoint;
        for (int& i : m_splineMore) i = int(spline.points().size()) - 1 - i;
        endEdit("Reverse spline");
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Drop all to ground")) {
        if (Terrain* terrain = Terrain::find(m_engine->scene())) {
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
    }
    ImGui::PopID();
}

void Editor::drawRiverProfile(River& river)
{
    // The river unrolled from source (left) to mouth (right): the ground under
    // its centre line before carving (brown), the carved bed (dark), the water
    // (blue; rapids white), deep cuts (red), locks (diamonds: drag them).
    if (!m_riverProfile) return;
    ImGui::SetNextWindowSize(ImVec2(760.0f, 340.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(("River profile: " + river.name() + "###River profile").c_str(), &m_riverProfile)) {
        ImGui::End();
        return;
    }
    Terrain* terrain = Terrain::find(m_engine->scene());
    Spline* spline = river.spline();
    if (!terrain || !spline) {
        ImGui::TextDisabled("No terrain, or no spline on the river.");
        ImGui::End();
        return;
    }
    const auto td = terrain->data();
    if (td != m_profileData || river.id() != m_profileRiver) {
        m_profile = riverProfileView(*td, river.id());
        m_profileData = td;
        m_profileRiver = river.id();
    }
    const RiverProfileView& v = m_profile;
    const size_t n = v.surface.size();
    if (v.step <= 0.0f || n < 2) {
        ImGui::TextDisabled("Not in the terrain yet (inactive, or fewer than two points).");
        ImGui::End();
        return;
    }
    const float length = v.distance(n - 1);
    const auto path = spline->path();
    // The lock heights as the points have them now (live while dragging).
    auto pointY = [&](size_t i) { return i < spline->points().size() ? spline->toWorld(spline->points()[i].position).y : 0.0f; };

    // Height range (frozen while a lock is dragged).
    if (m_profileDrag < 0) {
        float lo = 1e30f, hi = -1e30f;
        for (size_t k = 0; k < n; ++k) {
            lo = std::min({lo, v.bed[k], v.surface[k], v.ground[k]});
            hi = std::max({hi, v.ground[k], v.surface[k]});
        }
        for (const auto& l : v.locks) {
            lo = std::min(lo, pointY(l.point));
            hi = std::max(hi, pointY(l.point));
        }
        const float pad = std::max(0.5f, (hi - lo) * 0.08f);
        m_profileRange = {lo - pad, hi + pad};
    }
    const float lo = m_profileRange.x, hi = std::max(m_profileRange.y, m_profileRange.x + 0.1f);

    // Warnings under the plot.
    std::vector<std::string> warnings;
    char buf[200];
    for (const auto& c : v.cuts) {
        std::snprintf(buf, sizeof buf, "Cuts %.1f m deep through a rise at %.0f - %.0f m (move the river, or raise the water with a lock).", c.depth,
                      c.from, c.to);
        warnings.push_back(buf);
    }
    for (const auto& l : v.locks)
        if (l.clamped()) {
            std::snprintf(buf, sizeof buf, "Lock at point %zu (%.0f m) asks for %.2f m, held at %.2f m: %s.", l.point, l.distance, l.wanted, l.held,
                          l.held < l.wanted ? "a lock upstream is lower" : "the water it meets is higher");
            warnings.push_back(buf);
        }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float lineH = ImGui::GetTextLineHeightWithSpacing();
    const ImVec2 size(std::max(avail.x, 200.0f), std::max(avail.y - lineH * float(3 + warnings.size()), 120.0f));
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##profile", size);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float left = 48.0f, right = 10.0f, top = 6.0f, bottom = 18.0f;
    auto X = [&](float d) { return o.x + left + d / std::max(length, 1e-3f) * (size.x - left - right); };
    auto Y = [&](float h) { return o.y + top + (hi - h) / (hi - lo) * (size.y - top - bottom); };
    auto D = [&](float x) { return std::clamp((x - o.x - left) / (size.x - left - right) * length, 0.0f, length); };
    dl->AddRectFilled(o, ImVec2(o.x + size.x, o.y + size.y), IM_COL32(24, 26, 30, 255));
    // Deep cuts behind everything.
    for (const auto& c : v.cuts)
        dl->AddRectFilled(ImVec2(X(c.from) - 1.0f, o.y + top), ImVec2(X(c.to) + 1.0f, o.y + size.y - bottom), IM_COL32(200, 60, 50, 60));
    // Water between the bed and the surface, then the lines.
    const size_t stride = std::max<size_t>(1, n / size_t(std::max(1.0f, size.x)));
    for (size_t k = stride; k < n; k += stride) {
        const size_t a = k - stride;
        dl->AddQuadFilled(ImVec2(X(v.distance(a)), Y(v.surface[a])), ImVec2(X(v.distance(k)), Y(v.surface[k])),
                          ImVec2(X(v.distance(k)), Y(std::min(v.bed[k], v.surface[k]))), ImVec2(X(v.distance(a)), Y(std::min(v.bed[a], v.surface[a]))),
                          IM_COL32(50, 110, 200, 110));
    }
    auto polyline = [&](const std::vector<float>& h, uint32_t color, float thick) {
        for (size_t k = stride; k < n; k += stride)
            dl->AddLine(ImVec2(X(v.distance(k - stride)), Y(h[k - stride])), ImVec2(X(v.distance(k)), Y(h[k])), color, thick);
    };
    polyline(v.ground, IM_COL32(170, 130, 80, 255), 1.5f);
    polyline(v.bed, IM_COL32(110, 90, 70, 255), 1.0f);
    polyline(v.surface, IM_COL32(90, 170, 255, 255), 2.0f);
    for (size_t k = stride; k < n; k += stride)
        if (v.grade[k] >= RiverProfileView::kRapidsGrade)
            dl->AddLine(ImVec2(X(v.distance(k - stride)), Y(v.surface[k - stride])), ImVec2(X(v.distance(k)), Y(v.surface[k])), IM_COL32(255, 255, 255, 255), 3.0f);
    // The spline's points along the bottom.
    for (size_t i = 0; i < spline->points().size(); ++i) {
        const float x = X(std::min(path->pointDistance(i), length));
        dl->AddLine(ImVec2(x, o.y + size.y - bottom), ImVec2(x, o.y + size.y - bottom + 5.0f), IM_COL32(80, 220, 255, 200));
    }
    // Axes.
    std::snprintf(buf, sizeof buf, "%.1f", hi);
    dl->AddText(ImVec2(o.x + 2.0f, o.y + top), IM_COL32(170, 170, 170, 255), buf);
    std::snprintf(buf, sizeof buf, "%.1f", lo);
    dl->AddText(ImVec2(o.x + 2.0f, o.y + size.y - bottom - ImGui::GetTextLineHeight()), IM_COL32(170, 170, 170, 255), buf);
    std::snprintf(buf, sizeof buf, "%.0f m", length);
    dl->AddText(ImVec2(o.x + size.x - right - ImGui::CalcTextSize(buf).x, o.y + size.y - ImGui::GetTextLineHeight()), IM_COL32(170, 170, 170, 255), buf);
    dl->AddText(ImVec2(X(0.0f), o.y + size.y - ImGui::GetTextLineHeight()), IM_COL32(170, 170, 170, 255), "source");

    // Locks: a diamond at the height the point asks for, a line to the water
    // held there; drag one up / down to move its point (one undo step).
    const glm::vec2 mouse(ImGui::GetIO().MousePos.x, ImGui::GetIO().MousePos.y);
    int hoverLock = -1;
    for (const auto& l : v.locks) {
        const float x = X(l.distance), y = Y(pointY(l.point)), yh = Y(l.held);
        const uint32_t col = l.clamped() ? IM_COL32(255, 90, 70, 255) : IM_COL32(255, 200, 60, 255);
        dl->AddLine(ImVec2(x, y), ImVec2(x, yh), col, 1.0f);
        dl->AddQuadFilled(ImVec2(x, y - 6.0f), ImVec2(x + 6.0f, y), ImVec2(x, y + 6.0f), ImVec2(x - 6.0f, y), col);
        if (glm::length(mouse - glm::vec2(x, y)) < 9.0f) hoverLock = int(l.point);
    }
    if (m_profileDrag >= 0) {
        if (!ImGui::IsMouseDown(0) || size_t(m_profileDrag) >= spline->points().size()) {
            m_profileDrag = -1;
            endEdit("Move river lock");
        } else {
            SplinePoint p = spline->points()[size_t(m_profileDrag)];
            glm::vec3 w = spline->toWorld(p.position);
            w.y = m_profileDragY - (mouse.y - m_profileDragMouse) * (hi - lo) / (size.y - top - bottom);
            p.position = spline->toLocal(w);
            spline->setPoint(size_t(m_profileDrag), p);
        }
    } else if (hovered && hoverLock >= 0 && ImGui::IsMouseClicked(0)) {
        beginEdit(river);
        m_profileDrag = hoverLock;
        m_profileDragY = pointY(size_t(hoverLock));
        m_profileDragMouse = mouse.y;
    }
    if (hovered && m_profileDrag < 0) {
        const float d = D(mouse.x);
        const size_t k = std::min(n - 1, size_t(std::lround(d / v.step)));
        dl->AddLine(ImVec2(X(v.distance(k)), o.y + top), ImVec2(X(v.distance(k)), o.y + size.y - bottom), IM_COL32(255, 255, 255, 60));
        if (hoverLock >= 0)
            ImGui::SetTooltip("Lock at point %d: drag up / down", hoverLock);
        else
            ImGui::SetTooltip("%.0f m from the source\nwater %.2f m, %.2f m deep\nground before carving %.2f m\nspeed %.2f m/s%s", v.distance(k), v.surface[k],
                              v.surface[k] - v.bed[k], v.ground[k], v.speed[k], v.grade[k] >= RiverProfileView::kRapidsGrade ? "\nrapids" : "");
        // Double-click: select the nearest point (in the viewport and the inspector).
        if (ImGui::IsMouseDoubleClicked(0) && !spline->points().empty()) {
            size_t best = 0;
            for (size_t i = 1; i < spline->points().size(); ++i)
                if (std::abs(path->pointDistance(i) - d) < std::abs(path->pointDistance(best) - d)) best = i;
            m_splineEdit = true;
            m_splinePoint = int(best);
            m_splineMore.clear();
        }
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("Ground before carving (brown), bed, water (blue, rapids white), locks (diamonds: drag), deep cuts (red). Double-click: select a point.");
    ImGui::PopTextWrapPos();
    for (const std::string& w : warnings) ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.4f, 1.0f), "%s", w.c_str());
    if (warnings.empty()) ImGui::TextDisabled("No warnings.");
    ImGui::End();
}

} // namespace ve
