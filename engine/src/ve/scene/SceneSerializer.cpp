#include "ve/scene/SceneSerializer.hpp"

#include "ve/assets/AssetManager.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/FileSystem.hpp"
#include "ve/core/Log.hpp"
#include "ve/scene/Ids.hpp"
#include "ve/scene/MissingType.hpp"
#include "ve/scene/Prefab.hpp"

#include <glm/gtc/quaternion.hpp>

#include <chrono>
#include <fstream>
#include <functional>

namespace ve {

namespace {
// j[key] without copying (nlohmann's value(key, default) copies the subtree).
const Json& member(const Json& j, const char* key)
{
    static const Json kNull;
    if (!j.is_object()) return kNull;
    auto it = j.find(key);
    return it != j.end() ? *it : kNull;
}

// A type a scene file may name, or null: not registered, or made by code only (TypeInfo::codeOnly).
const TypeInfo* sceneType(const std::string& name)
{
    const TypeInfo* t = TypeRegistry::get().find(name);
    if (!t || t->codeOnly.empty()) return t;
    log::warnOnce("Scene: '" + name + "' objects are not used any more (their data is kept): " + t->codeOnly);
    return nullptr;
}

bool isPersistentRoot(const GameObject& o)
{
    if (!o.persistent || o.isDestroyed()) return false;
    const Transform* p = o.transform().parent();
    return !p || !p->gameObject().persistent;
}

// A component's type as files name it ("" if it can't be stored).
std::string storedType(const Component& c)
{
    if (const auto* missing = dynamic_cast<const MissingType*>(&c)) return missing->object ? std::string() : missing->typeName();
    const TypeInfo* t = TypeRegistry::get().of(c);
    return t ? t->name : std::string();
}

// The part of an object's JSON that describes its class.
Json classJson(const Json& j)
{
    Json out{{"type", j.value("type", std::string())}};
    if (auto it = j.find("fields"); it != j.end()) out["fields"] = *it;
    return out;
}
} // namespace

std::filesystem::path SceneSerializer::s_lastPath;
const std::filesystem::path& SceneSerializer::lastPath() { return s_lastPath; }

std::string SceneSerializer::idToString(uint64_t id)
{
    return idToHex(id);
}

uint64_t SceneSerializer::idFromString(const std::string& s)
{
    return idFromHex(s);
}

Json SceneSerializer::serializeFields(const TypeInfo& type, const void* object)
{
    Json fields = Json::object();
    for (const FieldInfo& f : type.fields)
        if (f.saved) fields[f.name] = f.get(object);
    return fields;
}

void SceneSerializer::applyFields(const TypeInfo& type, void* object, const Json& fields)
{
    if (!fields.is_object()) return;
    for (const FieldInfo& f : type.fields) {
        auto it = fields.find(f.name);
        if (it != fields.end()) f.set(object, *it);
    }
}

Json SceneSerializer::serializeComponent(const Component& c)
{
    if (const auto* missing = dynamic_cast<const MissingType*>(&c)) {
        Json j = missing->data; // (as it was read)
        j["enabled"] = c.enabled;
        return j;
    }
    const TypeInfo* type = TypeRegistry::get().of(c);
    Json j;
    j["type"] = type ? type->name : std::string("?");
    j["enabled"] = c.enabled;
    if (type) j["fields"] = serializeFields(*type, &c);
    return j;
}

Json SceneSerializer::serializeObject(const GameObject& o, bool worldTransform, bool expandPrefabRoot)
{
    const TypeInfo* type = TypeRegistry::get().of(o);
    Json j;
    j["id"] = idToString(o.id());
    if (o.prefabPart) j["pid"] = o.prefabPart;
    // A prefab instance: the prefab's path, where it is, what it changes.
    if (const auto* pi = expandPrefabRoot ? nullptr : o.getComponent<PrefabInstance>(); pi && !pi->isRemoved()) {
        if (const Json* pj = prefab::load(pi->prefab)) {
            const Transform& t = o.transform();
            const glm::vec3 p = worldTransform ? t.position() : t.localPosition();
            const glm::quat q = worldTransform ? t.rotation() : t.localRotation();
            const glm::vec3 s = t.localScale();
            j["prefab"] = pi->prefab;
            j["position"] = {p.x, p.y, p.z};
            j["rotation"] = {q.x, q.y, q.z, q.w};
            j["scale"] = {s.x, s.y, s.z};
            if (!pi->saveInGame) j["saveInGame"] = false;
            Json ov = prefab::overridesOf((*pj)["object"], serializeObject(o, false, true));
            if (!ov.empty()) j["overrides"] = std::move(ov);
            return j;
        }
        // (The prefab can't be read: stored whole, so nothing is lost.)
    }
    j["type"] = type ? type->name : std::string("GameObject");
    j["name"] = o.name();
    j["active"] = o.activeSelf();
    if (!o.tag.empty()) j["tag"] = o.tag;
    const Transform& t = o.transform();
    const glm::vec3 p = worldTransform ? t.position() : t.localPosition();
    const glm::quat q = worldTransform ? t.rotation() : t.localRotation();
    glm::vec3 s = t.localScale();
    if (worldTransform) {
        const glm::mat4& m = t.worldMatrix();
        s = {glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2]))};
    }
    j["position"] = {p.x, p.y, p.z};
    j["rotation"] = {q.x, q.y, q.z, q.w};
    j["scale"] = {s.x, s.y, s.z};
    if (type && !type->fields.empty()) j["fields"] = serializeFields(*type, &o);
    if (const MissingType* missing = MissingType::ofObject(o)) { // (its class isn't registered: stored as it was read)
        j["type"] = missing->typeName();
        if (auto it = missing->data.find("fields"); it != missing->data.end()) j["fields"] = *it;
    }

    Json comps = Json::array();
    for (const auto& c : o.components()) {
        if (c->persistent && !c->isRemoved() && !storedType(*c).empty()) comps.push_back(serializeComponent(*c));
    }
    if (!comps.empty()) j["components"] = std::move(comps);

    Json children = Json::array();
    for (const Transform* child : t.children()) {
        const GameObject& co = child->gameObject();
        if (co.persistent && !co.isDestroyed()) children.push_back(serializeObject(co));
    }
    if (!children.empty()) j["children"] = std::move(children);
    return j;
}

