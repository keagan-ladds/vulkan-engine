#include "ve/scene/Prefab.hpp"

#include "ve/assets/AssetManager.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/FileSystem.hpp"
#include "ve/core/Log.hpp"
#include "ve/scene/Ids.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"

#include <cmath>
#include <fstream>
#include <functional>
#include <map>
#include <unordered_map>

namespace ve::prefab {

namespace {

constexpr uint64_t kGolden = 0x9e3779b97f4a7c15ull;

// A prefab file as it was last read or written.
struct Loaded {
    Json json;
    std::filesystem::file_time_type written{}; ///< the file's time then (reloadChanged)
    bool completed = false;                    ///< completeFields has run
};

std::unordered_map<std::string, Loaded>& cache()
{
    static std::unordered_map<std::string, Loaded> c;
    return c;
}

// When the prefab's file was last written (the zero time: it isn't a loose file).
std::filesystem::file_time_type fileTime(const std::string& path)
{
    std::error_code ec;
    try {
        const auto t = std::filesystem::last_write_time(Engine::get().assets().resolve(path), ec);
        return ec ? std::filesystem::file_time_type{} : t;
    } catch (const std::exception&) {
        return {};
    }
}

uint64_t mix(uint64_t x)
{
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ull;
    x ^= x >> 33;
    return x ? x : 1;
}

uint64_t pidOf(const Json& j)
{
    auto it = j.find("pid");
    return it != j.end() && it->is_number_unsigned() ? it->get<uint64_t>() : 0;
}

// Children of an object node (a nested instance node has none here: its own prefab makes them).
Json* childrenOf(Json& j)
{
    auto it = j.find("children");
    return it != j.end() && it->is_array() ? &*it : nullptr;
}
const Json* childrenOf(const Json& j)
{
    auto it = j.find("children");
    return it != j.end() && it->is_array() ? &*it : nullptr;
}

template <class F>
void forEachBelow(Json& j, F&& fn) // pre-order, the root excluded
{
    if (Json* ch = childrenOf(j))
        for (Json& c : *ch) {
            fn(c);
            forEachBelow(c, fn);
        }
}

// Every object below the root gets a pid: kept if it has one; a legacy file
// (none at all) numbers them in pre-order from 1 (the order the old id
// derivation counted in, so instances keep their child ids); new objects in
// a file that has pids get numbers after the largest.
void ensurePids(Json& root)
{
    root.erase("pid");
    uint64_t maxPid = 0;
    bool any = false;
    forEachBelow(root, [&](Json& c) {
        if (const uint64_t p = pidOf(c)) {
            any = true;
            maxPid = std::max(maxPid, p);
        }
    });
    uint64_t counter = 0;
    forEachBelow(root, [&](Json& c) {
        if (!any) c["pid"] = ++counter;
        else if (!pidOf(c)) c["pid"] = ++maxPid;
    });
}

// Ids for an instance tree: the root's, and for parts derived from it and
// their pid (deterministic: a save game or a rebuild recreating the root with
// its id gets the same child ids). Objects without a pid (added to this
// instance) keep the id they were stored with.
void assignIds(Json& j, uint64_t rootId, bool root)
{
    if (root) j["id"] = idToHex(rootId);
    else if (const uint64_t pid = pidOf(j)) j["id"] = idToHex(mix(rootId + kGolden * pid));
    if (Json* ch = childrenOf(j))
        for (Json& c : *ch) assignIds(c, rootId, false);
}

uint64_t freshId(const Scene& scene)
{
    uint64_t id = newObjectId();
    while (scene.findById(id)) id = newObjectId();
    return id;
}

void stripIds(Json& j)
{
    j.erase("id");
    if (Json* ch = childrenOf(j))
        for (Json& c : *ch) stripIds(c);
}

// Equal, with floats compared loosely (prefab files may be hand-written:
// 0.1 there is 0.1f -> 0.10000000149 after a round trip through a float field).
bool near(const Json& a, const Json& b)
{
    if (a.is_number() && b.is_number()) {
        const double x = a.get<double>(), y = b.get<double>();
        return std::abs(x - y) <= 1e-5 * std::max({1.0, std::abs(x), std::abs(y)});
    }
    if (a.type() != b.type()) return false;
    if (a.is_array()) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (!near(a[i], b[i])) return false;
        return true;
    }
    if (a.is_object()) {
        if (a.size() != b.size()) return false;
        for (auto it = a.begin(); it != a.end(); ++it) {
            auto jt = b.find(it.key());
            if (jt == b.end() || !near(*it, *jt)) return false;
        }
        return true;
    }
    return a == b;
}

const Json& member(const Json& j, const char* key, const Json& fallback)
{
    if (!j.is_object()) return fallback;
    auto it = j.find(key);
    return it != j.end() ? *it : fallback;
}

// Components keyed "Type#n" (n-th of that type on the object), the instance link left out.
std::map<std::string, const Json*> componentsByKey(const Json& node)
{
    std::map<std::string, const Json*> out;
    std::map<std::string, int> seen;
    if (auto it = node.find("components"); it != node.end() && it->is_array())
        for (const Json& c : *it) {
            const std::string type = c.value("type", std::string());
            if (type == "PrefabInstance") continue;
            out[type + "#" + std::to_string(seen[type]++)] = &c;
        }
    return out;
}

bool isNestedInstance(const Json& node)
{
    return node.is_object() && node.contains("prefab");
}

// Fields a prefab file leaves out have their type's defaults. Adds them, read
// from an instance fresh from the file, so that they don't look like something
// every instance changes. What the instance's overrides set stays left out.
void completeNode(Json& pre, const Json& inst, const Json& changed)
{
    static const Json kNull;
    const auto fill = [](Json& node, const Json& from, const Json& overridden) {
        const Json& values = member(from, "fields", kNull);
        if (!values.is_object()) return;
        Json& fields = node["fields"];
        if (!fields.is_object()) fields = Json::object();
        for (auto it = values.begin(); it != values.end(); ++it)
            if (!fields.contains(it.key()) && !(overridden.is_object() && overridden.contains(it.key()))) fields[it.key()] = *it;
    };
    fill(pre, inst, member(changed, "fields", kNull));
    const auto comps = pre.find("components");
    if (comps == pre.end() || !comps->is_array()) return;
    const auto live = componentsByKey(inst);
    std::map<std::string, int> seen;
    for (Json& c : *comps) {
        const std::string type = c.value("type", std::string()), key = type + "#" + std::to_string(seen[type]++);
        if (const auto it = live.find(key); it != live.end()) fill(c, *it->second, member(member(member(changed, "components", kNull), key.c_str(), kNull), "fields", kNull));
    }
}

Json withoutIds(Json j)
{
    j.erase("id");
    return j;
}

// What `inst` changes from `pre` (one object, not its children).
Json diffNode(const Json& pre, const Json& inst, bool root)
{
    static const Json kNull;
    Json e = Json::object();
    if (isNestedInstance(pre) || isNestedInstance(inst)) {
        // A prefab inside the prefab: replaced whole if it differs.
        if (!near(withoutIds(pre), withoutIds(inst))) e["node"] = withoutIds(inst);
        return e;
    }
    static const Json kTrue = true, kEmpty = std::string();
    if (!near(member(pre, "name", kEmpty), member(inst, "name", kEmpty))) e["name"] = member(inst, "name", kEmpty);
    if (!near(member(pre, "active", kTrue), member(inst, "active", kTrue))) e["active"] = member(inst, "active", kTrue);
    if (!near(member(pre, "tag", kEmpty), member(inst, "tag", kEmpty))) e["tag"] = member(inst, "tag", kEmpty);
    if (!root)
        for (const char* k : {"position", "rotation", "scale"})
            if (!near(member(pre, k, kNull), member(inst, k, kNull))) e[k] = member(inst, k, kNull);
    const Json& pf = member(pre, "fields", kNull);
    const Json& inf = member(inst, "fields", kNull);
    if (inf.is_object())
        for (auto it = inf.begin(); it != inf.end(); ++it)
            if (!near(member(pf, it.key().c_str(), kNull), *it)) e["fields"][it.key()] = *it;

    const auto pc = componentsByKey(pre), ic = componentsByKey(inst);
    for (const auto& [key, c] : ic) {
        auto p = pc.find(key);
        if (p == pc.end()) {
            e["addedComponents"].push_back(*c);
            continue;
        }
        Json ce = Json::object();
        if (!near(member(*p->second, "enabled", kTrue), member(*c, "enabled", kTrue))) ce["enabled"] = member(*c, "enabled", kTrue);
        const Json& pcf = member(*p->second, "fields", kNull);
        const Json& icf = member(*c, "fields", kNull);
        if (icf.is_object())
            for (auto it = icf.begin(); it != icf.end(); ++it)
                if (!near(member(pcf, it.key().c_str(), kNull), *it)) ce["fields"][it.key()] = *it;
        if (!ce.empty()) e["components"][key] = std::move(ce);
    }
    for (const auto& [key, c] : pc)
        if (!ic.count(key)) e["removedComponents"].push_back(key);
    return e;
}

void indexByPid(const Json& j, uint64_t pid, uint64_t parent, std::unordered_map<uint64_t, std::pair<const Json*, uint64_t>>& out)
{
    out[pid] = {&j, parent};
    if (const Json* ch = childrenOf(j))
        for (const Json& c : *ch)
            if (const uint64_t p = pidOf(c)) indexByPid(c, p, pid, out);
}

Json* findByPid(Json& j, uint64_t pid)
{
    if (pid == 0 || pidOf(j) == pid) return &j;
    if (Json* ch = childrenOf(j))
        for (Json& c : *ch)
            if (Json* f = findByPid(c, pid)) return f;
    return nullptr;
}

bool removeByPid(Json& j, uint64_t pid)
{
    Json* ch = childrenOf(j);
    if (!ch) return false;
    for (size_t i = 0; i < ch->size(); ++i) {
        if (pidOf((*ch)[i]) == pid) {
            ch->erase(ch->begin() + std::ptrdiff_t(i));
            return true;
        }
        if (removeByPid((*ch)[i], pid)) return true;
    }
    return false;
}

// completeNode for the whole prefab. `instance` hasn't started yet: its fields are as loaded.
void completeFields(Json& prefabObject, const GameObject& instance, const Json* overrides)
{
    static const Json kNull;
    const Json tree = SceneSerializer::serializeObject(instance, false, true);
    std::unordered_map<uint64_t, std::pair<const Json*, uint64_t>> live;
    indexByPid(tree, 0, 0, live);
    const Json& changed = overrides ? member(*overrides, "objects", kNull) : kNull;
    const auto complete = [&](Json& node, uint64_t pid) {
        const auto it = live.find(pid);
        const Json& e = member(changed, std::to_string(pid).c_str(), kNull);
        // (Removed components would shift the others' keys: leave such a part as it is.)
        if (it != live.end() && !isNestedInstance(node) && !isNestedInstance(*it->second.first) && !e.contains("removedComponents"))
            completeNode(node, *it->second.first, e);
    };
    complete(prefabObject, 0);
    forEachBelow(prefabObject, [&](Json& c) {
        complete(c, pidOf(c));
        // (Not the root's: they say where this instance stands.)
        const auto it = live.find(pidOf(c));
        const Json& e = member(changed, std::to_string(pidOf(c)).c_str(), kNull);
        if (it == live.end()) return;
        for (const char* key : {"active", "position", "rotation", "scale"})
            if (!c.contains(key) && it->second.first->contains(key) && !(e.is_object() && e.contains(key))) c[key] = (*it->second.first)[key];
    });
}

// Reads the file; throws if it can't be used.
Json readFile(const std::string& path)
{
    const std::unique_ptr<std::istream> in = vfs::open(Engine::get().assets().resolve(path));
    if (!in) throw std::runtime_error("can't read");
    Json j;
    *in >> j;
    if (!j.contains("object") || !j["object"].is_object()) throw std::runtime_error("no \"object\"");
    ensurePids(j["object"]);
    return j;
}

void forgetParts(GameObject& o)
{
    o.prefabPart = 0;
    for (Transform* c : o.transform().children()) forgetParts(c->gameObject());
}

// Every id under `o` (persistent or not) moves out of the way, so a rebuild can reuse them.
void releaseIds(GameObject& o)
{
    for (Transform* c : o.transform().children()) releaseIds(c->gameObject());
    o.setId(freshId(o.scene()));
}

} // namespace

