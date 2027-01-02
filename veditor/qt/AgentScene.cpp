// The agents' tools for the scene: what types there are, reading objects, changing them in one undo step, terrain.

#include "AgentServer.hpp"
#include "AgentValues.hpp"
#include "Session.hpp"
#include "Shell.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Window.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/editor/EditorInternal.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/GameObject.hpp>
#include <ve/scene/MissingType.hpp>
#include <ve/scene/Prefab.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <ve/world/Terrain.hpp>

#include <QString>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>

namespace veditor {

namespace fs = std::filesystem;
using ve::Component;
using ve::FieldInfo;
using ve::FieldKind;
using ve::GameObject;
using ve::Json;
using ve::TypeInfo;
using Mode = ve::Editor::Mode;

// --- Values (AgentValues.hpp) --------------------------------------------------------------------

const char* agentKind(FieldKind kind)
{
    switch (kind) {
    case FieldKind::Bool: return "bool";
    case FieldKind::Int: return "int";
    case FieldKind::Float: return "float";
    case FieldKind::Vec2: return "vec2";
    case FieldKind::Vec3: return "vec3";
    case FieldKind::Vec4: return "vec4";
    case FieldKind::Color3: return "color (linear r, g, b)";
    case FieldKind::Color4: return "color (linear r, g, b, a)";
    case FieldKind::String: return "string";
    case FieldKind::Enum: return "enum";
    case FieldKind::Asset: return "asset";
    case FieldKind::Json: return "json";
    }
    return "?";
}

Json agentField(const FieldInfo& f, const void* object, bool help)
{
    Json j{{"name", f.name}, {"kind", agentKind(f.kind)}};
    if (f.min < f.max) j["range"] = {f.min, f.max};
    if (f.kind == FieldKind::Enum) j["choices"] = f.enumNames;
    if (!f.assetFilter.empty()) j["assets"] = f.assetFilter;
    if (!f.list.separators.empty()) {
        j["list"] = "separated by one of \"" + f.list.separators + "\"";
        if (f.list.value != ve::FieldList::Value::None) j["list"] = j["list"].get<std::string>() + ", each \"name" + f.list.between + "value\" (" + f.list.valueName + ")";
    }
    if (f.choices) {
        size_t n = 0;
        for (const ve::FieldChoice& c : f.choices(object)) {
            if (++n > 60) break;
            j["choices"].push_back(c.value);
        }
        if (f.otherNames) j["otherNames"] = true;
    }
    if (f.readOnly) j["readOnly"] = true;
    if (!f.label.empty()) j["label"] = f.label;
    // (Values are as files have them; names and help speak of what people see.)
    switch (f.shown) {
    case ve::FieldShown::AsStored:
        if (!f.unit.empty()) j["unit"] = f.unit;
        break;
    case ve::FieldShown::Degrees: j["stored"] = "in radians (people see degrees)"; break;
    case ve::FieldShown::Size: j["stored"] = "as 1 / size (people see the size in meters: 0.004 is 250 m)"; break;
    case ve::FieldShown::Slope: j["stored"] = "as a number from 0 (flat) to 1 (vertical) (people see degrees: 0.3 is " + tidy(float(ve::toShown(f.shown, 0.3))).dump() + ")"; break;
    }
    if (!f.zero.empty()) j["zeroMeans"] = f.zero;
    if (object && f.usable && !f.usable(object)) j["noEffectNow"] = true;
    if (const TypeInfo* part = f.structure.empty() ? nullptr : ve::TypeRegistry::get().find(f.structure))
        for (const FieldInfo& inner : part->fields)
            if (!inner.hidden) j["fields"].push_back(agentField(inner, nullptr, help));
    if (help && !f.tooltip.empty()) j["help"] = f.tooltip;
    return j;
}

Json agentFieldValue(const FieldInfo& f, const Json& value)
{
    const auto wrong = [&](const std::string& what) -> AgentError { return AgentError(f.name + " has to be " + what + ", not " + value.dump().substr(0, 200)); };
    const auto inRange = [&](double v) {
        if (f.min < f.max && (v < double(f.min) - 1e-6 || v > double(f.max) + 1e-6)) throw wrong("from " + tidy(f.min).dump() + " to " + tidy(f.max).dump());
    };
    if (f.readOnly) throw AgentError(f.name + " is only shown: it can't be set");
    size_t numbers = 0;
    switch (f.kind) {
    case FieldKind::Bool:
        if (!value.is_boolean()) throw wrong("true or false");
        return value;
    case FieldKind::Int:
        if (!value.is_number() || value.get<double>() != std::floor(value.get<double>())) throw wrong("a whole number");
        inRange(value.get<double>());
        return int64_t(value.get<double>());
    case FieldKind::Float:
        if (!value.is_number()) throw wrong("a number");
        inRange(value.get<double>());
        return value;
    case FieldKind::Enum: {
        if (value.is_string())
            for (size_t i = 0; i < f.enumNames.size(); ++i)
                if (QString::fromStdString(f.enumNames[i]).compare(QString::fromStdString(value.get<std::string>()), Qt::CaseInsensitive) == 0) return int(i);
        if (value.is_number_integer() && value.get<int64_t>() >= 0 && value.get<int64_t>() < int64_t(f.enumNames.size())) return value;
        throw wrong("one of " + Json(f.enumNames).dump());
    }
    case FieldKind::String:
    case FieldKind::Asset:
        if (value.is_null()) return "";
        if (!value.is_string()) throw wrong("a text");
        return value;
    case FieldKind::Vec2: numbers = 2; break;
    case FieldKind::Vec3:
    case FieldKind::Color3: numbers = 3; break;
    case FieldKind::Vec4:
    case FieldKind::Color4: numbers = 4; break;
    case FieldKind::Json: {
        const TypeInfo* part = f.structure.empty() ? nullptr : ve::TypeRegistry::get().find(f.structure);
        if (!part) return value;
        if (!value.is_object()) throw wrong("an object with its fields");
        Json out = Json::object();
        for (const auto& [key, v] : value.items()) {
            const FieldInfo* inner = part->field(key);
            if (!inner) throw AgentError(f.name + " has no field \"" + key + "\"");
            out[key] = agentFieldValue(*inner, v);
        }
        return out;
    }
    }
    if (!value.is_array() || value.size() != numbers || !std::all_of(value.begin(), value.end(), [](const Json& n) { return n.is_number(); })) throw wrong(std::to_string(numbers) + " numbers [..]");
    return value;
}

glm::vec3 agentVec3(const Json& v, const char* what)
{
    if (!v.is_array() || v.size() != 3 || !v[0].is_number() || !v[1].is_number() || !v[2].is_number()) throw AgentError(std::string(what) + " has to be three numbers [x, y, z], not " + v.dump().substr(0, 200));
    return {v[0].get<float>(), v[1].get<float>(), v[2].get<float>()};
}

glm::vec2 agentVec2(const Json& v, const char* what)
{
    if (!v.is_array() || v.size() != 2 || !v[0].is_number() || !v[1].is_number()) throw AgentError(std::string(what) + " has to be two numbers, not " + v.dump().substr(0, 200));
    return {v[0].get<float>(), v[1].get<float>()};
}

Json agentJson(const glm::vec3& v) { return {v.x, v.y, v.z}; }

bool agentMatches(const std::string& words, const std::string& text)
{
    const QString in = QString::fromStdString(text);
    for (const QString& word : QString::fromStdString(words).split(' ', Qt::SkipEmptyParts))
        if (!in.contains(word, Qt::CaseInsensitive)) return false;
    return true;
}

std::string agentPathIn(const fs::path& folder, const std::string& given)
{
    std::error_code ec;
    const fs::path path = QString::fromStdString(given).toStdWString();
    // (Windows would write "a.json:b" into a hidden part of a.json.)
    if (path.relative_path().wstring().find(L':') != std::wstring::npos) throw AgentError("\"" + given + "\" isn't a file's name");
    // (Links are followed as far as the path exists: one inside may lead out.)
    const fs::path root = fs::weakly_canonical(folder, ec);
    const fs::path full = fs::weakly_canonical(path.is_absolute() ? path : folder / path, ec);
    const fs::path inside = full.lexically_relative(root);
    if (given.empty() || ec || inside.empty() || inside == "." || *inside.begin() == "..") throw AgentError("\"" + given + "\" isn't inside " + QString::fromStdWString(folder.wstring()).toStdString());
    return QString::fromStdWString(inside.generic_wstring()).toStdString();
}

std::string agentId(const GameObject& object) { return ve::SceneSerializer::idToString(object.id()); }

namespace {

template <class F>
void everyObject(Shell& shell, F&& f)
{
    const ve::Scene& scene = shell.engine().scene();
    for (const auto* list : {&scene.objects(), &scene.pendingObjects()})
        for (const auto& o : *list)
            if (!o->isDestroyed() && !o->hideInHierarchy) f(*o);
}

GameObject* parentOf(const GameObject& o)
{
    const ve::Transform* p = o.transform().parent();
    return p ? &p->gameObject() : nullptr;
}

std::string pathOf(const GameObject& o)
{
    const GameObject* parent = parentOf(o);
    return (parent ? pathOf(*parent) + "/" : std::string()) + o.name();
}

const TypeInfo* typeOf(const GameObject& o) { return ve::TypeRegistry::get().of(o); }

std::string typeName(const GameObject& o)
{
    const TypeInfo* t = typeOf(o);
    return t ? t->name : "(code)";
}

Json namesOf(const TypeInfo& type, Json fields)
{
    for (const FieldInfo& f : type.fields)
        if (f.kind == FieldKind::Enum && fields.contains(f.name) && fields[f.name].is_number_integer())
            if (const auto i = fields[f.name].get<size_t>(); i < f.enumNames.size()) fields[f.name] = f.enumNames[i];
    return fields;
}

/// The values of a type's fields that `wanted` names ("Type" or "Type.field"; empty: all but the hidden ones).
Json fieldsOf(const TypeInfo& type, const void* object, const std::vector<std::string>& wanted)
{
    Json out = Json::object();
    const bool whole = std::find(wanted.begin(), wanted.end(), type.name) != wanted.end();
    for (const FieldInfo& f : type.fields) {
        if (wanted.empty() || whole ? f.hidden : std::find(wanted.begin(), wanted.end(), type.name + "." + f.name) == wanted.end()) continue;
        out[f.name] = f.get(object);
    }
    return namesOf(type, std::move(out));
}

Json readObject(GameObject& o, const std::vector<std::string>& wanted)
{
    const ve::Transform& t = o.transform();
    Json j{{"id", agentId(o)}, {"name", o.name()}, {"type", typeName(o)}, {"active", o.activeInHierarchy()}, {"position", agentJson(t.localPosition())}, {"rotation", agentJson(t.localEuler())}, {"scale", agentJson(t.localScale())}};
    if (!o.tag.empty()) j["tag"] = o.tag;
    if (!o.persistent) j["madeByCode"] = true;
    if (const auto* missing = ve::MissingType::ofObject(o)) j["missingType"] = missing->typeName() + ": the project's code has it, but isn't built (see problems). Its data is kept";
    if (GameObject* parent = parentOf(o)) {
        j["parent"] = {{"id", agentId(*parent)}, {"name", parent->name()}};
        j["world"] = {{"position", agentJson(t.position())}, {"rotation", agentJson(glm::degrees(glm::eulerAngles(t.rotation())))}};
    }
    if (ve::AABB b; ve::editor_internal::subtreeBounds(o, b)) j["bounds"] = {{"min", agentJson(b.min)}, {"max", agentJson(b.max)}};
    if (GameObject* root = ve::prefab::instanceRootOf(o)) {
        j["prefab"] = {{"path", root->getComponent<ve::PrefabInstance>()->prefab}, {"root", agentId(*root)}};
        if (root == &o) j["prefab"]["overrides"] = ve::prefab::countOverrides(ve::prefab::overridesOf(o));
    }
    if (const TypeInfo* type = typeOf(o); type && !type->fields.empty())
        if (Json fields = fieldsOf(*type, &o, wanted); !fields.empty()) j["fields"] = std::move(fields);
    j["components"] = Json::array();
    std::set<const TypeInfo*> made;
    for (const auto& c : o.components()) {
        if (c->isRemoved()) continue;
        const TypeInfo* type = ve::TypeRegistry::get().of(*c);
        if (!type) continue;
        if (o.persistent && !c->persistent && !made.insert(type).second) { // (a terrain has a body for every piece of ground)
            j["moreMadeByCode"][type->name] = j.value("moreMadeByCode", Json::object()).value(type->name, 0) + 1;
            continue;
        }
        Json fields = fieldsOf(*type, c.get(), wanted);
        if (!wanted.empty() && fields.empty()) continue;
        Json cj{{"type", type->name}, {"fields", std::move(fields)}};
        if (!c->enabled) cj["enabled"] = false;
        j["components"].push_back(std::move(cj));
    }
    if (const size_t n = t.children().size()) j["children"] = n;
    return j;
}

/// "word t:Light" for one object.
bool matches(const std::string& search, const GameObject& o)
{
    for (const QString& word : QString::fromStdString(search).split(' ', Qt::SkipEmptyParts)) {
        if (!word.startsWith("t:")) {
            if (!QString::fromStdString(o.name()).contains(word, Qt::CaseInsensitive)) return false;
            continue;
        }
        const std::string type = word.mid(2).toStdString();
        bool found = agentMatches(type, typeName(o));
        for (const auto& c : o.components())
            if (const TypeInfo* t = c->isRemoved() ? nullptr : ve::TypeRegistry::get().of(*c)) found |= agentMatches(type, t->name);
        if (!found) return false;
    }
    return true;
}

/// " Like it: A, B", or where to look.
/// @param wanted which ones to offer (empty: all)
std::string typesLike(const std::string& name, const std::function<bool(const TypeInfo&)>& wanted = {})
{
    std::string like;
    for (const auto& types : {ve::TypeRegistry::get().all(false), ve::TypeRegistry::get().all(true), ve::TypeRegistry::get().allKinds()})
        for (const TypeInfo* other : types)
            if ((!wanted || wanted(*other)) && (agentMatches(name, other->name) || agentMatches(other->name, name))) like += (like.empty() ? " Like it: " : ", ") + other->name;
    return like.empty() ? " Without names, types lists them all. One of the project's own is missing while its code isn't built: see problems." : like;
}

const TypeInfo& typeNamed(const std::string& name, bool component)
{
    const TypeInfo* t = ve::TypeRegistry::get().find(name);
    if (t && t->isComponent == component && !t->isData) return *t;
    throw AgentError("There is no " + std::string(component ? "component" : "object class") + " \"" + name + "\"." + typesLike(name, [component](const TypeInfo& other) { return !other.isData && other.isComponent == component; }));
}

const FieldInfo& fieldNamed(const TypeInfo& type, const std::string& name)
{
    if (const FieldInfo* f = type.field(name)) return *f;
    std::string names;
    for (const FieldInfo& f : type.fields)
        if (!f.hidden) names += (names.empty() ? "" : ", ") + f.name;
    throw AgentError(type.name + " has no field \"" + name + "\". It has " + (names.empty() ? "none" : names));
}

// --- scene_edit ------------------------------------------------------------------------------------

/// Does the operations of one scene_edit.
class SceneEdit {
public:
    explicit SceneEdit(Shell& shell) : m_shell(shell), m_ed(shell.editor()) {}

