// The selection set (an active object plus others), clicks with modifiers,
// box select, and what works on all of it: the multi-selection gizmo (a
// hidden pivot object), transforming around the pivot, delete, duplicate and
// group as one undo step each. See Editor.hpp.

#include "ve/editor/Editor.hpp"

#include "ve/core/Engine.hpp"
#include "ve/editor/EditorInternal.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"

#include <glm/gtc/quaternion.hpp>
#include <imgui.h>

#include <algorithm>
#include <set>

namespace ve {

using namespace editor_internal;

// -----------------------------------------------------------------------------
// The set
// -----------------------------------------------------------------------------

GameObject* Editor::selected() const
{
    return m_selected.get(m_engine->scene()); // (null once destroyed)
}

void Editor::select(GameObject* object)
{
    m_selected = object;
    m_moreSelected.clear();
    m_selectAnchor = object ? object->id() : 0;
    m_editBeforeValid = false;
    m_multiBeforeValid = false;
}

std::vector<GameObject*> Editor::selection() const
{
    std::vector<GameObject*> out;
    Scene& scene = m_engine->scene();
    for (const ObjectRef<>& r : m_moreSelected)
        if (GameObject* o = r.get(scene); o && !o->isDestroyed()) out.push_back(o);
    if (GameObject* a = selected(); a && !a->isDestroyed()) out.push_back(a);
    return out;
}

bool Editor::isSelected(const GameObject& object) const
{
    if (m_selected.id() == object.id()) return true;
    for (const ObjectRef<>& r : m_moreSelected)
        if (r.id() == object.id()) return true;
    return false;
}

void Editor::addToSelection(GameObject* object)
{
    if (!object) return;
    if (m_selected.id() == object->id()) return;
    std::erase_if(m_moreSelected, [&](const ObjectRef<>& r) { return r.id() == object->id(); });
    if (selected()) m_moreSelected.emplace_back(selected());
    m_selected = object;
    m_editBeforeValid = false;
    m_multiBeforeValid = false;
}

void Editor::toggleSelection(GameObject* object)
{
    if (!object) return;
    if (!isSelected(*object)) {
        addToSelection(object);
        m_selectAnchor = object->id();
        return;
    }
    if (m_selected.id() == object->id()) {
        // The most recent of the others becomes the active one.
        m_selected = ObjectRef<>();
        while (!m_moreSelected.empty() && !selected()) {
            m_selected = m_moreSelected.back();
            m_moreSelected.pop_back();
        }
    } else {
        std::erase_if(m_moreSelected, [&](const ObjectRef<>& r) { return r.id() == object->id(); });
    }
    m_editBeforeValid = false;
    m_multiBeforeValid = false;
}

void Editor::selectMany(const std::vector<GameObject*>& objects)
{
    select(nullptr);
    for (GameObject* o : objects) addToSelection(o);
    if (!objects.empty() && objects.back()) m_selectAnchor = objects.back()->id();
}

std::vector<GameObject*> Editor::selectionRoots(bool persistentOnly) const
{
    const std::vector<GameObject*> all = selection();
    std::set<const GameObject*> chosen(all.begin(), all.end());
    std::vector<GameObject*> out;
    for (GameObject* o : all) {
        if (persistentOnly && !o->persistent) continue;
        bool underChosen = false;
        for (const Transform* t = o->transform().parent(); t && !underChosen; t = t->parent())
            underChosen = chosen.count(&t->gameObject()) > 0;
        if (!underChosen) out.push_back(o);
    }
    return out;
}

void Editor::clickSelect(GameObject* object)
{
    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl) toggleSelection(object);
    else if (io.KeyShift) addToSelection(object);
    else select(object);
}

void Editor::rangeSelect(GameObject& object)
{
    // Between the anchor and the object, in the order the hierarchy drew them
    // (what's on screen: collapsed children aren't included).
    const auto& order = m_hierarchyOrder;
    const auto a = std::find(order.begin(), order.end(), m_selectAnchor);
    const auto b = std::find(order.begin(), order.end(), object.id());
    if (a == order.end() || b == order.end()) {
        addToSelection(&object);
        return;
    }
    const uint64_t anchor = m_selectAnchor;
    const auto lo = std::min(a, b), hi = std::max(a, b);
    Scene& scene = m_engine->scene();
    if (!ImGui::GetIO().KeyCtrl) select(nullptr); // Ctrl+Shift adds the range to what's selected
    for (auto it = lo; it <= hi; ++it)
        if (GameObject* o = scene.findById(*it); o && o != &object) addToSelection(o);
    addToSelection(&object); // the clicked one is the active one
    m_selectAnchor = anchor;
}