Json toJson(const GameObject& object)
{
    Json o = SceneSerializer::serializeObject(object, false, /*expand the root*/ true);
    o["position"] = {0.0f, 0.0f, 0.0f};
    o["rotation"] = {0.0f, 0.0f, 0.0f, 1.0f};
    // The source link is added per instance, not stored in the prefab itself.
    if (auto it = o.find("components"); it != o.end() && it->is_array()) {
        Json kept = Json::array();
        for (Json& c : *it)
            if (c.value("type", std::string()) != "PrefabInstance") kept.push_back(std::move(c));
        if (kept.empty()) o.erase("components");
        else o["components"] = std::move(kept);
    }
    stripIds(o); // (per instance)
    ensurePids(o);
    return Json{{"version", 2}, {"object", std::move(o)}};
}

bool save(const GameObject& object, const std::string& path)
{
    if (isGenerated(path)) {
        log::error("Prefab: {} is written by a tool, which would undo this: save under another name", path);
        return false;
    }
    const std::filesystem::path file = SceneSerializer::writablePath(path);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file);
    if (!out) {
        log::error("Prefab: can't write {}", file.string());
        return false;
    }
    Json j = toJson(object);
    out << j.dump(2) << '\n';
    out.close();
    cache()[path] = {std::move(j), fileTime(path)};
    log::info("Prefab saved: {}", file.string());
    return true;
}

