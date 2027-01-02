// Changing objects: the hierarchy's filter, where new ones go, parenting,
// components and prefab instances. See Editor.hpp.

#include "ve/editor/Editor.hpp"

#include "ve/core/Engine.hpp"
#include "ve/core/Window.hpp"
#include "ve/editor/EditorInternal.hpp"
#include "ve/physics/Physics.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/scene/Prefab.hpp"
#include "ve/scene/Scene.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace ve {

using namespace editor_internal;

namespace {

glm::vec3 placementPoint(const Engine& engine, const ViewProjector& view)
{
    glm::vec3 ro, rd;
    view.ray(view.size * 0.5f, ro, rd);
    if (auto hit = const_cast<Engine&>(engine).physics().raycast(ro, rd, 300.0f)) return hit->point;
    return ro + rd * 8.0f;
}

} // namespace

void Editor::setHierarchyFilter(const std::string& filter)
{
    std::snprintf(m_filter, sizeof(m_filter), "%s", filter.c_str());
}

bool Editor::matchesHierarchyFilter(const GameObject& object) const
{
    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        return s;
    };
    const std::string name = lower(object.name());
    std::istringstream in(lower(m_filter));
    for (std::string w; in >> w;) {
        if (w.size() > 2 && w.compare(0, 2, "t:") == 0) {
            // A class: the object's own, or one of its components'.
            const std::string type = w.substr(2);
            bool found = false;
            if (const TypeInfo* t = TypeRegistry::get().of(object)) found = lower(t->name).find(type) != std::string::npos;
            for (const auto& c : object.components()) {
                if (found) break;
                if (c->isRemoved()) continue;
                if (const TypeInfo* t = TypeRegistry::get().of(*c)) found = lower(t->name).find(type) != std::string::npos;
            }
            if (!found) return false;
        } else if (name.find(w) == std::string::npos) {
            return false;
        }
    }
    return true;
}

size_t Editor::selectAllVisible()
{
    std::vector<GameObject*> all;
    const bool filtered = std::any_of(m_filter, m_filter + std::strlen(m_filter), [](char c) { return !std::isspace((unsigned char)c); });
    for (const auto& up : m_engine->scene().objects()) {
        GameObject& o = *up;
        if (o.isDestroyed() || o.hideInHierarchy || o.id() == m_camera.id() || o.id() == m_pivot.id()) continue;
        if (!m_showCodeObjects && !o.persistent) continue;
        if (filtered) {
            if (matchesHierarchyFilter(o)) all.push_back(&o);
            continue;
        }
        // Whole objects: not inside another listed one.
        bool inside = false;
        for (const Transform* t = o.transform().parent(); t && !inside; t = t->parent())
            inside = !t->gameObject().hideInHierarchy && (m_showCodeObjects || t->gameObject().persistent);
        if (!inside) all.push_back(&o);
    }
    selectMany(all);
    return all.size();
}

glm::vec3 Editor::placePoint() const
{
    const VkExtent2D size = m_engine->window().drawableSize();
    return placementPoint(*m_engine, ViewProjector::from(m_engine->renderer().frameData().camera, {float(size.width), float(size.height)}));
}

void Editor::makePersistent(GameObject& o)
{
    beginEdit(o);
    o.persistent = true;
    const bool plain = typeid(o) == typeid(GameObject);
    for (const auto& c : o.components()) {
        if (plain && !c->isRemoved() && TypeRegistry::get().of(*c)) c->persistent = true;
    }
    endEdit("Keep " + o.name() + " in scene");
}

void Editor::moveUnder(const std::vector<uint64_t>& ids, GameObject* target)
{
    std::vector<GameObject*> moving;
    for (const uint64_t id : ids) {
        GameObject* o = m_engine->scene().findById(id);
        if (!o || o->isDestroyed() || !o->persistent) continue; // code objects keep their hierarchy
        bool follows = false; // (an ancestor that moves takes it along)
        for (const Transform* t = o->transform().parent(); t && !follows; t = t->parent())
            follows = t->gameObject().persistent && std::find(ids.begin(), ids.end(), t->gameObject().id()) != ids.end();
        if (!follows) moving.push_back(o);
    }
    // No cycles: the target must not be inside a moved object.
    std::erase_if(moving, [&](GameObject* m) {
        for (Transform* t = target ? &target->transform() : nullptr; t; t = t->parent())
            if (&t->gameObject() == m) return true;
        return false;
    });
    if (moving.empty()) return;
    beginMultiEdit(moving);
    for (GameObject* m : moving) m->setParent(target, true);
    const std::string what = moving.size() == 1 ? moving[0]->name() : counted(moving.size(), "object");
    endMultiEdit("Move " + what + (target ? " under " + target->name() : " to top level"));
}

void Editor::applyPrefab(GameObject& root)
{
    const auto* pi = root.getComponent<PrefabInstance>();
    if (!pi) return;
    const size_t others = prefab::instancesOf(m_engine->scene(), pi->prefab).size() - 1;
    const std::string path = pi->prefab;
    showStatus(prefab::applyToPrefab(root) ? "Saved the changes to " + path + (others ? " and updated " + counted(others, "other instance") : "")
                                           : failureText("save " + path, "the file can't be written"), 4.0f);
}

void Editor::revertPrefab(GameObject& root)
{
    const ObjectState before = snapshot(root.id());
    if (GameObject* n = prefab::revert(root)) pushUndo({"Revert " + n->name() + " to prefab", {before}, {snapshot(n->id())}});
}

void Editor::unpackPrefab(GameObject& root)
{
    const ObjectState before = snapshot(root.id());
    prefab::unpack(root);
    pushUndo({"Unpack " + root.name(), {before}, {snapshot(root.id())}});
}

void Editor::beginChange()
{
    beginMultiEdit(selection());
}

void Editor::endChange(const std::string& label, bool moved)
{
    if (!m_multiEditing) return;
    endMultiEdit(label);
    if (moved)
        for (GameObject* o : selection()) afterTransformEdit(*o);
}

void Editor::addComponent(const TypeInfo& type)
{
    if (!type.addTo) return;
    beginChange();
    for (GameObject* o : selection())
        if (o->persistent) o->scene().guardHook(nullptr, "constructor", [&] { type.addTo(*o)->persistent = true; });
    endChange("Add " + nameInText(type));
}

} // namespace ve
