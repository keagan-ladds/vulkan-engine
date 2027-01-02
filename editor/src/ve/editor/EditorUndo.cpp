// Undo / redo: per-object JSON snapshots, applying them, the cached "before"
// state of one-frame inspector edits, the undo-able structural operations and
// restoring the scene when Play stops. See Editor.hpp.

#include "ve/editor/Editor.hpp"

#include "ve/core/Engine.hpp"
#include "ve/editor/EditorInternal.hpp"
#include "ve/physics/Physics.hpp"
#include "ve/scene/Prefab.hpp"
#include "ve/world/WorldStreamer.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"

#include <functional>
#include <set>

namespace ve {

using namespace editor_internal;

Editor::ObjectState Editor::snapshot(uint64_t id) const
{
    ObjectState s;
    s.id = id;
    if (GameObject* o = m_engine->scene().findById(id); o && !o->isDestroyed()) {
        s.json = SceneSerializer::serializeObject(*o);
        if (const Transform* p = o->transform().parent()) s.parent = p->gameObject().id();
    }
    return s;
}

void Editor::applyStates(const std::vector<ObjectState>& states)
{
    Scene& scene = m_engine->scene();
    WorldStreamer* streamer = WorldStreamer::find(scene);
    for (const ObjectState& st : states) {
        // Streamed out since (a big world's Edit mode streams): back first, then edited in place.
        if (streamer && streamer->isUnloaded(st.id)) streamer->loadNow(st.id);
        GameObject* o = scene.findById(st.id);
        if (o && o->isDestroyed()) o = nullptr;
        if (st.json.is_null()) {
            if (o) keepStreamed(*o);
            if (o) o->destroy();
            continue;
        }
        GameObject* parent = st.parent ? scene.findById(st.parent) : nullptr;
        // A prefab instance (stored as prefab + overrides): in place from its whole tree when it still fits.
        const Json expanded = st.json.contains("prefab") ? prefab::expand(st.json) : Json();
        if (o && SceneSerializer::applyObject(*o, expanded.is_null() ? st.json : expanded)) {
            const Transform* want = parent ? &parent->transform() : nullptr;
            if (o->transform().parent() != want) o->setParent(parent, false);
            afterTransformEdit(*o);
        } else {
            if (o) o->destroy();
            SceneSerializer::createObject(scene, st.json, parent, false);
        }
    }
}

void Editor::pushUndo(UndoEntry entry)
{
    m_dirty = true;
    if (m_group) { // (undone from the last one back, redone from the first one on)
        m_group->before.insert(m_group->before.begin(), entry.before.begin(), entry.before.end());
        m_group->after.insert(m_group->after.end(), entry.after.begin(), entry.after.end());
        return;
    }
    m_undo.push_back(std::move(entry));
    if (m_undo.size() > 200) m_undo.erase(m_undo.begin());
    m_redo.clear();
}

void Editor::beginGroup()
{
    if (m_group) return;
    m_group.emplace();
    m_groupDirty = m_dirty;
}

void Editor::endGroup(const std::string& label)
{
    if (!m_group) return;
    UndoEntry entry = std::move(*m_group);
    m_group.reset();
    if (entry.before.empty()) return;
    entry.label = label;
    pushUndo(std::move(entry));
}

void Editor::cancelGroup()
{
    if (!m_group) return;
    const UndoEntry entry = std::move(*m_group);
    m_group.reset();
    applyStates(entry.before);
    m_dirty = m_groupDirty;
}

void Editor::undo()
{
    if (m_undo.empty()) return;
    UndoEntry e = std::move(m_undo.back());
    m_undo.pop_back();
    applyStates(e.before);
    m_dirty = true;
    m_status = "Undone: " + e.label;
    m_statusTime = 2.0f;
    m_redo.push_back(std::move(e));
}

void Editor::redo()
{
    if (m_redo.empty()) return;
    UndoEntry e = std::move(m_redo.back());
    m_redo.pop_back();
    applyStates(e.after);
    m_dirty = true;
    m_status = "Redone: " + e.label;
    m_statusTime = 2.0f;
    m_undo.push_back(std::move(e));
}

void Editor::beginEdit(GameObject& object)
{
    if (m_editing) return;
    m_editing = true;
    m_editBefore = snapshot(object.id());
}

void Editor::endEdit(const std::string& label)
{
    if (!m_editing) return;
    m_editing = false;
    ObjectState after = snapshot(m_editBefore.id);
    if (after.json == m_editBefore.json && after.parent == m_editBefore.parent) return;
    pushUndo({label, {m_editBefore}, {after}});
}

void Editor::afterTransformEdit(GameObject& object)
{
    // Physics bodies don't follow Transform edits by themselves (static ones never move).
    forSubtree(object, [](GameObject& g) {
        for (const auto& c : g.components()) {
            if (auto* rb = dynamic_cast<Rigidbody*>(c.get()); rb && !rb->isRemoved()) rb->rebuild();
        }
    });
}

GameObject* Editor::createObject(const Json& json, GameObject* parent, const std::string& label)
{
    GameObject* o = SceneSerializer::createObject(m_engine->scene(), json, parent, true);
    ObjectState before;
    before.id = o->id();
    before.parent = parent ? parent->id() : 0;
    pushUndo({label, {before}, {snapshot(o->id())}});
    select(o);
    return o;
}

void Editor::deleteObject(GameObject& object)
{
    if (object.id() == m_camera.id()) return;
    if (!object.persistent) {
        // Game code may hold pointers to its own objects (and worker threads may
        // use them): deleting those could crash the game.
        m_status = failureText("delete " + object.name(), "the game's code created it");
        m_statusTime = 3.0f;
        return;
    }
    ObjectState before = snapshot(object.id());
    ObjectState after;
    after.id = before.id;
    after.parent = before.parent;
    keepStreamed(object);
    object.destroy();
    pushUndo({"Delete " + object.name(), {before}, {after}});
    if (m_selected.id() == object.id()) select(nullptr);
}

GameObject* Editor::duplicate(GameObject& object)
{
    GameObject* parent = object.transform().parent() ? &object.transform().parent()->gameObject() : nullptr;
    Json j = SceneSerializer::serializeObject(object);
    GameObject* copy = createObject(j, parent, "Duplicate " + object.name());
    if (!object.persistent) {
        // Duplicating a code object gives a persistent copy of what the type can describe.
        copy->persistent = true;
    }
    return copy;
}

Json Editor::editedScene() const
{
    return m_mode == Mode::Play && !m_playSnapshot.is_null() ? m_playSnapshot : SceneSerializer::serializeScene(m_engine->scene());
}

void Editor::sceneReplaced()
{
}

void Editor::restoreSnapshot(const Json& snapshot)
{
    // In place where possible: objects that still exist get their saved state
    // re-applied (game code may hold pointers to them, e.g. the terrain); only
    // objects destroyed during play are re-created, and ones created during
    // play are removed.
    Scene& scene = m_engine->scene();
    std::set<uint64_t> keep;
    std::function<void(const Json&)> collectIds = [&](const Json& j) {
        keep.insert(SceneSerializer::idFromString(j.value("id", std::string())));
        if (auto ch = j.find("children"); ch != j.end())
            for (const Json& c : *ch) collectIds(c);
    };
    std::function<void(const Json&, GameObject*)> apply = [&](const Json& j, GameObject* parent) {
        // A prefab instance (prefab + overrides): its whole tree, so it's restored in place too.
        if (j.contains("prefab")) {
            if (const Json full = prefab::expand(j); !full.is_null()) {
                apply(full, parent);
                return;
            }
        }
        const uint64_t id = SceneSerializer::idFromString(j.value("id", std::string()));
        keep.insert(id);
        GameObject* o = scene.findById(id);
        if (o && !o->isDestroyed() && SceneSerializer::applyObject(*o, j)) {
            const Transform* want = parent ? &parent->transform() : o->transform().parent();
            if (o->transform().parent() != want) o->setParent(parent, false);
            afterTransformEdit(*o);
            if (auto ch = j.find("children"); ch != j.end())
                for (const Json& c : *ch) apply(c, o);
        } else {
            if (o && !o->isDestroyed()) o->destroy();
            SceneSerializer::createObject(scene, j, parent, false);
            collectIds(j);
        }
    };
    if (auto objects = snapshot.find("objects"); objects != snapshot.end())
        for (const Json& oj : *objects) apply(oj, nullptr);
    std::vector<GameObject*> extra;
    for (const auto& o : scene.objects()) {
        if (o->persistent && !o->isDestroyed() && !keep.count(o->id())) extra.push_back(o.get());
    }
    for (GameObject* o : extra) o->destroy();
}

} // namespace ve