const Json* load(const std::string& path)
{
    if (auto it = cache().find(path); it != cache().end()) return &it->second.json;
    try {
        const auto written = fileTime(path); // (before reading: a write in between is noticed later)
        Json j = readFile(path);
        return &(cache()[path] = {std::move(j), written}).json;
    } catch (const std::exception& e) {
        log::warnOnce("Prefab '" + path + "': " + e.what());
        return nullptr;
    }
}

void clearCache()
{
    cache().clear();
}

bool isGenerated(const std::string& path)
{
    std::error_code ec;
    if (!cache().contains(path) && fileTime(path) == std::filesystem::file_time_type{}) return false; // (no such file yet)
    const Json* j = load(path);
    return j && j->value("generated", false);
}

size_t reloadChanged(Scene& scene)
{
    std::vector<std::string> changed;
    for (auto& [path, loaded] : cache())
        if (const auto t = fileTime(path); t != std::filesystem::file_time_type{} && t != loaded.written) changed.push_back(path);
    size_t rebuilt = 0;
    for (const std::string& path : changed) {
        Json now;
        const auto written = fileTime(path);
        try {
            now = readFile(path);
        } catch (const std::exception& e) {
            log::warn("Prefab {} changed but can't be used ({}): keeping it as it was", path, e.what());
            cache()[path].written = written;
            continue;
        }
        // What each instance changes, against the file it was made from: against
        // the new one, everything new in it would look like a change of theirs.
        std::vector<std::pair<GameObject*, Json>> instances;
        for (GameObject* o : instancesOf(scene, path)) instances.emplace_back(o, overridesOf(*o));
        cache()[path] = {std::move(now), written};
        for (auto& [o, ov] : instances) rebuild(*o, cache()[path].json, ov);
        rebuilt += instances.size();
        log::info("Prefab {}: reloaded, {} instance(s) updated", path, instances.size());
    }
    return rebuilt;
}