    AgentResult run(const Json& operations, const std::string& label)
    {
        std::vector<uint64_t> selected;
        for (const GameObject* o : m_ed.selection()) selected.push_back(o->id());
        const auto pivot = m_ed.pivot();
        const auto tools = m_ed.tools();
        const auto back = [&] {
            std::vector<GameObject*> again;
            for (const uint64_t id : selected)
                if (GameObject* o = m_shell.engine().scene().findById(id)) again.push_back(o);
            m_ed.selectMany(again);
            m_ed.setPivot(pivot);
            m_ed.tools() = tools;
        };
        m_ed.setPivot(ve::Editor::Pivot::Center);
        m_ed.beginGroup();
        Json results = Json::array();
        size_t i = 0;
        try {
            for (; i < operations.size(); ++i) {
                Json r = one(operations[i]);
                if (operations[i].contains("as") && operations[i]["as"].is_string() && r.contains("id")) m_names[operations[i]["as"].get<std::string>()] = r["id"];
                results.push_back(std::move(r));
            }
        } catch (const std::exception& e) {
            if (m_ed.changing()) m_ed.endChange("Edit");
            m_ed.cancelGroup();
            back();
            const Json& op = operations[i];
            throw AgentError("Operation " + std::to_string(i + 1) + " (" + (op.is_object() ? op.value("op", Json("?")).dump() : "?") + "): " + e.what() + "\nNothing was changed." + (m_wrote.empty() ? "" : " Except for the file " + m_wrote + "."));
        }
        m_ed.endGroup(label);
        back();
        m_ed.showStatus(label);
        Json j{{"done", results.size()}, {"results", std::move(results)}, {"undo", label}};
        if (!m_warnings.empty()) j["warnings"] = m_warnings;
        return {std::move(j)};
    }

private:
    GameObject& object(const Json& reference)
    {
        if (!reference.is_string()) throw AgentError("An object is given by its id, name or path, not " + reference.dump().substr(0, 100));
        std::string name = reference.get<std::string>();
        if (name.rfind('$', 0) == 0) {
            const auto it = m_names.find(name.substr(1));
            if (it == m_names.end()) throw AgentError("No operation before this one has \"as\": \"" + name.substr(1) + "\"");
            name = it->second;
        }
        GameObject& o = agentObject(m_shell, name);
        return o;
    }
    GameObject& saved(const Json& reference)
    {
        GameObject& o = object(reference);
        if (!o.persistent) throw AgentError("\"" + o.name() + "\" was made by the game's code: change the code, or keep it first");
        return o;
    }
    GameObject& needed(const Json& op, const char* key = "object")
    {
        if (!op.contains(key)) throw AgentError(std::string("It needs \"") + key + "\"");
        return saved(op[key]);
    }
    std::vector<GameObject*> objects(const Json& op)
    {
        std::vector<GameObject*> all;
        if (op.contains("object")) all.push_back(&saved(op["object"]));
        if (op.contains("objects") && op["objects"].is_array())
            for (const Json& o : op["objects"]) all.push_back(&saved(o));
        if (all.empty()) throw AgentError("It needs \"objects\"");
        return all;
    }
    static std::string text(const Json& op, const char* key, bool needed = true)
    {
        if (op.contains(key) && op[key].is_string()) return op[key].get<std::string>();
        if (needed || op.contains(key)) throw AgentError(std::string("It needs \"") + key + "\", a text");
        return {};
    }
    static void only(const Json& op, std::initializer_list<const char*> keys)
    {
        for (const auto& [key, value] : op.items()) {
            if (key == "op" || key == "as" || std::any_of(keys.begin(), keys.end(), [&](const char* k) { return key == k; })) continue;
            std::string list;
            for (const char* k : keys) list += (list.empty() ? "" : ", ") + std::string(k);
            throw AgentError("It has no \"" + key + "\", but " + list);
        }
    }

