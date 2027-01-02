#include "vfx/Effect.hpp"

#include "vfx/EffectLayers.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/core/Log.hpp>
#include <ve/scene/SceneSerializer.hpp>

#include <algorithm>
#include <cmath>
#include <random>
#include <set>
#include <unordered_map>

namespace vfx {

namespace {

using ve::Json;

/// A field's value times a control.
Json times(const ve::FieldInfo& field, const Json& value, float factor)
{
    if (factor == 1.0f) return value;
    const auto part = [&](const Json& v) { return v.is_number() ? Json(v.get<float>() * factor) : v; };
    switch (field.kind) {
    case ve::FieldKind::Int:
    case ve::FieldKind::Float: return part(value);
    case ve::FieldKind::Vec2:
    case ve::FieldKind::Vec3:
    case ve::FieldKind::Color3: {
        Json out = value;
        for (Json& v : out) v = part(v);
        return out;
    }
    case ve::FieldKind::Curve: {
        if (value.is_number()) return part(value);
        Json out = value;
        for (Json& key : out) key[1] = part(key[1]);
        return out;
    }
    case ve::FieldKind::Gradient: {
        Json out = value;
        for (Json& key : out)
            for (size_t i = 1; i < 4; ++i) key[i] = part(key[i]);
        return out;
    }
    default: return value;
    }
}

void once(const std::string& message)
{
    static std::set<std::string> said;
    if (said.insert(message).second) ve::log::warn("{}", message);
}

const Json kNothing = Json::object();
const Json& member(const Json& j, const char* name)
{
    const auto at = j.find(name);
    return at == j.end() ? kNothing : *at;
}
template <class T>
T value(const Json& j, const char* name, T standard)
{
    const auto at = j.find(name);
    return at != j.end() && ve::detail::jsonHolds<T>(*at) ? at->get<T>() : standard;
}

/// Makes a layer or module and gives it its fields. T: its base.
/// @param called how controls name it, "Sparks." or "Sparks.Wind."
template <class T>
std::shared_ptr<T> make(const Json& j, const char* what, const std::string& called, const std::map<std::string, float>& factors)
{
    const std::string name = value(j, "type", std::string());
    std::shared_ptr<T> made = ve::TypeRegistry::get().makeKind<T>(name);
    if (!made) {
        once("Effects: there is no kind of " + std::string(what) + " called '" + name + "'; it is left out");
        return nullptr;
    }
    const ve::TypeInfo& type = *ve::TypeRegistry::get().find(name);
    // (fields read and write the object as what it is, not as its base)
    void* object = const_cast<void*>(dynamic_cast<const void*>(made.get()));
    ve::SceneSerializer::applyFields(type, object, member(j, "fields"));
    for (const auto& [field, factor] : factors)
        if (field.rfind(called, 0) == 0)
            if (const ve::FieldInfo* f = type.field(field.substr(called.size()))) f->set(object, times(*f, f->get(object), factor));
    made->type = name;
    made->enabled = value(j, "enabled", true);
    return made;
}

} // namespace

glm::quat rotationTo(const glm::vec3& up)
{
    const float len = glm::length(up);
    if (len < 1e-6f) return {1.0f, 0.0f, 0.0f, 0.0f};
    const glm::vec3 d = up / len;
    if (d.y > 0.99999f) return {1.0f, 0.0f, 0.0f, 0.0f};
    if (d.y < -0.99999f) return {0.0f, 1.0f, 0.0f, 0.0f};
    return glm::normalize(glm::quat(1.0f + d.y, glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), d)));
}

std::unique_ptr<EffectRun> EffectModule::run() const { return nullptr; }

// -----------------------------------------------------------------------------
// EffectFile
// -----------------------------------------------------------------------------