GameObject* instantiateJson(Scene& scene, const Json& prefabJson, const std::string& path, const glm::vec3& position,
                            const glm::quat& rotation, GameObject* parent, uint64_t id, const Json* overrides, const glm::vec3* scale)
{
    const auto object = prefabJson.find("object");
    Json o = object != prefabJson.end() ? *object : Json::object(); // (one copy: edited below)
    if (overrides && overrides->is_object() && !overrides->empty()) o = applyOverrides(o, *overrides);
    o["position"] = {position.x, position.y, position.z};
    o["rotation"] = {rotation.x, rotation.y, rotation.z, rotation.w};
    if (scale) o["scale"] = {scale->x, scale->y, scale->z};
    assignIds(o, id && !scene.findById(id) ? id : freshId(scene), true);
    Json& comps = o["components"];
    if (!comps.is_array()) comps = Json::array();
    comps.push_back({{"type", "PrefabInstance"}, {"fields", {{"prefab", path}}}});
    GameObject* made = SceneSerializer::createObject(scene, o, parent, false);
    if (const auto it = cache().find(path); made && it != cache().end() && &it->second.json == &prefabJson && !it->second.completed) {
        it->second.completed = true;
        completeFields(it->second.json["object"], *made, overrides);
    }
    return made;
}

GameObject* instantiate(Scene& scene, const std::string& path, const glm::vec3& position, const glm::quat& rotation,
                        GameObject* parent, uint64_t id)
{
    const Json* j = load(path);
    return j ? instantiateJson(scene, *j, path, position, rotation, parent, id) : nullptr;
}

