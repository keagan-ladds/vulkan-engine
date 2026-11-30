#include "ve/world/WorldStreamer.hpp"

#include "ve/core/Engine.hpp"
#include "ve/core/Log.hpp"
#include "ve/core/Profiler.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <unordered_set>

namespace ve {

namespace {
constexpr float kSector = 256.0f; // (D39)

float horizontal(glm::vec3 a, glm::vec3 b)
{
    return glm::length(glm::vec2(a.x - b.x, a.z - b.z));
}

std::vector<uint64_t> subtreeIds(const GameObject& root)
{
    std::vector<uint64_t> ids;
    std::function<void(const GameObject&)> visit = [&](const GameObject& o) {
        ids.push_back(o.id());
        for (const Transform* c : o.transform().children()) visit(c->gameObject());
    };
    visit(root);
    return ids;
}
} // namespace

WorldStreamer::WorldStreamer() : GameObject("World streamer")
{
    runInEditor = true; // (loading screens only update these; the editor's Edit mode is skipped in update())
}

WorldStreamer* WorldStreamer::find(const Scene& scene)
{
    return scene.findFirst<WorldStreamer>();
}

int64_t WorldStreamer::sectorKey(glm::vec2 p)
{
    const int x = int(std::floor(p.x / kSector)), z = int(std::floor(p.y / kSector));
    return (int64_t(z) << 32) | int64_t(uint32_t(x));
}

void WorldStreamer::start()
{
    scan();
    m_sinceScan = 0.0f;
    if (engine().loading()) {
        // A loading screen waits until the start area is loaded and the rest unloaded.
        m_loadTask = true;
        const uint64_t id = this->id();
        Scene* s = &scene();
        engine().addLoadTask("Streaming the world", [s, id] {
            auto* w = dynamic_cast<WorldStreamer*>(s->findById(id));
            return !w || w->m_settled ? 1.0f : 0.5f;
        });
    }
}

void WorldStreamer::onDestroy()
{
    for (const auto& [id, r] : m_records)
        for (uint64_t sub : r.ids) scene().setUnloaded(sub, false);
}

void WorldStreamer::scan()
{
    // Streaming roots in the scene (loaded): new ones join, ones gameplay destroyed leave.
    std::unordered_set<uint64_t> seen;
    scene().forEach<Streaming>([&](Streaming& s) {
        GameObject& o = s.gameObject();
        if (o.isDestroyed() || s.mode != Streaming::Mode::Streamed) return;
        if (o.transform().parent()) {
            log::warnOnce("WorldStreamer: '" + o.name() + "' has a Streaming component but isn't a root object (its root streams, or nothing)");
            return;
        }
        if (!o.persistent) {
            log::warnOnce("WorldStreamer: '" + o.name() + "' isn't persistent (not saved in the scene): it can't be streamed");
            return;
        }
        seen.insert(o.id());
        m_loaded[o.id()] = s.loadDistance;
        m_maxDistance = std::max(m_maxDistance, distanceOf(s.loadDistance));
    });
    for (auto it = m_loaded.begin(); it != m_loaded.end();)
        it = seen.count(it->first) ? std::next(it) : m_loaded.erase(it); // destroyed (gone for good) or switched off
    m_maxDistance = std::max(m_maxDistance, loadDistance);
}

std::vector<glm::vec3> WorldStreamer::focusPoints() const
{
    std::vector<glm::vec3> f;
    if (Camera* cam = scene().mainCamera()) f.push_back(cam->transform().position());
    scene().forEach<StreamingFocus>([&](StreamingFocus& s) {
        if (s.isActive()) f.push_back(s.transform().position());
    });
    return f;
}

void WorldStreamer::addRecord(uint64_t id, Record record)
{
    m_bySector[sectorKey({record.position.x, record.position.z})].push_back(id);
    m_records[id] = std::move(record);
    ++m_revision;
}

bool WorldStreamer::unload(uint64_t id)
{
    GameObject* o = scene().findById(id);
    const auto own = m_loaded.find(id);
    if (!o || own == m_loaded.end()) return false;
    Record r;
    r.object = SceneSerializer::serializeObject(*o, true);
    r.state = save::captureObject(*o);
    r.position = o->transform().position();
    r.loadDistance = own->second;
    r.ids = subtreeIds(*o);
    for (uint64_t sub : r.ids) scene().setUnloaded(sub, true);
    o->destroy();
    m_loaded.erase(own);
    addRecord(id, std::move(r));
    ++m_stats.unloads;
    return true;
}

bool WorldStreamer::load(uint64_t id)
{
    auto it = m_records.find(id);
    if (it == m_records.end()) return false;
    Record r = std::move(it->second);
    m_records.erase(it);
    auto& list = m_bySector[sectorKey({r.position.x, r.position.z})];
    std::erase(list, id);
    ++m_revision;
    for (uint64_t sub : r.ids) scene().setUnloaded(sub, false);
    GameObject* o = nullptr;
    try {
        o = SceneSerializer::createObject(scene(), r.object); // (the same ids: ObjectRefs find it again)
    } catch (const std::exception& e) {
        log::warn("WorldStreamer: can't create a streamed object again: {}", e.what());
    }
    if (!o) return false;
    save::applyObject(*o, r.state);
    m_loaded[id] = r.loadDistance;
    ++m_stats.loads;
    return true;
}

void WorldStreamer::step(const std::vector<glm::vec3>& focus, bool unbounded)
{
    auto nearest = [&](glm::vec3 p) {
        float d = 1e30f;
        for (const glm::vec3& f : focus) d = std::min(d, horizontal(p, f));
        return d;
    };
    // What should go: loaded roots beyond their distance x unloadFactor (farthest first).
    std::vector<std::pair<float, uint64_t>> out, in;
    for (const auto& [id, own] : m_loaded) {
        const GameObject* o = scene().findById(id);
        if (!o) continue;
        const float d = nearest(o->transform().position());
        if (d > distanceOf(own) * std::max(unloadFactor, 1.0f)) out.push_back({-d, id});
    }
    // What should come: records in the sectors around each focus, within their distance (nearest first).
    std::unordered_set<uint64_t> looked;
    const int reach = int(std::ceil(m_maxDistance / kSector));
    for (const glm::vec3& f : focus) {
        const int fx = int(std::floor(f.x / kSector)), fz = int(std::floor(f.z / kSector));
        for (int z = fz - reach; z <= fz + reach; ++z)
            for (int x = fx - reach; x <= fx + reach; ++x) {
                const auto s = m_bySector.find((int64_t(z) << 32) | int64_t(uint32_t(x)));
                if (s == m_bySector.end()) continue;
                for (uint64_t id : s->second) {
                    if (!looked.insert(id).second) continue;
                    const Record& r = m_records.at(id);
                    const float d = nearest(r.position);
                    if (d <= distanceOf(r.loadDistance)) in.push_back({d, id});
                }
            }
    }
    std::sort(out.begin(), out.end());
    std::sort(in.begin(), in.end());
    const auto t0 = std::chrono::steady_clock::now();
    auto budgetLeft = [&] {
        return unbounded || std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count() < budgetMs;
    };
    // Loads first (what the player is walking towards), then unloads; at least one a frame.
    size_t done = 0, i = 0, j = 0;
    for (; j < in.size() && (done == 0 || budgetLeft()); ++j, ++done) load(in[j].second);
    for (; i < out.size() && (done == 0 || budgetLeft()); ++i, ++done) unload(out[i].second);
    m_stats.pending = uint32_t((out.size() - i) + (in.size() - j));
    m_stats.loaded = uint32_t(m_loaded.size());
    m_stats.unloaded = uint32_t(m_records.size());
    m_stats.focuses = uint32_t(focus.size());
    if (m_stats.pending == 0) m_settled = true;
}

void WorldStreamer::update(float dt)
{
    VE_PROFILE("World streaming");
    if (engine().editorPaused()) return; // Edit mode: everything stays loaded
    m_sinceScan += dt;
    if (m_sinceScan >= 0.5f) {
        m_sinceScan = 0.0f;
        scan();
    }
    const auto focus = focusPoints();
    if (focus.empty()) {
        m_settled = true; // (nothing to stream around yet: don't hold a loading screen)
        return;
    }
    step(focus, engine().loading()); // (behind a loading screen: settle at once)
}

void WorldStreamer::settleAround(glm::vec3 p)
{
    scan();
    auto focus = focusPoints();
    focus.push_back(p);
    step(focus, true);
}

void WorldStreamer::saveState(Json& out) const
{
    Json list = Json::array();
    // (sorted: the same records give the same JSON)
    std::vector<uint64_t> ids;
    for (const auto& [id, r] : m_records) ids.push_back(id);
    std::sort(ids.begin(), ids.end());
    for (uint64_t id : ids) {
        const Record& r = m_records.at(id);
        Json sub = Json::array();
        for (uint64_t s : r.ids) sub.push_back(SceneSerializer::idToString(s));
        list.push_back({{"id", SceneSerializer::idToString(id)},
                        {"object", r.object},
                        {"state", r.state},
                        {"position", {r.position.x, r.position.y, r.position.z}},
                        {"loadDistance", r.loadDistance},
                        {"ids", sub}});
    }
    out["records"] = std::move(list);
}

void WorldStreamer::loadState(const Json& in)
{
    // The save's records replace ours; objects it had streamed out are taken out
    // of the (freshly loaded) scene again.
    for (const auto& [id, r] : m_records)
        for (uint64_t sub : r.ids) scene().setUnloaded(sub, false);
    m_records.clear();
    m_bySector.clear();
    for (const Json& e : in.value("records", Json::array())) {
        const uint64_t id = SceneSerializer::idFromString(e.value("id", std::string()));
        if (!id || !e.contains("object")) continue;
        Record r;
        r.object = e["object"];
        r.state = e.value("state", Json::object());
        const Json& p = e.value("position", Json::array());
        if (p.is_array() && p.size() == 3) r.position = {p[0].get<float>(), p[1].get<float>(), p[2].get<float>()};
        r.loadDistance = e.value("loadDistance", 0.0f);
        for (const Json& s : e.value("ids", Json::array())) r.ids.push_back(SceneSerializer::idFromString(s.get<std::string>()));
        if (GameObject* o = scene().findById(id)) o->destroy();
        m_loaded.erase(id);
        for (uint64_t sub : r.ids) scene().setUnloaded(sub, true);
        m_maxDistance = std::max(m_maxDistance, distanceOf(r.loadDistance));
        addRecord(id, std::move(r));
    }
    m_stats.unloaded = uint32_t(m_records.size());
    m_settled = false;
}

void registerStreamingTypes(TypeRegistry& r)
{
    r.add<Streaming>("Streaming", [](TypeBuilder<Streaming>& t) {
        t.category("World");
        t.enumField("mode", &Streaming::mode, {"Always loaded", "Streamed"});
        t.field("loadDistance", &Streaming::loadDistance).range(0.0f, 100000.0f)
            .tooltip("m (horizontal) from a focus within which it's loaded; 0 = the WorldStreamer's");
    });
    r.add<StreamingFocus>("StreamingFocus", [](TypeBuilder<StreamingFocus>& t) { t.category("World"); });
    r.add<WorldStreamer>("WorldStreamer", [](TypeBuilder<WorldStreamer>& t) {
        t.category("World");
        t.field("loadDistance", &WorldStreamer::loadDistance).range(1.0f, 100000.0f).tooltip("default load distance (m)");
        t.field("unloadFactor", &WorldStreamer::unloadFactor).range(1.0f, 4.0f).speed(0.01f).tooltip("unload beyond loadDistance x this");
        t.field("budgetMs", &WorldStreamer::budgetMs).range(0.1f, 50.0f).speed(0.05f).tooltip("main-thread time per frame for loads / unloads");
    });
}

} // namespace ve