std::shared_ptr<const EffectFile> EffectFile::fromJson(const Json& j, const std::map<std::string, float>& controls)
{
    auto file = std::make_shared<EffectFile>();
    if (!j.is_object()) return file;
    file->duration = std::max(value(j, "duration", file->duration), 0.01f);
    file->loop = value(j, "loop", file->loop);
    std::map<std::string, float> factors;
    for (const Json& c : member(j, "controls")) {
        if (!c.is_object()) continue;
        EffectControl control;
        control.name = value(c, "name", std::string());
        control.value = value(c, "value", control.value);
        control.min = value(c, "min", control.min);
        control.max = value(c, "max", control.max);
        for (const Json& f : member(c, "fields"))
            if (f.is_string()) control.fields.push_back(f.get<std::string>());
        const auto set = controls.find(control.name);
        const float factor = set != controls.end() ? set->second : control.value;
        for (const std::string& f : control.fields) factors.try_emplace(f, 1.0f).first->second *= factor;
        file->controls.push_back(std::move(control));
    }
    for (const Json& l : member(j, "layers")) {
        if (!l.is_object()) continue;
        const std::string name = value(l, "name", value(l, "type", std::string()));
        const auto layer = make<EffectLayer>(l, "layer", name + ".", factors);
        if (!layer) continue;
        layer->name = name;
        layer->start = std::max(value(l, "start", 0.0f), 0.0f);
        layer->length = std::max(value(l, "length", 0.0f), 0.0f);
        for (const Json& m : member(l, "modules")) {
            if (!m.is_object()) continue;
            if (const auto module = make<EffectModule>(m, "module", name + "." + value(m, "type", std::string()) + ".", factors)) layer->modules.push_back(module);
        }
        file->layers.push_back(layer);
    }
    return file;
}

std::shared_ptr<const EffectFile> EffectFile::get(const std::string& path)
{
    struct Cached {
        std::shared_ptr<const Json> content;
        std::shared_ptr<const EffectFile> file;
        uint32_t types = 0; // (new game code: its layers are other ones)
    };
    static std::unordered_map<std::string, Cached> cache;
    Cached& c = cache[path];
    const std::shared_ptr<const Json> now = ve::DataAssets::get(path);
    const uint32_t types = ve::TypeRegistry::get().version();
    if (!c.file || c.content != now || c.types != types) c = {now, fromJson(*now), types};
    return c.file;
}

// -----------------------------------------------------------------------------
// EffectInstance
// -----------------------------------------------------------------------------

EffectInstance::EffectInstance(ve::Scene& scene, std::string path, const glm::vec3& position, const EffectOptions& o)
    : options(o), m_scene(scene), m_path(std::move(path)), m_position(position), m_rotation(rotationTo(o.direction))
{
    static std::mt19937 seeds{std::random_device{}()};
    m_seed = o.seed != 0 ? o.seed : uint32_t(seeds()) | 1u;
    m_random = m_seed;
    load(false);
}

EffectInstance::EffectInstance(ve::Scene& scene, std::shared_ptr<const EffectFile> file, const glm::vec3& position, const EffectOptions& o)
    : options(o), m_scene(scene), m_own(std::move(file)), m_position(position), m_rotation(rotationTo(o.direction))
{
    static std::mt19937 seeds{std::random_device{}()};
    m_seed = o.seed != 0 ? o.seed : uint32_t(seeds()) | 1u;
    m_random = m_seed;
    load(false);
}

void EffectInstance::setFile(std::shared_ptr<const EffectFile> file)
{
    m_own = std::move(file);
    load(true);
}

EffectInstance::~EffectInstance() = default;

float EffectInstance::random()
{
    m_random = m_random * 747796405u + 2891336453u;
    const uint32_t w = ((m_random >> ((m_random >> 28u) + 4u)) ^ m_random) * 277803737u;
    return float(((w >> 22u) ^ w) >> 8u) * (1.0f / 16777216.0f);
}