size_t Editor::boxSelect(glm::vec2 a, glm::vec2 b, bool additive)
{
    const ImGuiIO& io = ImGui::GetIO();
    const ViewProjector view = ViewProjector::from(m_engine->renderer().frameData().camera, {io.DisplaySize.x, io.DisplaySize.y});
    const glm::vec2 lo = glm::min(a, b), hi = glm::max(a, b);
    auto inside = [&](const glm::vec3& p) {
        const auto s = view.project(p);
        return s && s->x >= lo.x && s->y >= lo.y && s->x <= hi.x && s->y <= hi.y;
    };
    std::vector<GameObject*> found;
    for (const auto& up : m_engine->scene().objects()) {
        GameObject& o = *up;
        // Whole objects, as a click picks them: persistent ones not inside
        // another persistent one (code objects at the top otherwise).
        if (o.isDestroyed() || o.hideInHierarchy || !o.activeInHierarchy()) continue;
        if (o.id() == m_camera.id() || o.id() == m_pivot.id()) continue;
        if (!m_showCodeObjects && !o.persistent) continue;
        bool insidePersistent = false;
        for (const Transform* t = o.transform().parent(); t && !insidePersistent; t = t->parent())
            insidePersistent = t->gameObject().persistent || !o.persistent;
        if (insidePersistent) continue;
        // Fully inside: every corner of its bounds (a point for objects without meshes).
        AABB box;
        bool in = true;
        if (subtreeBounds(o, box)) {
            for (int c = 0; c < 8 && in; ++c)
                in = inside({(c & 1) ? box.max.x : box.min.x, (c & 2) ? box.max.y : box.min.y, (c & 4) ? box.max.z : box.min.z});
        } else {
            in = inside(o.transform().position());
        }
        if (in) found.push_back(&o);
    }
    if (!additive) select(nullptr);
    for (GameObject* o : found) addToSelection(o);
    return found.size();
}

// -----------------------------------------------------------------------------
// Undo over several objects
// -----------------------------------------------------------------------------

void Editor::refreshMultiBefore(const std::vector<GameObject*>& objects, float dt)
{
    m_multiBeforeAge += dt;
    bool same = m_multiBeforeValid && m_multiBefore.size() == objects.size();
    for (size_t i = 0; same && i < objects.size(); ++i) same = m_multiBefore[i].id == objects[i]->id();
    if (!m_multiEditing && (!same || m_multiBeforeAge > 1.0f)) {
        m_multiBefore.clear();
        for (GameObject* o : objects) m_multiBefore.push_back(snapshot(o->id()));
        m_multiBeforeValid = true;
        m_multiBeforeAge = 0.0f;
    }
}

void Editor::beginMultiEdit(const std::vector<GameObject*>& objects, bool cached)
{
    if (m_multiEditing) return;
    if (!cached) m_multiBeforeValid = false;
    refreshMultiBefore(objects, 0.0f);
    m_multiEditing = true;
}

void Editor::endMultiEdit(const std::string& label)
{
    if (!m_multiEditing) return;
    m_multiEditing = false;
    m_multiBeforeValid = false;
    UndoEntry e{label, {}, {}};
    for (const ObjectState& before : m_multiBefore) {
        ObjectState after = snapshot(before.id);
        if (after.json == before.json && after.parent == before.parent) continue;
        e.before.push_back(before);
        e.after.push_back(std::move(after));
    }
    if (!e.before.empty()) pushUndo(std::move(e));
}

// -----------------------------------------------------------------------------
// Delete / duplicate / group
// -----------------------------------------------------------------------------