// -----------------------------------------------------------------------------
// Overrides
// -----------------------------------------------------------------------------

Json overridesOf(const Json& prefabObject, const Json& instanceObject)
{
    Json ov = Json::object();
    std::unordered_map<uint64_t, std::pair<const Json*, uint64_t>> pre, inst;
    indexByPid(prefabObject, 0, 0, pre);
    indexByPid(instanceObject, 0, 0, inst);
    // Changed and added objects.
    std::function<void(const Json&, uint64_t)> visit = [&](const Json& node, uint64_t pid) {
        if (auto p = pre.find(pid); p != pre.end()) {
            Json e = diffNode(*p->second.first, node, pid == 0);
            if (!e.empty()) ov["objects"][std::to_string(pid)] = std::move(e);
        }
        if (isNestedInstance(node)) return; // (its children belong to its own prefab)
        if (const Json* ch = childrenOf(node))
            for (const Json& c : *ch) {
                const uint64_t cp = pidOf(c);
                if (cp && pre.count(cp)) visit(c, cp);
                else ov["addedObjects"].push_back({{"parent", pid}, {"object", c}});
            }
    };
    visit(instanceObject, 0);
    // Removed ones (the topmost of each removed branch).
    for (const auto& [pid, entry] : pre) {
        if (pid == 0 || inst.count(pid)) continue;
        if (entry.second != 0 && !inst.count(entry.second)) continue; // its parent went too
        ov["removedObjects"].push_back(pid);
    }
    if (ov.contains("removedObjects")) std::sort(ov["removedObjects"].begin(), ov["removedObjects"].end());
    return ov;
}

Json overridesOf(const GameObject& instanceRoot)
{
    const auto* pi = instanceRoot.getComponent<PrefabInstance>();
    const Json* pj = pi ? load(pi->prefab) : nullptr;
    if (!pj) return Json::object();
    return overridesOf((*pj)["object"], SceneSerializer::serializeObject(instanceRoot, false, true));
}

