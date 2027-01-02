#include "ve/world/WorldStreamer.hpp"

#include "ve/assets/AssetManager.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/FileSystem.hpp"
#include "ve/core/Log.hpp"
#include "ve/core/Profiler.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Prefab.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"

#include <glm/gtx/matrix_decompose.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <stdexcept>
#include <typeinfo>
#include <unordered_set>
#include <utility>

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

// The ids in an object's JSON (a prefab instance: its whole tree).
void jsonIds(const Json& j, std::vector<uint64_t>& out)
{
    if (j.contains("prefab")) {
        if (const Json full = prefab::expand(j); !full.is_null()) {
            jsonIds(full, out);
            return;
        }
    }
    if (const uint64_t id = SceneSerializer::idFromString(j.value("id", std::string()))) out.push_back(id);
    if (auto ch = j.find("children"); ch != j.end() && ch->is_array())
        for (const Json& c : *ch) jsonIds(c, out);
}

// The Streaming component's fields in an object's JSON (a prefab instance: from its prefab), or null.
Json streamingFields(const Json& j)
{
    const Json full = j.contains("prefab") ? prefab::expand(j) : Json();
    const Json& o = full.is_null() ? j : full;
    if (auto cs = o.find("components"); cs != o.end() && cs->is_array())
        for (const Json& c : *cs)
            if (c.value("type", std::string()) == "Streaming") return c.value("fields", Json::object());
    return Json();
}

glm::ivec2 sectorOfKey(int64_t key)
{
    return {int32_t(uint32_t(uint64_t(key) & 0xffffffffu)), int32_t(key >> 32)};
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
    listSectorFiles();
    // Put into a scene that is being edited (undo brings a deleted streamer back): its objects may be loaded
    // and elsewhere by now, so all files are read and written anew. A scene that opens reads them as needed.
    if (engine().editorPaused() && !engine().loading()) readAllSectors();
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
    for (const auto& [id, own] : m_loaded) scene().setStoredElsewhere(id, false);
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
        if (usesSectorFiles()) scene().setStoredElsewhere(o.id(), true); // (saved in its sector's file)
        m_loaded[o.id()] = s.loadDistance;
        m_maxDistance = std::max(m_maxDistance, distanceOf(s.loadDistance));
    });
    for (auto it = m_loaded.begin(); it != m_loaded.end();) {
        if (seen.count(it->first)) {
            ++it;
            continue;
        }
        // Destroyed (gone for good), switched off or put under another object: the scene file has it again.
        scene().setStoredElsewhere(it->first, false);
        it = m_loaded.erase(it);
    }
    m_maxDistance = std::max(m_maxDistance, loadDistance);
}