size_t Editor::deleteSelection()
{
    UndoEntry e{"Delete", {}, {}};
    size_t skipped = 0;
    std::vector<GameObject*> doomed;
    for (GameObject* o : selectionRoots()) {
        if (o->id() == m_camera.id()) continue;
        if (!o->persistent) { // (see deleteObject)
            ++skipped;
            continue;
        }
        ObjectState before = snapshot(o->id());
        ObjectState after;
        after.id = before.id;
        after.parent = before.parent;
        e.before.push_back(std::move(before));
        e.after.push_back(std::move(after));
        doomed.push_back(o);
    }
    if (doomed.size() == 1) e.label = "Delete " + doomed[0]->name();
    else if (!doomed.empty()) e.label = "Delete " + std::to_string(doomed.size()) + " objects";
    for (GameObject* o : doomed) o->destroy();
    if (!doomed.empty()) pushUndo(std::move(e));
    if (skipped) {
        m_status = "Skipped " + std::to_string(skipped) + " object(s) created by game code";
        m_statusTime = 3.0f;
    }
    // Code objects that were skipped stay selected.
    std::vector<GameObject*> left;
    for (GameObject* o : selection())
        if (!o->isDestroyed() && std::find(doomed.begin(), doomed.end(), o) == doomed.end()) left.push_back(o);
    selectMany(left);
    return doomed.size();
}

std::vector<GameObject*> Editor::duplicateSelection()
{
    const std::vector<GameObject*> roots = selectionRoots();
    UndoEntry e{roots.size() == 1 ? "Duplicate " + (roots.empty() ? std::string() : roots[0]->name())
                                  : "Duplicate " + std::to_string(roots.size()) + " objects",
                {}, {}};
    std::vector<GameObject*> copies;
    for (GameObject* o : roots) {
        GameObject* parent = o->transform().parent() ? &o->transform().parent()->gameObject() : nullptr;
        GameObject* copy = SceneSerializer::createObject(m_engine->scene(), SceneSerializer::serializeObject(*o), parent, true);
        copy->persistent = true; // (a code object's copy is persistent: what its type can describe)
        ObjectState before;
        before.id = copy->id();
        before.parent = parent ? parent->id() : 0;
        e.before.push_back(before);
        e.after.push_back(snapshot(copy->id()));
        copies.push_back(copy);
    }
    if (!copies.empty()) pushUndo(std::move(e));
    selectMany(copies);
    return copies;
}

GameObject* Editor::groupSelection(const std::string& name)
{
    const std::vector<GameObject*> roots = selectionRoots(true);
    if (roots.empty()) return nullptr;
    // Under the common parent, if there's one.
    const Transform* commonT = roots[0]->transform().parent();
    for (GameObject* o : roots)
        if (o->transform().parent() != commonT) commonT = nullptr;
    GameObject* common = commonT ? &const_cast<Transform*>(commonT)->gameObject() : nullptr;
    if (common && !common->persistent) common = nullptr;

    UndoEntry e{"Group " + std::to_string(roots.size()) + " object(s)", {}, {}};
    for (GameObject* o : roots) e.before.push_back(snapshot(o->id()));

    glm::vec3 centre(0.0f);
    for (GameObject* o : roots) centre += o->transform().position();
    centre /= float(roots.size());
    Json j{{"type", "GameObject"}, {"name", name}};
    GameObject* group = SceneSerializer::createObject(m_engine->scene(), j, common, true);
    group->transform().setPosition(centre);
    for (GameObject* o : roots) o->setParent(group, true);

    // Undo: the members go back first (in place), then the group, empty by
    // then, goes. Redo: the group first, without its children (they still
    // exist and are moved back into it), then the members.
    ObjectState groupBefore;
    groupBefore.id = group->id();
    groupBefore.parent = common ? common->id() : 0;
    e.before.push_back(groupBefore);
    ObjectState groupAfter = snapshot(group->id());
    groupAfter.json.erase("children");
    e.after.push_back(std::move(groupAfter));
    for (GameObject* o : roots) e.after.push_back(snapshot(o->id()));
    pushUndo(std::move(e));
    select(group);
    return group;
}

// -----------------------------------------------------------------------------
// Moving several objects around a pivot
// -----------------------------------------------------------------------------

glm::vec3 Editor::pivotPoint(const std::vector<GameObject*>& objects) const
{
    if (objects.empty()) return glm::vec3(0.0f);
    if (m_pivotMode == Pivot::Active)
        if (GameObject* a = selected()) return a->transform().position();
    glm::vec3 c(0.0f);
    for (GameObject* o : objects) c += o->transform().position();
    return c / float(objects.size());
}