Json SceneSerializer::serializeScene(const Scene& scene, bool forFile)
{
    Json objects = Json::array();
    // (Pending ones too: saving right after something was created must not leave it out.)
    for (const auto* list : {&scene.objects(), &scene.pendingObjects()})
        for (const auto& o : *list) {
            if (forFile && scene.isStoredElsewhere(o->id())) continue; // (in a sector file)
            if (isPersistentRoot(*o)) objects.push_back(serializeObject(*o, o->transform().parent() != nullptr));
        }
    return Json{{"version", 1}, {"objects", std::move(objects)}};
}

namespace {
void applyTransformAndBasics(GameObject& o, const Json& j)
{
    if (auto it = j.find("name"); it != j.end() && it->is_string()) o.setName(it->get<std::string>());
    o.setActive(j.value("active", true));
    o.tag = j.value("tag", std::string());
    Transform& t = o.transform();
    t.setLocalPosition(detail::vecFromJson(member(j, "position"), glm::vec3(0.0f)));
    const glm::vec4 q = detail::vecFromJson(member(j, "rotation"), glm::vec4(0, 0, 0, 1));
    t.setLocalRotation(glm::normalize(glm::quat(q.w, q.x, q.y, q.z)));
    t.setLocalScale(detail::vecFromJson(member(j, "scale"), glm::vec3(1.0f)));
}
} // namespace