void EffectInstance::load(bool keep)
{
    m_seen = ve::DataAssets::generation();
    const uint32_t types = ve::TypeRegistry::get().version();
    keep = keep && types == m_types; // (what game code made before isn't what the new code expects)
    m_types = types;
    const std::shared_ptr<const EffectFile> now = m_own ? m_own : options.controls.empty() ? EffectFile::get(m_path) : EffectFile::fromJson(*ve::DataAssets::get(m_path), options.controls);
    if (keep && now == m_file) return;
    m_file = now;
    // An edited file: layers that are still there play on with their new values.
    std::vector<Playing> before = std::move(m_layers);
    m_layers.clear();
    for (size_t i = 0; i < now->layers.size(); ++i) {
        const auto& layer = now->layers[i];
        Playing p;
        const auto same = [&](const Playing& b) {
            if (!b.layer || b.layer->type != layer->type || b.layer->modules.size() != layer->modules.size()) return false;
            for (size_t m = 0; m < layer->modules.size(); ++m)
                if (b.layer->modules[m]->type != layer->modules[m]->type) return false;
            return true;
        };
        auto at = keep ? std::find_if(before.begin(), before.end(), [&](const Playing& b) { return same(b) && b.layer->name == layer->name; }) : before.end();
        if (keep && at == before.end() && i < before.size() && same(before[i])) at = before.begin() + std::ptrdiff_t(i); // (renamed)
        if (at != before.end()) {
            p = std::move(*at);
            at->layer = nullptr;
        } else {
            p.run = layer->run();
            for (size_t m = 0; m < layer->modules.size(); ++m)
                if (auto run = layer->modules[m]->run()) p.modules.emplace_back(m, std::move(run));
        }
        p.layer = layer;
        m_layers.push_back(std::move(p));
    }
}

void EffectInstance::restart()
{
    for (Playing& p : m_layers) {
        if (p.run) p.run->clear();
        for (auto& [i, run] : p.modules) run->clear();
    }
    m_layers.clear();
    m_time = m_total = 0.0f;
    m_random = m_seed;
    m_stopped = m_over = false;
    load(false);
}

void EffectInstance::step(float dt)
{
    if (ve::DataAssets::generation() != m_seen || ve::TypeRegistry::get().version() != m_types) load(true);
    while (dt > 1e-6f) {
        const float now = std::min(dt, maxStep);
        advance(now);
        dt -= now;
    }
}

void EffectInstance::advance(float dt)
{
    float until = m_time + dt;
    if (m_file->loop && until >= m_file->duration) { // the next round
        until = std::fmod(until, m_file->duration);
        for (Playing& p : m_layers) p.begun = false;
    }
    m_time = until;
    m_total += dt;
    for (size_t i = 0; i < m_layers.size(); ++i) {
        Playing& p = m_layers[i];
        const EffectLayer& layer = *p.layer;
        const bool shown = layer.enabled && (solo < 0 || solo == int(i)) &&
                           (part == EffectPart::All || (dynamic_cast<const SpritesLayer*>(&layer) != nullptr) == (part == EffectPart::Particles));
        EffectStep step{*this, dt, 0.0f, layer.length, false};
        if (!p.begun && m_time >= layer.start && !m_stopped && shown) {
            p.begun = true;
            p.time = 0.0f;
            step.on = true;
            p.run->begin(layer, step);
            for (auto& [m, run] : p.modules)
                if (layer.modules[m]->enabled) run->begin(layer, step);
        }
        const bool first = p.time == 0.0f && step.on;
        p.time += dt;
        step.time = p.time;
        step.on = p.begun && shown && !m_stopped && (first || p.time <= layer.length + 1e-4f);
        p.run->update(layer, step);
        step.sprites = p.run->sprites();
        for (auto& [m, run] : p.modules)
            if (layer.modules[m]->enabled) run->update(layer, step);
    }
    m_lamps->clear();
    for (const Playing& p : m_layers)
        if (const EffectLamp* lamp = p.run->lamp()) m_lamps->push_back(*lamp);
    if (m_stopped || (!m_file->loop && m_time >= m_file->duration)) {
        m_over = std::none_of(m_layers.begin(), m_layers.end(), [&](const Playing& p) {
            const bool waits = !m_stopped && p.layer->enabled && (!p.begun ? m_time < p.layer->start : p.time < p.layer->length);
            return waits || p.run->alive() || std::any_of(p.modules.begin(), p.modules.end(), [](const auto& m) { return m.second->alive(); });
        });
    }
}

SpriteEmitter* EffectInstance::sprites(const std::string& layer) const
{
    for (const Playing& p : m_layers)
        if (p.layer->name == layer) return p.run->sprites();
    return nullptr;
}

const std::vector<EffectPoint>* EffectInstance::points(const std::string& layer) const
{
    for (const Playing& p : m_layers)
        if (p.layer->name == layer) return p.run->points();
    return nullptr;
}

bool EffectInstance::finished() const { return m_over; }

void EffectInstance::moveTo(const glm::vec3& position, const glm::quat& rotation)
{
    m_position = position;
    m_rotation = rotation;
}

} // namespace vfx