    /// Sees to it that a field takes a value, and notes what looks wrong about it.
    Json checked(const TypeInfo& type, const FieldInfo& f, const void* on, const Json& value)
    {
        Json v;
        try {
            v = agentFieldValue(f, value);
        } catch (const AgentError& e) {
            throw AgentError(type.name + "." + e.what());
        }
        if (!v.is_string() || v.get<std::string>().empty() || !f.list.separators.empty()) return v;
        const std::string s = v.get<std::string>();
        std::error_code ec;
        if (!f.assetFilter.empty() && f.assetFilter.find(QString::fromStdString(s).section('.', -1).toLower().toStdString()) != std::string::npos && !fs::exists(m_shell.session().project().assets() / QString::fromStdString(s).toStdWString(), ec))
            m_warnings.push_back(type.name + "." + f.name + ": the project has no file " + s);
        if (f.choices && !f.otherNames) {
            const auto choices = f.choices(on);
            if (std::none_of(choices.begin(), choices.end(), [&](const ve::FieldChoice& c) { return c.value == s; })) m_warnings.push_back(type.name + "." + f.name + ": there is no \"" + s + "\" to choose now");
        }
        return v;
    }

    Json fieldsJson(const TypeInfo& type, const Json& fields)
    {
        if (!fields.is_object()) throw AgentError("fields has to be an object");
        Json out = Json::object();
        for (const auto& [key, value] : fields.items()) {
            const std::string name = key.rfind(type.name + ".", 0) == 0 ? key.substr(type.name.size() + 1) : key;
            out[name] = checked(type, fieldNamed(type, name), nullptr, value);
        }
        return out;
    }

    static Json rotationJson(const glm::vec3& degrees)
    {
        const glm::quat q(glm::radians(degrees));
        return {q.x, q.y, q.z, q.w};
    }

    /// An object of "create" as scene files have it.
    Json objectJson(const Json& op, bool top)
    {
        only(op, top ? std::initializer_list<const char*>{"type", "name", "parent", "position", "rotation", "scale", "world", "active", "tag", "fields", "components", "children"}
                     : std::initializer_list<const char*>{"type", "name", "position", "rotation", "scale", "active", "tag", "fields", "components", "children"});
        const std::string typeName = op.contains("type") ? text(op, "type") : "GameObject";
        const TypeInfo& type = typeNamed(typeName, false);
        if (!type.creatable) throw AgentError(type.name + " can't be made in the editor" + (type.codeOnly.empty() ? "" : ": " + type.codeOnly));
        Json j{{"type", type.name}, {"name", op.contains("name") ? text(op, "name") : type.name}};
        if (op.contains("position")) j["position"] = agentJson(agentVec3(op["position"], "position"));
        if (op.contains("rotation")) j["rotation"] = rotationJson(agentVec3(op["rotation"], "rotation"));
        if (op.contains("scale")) j["scale"] = agentJson(scaleOf(op["scale"]));
        if (op.contains("active")) j["active"] = flag(op["active"], "active");
        if (op.contains("tag")) j["tag"] = text(op, "tag");
        if (op.contains("fields")) j["fields"] = fieldsJson(type, op["fields"]);
        for (const char* list : {"components", "children"})
            if (op.contains(list) && !op[list].is_array()) throw AgentError(std::string(list) + " has to be a list");
        if (op.contains("components"))
            for (const Json& c : op["components"]) {
                const Json given = c.is_string() ? Json{{"type", c}} : c;
                if (!given.is_object()) throw AgentError("A component is {type, fields}");
                only(given, {"type", "fields", "enabled"});
                const std::string componentName = text(given, "type");
                const TypeInfo& ct = component(componentName);
                Json cj{{"type", ct.name}, {"fields", given.contains("fields") ? fieldsJson(ct, given["fields"]) : Json::object()}};
                if (given.contains("enabled")) cj["enabled"] = flag(given["enabled"], "enabled");
                j["components"].push_back(std::move(cj));
            }
        if (op.contains("children"))
            for (const Json& c : op["children"]) {
                if (!c.is_object()) throw AgentError("A child is an object like the one of create");
                j["children"].push_back(objectJson(c, false));
            }
        return j;
    }
    static const TypeInfo& component(const std::string& name)
    {
        const TypeInfo& t = typeNamed(name, true);
        if (!t.creatable || !t.addTo) throw AgentError(t.name + " can't be added in the editor" + (t.codeOnly.empty() ? "" : ": " + t.codeOnly));
        return t;
    }
    static bool flag(const Json& v, const char* what)
    {
        if (!v.is_boolean()) throw AgentError(std::string(what) + " has to be true or false");
        return v.get<bool>();
    }
    static glm::vec3 scaleOf(const Json& v) { return v.is_number() ? glm::vec3(v.get<float>()) : agentVec3(v, "scale"); }