GameObject* SceneSerializer::createObject(Scene& scene, const Json& j, GameObject* parent, bool newIds)
{
    // A prefab instance (prefab + overrides): the prefab as it is now, with them.
    if (auto pf = j.find("prefab"); pf != j.end() && pf->is_string()) {
        const std::string path = pf->get<std::string>();
        if (const Json* pj = prefab::load(path)) {
            const uint64_t id = newIds ? 0 : idFromString(j.value("id", std::string()));
            const glm::vec3 pos = detail::vecFromJson(member(j, "position"), glm::vec3(0.0f));
            const glm::vec4 q = detail::vecFromJson(member(j, "rotation"), glm::vec4(0, 0, 0, 1));
            const glm::vec3 scale = detail::vecFromJson(member(j, "scale"), glm::vec3(1.0f));
            const Json& ov = member(j, "overrides");
            GameObject* o = prefab::instantiateJson(scene, *pj, path, pos, glm::normalize(glm::quat(q.w, q.x, q.y, q.z)), parent, id,
                                                    ov.is_object() ? &ov : nullptr, &scale);
            if (o) {
                o->prefabPart = j.value("pid", uint64_t(0));
                if (auto* pi = o->getComponent<PrefabInstance>()) pi->saveInGame = j.value("saveInGame", true);
                return o;
            }
        }
        log::warn("Scene: prefab '{}' can't be loaded; '{}' is missing", path, j.value("id", std::string()));
        GameObject* o = &scene.spawn("Missing prefab " + path);
        o->persistent = false; // (not saved over the reference: fix the prefab and reload)
        if (parent) o->setParent(parent, false);
        return o;
    }
    const std::string typeName = j.value("type", std::string("GameObject"));
    const TypeInfo* type = sceneType(typeName);
    if (!type && TypeRegistry::get().find(typeName)) {
        // (sceneType said why)
    } else if (!type || !type->spawn) {
        log::warn("Scene: unknown or non-creatable type '{}' ({}); using a plain GameObject that keeps its data", typeName,
                  j.value("name", std::string()));
        type = nullptr;
    }
    GameObject* o = nullptr;
    // (A constructor that fails: like an unknown type, so its data is kept.)
    if (type && !scene.guardHook(nullptr, "constructor", [&] { o = type->spawn(scene); })) type = nullptr;
    if (!type) o = &scene.spawn("GameObject");
    if (!type) o->addComponent<MissingType>(classJson(j), true); // (not persistent: written as the object's own type and fields)
    o->persistent = true;
    o->prefabPart = j.value("pid", uint64_t(0));
    const uint64_t id = newIds ? 0 : idFromString(j.value("id", std::string()));
    o->setId(id != 0 && !scene.findById(id) ? id : newObjectId());
    if (parent) o->setParent(parent, false);
    applyTransformAndBasics(*o, j);
    if (auto it = j.find("fields"); type && it != j.end()) scene.guardHook(o, "loading fields", [&] { applyFields(*type, o, *it); });

    if (auto it = j.find("components"); it != j.end() && it->is_array()) {
        for (const Json& cj : *it) {
            const std::string cname = cj.value("type", std::string());
            const TypeInfo* ct = sceneType(cname);
            Component* c = nullptr;
            const bool known = ct && ct->addTo;
            if (!known || !scene.guardHook(nullptr, "constructor", [&] { c = ct->addTo(*o); })) {
                if (!known && !TypeRegistry::get().find(cname)) log::warn("Scene: unknown component '{}' on '{}' (its data is kept)", cname, o->name());
                auto& missing = o->addComponent<MissingType>(cj, false);
                missing.persistent = true;
                missing.enabled = cj.value("enabled", true);
                continue;
            }
            c->persistent = true;
            c->enabled = cj.value("enabled", true);
            if (auto f = cj.find("fields"); f != cj.end()) scene.guardHook(o, "loading fields", [&] { applyFields(*ct, c, *f); });
        }
    }
    if (auto it = j.find("children"); it != j.end() && it->is_array()) {
        for (const Json& cj : *it) createObject(scene, cj, o, newIds);
    }
    // An instance stored whole by an older version: its parts get their pids
    // from the prefab (same structure), so it saves as prefab + overrides.
    if (o->getComponent<PrefabInstance>() && !j.contains("pid")) {
        bool hasParts = false;
        for (Transform* c : o->transform().children()) hasParts |= c->gameObject().prefabPart != 0;
        if (!hasParts) prefab::adoptParts(*o);
    }
    return o;
}

