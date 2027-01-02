#include "EffectDocument.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/core/Log.hpp>
#include <ve/core/Window.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <vfx/Effect.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace veditor {

using ve::DataAssets;
using ve::FieldInfo;
using ve::FieldKind;
using ve::Json;
using ve::TypeInfo;
using ve::TypeRegistry;

namespace {

constexpr size_t kUndoSteps = 200;
const Json kNone = Json::object(), kNoList = Json::array();

const Json& member(const Json& j, const char* name, const Json& otherwise)
{
    const auto at = j.is_object() ? j.find(name) : j.end();
    return j.is_object() && at != j.end() ? *at : otherwise;
}

std::string text(const Json& j, const char* name)
{
    const Json& v = member(j, name, kNone);
    return v.is_string() ? v.get<std::string>() : std::string();
}

/// A list in the file, made if it isn't there.
Json& list(Json& j, const char* name)
{
    Json& l = j[name];
    if (!l.is_array()) l = Json::array();
    return l;
}

bool multiplies(const FieldInfo& f)
{
    if (f.hidden || f.readOnly) return false;
    switch (f.kind) {
    case FieldKind::Int:
    case FieldKind::Float:
    case FieldKind::Vec2:
    case FieldKind::Vec3:
    case FieldKind::Curve:
    case FieldKind::Gradient: return true;
    default: return false;
    }
}

} // namespace

void EffectDocument::open(const std::string& path)
{
    m_path = path;
    m_undo.clear();
    m_redo.clear();
    m_running.clear();
    m_json = nullptr;
    m_selected = -1;
    ++m_version;
    if (path.empty()) return;
    m_json = DataAssets::get(path);
    m_seen = DataAssets::generation();
    if (layers() > 0) m_selected = 0;
}

bool EffectDocument::refresh()
{
    if (m_path.empty() || DataAssets::generation() == m_seen) return false;
    m_seen = DataAssets::generation();
    const auto now = DataAssets::get(m_path);
    if (now == m_json) return false;
    m_json = now;
    m_undo.clear(); // (the steps before would bring back what was dropped)
    m_redo.clear();
    m_running.clear();
    m_selected = std::min(m_selected, layers() - 1);
    ++m_version;
    return true;
}

void EffectDocument::hand()
{
    DataAssets::set(m_path, *m_json);
    m_json = DataAssets::get(m_path);
    m_seen = DataAssets::generation();
    m_selected = std::clamp(m_selected, -1, layers() - 1);
    ++m_version;
}

void EffectDocument::change(const std::string& what, const std::function<void(Json&)>& fn)
{
    if (!m_json) return;
    Json now = m_json->is_object() ? *m_json : Json::object();
    const int selected = m_selected;
    fn(now);
    if (now == *m_json) return;
    if (what.empty() || what != m_running) {
        m_undo.push_back({*m_json, selected});
        if (m_undo.size() > kUndoSteps) m_undo.erase(m_undo.begin());
    }
    m_running = what;
    m_redo.clear();
    m_json = std::make_shared<const Json>(std::move(now));
    hand();
}

void EffectDocument::undo()
{
    if (m_undo.empty()) return;
    m_redo.push_back({*m_json, m_selected});
    m_json = std::make_shared<const Json>(std::move(m_undo.back().json));
    m_selected = m_undo.back().selected;
    m_undo.pop_back();
    m_running.clear();
    hand();
}

void EffectDocument::redo()
{
    if (m_redo.empty()) return;
    m_undo.push_back({*m_json, m_selected});
    m_json = std::make_shared<const Json>(std::move(m_redo.back().json));
    m_selected = m_redo.back().selected;
    m_redo.pop_back();
    m_running.clear();
    hand();
}

// --- Layers --------------------------------------------------------------------------

int EffectDocument::layers() const { return m_json ? int(member(*m_json, "layers", kNoList).size()) : 0; }

const Json& EffectDocument::layer(int i) const
{
    return i >= 0 && i < layers() ? member(*m_json, "layers", kNoList)[size_t(i)] : kNone;
}

std::string EffectDocument::layerType(int i) const { return text(layer(i), "type"); }

std::string EffectDocument::layerName(int i) const
{
    const std::string name = text(layer(i), "name");
    return name.empty() ? layerType(i) : name;
}

bool EffectDocument::layerKnown(int i) const { return type({i}) != nullptr; }

bool EffectDocument::takesModules(int i) const
{
    const auto made = TypeRegistry::get().makeKind<vfx::EffectLayer>(layerType(i));
    return made && made->takesModules();
}

int EffectDocument::playedIndex(int index) const
{
    if (!layerKnown(index)) return -1;
    int played = 0;
    for (int i = 0; i < index; ++i) played += layerKnown(i) ? 1 : 0;
    return played;
}