void Editor::applyPivotDelta(const glm::vec3& p0, const glm::quat& r0, const glm::vec3& p1, const glm::quat& r1,
                             const glm::vec3& scale)
{
    // Each object's offset from the pivot, in the pivot's axes, is scaled and
    // turned with it; its own rotation turns by the pivot's change and its
    // own scale is multiplied (in its own axes: exact for unrotated scaling).
    const glm::quat turn = r1 * glm::inverse(r0);
    Scene& scene = m_engine->scene();
    for (const MultiStart& st : m_multiStart) {
        GameObject* o = scene.findById(st.id);
        if (!o || o->isDestroyed()) continue;
        const glm::vec3 local = glm::inverse(r0) * (st.position - p0);
        o->transform().setPosition(p1 + r1 * (scale * local));
        o->transform().setRotation(glm::normalize(turn * st.rotation));
        o->transform().setLocalScale(st.scale * scale);
    }
}

void Editor::transformSelection(const glm::vec3& move, const glm::quat& rotate, const glm::vec3& scale)
{
    const std::vector<GameObject*> roots = selectionRoots();
    if (roots.empty()) return;
    beginMultiEdit(roots);
    m_multiStart.clear();
    for (GameObject* o : roots) m_multiStart.push_back({o->id(), o->transform().position(), o->transform().rotation(), o->transform().localScale()});
    const glm::vec3 p0 = pivotPoint(roots);
    const glm::quat r0(1.0f, 0.0f, 0.0f, 0.0f);
    applyPivotDelta(p0, r0, p0 + move, glm::normalize(rotate * r0), scale);
    m_multiStart.clear();
    endMultiEdit(roots.size() == 1 ? "Move" : "Move " + std::to_string(roots.size()) + " objects");
    for (GameObject* o : roots) afterTransformEdit(*o);
}

bool Editor::multiGizmo(const ViewProjector& view, DebugDraw& dd)
{
    const std::vector<GameObject*> roots = selectionRoots();
    for (GameObject* o : selection()) {
        AABB b;
        if (subtreeBounds(*o, b)) dd.aabb(b.min, b.max, o == selected() ? IM_COL32(255, 200, 40, 200) : IM_COL32(255, 160, 40, 120));
    }
    if (roots.empty()) return false;
    GameObject* pivot = m_pivot.get(m_engine->scene());
    if (!pivot) {
        pivot = &m_engine->scene().spawn("Editor Pivot");
        pivot->hideInHierarchy = true;
        pivot->runInEditor = true;
        m_pivot = pivot;
    }
    Transform& pt = pivot->transform();
    if (!m_gizmo.active()) {
        // Between drags the pivot follows the selection.
        pt.setPosition(pivotPoint(roots));
        GameObject* a = selected();
        pt.setRotation(m_pivotMode == Pivot::Active && m_gizmoOptions.local && a ? a->transform().rotation() : glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
        pt.setLocalScale(glm::vec3(1.0f));
    }
    const Gizmo::Event ev = m_gizmo.manipulate(ImGui::GetBackgroundDrawList(), view, pt, m_gizmoOptions);
    switch (ev) {
    case Gizmo::Event::Began:
        beginMultiEdit(roots);
        m_multiStart.clear();
        for (GameObject* o : roots) m_multiStart.push_back({o->id(), o->transform().position(), o->transform().rotation(), o->transform().localScale()});
        m_pivotStartPos = pt.position();
        m_pivotStartRot = pt.rotation();
        break;
    case Gizmo::Event::Changed:
    case Gizmo::Event::Ended:
        applyPivotDelta(m_pivotStartPos, m_pivotStartRot, pt.position(), pt.rotation(), pt.localScale());
        if (ev == Gizmo::Event::Ended) {
            const char* what = m_gizmoOptions.mode == GizmoMode::Translate ? "Move" : m_gizmoOptions.mode == GizmoMode::Rotate ? "Rotate" : "Scale";
            endMultiEdit(std::string(what) + " " + std::to_string(roots.size()) + " objects");
            for (GameObject* o : roots) afterTransformEdit(*o);
            m_multiStart.clear();
        }
        break;
    default: break;
    }
    return m_gizmo.active() || m_gizmo.hovered();
}

} // namespace ve