    /// A component's field, class's field or component: "Type#1.field", "Type".
    struct Target {
        const TypeInfo* type;
        void* on;
        Component* component;
        std::string field;
    };
    static Target target(GameObject& o, const std::string& name)
    {
        const size_t dot = name.find('.');
        std::string type = name.substr(0, dot);
        const std::string field = dot == std::string::npos ? std::string() : name.substr(dot + 1);
        int nth = 0;
        if (const size_t at = type.find('#'); at != std::string::npos) {
            nth = std::atoi(type.c_str() + at + 1);
            type.resize(at);
        }
        const TypeInfo* own = typeOf(o);
        if (own && own->name == type) return {own, &o, nullptr, field};
        std::string has;
        for (const auto& c : o.components()) {
            const TypeInfo* t = c->isRemoved() ? nullptr : ve::TypeRegistry::get().of(*c);
            if (!t) continue;
            if (t->name == type && nth-- == 0) return {t, c.get(), c.get(), field};
            has += ", " + t->name;
        }
        if (own && dot == std::string::npos && own->field(name)) return {own, &o, nullptr, name};
        throw AgentError("\"" + o.name() + "\" has no " + type + ". It is a " + typeName(o) + (has.empty() ? " without components" : " with " + has.substr(2)));
    }

    /// One change of an object, inside this undo step.
    template <class F>
    void change(GameObject& o, bool moved, F&& f)
    {
        m_ed.select(&o);
        m_ed.beginChange();
        try {
            f();
        } catch (...) {
            m_ed.endChange("Edit", moved);
            throw;
        }
        m_ed.endChange("Edit", moved);
    }

    void setFields(GameObject& o, const Json& fields)
    {
        if (!fields.is_object()) throw AgentError("fields has to be an object: {\"Type.field\": value}");
        // Everything is looked at before anything changes: an onChanged may make components again.
        std::vector<std::pair<std::string, Json>> values;
        for (const auto& [key, value] : fields.items()) {
            const Target t = target(o, key);
            if (value.is_object() && t.field.empty()) {
                for (const auto& [name, v] : value.items()) values.emplace_back(key + "." + name, checked(*t.type, fieldNamed(*t.type, name), t.on, v));
                continue;
            }
            if (t.field.empty()) throw AgentError("\"" + key + "\" is a type: give \"" + key + ".field\"");
            values.emplace_back(key, checked(*t.type, fieldNamed(*t.type, t.field), t.on, value));
        }
        std::set<std::string> done;
        for (const auto& [key, value] : values) {
            const Target t = target(o, key);
            t.type->field(t.field)->set(t.on, value);
        }
        for (const auto& [key, value] : values) {
            const std::string of = key.substr(0, key.find('.'));
            if (!done.insert(of).second) continue;
            const Target t = target(o, key);
            if (t.type->onChanged) o.scene().guardHook(&o, "onChanged", [&] { t.type->onChanged(t.on); });
        }
    }

    void setTransform(GameObject& o, const Json& op)
    {
        const bool world = op.contains("world") && flag(op["world"], "world");
        ve::Transform& t = o.transform();
        if (op.contains("scale")) t.setLocalScale(scaleOf(op["scale"]));
        if (op.contains("rotation")) {
            const glm::quat q(glm::radians(agentVec3(op["rotation"], "rotation")));
            world ? t.setRotation(q) : t.setLocalRotation(q);
        }
        if (op.contains("position")) {
            const glm::vec3 p = agentVec3(op["position"], "position");
            world ? t.setPosition(p) : t.setLocalPosition(p);
        }
    }
    static bool hasTransform(const Json& op) { return op.contains("position") || op.contains("rotation") || op.contains("scale"); }

    static Json about(const GameObject& o) { return {{"id", agentId(o)}, {"name", o.name()}}; }

    std::string prefabPath(const std::string& given)
    {
        std::string path = agentPathIn(m_shell.session().project().assets(), given);
        if (fs::path(path).extension() != ".prefab") path += ".prefab";
        return path;
    }
    GameObject& instance(const Json& op)
    {
        GameObject* root = ve::prefab::instanceRootOf(needed(op));
        if (!root) throw AgentError("It isn't an instance of a prefab");
        return *root;
    }