Json applyOverrides(const Json& prefabObject, const Json& ov)
{
    Json r = prefabObject;
    if (!ov.is_object()) return r;
    if (auto objects = ov.find("objects"); objects != ov.end() && objects->is_object()) {
        for (auto it = objects->begin(); it != objects->end(); ++it) {
            Json* node = findByPid(r, std::stoull(it.key()));
            if (!node) continue; // (the prefab no longer has it)
            const Json& e = *it;
            if (auto n = e.find("node"); n != e.end()) {
                const uint64_t pid = pidOf(*node);
                *node = *n;
                if (pid) (*node)["pid"] = pid;
                continue;
            }
            for (const char* k : {"name", "active", "tag", "position", "rotation", "scale"})
                if (auto v = e.find(k); v != e.end()) (*node)[k] = *v;
            if (auto f = e.find("fields"); f != e.end() && f->is_object())
                for (auto ft = f->begin(); ft != f->end(); ++ft) (*node)["fields"][ft.key()] = *ft;
            // Components: changed, removed, added (keys are counted before anything is removed).
            Json& comps = (*node)["components"];
            if (!comps.is_array()) comps = Json::array();
            std::map<std::string, size_t> index;
            std::map<std::string, int> seen;
            for (size_t i = 0; i < comps.size(); ++i) {
                const std::string type = comps[i].value("type", std::string());
                index[type + "#" + std::to_string(seen[type]++)] = i;
            }
            if (auto cs = e.find("components"); cs != e.end() && cs->is_object())
                for (auto ct = cs->begin(); ct != cs->end(); ++ct) {
                    auto at = index.find(ct.key());
                    if (at == index.end()) continue;
                    Json& c = comps[at->second];
                    if (auto en = ct->find("enabled"); en != ct->end()) c["enabled"] = *en;
                    if (auto cf = ct->find("fields"); cf != ct->end() && cf->is_object())
                        for (auto ft = cf->begin(); ft != cf->end(); ++ft) c["fields"][ft.key()] = *ft;
                }
            std::vector<size_t> gone;
            if (auto rc = e.find("removedComponents"); rc != e.end() && rc->is_array())
                for (const Json& k : *rc)
                    if (auto at = index.find(k.get<std::string>()); at != index.end()) gone.push_back(at->second);
            std::sort(gone.rbegin(), gone.rend());
            for (size_t i : gone) comps.erase(comps.begin() + std::ptrdiff_t(i));
            if (auto ac = e.find("addedComponents"); ac != e.end() && ac->is_array())
                for (const Json& c : *ac) comps.push_back(c);
            if (comps.empty()) node->erase("components");
        }
    }
    if (auto rm = ov.find("removedObjects"); rm != ov.end() && rm->is_array())
        for (const Json& pid : *rm) removeByPid(r, pid.get<uint64_t>());
    if (auto add = ov.find("addedObjects"); add != ov.end() && add->is_array())
        for (const Json& a : *add) {
            Json* parent = findByPid(r, a.value("parent", uint64_t(0)));
            if (!parent || isNestedInstance(*parent)) parent = &r;
            (*parent)["children"].push_back(a.value("object", Json::object()));
        }
    return r;
}

Json expand(const Json& node)
{
    const std::string path = node.value("prefab", std::string());
    const Json* pj = path.empty() ? nullptr : load(path);
    if (!pj) return nullptr;
    static const Json kNull;
    const Json& ov = node.contains("overrides") ? node["overrides"] : kNull;
    Json o = ov.is_object() ? applyOverrides((*pj)["object"], ov) : (*pj)["object"];
    for (const char* k : {"position", "rotation", "scale"})
        if (node.contains(k)) o[k] = node[k];
    const uint64_t id = idFromHex(node.value("id", std::string()));
    assignIds(o, id ? id : newObjectId(), true);
    if (node.contains("pid")) o["pid"] = node["pid"];
    Json& comps = o["components"];
    if (!comps.is_array()) comps = Json::array();
    Json link = {{"type", "PrefabInstance"}, {"fields", {{"prefab", path}}}};
    if (!node.value("saveInGame", true)) link["fields"]["saveInGame"] = false;
    comps.push_back(std::move(link));
    return o;
}

size_t countOverrides(const Json& ov)
{
    if (!ov.is_object()) return 0;
    size_t n = 0;
    if (auto objects = ov.find("objects"); objects != ov.end())
        for (const Json& e : *objects) {
            if (e.contains("node")) {
                ++n;
                continue;
            }
            for (const char* k : {"name", "active", "tag", "position", "rotation", "scale"}) n += e.contains(k) ? 1 : 0;
            if (auto f = e.find("fields"); f != e.end()) n += f->size();
            if (auto cs = e.find("components"); cs != e.end())
                for (const Json& c : *cs) n += (c.contains("enabled") ? 1 : 0) + (c.contains("fields") ? c["fields"].size() : 0);
            if (auto r = e.find("removedComponents"); r != e.end()) n += r->size();
            if (auto a = e.find("addedComponents"); a != e.end()) n += a->size();
        }
    for (const char* k : {"removedObjects", "addedObjects"})
        if (auto it = ov.find(k); it != ov.end()) n += it->size();
    return n;
}

// -----------------------------------------------------------------------------
// Instances in a scene
// -----------------------------------------------------------------------------

std::vector<GameObject*> instancesOf(Scene& scene, const std::string& path)
{
    std::vector<GameObject*> out;
    // (By component: also objects created this frame that haven't started yet.)
    scene.forEach<PrefabInstance>([&](PrefabInstance& pi) {
        GameObject& o = pi.gameObject();
        if (!o.isDestroyed() && o.persistent && !pi.isRemoved() && pi.prefab == path) out.push_back(&o);
    });
    return out;
}

