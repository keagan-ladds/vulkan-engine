// Big worlds: making a scene stream, and not losing what is streamed out. See Editor.hpp.

#include "ve/editor/Editor.hpp"

#include "ve/core/Engine.hpp"
#include "ve/editor/EditorInternal.hpp"
#include "ve/scene/MeshComponents.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"
#include "ve/world/WorldStreamer.hpp"

#include <set>
#include <typeinfo>

namespace ve {

using namespace editor_internal;

namespace {

// What has to stay in the scene file, by type name: it shapes the land (loading it would rebuild
// ground, foliage or grass each time), or the whole scene needs it.
const std::set<std::string> kStays = {
    "Terrain", "TerrainStamp", "TerrainMask", "TerrainSpline", "River", "Lake", "Water", "WaterSurface",
    "Foliage", "FoliageArea", "FoliageEdits", "FoliageExclusion", "FoliageType", "GrassLayer",
    "NavMeshSurface", "ReflectionProbeGrid", "ProxySet", "DirectionalLight", "DayNightCycle", "Weather", "SceneEnvironment",
    "Camera", "PlayerStart", "WorldStreamer", "StreamingFocus", "NetworkObject"};

} // namespace

std::vector<Editor::StreamingCandidate> Editor::streamingCandidates() const
{
    std::vector<StreamingCandidate> out;
    for (const auto& o : m_engine->scene().objects()) {
        if (!o->persistent || o->isDestroyed() || o->transform().parent() || o->getComponent<Streaming>()) continue;
        bool visible = false, stays = false;
        forSubtree(*o, [&](GameObject& g) {
            if (const TypeInfo* t = TypeRegistry::get().of(g)) stays |= kStays.count(t->name) != 0;
            for (const auto& c : g.components()) {
                if (c->isRemoved()) continue;
                visible |= dynamic_cast<const MeshRenderer*>(c.get()) != nullptr;
                if (const TypeInfo* t = TypeRegistry::get().of(*c)) stays |= kStays.count(t->name) != 0;
            }
        });
        const GameObject& object = *o;
        if (visible && !stays) out.push_back({o->id(), o->name(), typeid(object) == typeid(GameObject)});
    }
    return out;
}

bool Editor::setUpStreaming(const std::vector<uint64_t>& objects, float loadDistance)
{
    if (m_mode != Mode::Edit || m_scenePath.empty()) return false;
    Scene& scene = m_engine->scene();
    UndoEntry e{"Set up streaming", {}, {}};
    std::vector<uint64_t> changed;
    for (const uint64_t id : objects) {
        GameObject* o = scene.findById(id);
        if (!o || o->isDestroyed() || !o->persistent || o->transform().parent() || o->getComponent<Streaming>()) continue;
        e.before.push_back(snapshot(id));
        o->addComponent<Streaming>().persistent = true;
        changed.push_back(id);
    }
    // (Last, so that undo has the objects back before their streamer goes.)
    WorldStreamer* w = WorldStreamer::find(scene);
    if (w) {
        e.before.push_back(snapshot(w->id()));
    } else {
        w = dynamic_cast<WorldStreamer*>(SceneSerializer::createObject(scene, {{"type", "WorldStreamer"}, {"name", "World streamer"}}, nullptr, true));
        if (!w) return false;
        ObjectState none;
        none.id = w->id();
        e.before.push_back(none);
    }
    w->loadDistance = loadDistance;
    if (!w->usesSectorFiles()) w->setSectorFolder(WorldStreamer::freeSectorFolder(m_scenePath));
    changed.push_back(w->id());
    for (const uint64_t id : changed) e.after.push_back(snapshot(id));
    pushUndo(std::move(e));
    const size_t added = changed.size() - 1;
    showStatus((added ? counted(added, "more object") + (added == 1 ? " streams" : " stream") + " now." : std::string("Streaming is set up.")) + " Save the scene to split it into sector files.", 5.0f);
    return true;
}

void Editor::keepStreamed(GameObject& object)
{
    forSubtree(object, [](GameObject& g) {
        if (auto* w = dynamic_cast<WorldStreamer*>(&g)) w->releaseAll();
    });
}

void Editor::renameSectorFolder(uint64_t streamer, const std::string& from, const std::string& to)
{
    for (auto* steps : {&m_undo, &m_redo})
        for (UndoEntry& e : *steps)
            for (auto* states : {&e.before, &e.after})
                for (ObjectState& s : *states) {
                    if (s.id != streamer || !s.json.is_object()) continue;
                    if (auto f = s.json.find("fields"); f != s.json.end() && f->value("sectorFolder", std::string()) == from) (*f)["sectorFolder"] = to;
                }
}

} // namespace ve