    Json one(const Json& op)
    {
        if (!op.is_object()) throw AgentError("An operation is an object with \"op\"");
        const std::string what = text(op, "op");
        ve::Scene& scene = m_shell.engine().scene();
        if (what == "create") {
            const Json j = objectJson(op, true);
            GameObject* parent = op.contains("parent") && !op["parent"].is_null() ? &saved(op["parent"]) : nullptr;
            Json placed = j;
            if (!parent && !op.contains("position")) placed["position"] = agentJson(m_ed.placePoint());
            GameObject* o = m_ed.createObject(placed, parent, "Create");
            if (parent && op.contains("world") && flag(op["world"], "world")) change(*o, true, [&] { setTransform(*o, op); });
            return about(*o);
        }
        if (what == "place") {
            only(op, {"asset", "position", "rotation", "scale", "world", "name", "parent"});
            const std::string path = agentPathIn(m_shell.session().project().assets(), text(op, "asset"));
            std::error_code ec;
            if (!fs::exists(m_shell.session().project().assets() / QString::fromStdString(path).toStdWString(), ec)) throw AgentError("There is no asset " + path);
            GameObject* o = m_ed.placeAsset(path, op.contains("position") ? agentVec3(op["position"], "position") : m_ed.placePoint());
            if (!o) throw AgentError(path + " can't be placed: only models, prefabs, sounds and images can");
            const uint64_t id = o->id();
            if (op.contains("parent") && !op["parent"].is_null()) m_ed.moveUnder({id}, &saved(op["parent"]));
            if (hasTransform(op) || op.contains("name"))
                change(*o, true, [&] {
                    setTransform(*o, op);
                    if (op.contains("name")) o->setName(text(op, "name"));
                });
            return about(*o);
        }
        if (what == "preset") {
            only(op, {"name", "position"});
            GameObject* o = m_ed.createPreset(text(op, "name"));
            if (!o) {
                std::string names;
                for (const ve::CreatePreset& p : ve::Editor::createPresets()) names += (names.empty() ? "" : ", ") + p.name;
                throw AgentError("There is no preset \"" + text(op, "name") + "\", but " + names);
            }
            if (op.contains("position")) change(*o, true, [&] { setTransform(*o, op); });
            return about(*o);
        }
        if (what == "set") {
            only(op, {"object", "name", "tag", "active", "position", "rotation", "scale", "world", "fields", "enabled"});
            GameObject& o = needed(op);
            change(o, hasTransform(op), [&] {
                if (op.contains("name")) o.setName(text(op, "name"));
                if (op.contains("tag")) o.tag = text(op, "tag");
                if (op.contains("active")) o.setActive(flag(op["active"], "active"));
                setTransform(o, op);
                if (op.contains("fields")) setFields(o, op["fields"]);
                if (op.contains("enabled")) {
                    if (!op["enabled"].is_object()) throw AgentError("enabled has to be {\"Type\": true or false}");
                    for (const auto& [name, on] : op["enabled"].items()) {
                        Component* c = target(o, name).component;
                        if (!c) throw AgentError("\"" + name + "\" isn't a component of it");
                        c->enabled = flag(on, "enabled");
                        if (auto* r = dynamic_cast<ve::MeshRenderer*>(c)) r->refresh();
                    }
                }
            });
            return about(o);
        }
        if (what == "add_component") {
            only(op, {"object", "type", "fields"});
            GameObject& o = needed(op);
            const std::string typeName = text(op, "type");
            const TypeInfo& type = component(typeName);
            const Json fields = op.contains("fields") ? fieldsJson(type, op["fields"]) : Json::object();
            m_ed.select(&o);
            const auto count = [&] { return std::count_if(o.components().begin(), o.components().end(), [&](const auto& c) { return !c->isRemoved() && ve::TypeRegistry::get().of(*c) == &type; }); };
            const auto before = count();
            m_ed.addComponent(type);
            if (count() == before) throw AgentError(type.name + " couldn't be added");
            if (!fields.empty()) {
                Json named = Json::object();
                for (const auto& [name, value] : fields.items()) named[type.name + "#" + std::to_string(before) + "." + name] = value;
                change(o, false, [&] { setFields(o, named); });
            }
            return about(o);
        }
        if (what == "remove_component") {
            only(op, {"object", "component"});
            GameObject& o = needed(op);
            Component* c = target(o, text(op, "component")).component;
            if (!c) throw AgentError("That is the object's class, not a component");
            change(o, false, [&] { o.removeComponent(c); });
            return about(o);
        }
        if (what == "delete") {
            only(op, {"object", "objects"});
            Json gone = Json::array();
            std::vector<uint64_t> ids;
            for (const GameObject* o : objects(op)) ids.push_back(o->id());
            for (const uint64_t id : ids)
                if (GameObject* o = scene.findById(id)) { // (else it went with its parent)
                    gone.push_back(o->name());
                    m_ed.deleteObject(*o);
                }
            return {{"deleted", std::move(gone)}};
        }
        if (what == "duplicate") {
            only(op, {"object", "objects", "offset"});
            m_ed.selectMany(objects(op));
            const auto copies = m_ed.duplicateSelection();
            if (copies.empty()) throw AgentError("It couldn't be duplicated");
            if (op.contains("offset")) m_ed.transformSelection(agentVec3(op["offset"], "offset"));
            Json r = about(*copies.front());
            for (const GameObject* c : copies) r["ids"].push_back(agentId(*c));
            return r;
        }
        if (what == "group") {
            only(op, {"object", "objects", "name"});
            m_ed.selectMany(objects(op));
            GameObject* group = m_ed.groupSelection(op.contains("name") ? text(op, "name") : "Group");
            if (!group) throw AgentError("They couldn't be grouped");
            return about(*group);
        }
        if (what == "parent") {
            only(op, {"object", "objects", "parent"});
            std::vector<uint64_t> ids;
            const auto moved = objects(op);
            for (const GameObject* o : moved) ids.push_back(o->id());
            if (!op.contains("parent")) throw AgentError("It needs \"parent\" (null: the top level)");
            GameObject* parent = op["parent"].is_null() ? nullptr : &saved(op["parent"]);
            for (const GameObject* p = parent; p; p = parentOf(*p))
                if (std::find(moved.begin(), moved.end(), p) != moved.end()) throw AgentError("\"" + parent->name() + "\" is inside of what is moved");
            m_ed.moveUnder(ids, parent);
            return about(*moved.front());
        }
        if (what == "transform") {
            only(op, {"object", "objects", "move", "rotate", "scale"});
            const auto all = objects(op);
            m_ed.selectMany(all);
            m_ed.transformSelection(op.contains("move") ? agentVec3(op["move"], "move") : glm::vec3(0.0f),
                                    op.contains("rotate") ? glm::quat(glm::radians(agentVec3(op["rotate"], "rotate"))) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
                                    op.contains("scale") ? scaleOf(op["scale"]) : glm::vec3(1.0f));
            return about(*all.front());
        }
        if (what == "save_prefab") {
            only(op, {"object", "path"});
            GameObject& o = needed(op);
            const uint64_t id = o.id();
            const std::string path = prefabPath(op.contains("path") ? text(op, "path") : ve::Editor::prefabPathFor(o));
            if (ve::prefab::isGenerated(path)) throw AgentError(path + " is made by a tool: it can't be saved over");
            if (!m_ed.savePrefab(o, path)) throw AgentError("Can't write " + path);
            m_wrote = path;
            GameObject* now = scene.findById(id);
            Json r = now ? about(*now) : Json::object();
            r["prefab"] = path;
            return r;
        }
        if (what == "apply_prefab" || what == "revert_prefab" || what == "unpack_prefab") {
            only(op, {"object"});
            GameObject& root = instance(op);
            const uint64_t id = root.id();
            const std::string path = root.getComponent<ve::PrefabInstance>()->prefab;
            if (what == "apply_prefab" && ve::prefab::isGenerated(path)) throw AgentError(path + " is made by a tool: changes to it can't be applied");
            if (what == "apply_prefab") {
                agentPathIn(m_shell.session().project().assets(), path); // (a field can say anything)
                m_ed.applyPrefab(root);
                m_wrote = path;
            } else what == "revert_prefab" ? m_ed.revertPrefab(root) : m_ed.unpackPrefab(root);
            GameObject* now = scene.findById(id);
            return now ? about(*now) : Json{{"done", true}};
        }
        if (what == "keep") {
            only(op, {"object"});
            if (!op.contains("object")) throw AgentError("It needs \"object\"");
            GameObject& o = object(op["object"]);
            m_ed.makePersistent(o);
            return about(o);
        }
        throw AgentError("There is no operation \"" + what + "\"");
    }

