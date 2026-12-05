#include "ve/world/WorldStreamer.hpp"

#include "ve/core/Engine.hpp"
#include "ve/core/Log.hpp"
#include "ve/core/Profiler.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"

#include <glm/gtx/matrix_decompose.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <typeinfo>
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
    for (auto& [id, r] : m_records) {
        hideProxy(r);
        for (uint64_t sub : r.ids) scene().setUnloaded(sub, false);
    }
}

uint64_t WorldStreamer::proxyOf(uint64_t id) const
{
    const auto it = m_records.find(id);
    return it != m_records.end() ? it->second.proxy : 0;
}

std::vector<WorldStreamer::ProxyPart> WorldStreamer::captureParts(const GameObject& root)
{
    std::vector<ProxyPart> parts;
    std::function<void(const GameObject&)> visit = [&](const GameObject& o) {
        if (!o.activeInHierarchy()) return;
        for (const auto& c : o.components()) {
            // Plain MeshRenderers only (skinned ones draw a pose their animator makes).
            const Component& comp = *c;
            if (typeid(comp) != typeid(MeshRenderer) || !comp.enabled) continue;
            const auto& mr = static_cast<const MeshRenderer&>(*c);
            if (mr.visible && mr.mesh) parts.push_back({mr.mesh, mr.materials, o.transform().worldMatrix()});
        }
        for (const Transform* child : o.transform().children()) visit(child->gameObject());
    };
    visit(root);
    return parts;
}

void WorldStreamer::showProxy(Record& r)
{
    if (r.proxy || r.parts.empty()) return;
    GameObject& root = scene().spawn(r.name + " (far)");
    root.persistent = false;
    for (const ProxyPart& part : r.parts) {
        GameObject& o = scene().spawn(r.name + " (far part)");
        o.persistent = false;
        o.transform().setParent(&root.transform(), false);
        glm::vec3 scale, translation, skew;
        glm::quat rotation;
        glm::vec4 perspective;
        glm::decompose(part.world, scale, rotation, translation, skew, perspective);
        o.transform().setLocalPosition(translation);
        o.transform().setLocalRotation(rotation);
        o.transform().setLocalScale(scale);
        auto& mr = o.addComponent<MeshRenderer>(part.mesh, part.materials);
        mr.castShadows = false;
        mr.isStatic = true; // (batched on the GPU while it's there)
    }
    r.proxy = root.id();
}

void WorldStreamer::hideProxy(Record& r)
{
    if (!r.proxy) return;
    if (GameObject* o = scene().findById(r.proxy)) o->destroy();
    r.proxy = 0;
}

void WorldStreamer::scan()
{
    // Streaming roots in the scene (loaded): new ones join, ones gameplay destroyed leave.
    std::unordered_set<uint64_t> seen;
    scene().forEach<Streaming>([&](Streaming& s) {
        GameObject& o = s.gameObject();
        if (o.isDestroyed() || s.mode != Streaming::Mode::Streamed) return;
        if (m_records.count(o.id())) return; // (a copy loadState keeps for its look: the record is what counts)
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
    r.name = o->name();
    if (const Streaming* s = o->getComponent<Streaming>(); s && s->farDistance > 0.0f) {
        r.farDistance = s->farDistance;
        r.parts = captureParts(*o);
        m_maxFar = std::max(m_maxFar, r.farDistance);
    }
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
    hideProxy(r);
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
    // (Far proxies: records within their farDistance, looked at in the same walk.)
    std::unordered_set<uint64_t> looked;
    std::vector<uint64_t> proxied;
    const int reach = int(std::ceil(std::max(m_maxDistance, m_maxFar) / kSector));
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
                    else if (r.farDistance > 0.0f && d <= r.farDistance) proxied.push_back(id);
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
    // Far proxies: in range ones shown; ones that fell behind (farDistance x unloadFactor) go.
    for (uint64_t id : proxied) {
        auto it = m_records.find(id);
        if (it != m_records.end() && !it->second.proxy && budgetLeft()) showProxy(it->second);
    }
    uint32_t proxies = 0;
    for (auto& [id, r] : m_records) {
        if (!r.proxy) continue;
        if (nearest(r.position) > r.farDistance * std::max(unloadFactor, 1.0f)) hideProxy(r);
        else ++proxies;
    }
    m_stats.proxies = proxies;
    m_stats.pending = uint32_t((out.size() - i) + (in.size() - j));
    m_stats.loaded = uint32_t(m_loaded.size());
    m_stats.unloaded = uint32_t(m_records.size());
    m_stats.focuses = uint32_t(focus.size());
    if (m_stats.pending == 0) m_settled = true;
}

void WorldStreamer::takePendingLooks()
{
    // Objects a save had streamed out, kept for a few frames for their look (loadState).
    for (auto it = m_pendingLooks.begin(); it != m_pendingLooks.end();) {
        GameObject* o = scene().findById(it->first);
        auto rec = m_records.find(it->first);
        if (!o || o->isDestroyed() || rec == m_records.end()) {
            it = m_pendingLooks.erase(it);
            continue;
        }
        std::vector<ProxyPart> parts = captureParts(*o);
        if (parts.empty() && ++it->second < 10) {
            ++it;
            continue;
        }
        rec->second.parts = std::move(parts);
        o->destroy();
        it = m_pendingLooks.erase(it);
    }
}

void WorldStreamer::update(float dt)
{
    VE_PROFILE("World streaming");
    if (!m_pendingLooks.empty()) takePendingLooks();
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
    // (Proxy looks of records we have: the save's record of the same object reuses them.)
    std::unordered_map<uint64_t, Record> looks;
    for (auto& [id, r] : m_records) {
        hideProxy(r);
        for (uint64_t sub : r.ids) scene().setUnloaded(sub, false);
        if (!r.parts.empty()) looks[id] = std::move(r);
    }
    m_records.clear();
    m_bySector.clear();
    m_pendingLooks.clear();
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
        if (GameObject* o = scene().findById(id)) {
            // The freshly loaded copy goes; for a far proxy its look is taken
            // first, once its meshes exist (objects often build them in start(),
            // which hasn't run yet): update() does that within a few frames.
            r.name = o->name();
            if (const Streaming* s = o->getComponent<Streaming>(); s && s->farDistance > 0.0f) {
                r.farDistance = s->farDistance;
                m_maxFar = std::max(m_maxFar, r.farDistance);
                m_pendingLooks.push_back({id, 0});
            } else {
                o->destroy();
            }
        } else if (auto look = looks.find(id); look != looks.end()) {
            r.name = look->second.name;
            r.farDistance = look->second.farDistance;
            r.parts = std::move(look->second.parts);
            m_maxFar = std::max(m_maxFar, r.farDistance);
        }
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
        t.field("farDistance", &Streaming::farDistance).range(0.0f, 100000.0f)
            .tooltip("> 0: while unloaded, its meshes are drawn (no shadows, colliders or behaviour) within this distance (m) of a focus");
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