std::vector<glm::vec3> WorldStreamer::focusPoints() const
{
    std::vector<glm::vec3> f;
    if (Camera* cam = scene().mainCamera()) f.push_back(cam->transform().position());
    if (engine().editorPaused()) return f; // Edit mode: around the editor's camera only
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
    scene().setStoredElsewhere(id, false);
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
    if (usesSectorFiles()) scene().setStoredElsewhere(o->id(), true);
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
                const int64_t key = (int64_t(z) << 32) | int64_t(uint32_t(x));
                if (isUnread(key)) readSector(key); // (its objects become records)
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
    m_stats.sectorFiles = uint32_t(m_sectorFiles.size());
    m_stats.sectorsRead = uint32_t(m_sectorsRead.size());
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
    if (m_listedFolder != sectorFolder) changeFolder(); // (changed in the inspector)
    if (engine().editorPaused() && !streamsInEdit()) {
        // Edit mode: everything stays loaded, so there's nothing to wait for
        // (a level loaded straight into the editor would otherwise hold its
        // loading screen on "Streaming the world" forever).
        m_settled = true;
        return;
    }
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
    // Sector files: the loaded objects that came from them are saved as
    // records too (they aren't in the level file), and which sectors were read
    // (their objects are all in the save; unread ones come from their files).
    if (usesSectorFiles()) {
        std::vector<uint64_t> loaded;
        for (const auto& [id, own] : m_loaded) loaded.push_back(id);
        std::sort(loaded.begin(), loaded.end());
        for (uint64_t id : loaded) {
            const GameObject* o = scene().findById(id);
            if (!o || o->isDestroyed() || !scene().isStoredElsewhere(id)) continue;
            Json sub = Json::array();
            for (uint64_t s : subtreeIds(*o)) sub.push_back(SceneSerializer::idToString(s));
            const glm::vec3 p = o->transform().position();
            list.push_back({{"id", SceneSerializer::idToString(id)},
                            {"object", SceneSerializer::serializeObject(*o, true)},
                            {"state", save::captureObject(*o)},
                            {"position", {p.x, p.y, p.z}},
                            {"loadDistance", m_loaded.at(id)},
                            {"ids", sub}});
        }
        std::vector<int64_t> keys(m_sectorsRead.begin(), m_sectorsRead.end());
        std::sort(keys.begin(), keys.end());
        Json sectors = Json::array();
        for (int64_t k : keys) {
            const glm::ivec2 c = sectorOfKey(k);
            sectors.push_back({c.x, c.y});
        }
        out["sectors"] = std::move(sectors);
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
    // Sector files: the save's read sectors replace ours. Objects loaded from
    // those sectors' files since the scene loaded go (the save has the ones
    // that were still there); a sector read again later skips ids that exist.
    std::unordered_set<uint64_t> saved;
    for (const Json& e : in.value("records", Json::array())) saved.insert(SceneSerializer::idFromString(e.value("id", std::string())));
    if (auto sectors = in.find("sectors"); sectors != in.end() && sectors->is_array()) {
        m_sectorsRead.clear();
        for (const Json& c : *sectors)
            if (c.is_array() && c.size() == 2) m_sectorsRead.insert((int64_t(c[1].get<int>()) << 32) | int64_t(uint32_t(c[0].get<int>())));
        for (auto it = m_loaded.begin(); it != m_loaded.end();) {
            GameObject* o = scene().findById(it->first);
            const bool fromSaved = o && scene().isStoredElsewhere(it->first) &&
                                   m_sectorsRead.count(sectorKey({o->transform().position().x, o->transform().position().z}));
            if (fromSaved && !saved.count(it->first)) {
                scene().setStoredElsewhere(it->first, false);
                o->destroy(); // (gone in the save: destroyed by gameplay before it was saved)
                it = m_loaded.erase(it);
            } else {
                ++it;
            }
        }
    }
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

// -----------------------------------------------------------------------------
// Scene files per sector (phase 8)
// -----------------------------------------------------------------------------

bool WorldStreamer::streamsInEdit() const
{
    return usesSectorFiles();
}

std::string WorldStreamer::sectorFile(int64_t key) const
{
    const glm::ivec2 c = sectorOfKey(key);
    return sectorFolder + "/" + std::to_string(c.x) + "_" + std::to_string(c.y) + ".json";
}

bool WorldStreamer::isUnread(int64_t key) const
{
    return m_sectorFiles.count(key) && !m_sectorsRead.count(key) && !m_damaged.count(key);
}

void WorldStreamer::readAllSectors()
{
    const std::vector<int64_t> keys(m_sectorFiles.begin(), m_sectorFiles.end());
    for (int64_t key : keys)
        if (isUnread(key)) readSector(key);
}

void WorldStreamer::releaseAll()
{
    readAllSectors();
    std::vector<uint64_t> ids;
    for (const auto& [id, r] : m_records) ids.push_back(id);
    std::sort(ids.begin(), ids.end());
    for (uint64_t id : ids) load(id);
    for (const auto& [id, own] : m_loaded) scene().setStoredElsewhere(id, false);
}

std::vector<std::string> WorldStreamer::changeFolder()
{
    // Every object comes along, also those of sectors no one has been near.
    const std::string to = sectorFolder;
    sectorFolder = m_listedFolder;
    readAllSectors();
    std::vector<std::string> behind = damagedSectorFiles();
    if (!behind.empty()) log::warn("WorldStreamer: {} damaged sector file(s) stay behind in {}", behind.size(), sectorFolder);
    sectorFolder = to;
    listSectorFiles();
    if (usesSectorFiles()) {
        readAllSectors(); // (what is there already joins, so that saving can't leave an object in two files)
        for (const auto& [id, own] : m_loaded) scene().setStoredElsewhere(id, true);
    } else {
        releaseAll(); // (the scene file has them again; a running game streams them out as usual)
    }
    return behind;
}

std::vector<std::string> WorldStreamer::setSectorFolder(const std::string& folder)
{
    sectorFolder = folder;
    return m_listedFolder != sectorFolder ? changeFolder() : std::vector<std::string>();
}

std::vector<std::string> WorldStreamer::damagedSectorFiles() const
{
    std::vector<std::string> out;
    for (int64_t key : m_damaged) out.push_back(sectorFile(key));
    std::sort(out.begin(), out.end());
    return out;
}

std::string WorldStreamer::freeSectorFolder(const std::string& scenePath)
{
    std::filesystem::path base(scenePath);
    base.replace_extension();
    for (int n = 1;; ++n) {
        const std::string folder = base.generic_string() + (n > 1 ? "-" + std::to_string(n) : "") + ".sectors";
        std::error_code ec;
        const std::filesystem::path dir = SceneSerializer::writablePath(folder);
        if (!std::filesystem::exists(dir, ec) || std::filesystem::is_empty(dir, ec)) return folder;
    }
}

void WorldStreamer::listSectorFiles()
{
    m_listedFolder = sectorFolder;
    m_sectorFiles.clear();
    m_sectorsRead.clear();
    m_damaged.clear();
    if (sectorFolder.empty()) return;
    // (the folder under every asset root, or as it is if absolute; none yet = saving the scene writes them)
    std::vector<std::filesystem::path> files;
    const std::filesystem::path folder(sectorFolder);
    if (folder.is_absolute()) files = vfs::list(folder, false);
    else
        for (const auto& root : engine().assets().searchPaths())
            for (auto& f : vfs::list(root / folder, false)) files.push_back(std::move(f));
    for (const auto& f : files) {
        int x = 0, z = 0;
        char tail[8] = {};
        if (f.extension() != ".json" || std::sscanf(f.stem().string().c_str(), "%d_%d%7s", &x, &z, tail) != 2) continue;
        m_sectorFiles.insert((int64_t(z) << 32) | int64_t(uint32_t(x)));
    }
    log::info("WorldStreamer: {} sector files in {}", m_sectorFiles.size(), sectorFolder);
}

void WorldStreamer::readSector(int64_t key)
{
    // All of it or nothing: a file with anything wrong in it is left alone,
    // and never written over (writeSectorFiles).
    std::vector<std::pair<uint64_t, Record>> read;
    try {
        const auto text = vfs::readText(engine().assets().resolve(sectorFile(key)));
        if (!text) throw std::runtime_error("the file can't be opened");
        const Json file = Json::parse(*text);
        for (const Json& j : file.at("objects")) {
            const uint64_t id = SceneSerializer::idFromString(j.value("id", std::string()));
            if (!id) throw std::runtime_error("an object without an id");
            Record r;
            r.object = j;
            r.state = Json::object();
            if (const auto p = j.find("position"); p != j.end()) r.position = {p->at(0).get<float>(), p->at(1).get<float>(), p->at(2).get<float>()};
            r.name = j.value("name", std::string("Streamed object"));
            jsonIds(j, r.ids);
            const Json fields = streamingFields(j);
            if (fields.is_object()) {
                r.loadDistance = fields.value("loadDistance", 0.0f);
                r.farDistance = fields.value("farDistance", 0.0f);
            }
            read.push_back({id, std::move(r)});
        }
    } catch (const std::exception& e) {
        m_damaged.insert(key);
        log::error("WorldStreamer: can't read {} (its objects are missing, and saving leaves the file as it is): {}", sectorFile(key), e.what());
        return;
    }
    m_sectorsRead.insert(key);
    for (auto& [id, r] : read) {
        if (m_records.count(id) || m_loaded.count(id)) continue;
        if (GameObject* live = scene().findById(id); live && !live->isDestroyed()) continue; // (already here)
        m_maxDistance = std::max(m_maxDistance, distanceOf(r.loadDistance));
        m_maxFar = std::max(m_maxFar, r.farDistance);
        for (uint64_t sub : r.ids) scene().setUnloaded(sub, true);
        addRecord(id, std::move(r));
    }
}

int WorldStreamer::writeSectorFiles(std::string* error)
{
    if (m_listedFolder != sectorFolder) changeFolder(); // (changed just now)
    scan();                                             // (what streams may have changed just now too)
    if (!usesSectorFiles()) return 0;
    // Damaged files: repaired since, or deleted to have them made anew?
    for (int64_t key : std::exchange(m_damaged, {})) {
        std::error_code ec;
        if (std::filesystem::exists(SceneSerializer::writablePath(sectorFile(key)), ec)) readSector(key);
        else m_sectorFiles.erase(key);
    }
    // Every streamed object by the sector it's in now: loaded ones as they
    // are, unloaded ones from their records.
    std::map<int64_t, std::vector<std::pair<uint64_t, Json>>> content;
    for (bool more = true; more;) {
        content.clear();
        for (const auto& [id, own] : m_loaded)
            if (const GameObject* o = scene().findById(id); o && !o->isDestroyed()) {
                const glm::vec3 p = o->transform().position();
                content[sectorKey({p.x, p.z})].push_back({id, SceneSerializer::serializeObject(*o, true)});
            }
        for (const auto& [id, r] : m_records) content[sectorKey({r.position.x, r.position.z})].push_back({id, r.object});
        // An object moved into a sector whose file wasn't read: read it first (its objects join).
        more = false;
        for (const auto& [key, list] : content)
            if (isUnread(key)) {
                readSector(key);
                more = true;
            }
    }
    for (const auto& [key, list] : content)
        if (m_damaged.count(key)) {
            if (error) *error = sectorFile(key) + " is damaged and has objects to save: repair it, or delete it to have it made anew";
            log::error("WorldStreamer: {} is damaged and has objects to save: nothing is written", sectorFile(key));
            return -1;
        }
    std::vector<int64_t> keys(m_sectorsRead.begin(), m_sectorsRead.end());
    for (const auto& [key, list] : content) keys.push_back(key);
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    int written = 0;
    for (int64_t key : keys) {
        const std::filesystem::path file = SceneSerializer::writablePath(sectorFile(key));
        std::error_code ec;
        auto it = content.find(key);
        if (it == content.end() || it->second.empty()) {
            if (std::filesystem::remove(file, ec)) ++written; // (emptied)
            m_sectorFiles.erase(key);
            continue;
        }
        auto& list = it->second;
        std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        Json objects = Json::array();
        for (auto& [id, j] : list) objects.push_back(std::move(j));
        const std::string text = Json{{"version", 1}, {"objects", std::move(objects)}}.dump(2) + "\n";
        std::string old;
        if (std::ifstream in(file, std::ios::binary); in) {
            std::ostringstream ss;
            ss << in.rdbuf();
            old = ss.str();
        }
        m_sectorFiles.insert(key);
        m_sectorsRead.insert(key);
        if (old == text) continue;
        std::filesystem::create_directories(file.parent_path(), ec);
        std::ofstream out(file, std::ios::binary);
        if (!out || !(out << text) || !out.flush()) {
            if (error) *error = "can't write " + file.string();
            log::error("WorldStreamer: can't write {}", file.string());
            return -1;
        }
        ++written;
    }
    log::info("WorldStreamer: {} sector file(s) written to {}", written, sectorFolder);
    return written;
}

WorldCookScope WorldStreamer::cookScope(const Scene& scene)
{
    WorldCookScope s;
    const WorldStreamer* w = find(scene);
    if (!w || !w->usesSectorFiles() || w->cookDistance <= 0.0f || !Engine::get().editorPaused()) return s;
    if (Camera* cam = scene.mainCamera()) {
        const glm::vec3 p = cam->transform().position();
        s.limited = true;
        s.center = {p.x, p.z};
        s.radius = w->cookDistance;
    }
    return s;
}

void registerStreamingTypes(TypeRegistry& r)
{
    r.add<Streaming>("Streaming", [](TypeBuilder<Streaming>& t) {
        t.category("World");
        t.about("Loads this object and its children only while the player is near. Needs a world streamer in the scene.");
        t.enumField("mode", &Streaming::mode, {"Always loaded", "Streamed"})
            .tooltip("Streamed objects load near a focus and unload further away. Always loaded turns streaming off for this object.");
        t.field("loadDistance", &Streaming::loadDistance).range(0.0f, 100000.0f).unit("m")
            .tooltip("Loads within this horizontal distance of the camera or a streaming focus. 0 uses the world streamer's distance.");
        t.field("farDistance", &Streaming::farDistance).range(0.0f, 100000.0f).label("Far draw distance").unit("m")
            .tooltip("While unloaded, its meshes are still drawn up to this distance, without shadows or collision. 0 draws nothing.");
    });
    r.add<StreamingFocus>("StreamingFocus", [](TypeBuilder<StreamingFocus>& t) {
        t.category("World");
        t.about("Keeps the streamed world loaded around this object, such as a player. The main camera always does.");
    });
    r.add<WorldStreamer>("WorldStreamer", [](TypeBuilder<WorldStreamer>& t) {
        t.category("World");
        t.about("Loads and unloads the scene's streaming objects around the camera and every streaming focus. Use one in a scene.");
        t.field("loadDistance", &WorldStreamer::loadDistance).range(1.0f, 100000.0f).unit("m")
            .tooltip("Objects load within this horizontal distance, unless they set their own.");
        t.field("unloadFactor", &WorldStreamer::unloadFactor).range(1.0f, 4.0f).speed(0.01f).label("Unload factor").unit("×")
            .tooltip("Objects unload beyond the load distance times this. Above 1 stops them from flickering at the edge.");
        t.field("budgetMs", &WorldStreamer::budgetMs).range(0.1f, 50.0f).speed(0.05f).label("Time per frame").unit("ms")
            .tooltip("Time spent on loading and unloading in each frame. Higher loads faster but can cause stutter.");
        t.field("sectorFolder", &WorldStreamer::sectorFolder)
            .tooltip("Folder for streamed objects, such as scenes/bigworld.sectors, so that the editor loads only what is near. Empty keeps them in the scene file.");
        t.field("cookDistance", &WorldStreamer::cookDistance).range(0.0f, 100000.0f).label("Background build distance").unit("m")
            .tooltip("While editing with a sector folder, world data is prepared within this distance of the camera. 0 prepares all of it.");
    });
}

} // namespace ve