    Shell& m_shell;
    ve::Editor& m_ed;
    std::map<std::string, std::string> m_names; ///< "as"
    std::vector<std::string> m_warnings;
    std::string m_wrote;
};

void needsEditing(Shell& shell)
{
    if (shell.engine().loading()) throw AgentError("A scene is loading: wait until loaded");
    if (shell.editor().mode() != Mode::Edit) throw AgentError("The game is playing: stop it first (play, action stop)");
    if (shell.editor().changing()) throw AgentError("The user is changing something this moment: try again");
}

/// Whether a ray meets a box, and where.
std::optional<float> rayBox(const glm::vec3& o, const glm::vec3& d, const ve::AABB& b)
{
    float from = 0.0f, to = 1e30f;
    for (int i = 0; i < 3; ++i) {
        if (std::abs(d[i]) < 1e-9f) {
            if (o[i] < b.min[i] || o[i] > b.max[i]) return std::nullopt;
            continue;
        }
        float a = (b.min[i] - o[i]) / d[i], c = (b.max[i] - o[i]) / d[i];
        if (a > c) std::swap(a, c);
        from = std::max(from, a);
        to = std::min(to, c);
    }
    return from <= to ? std::optional(from) : std::nullopt;
}

Json castRay(Shell& shell, const glm::vec3& from, glm::vec3 direction, float distance)
{
    if (glm::length(direction) < 1e-6f) throw AgentError("A ray needs a direction");
    direction = glm::normalize(direction);
    if (shell.editor().mode() == Mode::Play) {
        const auto hit = shell.engine().physics().raycast(from, direction, distance, nullptr, true);
        if (!hit) return nullptr;
        Json j{{"point", agentJson(hit->point)}, {"normal", agentJson(hit->normal)}, {"distance", hit->distance}};
        if (hit->gameObject) j["object"] = {{"id", agentId(*hit->gameObject)}, {"name", hit->gameObject->name()}};
        return j;
    }
    // While editing nothing is simulated: the ground, and the boxes around meshes.
    Json best;
    float nearest = distance;
    if (const ve::Terrain* ground = ve::Terrain::find(shell.engine().scene())) {
        const auto below = [&](float t) {
            const glm::vec3 p = from + direction * t;
            return ground->inBounds(p.x, p.z) && p.y < ground->height(p.x, p.z);
        };
        for (float t = 0.0f, before = 0.0f; t < distance; before = t, t += std::max(0.25f, t * 0.005f)) {
            if (!below(t)) continue;
            float low = before, high = t;
            for (int i = 0; i < 20; ++i) (below((low + high) * 0.5f) ? high : low) = (low + high) * 0.5f;
            nearest = high;
            best = {{"point", agentJson(from + direction * high)}, {"distance", high}, {"object", {{"id", agentId(*ground)}, {"name", ground->name()}}}};
            break;
        }
    }
    everyObject(shell, [&](GameObject& o) {
        const auto* r = o.getComponent<ve::MeshRenderer>();
        if (!r || !r->mesh || !o.activeInHierarchy() || dynamic_cast<ve::Terrain*>(&o)) return;
        const ve::AABB box = r->mesh->bounds().transformed(o.transform().worldMatrix());
        const auto t = box.valid() ? rayBox(from, direction, box) : std::nullopt;
        if (!t || *t > nearest || *t <= 0.0f) return; // (0: it starts inside, as in a sky or a room)
        nearest = *t;
        best = {{"point", agentJson(from + direction * *t)}, {"distance", *t}, {"object", {{"id", agentId(o)}, {"name", o.name()}}}, {"about", "the box around its mesh"}};
    });
    return best;
}

} // namespace

GameObject& agentObject(Shell& shell, const std::string& reference)
{
    ve::Scene& scene = shell.engine().scene();
    if (reference.size() == 16 && reference.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos)
        if (GameObject* o = scene.findById(ve::SceneSerializer::idFromString(reference))) return *o;
    std::vector<GameObject*> named, pathed;
    everyObject(shell, [&](GameObject& o) {
        if (o.name() == reference) named.push_back(&o);
        else if (reference.find('/') != std::string::npos) {
            const std::string path = pathOf(o);
            if (path == reference || (path.size() > reference.size() && path.ends_with("/" + reference))) pathed.push_back(&o);
        }
    });
    if (named.empty()) named = std::move(pathed);
    // (What is in the scene file goes before what the code made.)
    if (named.size() > 1 && std::count_if(named.begin(), named.end(), [](GameObject* o) { return o->persistent; }) == 1) std::erase_if(named, [](GameObject* o) { return !o->persistent; });
    if (named.size() == 1) return *named.front();
    if (named.empty()) throw AgentError("There is no object \"" + reference + "\" in the scene");
    std::string ids;
    for (size_t i = 0; i < std::min<size_t>(named.size(), 5); ++i) ids += "\n" + agentId(*named[i]) + "  " + pathOf(*named[i]);
    throw AgentError(std::to_string(named.size()) + " objects are called \"" + reference + "\": use an id." + ids);
}

glm::vec3 agentPlace(Shell& shell, const Json& value, const char* what)
{
    if (!value.is_string()) return agentVec3(value, what);
    GameObject& o = agentObject(shell, value.get<std::string>());
    ve::AABB b;
    return ve::editor_internal::subtreeBounds(o, b) ? b.center() : o.transform().position();
}

Json agentSummary(const GameObject& o, int childrenBelow, bool code)
{
    Json j{{"id", agentId(o)}, {"name", o.name()}, {"position", agentJson(o.transform().position())}};
    if (const std::string type = typeName(o); type != "GameObject") j["type"] = type;
    for (const auto& c : o.components())
        if (const TypeInfo* t = c->isRemoved() ? nullptr : ve::TypeRegistry::get().of(*c)) j["components"].push_back(t->name);
    if (!o.activeSelf()) j["active"] = false;
    if (!o.persistent) j["madeByCode"] = true;
    size_t hidden = 0;
    for (const ve::Transform* t : o.transform().children()) {
        const GameObject& child = t->gameObject();
        if (child.isDestroyed() || child.hideInHierarchy || (!code && !child.persistent)) continue;
        if (childrenBelow > 0) j["children"].push_back(agentSummary(child, childrenBelow - 1, code));
        else ++hidden;
    }
    if (hidden) j["children"] = hidden;
    return j;
}

void addAgentScene(AgentServer& server, Shell& shell)
{
    server.handle("types", [&shell](AgentCall& call) -> AgentAnswer {
        const auto names = call.get<std::vector<std::string>>("names");
        const std::string search = call.get<std::string>("search");
        auto& registry = ve::TypeRegistry::get();
        if (!names.empty()) {
            GameObject* of = call.has("object") ? &agentObject(shell, call.get<std::string>("object")) : nullptr;
            Json out = Json::array();
            for (const std::string& name : names) {
                const TypeInfo* t = registry.find(name);
                if (!t) throw AgentError("There is no type \"" + name + "\"." + typesLike(name));
                Json j{{"name", t->name}, {"is", t->base != std::type_index(typeid(void)) ? "part" : t->isData ? "data" : t->isComponent ? "component" : "object class"}, {"category", t->category}};
                if (!t->creatable) j["creatable"] = false;
                if (!t->codeOnly.empty()) j["instead"] = t->codeOnly;
                if (t->module) j["project"] = true;
                const void* on = nullptr;
                if (of && typeOf(*of) == t) on = of;
                if (of)
                    for (const auto& c : of->components())
                        if (!on && !c->isRemoved() && registry.of(*c) == t) on = c.get();
                j["fields"] = Json::array();
                for (const FieldInfo& f : t->fields)
                    if (!f.hidden) j["fields"].push_back(agentField(f, on, true));
                out.push_back(std::move(j));
            }
            return AgentResult{{{"types", std::move(out)}}};
        }
        Json classes = Json::object(), components = Json::object(), parts = Json::object();
        for (Json* list : {&classes, &components, &parts})
            for (const TypeInfo* t : list == &parts ? registry.allKinds() : registry.all(list == &components)) {
                if (list != &parts && !t->creatable) continue;
                std::string text = t->name;
                for (const FieldInfo& f : t->fields) text += " " + f.name;
                if (search.empty() || agentMatches(search, text)) (*list)[t->category].push_back(t->module ? t->name + " (project)" : t->name);
            }
        Json presets = Json::array();
        for (const ve::CreatePreset& p : ve::Editor::createPresets())
            if (search.empty() || agentMatches(search, p.name + " " + p.tip)) presets.push_back({{"name", p.name}, {"about", p.tip}});
        return AgentResult{{{"objectClasses", std::move(classes)}, {"components", std::move(components)}, {"parts", std::move(parts)}, {"presets", std::move(presets)}}};
    });

    server.handle("scene_read", [&shell](AgentCall& call) -> AgentAnswer {
        const bool code = call.get<bool>("code", false);
        const std::string search = call.get<std::string>("search");
        const int depth = std::clamp(call.get<int>("depth", 1), 0, 50);
        const size_t offset = size_t(std::max(call.get<int>("offset", 0), 0)), limit = size_t(std::clamp(call.get<int>("limit", 200), 1, 2000));
        GameObject* root = call.has("root") ? &agentObject(shell, call.get<std::string>("root")) : nullptr;
        const bool list = !search.empty() || call.has("near");
        std::vector<GameObject*> found;
        everyObject(shell, [&](GameObject& o) {
            if (!code && !o.persistent) return;
            if (!list) {
                if (root ? &o == root : !parentOf(o)) found.push_back(&o);
                return;
            }
            bool under = !root;
            for (const GameObject* p = &o; p && !under; p = parentOf(*p)) under = p == root;
            if (under && (search.empty() || matches(search, o))) found.push_back(&o);
        });
        if (call.has("near")) {
            const glm::vec3 at = agentVec3(call.arguments["near"], "near");
            const float radius = call.get<float>("radius", 50.0f);
            const auto distance = [&](const GameObject* o) { return glm::distance(o->transform().position(), at); };
            std::erase_if(found, [&](const GameObject* o) { return distance(o) > radius; });
            std::stable_sort(found.begin(), found.end(), [&](const GameObject* a, const GameObject* b) { return distance(a) < distance(b); });
        }
        Json objects = Json::array();
        for (size_t i = offset; i < std::min(found.size(), offset + limit); ++i) {
            Json j = agentSummary(*found[i], list ? 0 : depth, code);
            if (list && parentOf(*found[i])) j["path"] = pathOf(*found[i]);
            objects.push_back(std::move(j));
        }
        Json out{{"scene", shell.editor().scenePath()}, {"found", found.size()}, {"objects", std::move(objects)}};
        if (offset + limit < found.size()) out["nextOffset"] = offset + limit;
        return AgentResult{std::move(out)};
    });

    server.handle("object_read", [&shell](AgentCall& call) -> AgentAnswer {
        const auto fields = call.get<std::vector<std::string>>("fields");
        Json objects = Json::array();
        for (const std::string& name : call.get<std::vector<std::string>>("objects")) objects.push_back(readObject(agentObject(shell, name), fields));
        return AgentResult{{{"objects", std::move(objects)}}};
    });

    server.handle("scene_edit", [&shell](AgentCall& call) -> AgentAnswer {
        needsEditing(shell);
        const Json operations = call.get<Json>("operations", Json::array());
        if (!operations.is_array() || operations.empty()) throw AgentError("operations has to be a list with at least one operation");
        std::string label = call.get<std::string>("label");
        if (label.empty()) label = operations.size() == 1 && operations[0].is_object() && operations[0].contains("op") ? "Agent: " + operations[0]["op"].get<std::string>() : "Agent: " + std::to_string(operations.size()) + " changes";
        return SceneEdit(shell).run(operations, label);
    });

    server.handle("undo", [&shell](AgentCall& call) -> AgentAnswer {
        needsEditing(shell);
        ve::Editor& ed = shell.editor();
        const bool redo = call.get<bool>("redo", false);
        Json done = Json::array();
        for (int i = std::clamp(call.get<int>("steps", 1), 1, 200); i > 0; --i) {
            const std::string label = redo ? ed.redoLabel() : ed.undoLabel();
            if (label.empty()) break;
            redo ? ed.redo() : ed.undo();
            done.push_back(label);
        }
        if (done.empty()) throw AgentError(redo ? "There is nothing to redo" : "There is nothing to undo");
        return AgentResult{{{redo ? "redone" : "undone", std::move(done)}, {"nextUndo", ed.undoLabel()}, {"nextRedo", ed.redoLabel()}}};
    });

    server.handle("scene_file", [&shell](AgentCall& call) -> AgentAnswer {
        needsEditing(shell);
        ve::Editor& ed = shell.editor();
        const fs::path assets = shell.session().project().assets();
        const std::string action = call.get<std::string>("action"), unsaved = call.get<std::string>("unsaved");
        std::string path = call.has("path") ? agentPathIn(assets, call.get<std::string>("path")) : std::string();
        if (!path.empty() && (path.rfind("scenes/", 0) != 0 || !path.ends_with(".json"))) throw AgentError("Scenes are .json files in the assets' scenes folder: scenes/name.json");
        if (action == "save") {
            if (path.empty()) path = ed.scenePath();
            if (path.empty()) throw AgentError("The scene has no file yet: give a path, \"scenes/name.json\"");
            std::error_code ec;
            if (path != ed.scenePath() && fs::exists(assets / QString::fromStdString(path).toStdWString(), ec) && !call.get<bool>("overwrite", false)) throw AgentError("There is another scene in " + path + ": overwrite replaces it");
            if (!ed.saveScene(path)) throw AgentError("The scene couldn't be saved. " + ed.status());
            return AgentResult{{{"saved", ed.scenePath()}}};
        }
        if (action != "open" && action != "new") throw AgentError("action has to be open, save or new");
        std::error_code ec;
        if (action == "open" && (path.empty() || !fs::exists(assets / QString::fromStdString(path).toStdWString(), ec))) throw AgentError("There is no scene \"" + path + "\". asset_list with type Scenes lists them");
        if (ed.unsavedChanges()) {
            if (unsaved.empty()) throw AgentError("The open scene has unsaved changes: say with unsaved whether to save or discard them");
            if (unsaved == "save" && (ed.scenePath().empty() || !ed.saveScene(ed.scenePath()))) throw AgentError("The open scene couldn't be saved" + std::string(ed.scenePath().empty() ? ": it has no file yet, save it with a path first" : ". " + ed.status()));
        }
        if (action == "new") {
            ed.newScene();
            return AgentResult{{{"scene", ""}, {"about", "A new scene, without a file until it is saved"}}};
        }
        ed.openScene(path);
        call.step = [&shell, path, frames = 0]() mutable -> AgentAnswer {
            if (shell.engine().loading() || ++frames < 3) return std::nullopt;
            if (shell.editor().scenePath() != path) throw AgentError(path + " couldn't be opened. " + shell.editor().status());
            size_t objects = 0;
            everyObject(shell, [&](GameObject& o) { objects += o.persistent; });
            return AgentResult{{{"scene", path}, {"objects", objects}}};
        };
        return std::nullopt;
    });

    server.handle("select", [&shell](AgentCall& call) -> AgentAnswer {
        ve::Editor& ed = shell.editor();
        if (call.has("asset")) {
            const std::string path = agentPathIn(shell.session().project().assets(), call.get<std::string>("asset"));
            ed.browseTo(path);
            if (!call.has("objects")) return AgentResult{{{"asset", path}}};
        }
        std::vector<GameObject*> objects;
        for (const std::string& name : call.get<std::vector<std::string>>("objects")) objects.push_back(&agentObject(shell, name));
        ed.selectMany(objects);
        if (call.get<bool>("frame", false)) ed.frameSelection();
        Json names = Json::array();
        for (const GameObject* o : ed.selection()) names.push_back({{"id", agentId(*o)}, {"name", o->name()}});
        return AgentResult{{{"selected", std::move(names)}}};
    });

    server.handle("scene_query", [&shell](AgentCall& call) -> AgentAnswer {
        Json out = Json::object();
        const ve::Terrain* ground = ve::Terrain::find(shell.engine().scene());
        for (const Json& p : call.get<Json>("ground", Json::array())) {
            const glm::vec2 at = agentVec2(p, "ground");
            if (!ground) throw AgentError("The scene has no terrain: use rays");
            out["ground"].push_back(ground->inBounds(at.x, at.y) ? Json(ground->height(at.x, at.y)) : Json());
        }
        for (const Json& r : call.get<Json>("rays", Json::array())) {
            if (!r.is_object() || !r.contains("from") || !r.contains("direction")) throw AgentError("A ray is {from, direction, distance}");
            out["rays"].push_back(castRay(shell, agentVec3(r["from"], "from"), agentVec3(r["direction"], "direction"), std::clamp(r.value("distance", 1000.0f), 0.01f, 20000.0f)));
        }
        if (!call.has("pixel")) return AgentResult{std::move(out)};
        const glm::vec2 at = agentVec2(call.arguments["pixel"], "pixel");
        if (at.x < 0.0f || at.y < 0.0f || at.x > 1.0f || at.y > 1.0f) throw AgentError("pixel is a part of the picture: 0 to 1 across and down");
        needsEditing(shell);
        const VkExtent2D size = shell.engine().window().drawableSize();
        const glm::vec2 pixel = at * glm::vec2(float(size.width) - 1.0f, float(size.height) - 1.0f);
        out["pixel"] = {{"ground", agentJson(shell.editor().pointUnder(pixel))}};
        auto hit = std::make_shared<std::optional<uint64_t>>();
        shell.editor().pickObject(glm::ivec2(pixel), [hit](GameObject* o) { *hit = o ? o->id() : 0; });
        call.step = [&shell, hit, out, frames = 0]() mutable -> AgentAnswer {
            if (!*hit && ++frames < 120) return std::nullopt;
            GameObject* o = *hit && **hit ? shell.engine().scene().findById(**hit) : nullptr;
            out["pixel"]["object"] = o ? Json{{"id", agentId(*o)}, {"name", o->name()}} : Json();
            return AgentResult{std::move(out)};
        };
        return std::nullopt;
    });

    server.handle("terrain_edit", [&shell](AgentCall& call) -> AgentAnswer {
        needsEditing(shell);
        ve::Editor& ed = shell.editor();
        ve::Terrain* terrain = call.has("terrain") ? dynamic_cast<ve::Terrain*>(&agentObject(shell, call.get<std::string>("terrain"))) : ve::Terrain::find(shell.engine().scene());
        if (!terrain) throw AgentError(call.has("terrain") ? "That object isn't a terrain" : "The scene has no terrain. scene_edit creates one: {op: create, type: Terrain}");
        struct Stroke {
            std::string mode, plant;
            ve::Terrain::Brush brush;
            std::vector<glm::vec2> path;
            float seconds;
        };
        std::vector<Stroke> strokes;
        double work = 0.0;
        for (const Json& s : call.get<Json>("strokes", Json::array())) {
            if (!s.is_object()) throw AgentError("A stroke is an object");
            AgentCall a; // (its checked reading of values)
            a.arguments = s;
            for (const auto& [key, value] : s.items())
                if (!std::set<std::string>{"mode", "path", "radius", "strength", "seconds", "height", "biome", "plant"}.contains(key)) throw AgentError("A stroke has no \"" + key + "\"");
            Stroke stroke{a.get<std::string>("mode"), a.get<std::string>("plant"), {}, {}, std::clamp(a.get<float>("seconds", 1.0f), 0.0f, 60.0f)};
            static const std::map<std::string, ve::Terrain::Brush::Mode> kModes{{"raise", ve::Terrain::Brush::Mode::Raise}, {"lower", ve::Terrain::Brush::Mode::Lower}, {"smooth", ve::Terrain::Brush::Mode::Smooth},
                                                                               {"flatten", ve::Terrain::Brush::Mode::Flatten}, {"paint", ve::Terrain::Brush::Mode::Paint}};
            const auto mode = kModes.find(stroke.mode);
            if (mode == kModes.end() && stroke.mode != "place" && stroke.mode != "erase") throw AgentError("mode has to be raise, lower, smooth, flatten, paint, place or erase");
            if (mode != kModes.end()) stroke.brush.mode = mode->second;
            stroke.brush.radius = std::clamp(a.get<float>("radius", 6.0f), 0.1f, 2000.0f);
            stroke.brush.strength = std::clamp(a.get<float>("strength", 0.5f), 0.0f, 1.0f);
            for (const Json& p : a.get<Json>("path", Json::array())) {
                stroke.path.push_back(agentVec2(p, "path"));
                if (!terrain->inBounds(stroke.path.back().x, stroke.path.back().y)) throw AgentError("The place " + p.dump() + " isn't on the terrain");
                if (stroke.path.size() > 1) work += double(glm::distance(stroke.path.back(), stroke.path[stroke.path.size() - 2]) / (stroke.brush.radius * 0.25f)) * double(stroke.seconds) * 2.5 * double(stroke.brush.radius * stroke.brush.radius);
            }
            if (stroke.path.empty()) throw AgentError("A stroke needs a path of at least one place [x, z]");
            work += double(stroke.seconds) * 10.0 * double(stroke.brush.radius * stroke.brush.radius);
            if (stroke.mode == "flatten") {
                if (!a.has("height")) throw AgentError("flatten needs a height");
                stroke.brush.height = a.get<float>("height");
            }
            if (stroke.mode == "paint") {
                const auto biome = std::find_if(terrain->biomes.begin(), terrain->biomes.end(), [&](const auto& b) { return b.name == a.get<std::string>("biome"); });
                stroke.brush.biome = biome == terrain->biomes.end() ? -1 : int(biome - terrain->biomes.begin());
                if (stroke.brush.biome < 0) {
                    std::string names;
                    for (const auto& b : terrain->biomes) names += (names.empty() ? "" : ", ") + b.name;
                    throw AgentError("The terrain has no biome \"" + a.get<std::string>("biome") + "\", but " + names);
                }
            }
            strokes.push_back(std::move(stroke));
        }
        if (strokes.empty()) throw AgentError("There are no strokes");
        if (work > 4e8) throw AgentError("That is more brushing than the editor can do at once: use fewer or shorter strokes, less seconds, or several calls");
        Json plants = Json::array();
        const uint64_t id = terrain->id();
        ed.beginGroup();
        try {
            for (const Stroke& s : strokes) {
                if (s.mode == "place") {
                    const size_t n = ed.placePlants(*terrain, s.plant, s.path);
                    if (n == 0) throw AgentError("The terrain grows no plant \"" + s.plant + "\"");
                    plants.push_back(n);
                } else if (s.mode == "erase") plants.push_back(ed.erasePlants(*terrain, s.plant, s.path, s.brush.radius));
                else ed.brushTerrain(*terrain, s.brush, s.path, s.seconds);
            }
        } catch (...) {
            ed.cancelGroup();
            throw;
        }
        ed.endGroup("Agent: shape terrain");
        Json out{{"done", strokes.size()}, {"terrain", ve::SceneSerializer::idToString(id)}};
        if (!plants.empty()) out["plants"] = std::move(plants);
        // (The ground's new shape is there some frames later.)
        call.step = [&shell, out, id, path = strokes.back().path.back(), frames = 0]() mutable -> AgentAnswer {
            if (++frames < 10) return std::nullopt;
            if (const auto* t = dynamic_cast<ve::Terrain*>(shell.engine().scene().findById(id))) out["heightAtEnd"] = t->height(path.x, path.y);
            return AgentResult{std::move(out)};
        };
        return std::nullopt;
    });
}

} // namespace veditor