void EffectDocument::select(int index)
{
    index = std::clamp(index, -1, layers() - 1);
    if (index == m_selected) return;
    m_selected = index;
    m_running.clear();
    ++m_version;
}

const Json* EffectDocument::object(Place p) const
{
    if (!m_json) return nullptr;
    if (p.layer < 0) return m_json.get();
    if (p.layer >= layers()) return nullptr;
    if (p.module < 0) return &layer(p.layer);
    const Json& modules = member(layer(p.layer), "modules", kNoList);
    return size_t(p.module) < modules.size() ? &modules[size_t(p.module)] : nullptr;
}

const TypeInfo* EffectDocument::type(Place p) const
{
    TypeRegistry& types = TypeRegistry::get();
    if (p.layer < 0) return types.ofAsset(".effect");
    const Json* j = object(p);
    const TypeInfo* t = j ? types.find(text(*j, "type")) : nullptr;
    const std::type_index base = p.module < 0 ? typeid(vfx::EffectLayer) : typeid(vfx::EffectModule);
    return t && t->base == base ? t : nullptr;
}

std::shared_ptr<void> EffectDocument::made(Place p) const
{
    const TypeInfo* t = type(p);
    return t && t->make ? t->make() : nullptr;
}

Json EffectDocument::standard(Place p, const FieldInfo& f) const
{
    const auto o = made(p);
    return o ? f.get(o.get()) : Json();
}

bool EffectDocument::usable(Place p, const FieldInfo& f) const
{
    if (!f.usable) return true;
    const auto o = made(p);
    const ve::TypeInfo* t = type(p);
    const Json* j = object(p);
    if (!o || !t) return true;
    if (j) {
        const Json& fields = p.layer < 0 ? *j : member(*j, "fields", kNone);
        for (const FieldInfo& other : t->fields)
            if (const auto at = fields.find(other.name); at != fields.end()) other.set(o.get(), *at);
    }
    return f.usable(o.get());
}

Json EffectDocument::value(Place p, const FieldInfo& f) const
{
    const auto o = made(p);
    const Json* j = object(p);
    if (!o) return {};
    if (!j) return f.get(o.get());
    const Json& fields = p.layer < 0 ? *j : member(*j, "fields", kNone);
    const auto at = fields.find(f.name);
    if (at != fields.end()) f.set(o.get(), *at); // (through the type: names of an enum, one number for a curve)
    return f.get(o.get());
}

void EffectDocument::setValue(Place p, const FieldInfo& f, const Json& value)
{
    Json v = value;
    if (f.kind == FieldKind::Enum && v.is_number_integer() && v.get<size_t>() < f.enumNames.size()) v = f.enumNames[v.get<size_t>()]; // (files are read by people too)
    change("value " + std::to_string(p.layer) + " " + std::to_string(p.module) + " " + f.name, [&](Json& j) {
        if (p.layer < 0) {
            j[f.name] = v;
            return;
        }
        Json& l = list(j, "layers")[size_t(p.layer)];
        (p.module < 0 ? l : list(l, "modules")[size_t(p.module)])["fields"][f.name] = v;
    });
}

std::string EffectDocument::uniqueName(const std::string& wanted) const
{
    const auto taken = [this](const std::string& name) {
        for (int i = 0; i < layers(); ++i)
            if (layerName(i) == name) return true;
        return false;
    };
    std::string name = wanted;
    for (int n = 2; taken(name); ++n) name = wanted + " " + std::to_string(n);
    return name;
}

void EffectDocument::setLayer(int index, const std::string& what, const Json& value)
{
    if (index < 0 || index >= layers()) return;
    Json v = value;
    const std::string before = layerName(index);
    if (what == "name") {
        std::string name = value.is_string() ? value.get<std::string>() : std::string();
        std::replace(name.begin(), name.end(), '.', ' '); // (a control's field is "layer.field")
        std::replace(name.begin(), name.end(), ';', ' ');
        if (name.empty() || name == before) return;
        v = uniqueName(name);
    }
    change("layer " + std::to_string(index) + " " + what, [&](Json& j) {
        list(j, "layers")[size_t(index)][what] = v;
        if (what != "name") return;
        for (Json& c : list(j, "controls"))
            for (Json& f : list(c, "fields"))
                if (f.is_string() && f.get<std::string>().rfind(before + ".", 0) == 0) f = v.get<std::string>() + f.get<std::string>().substr(before.size());
    });
}

void EffectDocument::addLayer(Json l)
{
    const int at = m_selected < 0 ? layers() : m_selected + 1;
    const std::string name = text(l, "name");
    l["name"] = uniqueName(name.empty() ? text(l, "type") : name);
    for (const char* time : {"start", "length"})
        if (!l.contains(time)) l[time] = 0.0f;
    if (!l.contains("fields")) l["fields"] = Json::object();
    change("", [&](Json& j) {
        Json& all = list(j, "layers");
        all.insert(all.begin() + at, std::move(l));
    });
    select(at);
}