bool SceneSerializer::applyObject(GameObject& o, const Json& j)
{
    // Same persistent component types in the same order? Otherwise re-create.
    std::vector<Component*> comps;
    for (const auto& c : o.components()) {
        if (c->persistent && !c->isRemoved()) comps.push_back(c.get());
    }
    static const Json kNoComponents = Json::array();
    const Json& listed = member(j, "components");
    const Json& cjs = listed.is_array() ? listed : kNoComponents;
    if (cjs.size() != comps.size()) return false;
    for (size_t i = 0; i < comps.size(); ++i) {
        const std::string name = storedType(*comps[i]);
        if (name.empty() || name != cjs[i].value("type", std::string())) return false;
        // The type exists by now: re-create, so the placeholder becomes the real thing.
        if (dynamic_cast<MissingType*>(comps[i]) && sceneType(name)) return false;
    }
    if (MissingType* missing = MissingType::ofObject(o)) {
        if (sceneType(missing->typeName())) return false;
        missing->data = classJson(j);
    }
    applyTransformAndBasics(o, j);
    const TypeInfo* type = TypeRegistry::get().of(o);
    if (type) {
        if (auto it = j.find("fields"); it != j.end()) {
            o.scene().guardHook(&o, "onChanged", [&] {
                applyFields(*type, &o, *it);
                if (type->onChanged) type->onChanged(&o);
            });
        }
    }
    for (size_t i = 0; i < comps.size(); ++i) {
        const TypeInfo* ct = TypeRegistry::get().of(*comps[i]);
        comps[i]->enabled = cjs[i].value("enabled", true);
        if (auto* missing = dynamic_cast<MissingType*>(comps[i])) {
            missing->data = cjs[i];
            continue;
        }
        o.scene().guardHook(&o, "onChanged", [&] {
            applyFields(*ct, comps[i], member(cjs[i], "fields")); // (null: nothing to apply)
            if (ct->onChanged) ct->onChanged(comps[i]);
        });
    }
    return true;
}

void SceneSerializer::clearPersistent(Scene& scene)
{
    std::vector<GameObject*> roots;
    for (const auto& o : scene.objects()) {
        if (isPersistentRoot(*o)) roots.push_back(o.get());
    }
    for (GameObject* o : roots) o->destroy();
}

std::filesystem::path SceneSerializer::writablePath(const std::filesystem::path& relative)
{
    if (relative.is_absolute()) return relative;
    const auto& dirs = Engine::get().assets().searchPaths();
    return dirs.empty() ? relative : dirs.front() / relative;
}

bool SceneSerializer::save(const Scene& scene, const std::filesystem::path& path)
{
    const std::filesystem::path file = writablePath(path);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file);
    if (!out) {
        log::error("Scene: can't write {}", file.string());
        return false;
    }
    out << serializeScene(scene, true).dump(2) << '\n';
    s_lastPath = path;
    log::info("Scene saved: {}", file.string());
    return true;
}

void SceneSerializer::markLevelObjects(Scene& scene, const std::vector<GameObject*>& roots)
{
    // Remember the level's objects (save games record which ones are gone).
    std::function<void(GameObject&)> mark = [&](GameObject& o) {
        if (o.persistent) scene.addLevelObject(o.id());
        for (Transform* c : o.transform().children()) mark(c->gameObject());
    };
    for (GameObject* r : roots)
        if (r && !r->isDestroyed()) mark(*r);
}

std::optional<Json> SceneSerializer::read(const std::filesystem::path& path)
{
    std::filesystem::path file;
    try {
        file = Engine::get().assets().resolve(path);
    } catch (const std::exception& e) {
        log::warn("Scene: {}", e.what());
        return std::nullopt;
    }
    const std::unique_ptr<std::istream> in = vfs::open(file); // (disk, or a packaged game's archive)
    Json json;
    try {
        if (!in) throw std::runtime_error("can't read");
        *in >> json;
    } catch (const std::exception& e) {
        log::error("Scene: {} is not valid JSON: {}", file.string(), e.what());
        return std::nullopt;
    }
    return json;
}