GameObject* instanceRootOf(GameObject& object)
{
    for (GameObject* o = &object; o; o = o->transform().parent() ? &o->transform().parent()->gameObject() : nullptr)
        if (o->getComponent<PrefabInstance>()) return o;
    return nullptr;
}

GameObject* rebuild(GameObject& instanceRoot, const Json& prefabJson, const Json& overrides)
{
    Scene& scene = instanceRoot.scene();
    const auto* pi = instanceRoot.getComponent<PrefabInstance>();
    const std::string path = pi ? pi->prefab : std::string();
    const bool saveInGame = pi ? pi->saveInGame : true;
    const Transform& t = instanceRoot.transform();
    GameObject* parent = t.parent() ? &t.parent()->gameObject() : nullptr;
    const glm::vec3 position = t.localPosition(), scale = t.localScale();
    const glm::quat rotation = t.localRotation();
    const uint64_t id = instanceRoot.id(), part = instanceRoot.prefabPart;
    releaseIds(instanceRoot); // (the new copy takes the same ids)
    instanceRoot.destroy();
    GameObject* o = instantiateJson(scene, prefabJson, path, position, rotation, parent, id, &overrides, &scale);
    if (!o) return nullptr;
    o->prefabPart = part;
    if (auto* npi = o->getComponent<PrefabInstance>()) npi->saveInGame = saveInGame;
    return o;
}

GameObject* applyToPrefab(GameObject& instanceRoot)
{
    const auto* pi = instanceRoot.getComponent<PrefabInstance>();
    if (!pi) return nullptr;
    const std::string path = pi->prefab;
    if (isGenerated(path)) {
        log::warn("Prefab: {} is written by a tool: its instances keep their changes themselves", path);
        return nullptr;
    }
    Scene& scene = instanceRoot.scene();
    // The others' overrides against the prefab as it was.
    std::vector<std::pair<GameObject*, Json>> others;
    for (GameObject* o : instancesOf(scene, path))
        if (o != &instanceRoot) others.emplace_back(o, overridesOf(*o));
    if (!save(instanceRoot, path)) return nullptr;
    const Json* now = load(path);
    if (!now) return nullptr;
    GameObject* rebuilt = rebuild(instanceRoot, *now, Json::object()); // (its new parts get their pids)
    for (auto& [o, ov] : others) rebuild(*o, *now, ov);
    log::info("Prefab {}: applied, {} other instance(s) updated", path, others.size());
    return rebuilt;
}

GameObject* revert(GameObject& instanceRoot)
{
    const auto* pi = instanceRoot.getComponent<PrefabInstance>();
    const Json* pj = pi ? load(pi->prefab) : nullptr;
    return pj ? rebuild(instanceRoot, *pj, Json::object()) : nullptr;
}

void unpack(GameObject& instanceRoot)
{
    if (auto* pi = instanceRoot.getComponent<PrefabInstance>()) instanceRoot.removeComponent(pi);
    forgetParts(instanceRoot);
}

void adoptParts(GameObject& instanceRoot)
{
    const auto* pi = instanceRoot.getComponent<PrefabInstance>();
    const Json* pj = pi ? load(pi->prefab) : nullptr;
    if (!pj) return;
    // Walk both trees together while their persistent children line up.
    std::function<void(GameObject&, const Json&)> match = [&](GameObject& o, const Json& node) {
        std::vector<GameObject*> kids;
        for (Transform* c : o.transform().children())
            if (c->gameObject().persistent && !c->gameObject().isDestroyed()) kids.push_back(&c->gameObject());
        const Json* ch = childrenOf(node);
        if (!ch || ch->size() != kids.size()) return;
        for (size_t i = 0; i < kids.size(); ++i) {
            if (kids[i]->prefabPart == 0) kids[i]->prefabPart = pidOf((*ch)[i]);
            if (!isNestedInstance((*ch)[i])) match(*kids[i], (*ch)[i]);
        }
    };
    match(instanceRoot, (*pj)["object"]);
}

} // namespace ve::prefab