void EffectDocument::duplicateLayer(int index)
{
    if (index < 0 || index >= layers()) return;
    Json copy = layer(index);
    copy["name"] = layerName(index);
    select(index);
    addLayer(std::move(copy));
}

void EffectDocument::removeLayer(int index)
{
    if (index < 0 || index >= layers()) return;
    change("", [&](Json& j) { list(j, "layers").erase(size_t(index)); });
}

void EffectDocument::moveLayer(int from, int to)
{
    if (from < 0 || from >= layers()) return;
    to = std::clamp(to, 0, layers() - 1);
    if (from == to) return;
    change("", [&](Json& j) {
        Json& all = list(j, "layers");
        Json l = all[size_t(from)];
        all.erase(size_t(from));
        all.insert(all.begin() + to, std::move(l));
    });
    select(to);
}

// --- Modules -------------------------------------------------------------------------

void EffectDocument::addModule(int l, const std::string& type)
{
    if (l < 0 || l >= layers()) return;
    change("", [&](Json& j) { list(list(j, "layers")[size_t(l)], "modules").push_back({{"type", type}, {"enabled", true}, {"fields", Json::object()}}); });
}

void EffectDocument::removeModule(int l, int module)
{
    if (!object({l, module}) || module < 0) return;
    change("", [&](Json& j) { list(list(j, "layers")[size_t(l)], "modules").erase(size_t(module)); });
}

void EffectDocument::setModuleEnabled(int l, int module, bool enabled)
{
    if (!object({l, module}) || module < 0) return;
    change("", [&](Json& j) { list(list(j, "layers")[size_t(l)], "modules")[size_t(module)]["enabled"] = enabled; });
}

// --- Controls ------------------------------------------------------------------------

const Json& EffectDocument::controls() const { return m_json ? member(*m_json, "controls", kNoList) : kNoList; }

void EffectDocument::addControl()
{
    change("", [&](Json& j) {
        Json& all = list(j, "controls");
        std::string name = "amount";
        for (int n = 2; std::any_of(all.begin(), all.end(), [&](const Json& c) { return text(c, "name") == name; }); ++n) name = "amount " + std::to_string(n);
        all.push_back({{"name", name}, {"value", 1.0f}, {"min", 0.0f}, {"max", 2.0f}, {"fields", Json::array()}});
    });
}

void EffectDocument::removeControl(int index)
{
    if (index < 0 || size_t(index) >= controls().size()) return;
    change("", [&](Json& j) { list(j, "controls").erase(size_t(index)); });
}

void EffectDocument::setControl(int index, const std::string& what, const Json& value)
{
    if (index < 0 || size_t(index) >= controls().size()) return;
    change("control " + std::to_string(index) + " " + what, [&](Json& j) { list(j, "controls")[size_t(index)][what] = value; });
}

std::vector<std::string> EffectDocument::controllable() const
{
    std::vector<std::string> out;
    for (int i = 0; i < layers(); ++i) {
        const auto add = [&](const TypeInfo* t, const std::string& before) {
            if (!t) return;
            for (const FieldInfo& f : t->fields)
                if (multiplies(f)) out.push_back(before + f.name);
        };
        add(type({i}), layerName(i) + ".");
        const Json& modules = member(layer(i), "modules", kNoList);
        for (int m = 0; m < int(modules.size()); ++m) add(type({i, m}), layerName(i) + "." + text(modules[size_t(m)], "type") + ".");
    }
    return out;
}

void EffectDocument::replace(const Json& content)
{
    change("", [&](Json& j) {
        for (const auto& [name, v] : content.items()) j[name] = v;
    });
    m_selected = layers() > 0 ? 0 : -1;
    ++m_version;
}

// --- Examples ------------------------------------------------------------------------

const std::vector<EffectExample>& effectExamples()
{
    static const std::vector<EffectExample> all = [] {
        std::vector<EffectExample> found;
        std::error_code ec;
        for (const auto& file : std::filesystem::directory_iterator(ve::executableDirectory() / "examples" / "effects", ec)) {
            if (file.path().extension() != ".effect") continue;
            std::ifstream in(file.path());
            Json content = Json::parse(in, nullptr, false);
            if (!content.is_object()) {
                ve::log::warn("The example {} can't be read", file.path().filename().string());
                continue;
            }
            std::string name = file.path().stem().string();
            std::replace(name.begin(), name.end(), '_', ' ');
            name[0] = char(std::toupper(static_cast<unsigned char>(name[0])));
            found.push_back({std::move(name), std::move(content)});
        }
        std::sort(found.begin(), found.end(), [](const EffectExample& a, const EffectExample& b) { return a.name < b.name; });
        return found;
    }();
    return all;
}

} // namespace veditor