std::vector<GameObject*> SceneSerializer::loadJson(Scene& scene, const Json& json, const std::filesystem::path& from)
{
    if (!from.empty()) s_lastPath = from;
    std::vector<GameObject*> roots;
    if (const Json& objects = member(json, "objects"); objects.is_array())
        for (const Json& oj : objects) roots.push_back(createObject(scene, oj));
    markLevelObjects(scene, roots);
    return roots;
}

// -----------------------------------------------------------------------------
// SceneLoad (over frames)
// -----------------------------------------------------------------------------

std::shared_ptr<SceneLoad> SceneSerializer::loadAsync(Scene& scene, const std::filesystem::path& path)
{
    return std::make_shared<SceneLoad>(scene, path);
}

SceneLoad::SceneLoad(Scene& scene, std::filesystem::path path) : m_scene(&scene), m_path(std::move(path))
{
    m_parsed = std::make_shared<Parsed>();
    try {
        m_parsed->file = Engine::get().assets().resolve(m_path); // (main thread: the asset manager isn't thread-safe)
    } catch (const std::exception& e) {
        m_parsed->error = e.what();
        return;
    }
    // The job owns what it writes (Jobs.hpp rules): the parsed JSON only.
    m_job = jobs::submit([parsed = m_parsed](const std::atomic<bool>&) {
        const std::unique_ptr<std::istream> in = vfs::open(parsed->file); // (disk, or a packaged game's archive)
        try {
            if (!in) throw std::runtime_error("can't read");
            *in >> parsed->json;
        } catch (const std::exception& e) {
            parsed->error = parsed->file.string() + " is not valid JSON: " + e.what();
        }
    });
}

SceneLoad::~SceneLoad()
{
    m_job.cancel();
    if (!m_done) m_job.wait(); // (it only touches m_parsed, but don't leave it running for nothing)
    if (m_holding) m_scene->releaseStarts();
}

float SceneLoad::progress() const
{
    if (m_done) return 1.0f;
    if (m_total == 0) return 0.05f;
    return 0.1f + 0.9f * float(m_next) / float(m_total);
}

float SceneLoad::step(float budgetMs)
{
    if (m_done) return 1.0f;
    if (!m_job.done()) return progress(); // still parsing
    if (!m_parsed->error.empty()) {
        m_error = m_parsed->error;
        log::error("Scene: {}", m_error);
        finish();
        return 1.0f;
    }
    const Json& objects = member(m_parsed->json, "objects");
    m_total = objects.is_array() ? objects.size() : 0;
    if (!m_holding) {
        m_holding = true;
        m_scene->holdStarts();
    }
    const auto t0 = std::chrono::steady_clock::now();
    while (m_next < m_total) {
        m_roots.push_back(SceneSerializer::createObject(*m_scene, objects[m_next++]));
        if (budgetMs > 0.0f && std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count() >= budgetMs) break;
    }
    if (m_next >= m_total) finish();
    return progress();
}

void SceneLoad::finish()
{
    m_done = true;
    if (m_error.empty()) {
        SceneSerializer::markLevelObjects(*m_scene, m_roots);
        SceneSerializer::s_lastPath = m_path;
        log::info("Scene loaded: {} ({} root objects, over frames)", m_path.string(), m_roots.size());
    }
    m_parsed.reset(); // (the JSON can be big)
    // The objects may start from the next Scene::startPending() on: code that
    // wants to adjust them first does it right after the step() that finished
    // (Engine::addSceneLoad's `then`).
    if (m_holding) {
        m_holding = false;
        m_scene->releaseStarts();
    }
}

std::vector<GameObject*> SceneSerializer::load(Scene& scene, const std::filesystem::path& path)
{
    const std::optional<Json> json = read(path);
    if (!json) return {};
    auto roots = loadJson(scene, *json, path);
    log::info("Scene loaded: {} ({} root objects)", path.string(), roots.size());
    return roots;
}

} // namespace ve
