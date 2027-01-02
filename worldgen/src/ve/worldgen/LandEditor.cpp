#include "ve/worldgen/LandEditor.hpp"

#include "ve/core/FileSystem.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <utility>

namespace ve::worldgen {

namespace {

using Type = LandFeature::Type;
using Kind = LandShape::Kind;

constexpr size_t kUndoSteps = 200;

std::filesystem::file_time_type timeOf(const std::filesystem::path& file)
{
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(file, ec);
    return ec ? std::filesystem::file_time_type{} : time;
}

std::string textOf(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("can't read " + file.string());
    return {std::istreambuf_iterator<char>(in), {}};
}

// The terrain features a layer's mask names; empty = none.
std::vector<std::string> maskFeatures(const LayerJson& layer)
{
    const auto mask = layer.find("mask");
    if (mask == layer.end() || !mask->contains("feature")) return {};
    const LayerJson& names = (*mask)["feature"];
    return names.is_array() ? names.get<std::vector<std::string>>() : std::vector{names.get<std::string>()};
}

// The side of a shape nearest to `p`: the point it starts at, and how far along `p` is (0..1).
std::pair<int, float> nearestSide(const LandShape& shape, glm::vec2 p)
{
    const int n = int(shape.points.size()), sides = shape.kind == Kind::Outline ? n : n - 1;
    float nearest = std::numeric_limits<float>::max();
    std::pair<int, float> best{0, 0.0f};
    for (int i = 0; i < sides; ++i) {
        const glm::vec2 a = shape.points[size_t(i)], d = shape.points[size_t((i + 1) % n)] - a;
        const float length2 = glm::dot(d, d), t = length2 > 0.0f ? std::clamp(glm::dot(p - a, d) / length2, 0.0f, 1.0f) : 0.0f;
        if (const float away = glm::distance(p, a + t * d); away < nearest) nearest = away, best = {i, t};
    }
    return best;
}

// About how much ground a shape covers (m²): the smallest one under the mouse is the one meant.
float areaOf(const LandShape& s, float size)
{
    float sum = 0.0f;
    switch (s.kind) {
    case Kind::Outline:
        for (size_t i = 0, k = s.points.size() - 1; i < s.points.size(); k = i++) sum += s.points[k].x * s.points[i].y - s.points[i].x * s.points[k].y;
        return 0.5f * std::abs(sum);
    case Kind::Line:
        for (size_t i = 1; i < s.points.size(); ++i) sum += glm::distance(s.points[i - 1], s.points[i]);
        return sum * s.width;
    case Kind::Round: return 3.14159f * s.radius.x * s.radius.y;
    case Kind::Border: return size * size; // (behind everything that stands on it)
    }
    return sum;
}

const char* usualName(Type type)
{
    switch (type) {
    case Type::Valley: return "Valley";
    case Type::Plain: return "Plain";
    case Type::Hill: return "Hill";
    case Type::Plateau: return "Plateau";
    case Type::Mountains: return "Mountains";
    case Type::Lake: return "Lake";
    case Type::Area: return "Area";
    }
    return "Feature";
}

} // namespace

LandEditor::LandEditor(std::filesystem::path folder) : m_folder(std::move(folder)), m_recipe(Recipe::load(m_folder / "world.json"))
{
    if (!vfs::exists(file()))
        throw std::runtime_error("This world's layout is painted (layout/elevation.png), so it can't be edited here. Only worlds with a layout/land.json can.");
    m_text = textOf(m_folder / "world.json");
    m_json = LayerJson::parse(m_text);
    m_layers = m_savedLayers = m_json.at("layers");
    m_land = Land::load(file(), m_recipe);
    m_saved = m_land;
    m_landTime = timeOf(file());
    m_recipeTime = timeOf(m_folder / "world.json");
}

Recipe LandEditor::recipeWith(const LayerJson& layers) const
{
    LayerJson all = m_json;
    all["layers"] = layers;
    return Recipe::parse(nlohmann::json::parse(all.dump()));
}

void LandEditor::save()
{
    if (m_layers != m_savedLayers) {
        const std::filesystem::path recipe = m_folder / "world.json";
        const std::string there = textOf(recipe);
        std::string text = withLayers(there, m_layers);
        Recipe::parse(nlohmann::json::parse(text)); // (throws before anything is written)
        replaceFile(recipe, text);
        // (Something else changed it meanwhile: it counts as changed on the disk, so it is read again.)
        m_recipeTime = there == m_text ? timeOf(recipe) : std::filesystem::file_time_type::min();
        m_text = std::move(text);
        m_savedLayers = m_layers;
    }
    m_land.save(file());
    m_saved = m_land;
    m_landTime = timeOf(file());
}

bool LandEditor::changedOnDisk() const
{
    return timeOf(file()) != m_landTime || timeOf(m_folder / "world.json") != m_recipeTime;
}

void LandEditor::select(LandItem item)
{
    m_selected = shape(item) ? item : LandItem{};
    m_layer = -1;
}

void LandEditor::selectLayer(int index)
{
    m_selected = {};
    m_layer = index >= 0 && size_t(index) < m_layers.size() ? index : -1;
}

const LandShape* LandEditor::shape(LandItem item) const
{
    const size_t count = item.region ? m_land.regions.size() : m_land.features.size();
    if (!item || size_t(item.index) >= count) return nullptr;
    return item.region ? &m_land.regions[size_t(item.index)].shape : &m_land.features[size_t(item.index)].shape;
}

LandItem LandEditor::itemAt(glm::vec2 place, float slack) const
{
    LandItem best;
    float smallest = std::numeric_limits<float>::max();
    const auto look = [&](const LandShape& s, LandItem item, float behind) {
        if (s.distance(place, m_recipe.size) > slack) return;
        const float area = areaOf(s, m_recipe.size) * behind;
        if (area < smallest) smallest = area, best = item;
    };
    for (size_t i = 0; i < m_land.features.size(); ++i) look(m_land.features[i].shape, {false, int(i)}, 1.0f);
    for (size_t i = 0; i < m_land.regions.size(); ++i) look(m_land.regions[i].shape, {true, int(i)}, 4.0f); // (regions lie under the features)
    return best;
}

template <class F>
void LandEditor::change(F&& f)
{
    const bool whole = !changing();
    if (whole) beginChange();
    f();
    m_land.follow();
    ++m_version;
    if (whole) endChange();
}

void LandEditor::beginChange()
{
    if (!m_before) m_before = now();
}

void LandEditor::endChange()
{
    if (!m_before) return;
    if (m_before->land != m_land || m_before->layers != m_layers) {
        m_undo.push_back(std::move(*m_before));
        if (m_undo.size() > kUndoSteps) m_undo.erase(m_undo.begin());
        m_redo.clear();
    }
    m_before.reset();
}

// Takes the newest state of `from`; the one there was goes to `to`.
void LandEditor::go(std::vector<State>& from, std::vector<State>& to)
{
    endChange();
    if (from.empty()) return;
    State state = std::move(from.back());
    from.pop_back();
    to.push_back(now());
    if (state.layers != m_layers) m_recipe = recipeWith(state.layers);
    m_land = std::move(state.land);
    m_layers = std::move(state.layers);
    m_selected = state.selected;
    m_layer = state.layer;
    ++m_version;
}

void LandEditor::undo() { go(m_undo, m_redo); }
void LandEditor::redo() { go(m_redo, m_undo); }

void LandEditor::set(Land land)
{
    change([&] { m_land = std::move(land); });
    if (m_selected) select(m_selected);
}

void LandEditor::setLayers(LayerJson layers)
{
    if (layers == m_layers) return;
    Recipe recipe = recipeWith(layers); // (throws before anything changes)
    change([&] {
        m_layers = std::move(layers);
        m_recipe = std::move(recipe);
        if (m_layer >= int(m_layers.size())) m_layer = -1;
    });
}

void LandEditor::addLayer(const std::string& op)
{
    LayerJson layers = m_layers;
    const auto is = [&](size_t i, std::initializer_list<const char*> ops) { return std::find(ops.begin(), ops.end(), layers[i].at("op")) != ops.end(); };
    size_t at = layers.size();
    if (op == "layoutElevation") at = 0;
    if (op == "streamPower") {
        for (size_t i = 0; i < layers.size(); ++i)
            if (is(i, {"dunes", "kopjes", "delta", "thermal"})) at = std::min(at, i);
        for (size_t i = 0; i < layers.size(); ++i)
            if (is(i, {"streamPower"})) at = i + 1;
    }
    layers.insert(layers.begin() + std::ptrdiff_t(at), newLayer(op, freeLayerName(op == "streamPower" ? "erosion" : op == "noise" ? "hills" : op == "thermal" ? "slides" : op == "layoutElevation" ? "base" : op)));
    const bool whole = !changing();
    if (whole) beginChange();
    try {
        setLayers(std::move(layers));
        selectLayer(int(at));
    } catch (...) {
        if (whole) endChange();
        throw;
    }
    if (whole) endChange();
}

void LandEditor::moveLayer(int places)
{
    if (m_layer < 0) return;
    const int to = std::clamp(m_layer + places, 0, int(m_layers.size()) - 1);
    if (to == m_layer) return;
    LayerJson layers = m_layers;
    LayerJson moved = layers[size_t(m_layer)];
    layers.erase(layers.begin() + m_layer);
    layers.insert(layers.begin() + to, std::move(moved));
    Recipe recipe = recipeWith(layers);
    change([&] {
        m_layers = std::move(layers);
        m_recipe = std::move(recipe);
        m_layer = to;
    });
}

std::string LandEditor::freeLayerName(const std::string& base) const
{
    const auto taken = [&](const std::string& name) { return std::any_of(m_layers.begin(), m_layers.end(), [&](const LayerJson& l) { return l.at("id") == name; }); };
    std::string name = base;
    for (int i = 2; taken(name); ++i) name = base + " " + std::to_string(i);
    return name;
}

std::string LandEditor::freeName(const std::string& base) const
{
    const auto taken = [&](const std::string& name) { return std::any_of(m_land.features.begin(), m_land.features.end(), [&](const LandFeature& f) { return f.name == name; }); };
    std::string name = base;
    for (int i = 2; taken(name); ++i) name = base + " " + std::to_string(i);
    return name;
}

LandItem LandEditor::addFeature(LandFeature::Type type, LandShape shape, const Grid<float>* ground)
{
    LandFeature f;
    f.name = freeName(usualName(type));
    f.type = type;
    f.shape = std::move(shape);
    if (type == Type::Mountains) f.height = 200.0f, f.peaks = 200.0f, f.foothills = 80.0f, f.edge = 160.0f;
    if (type == Type::Plain) f.height = ground && !f.shape.points.empty() ? std::round(ground->sample(f.shape.points.front())) : m_land.height;
    if (type == Type::Valley) {
        // Down the ground there is, but always falling a little: 1 m in 500.
        for (size_t i = 0; i < f.shape.points.size(); ++i) {
            float h = ground ? ground->sample(f.shape.points[i]) : m_land.height;
            if (i > 0) h = std::min(h, f.floor.back() - glm::distance(f.shape.points[i - 1], f.shape.points[i]) / 500.0f);
            f.floor.push_back(std::round(h * 10.0f) / 10.0f);
        }
    }
    const LandItem item{false, int(m_land.features.size())};
    change([&] { m_land.features.push_back(std::move(f)), m_selected = item, m_layer = -1; });
    return item;
}

LandItem LandEditor::addRegion(const std::string& biome, LandShape shape)
{
    const LandItem item{true, int(m_land.regions.size())};
    change([&] {
        LandRegion region;
        region.biome = biome;
        region.shape = std::move(shape);
        m_land.regions.push_back(std::move(region));
        m_selected = item;
        m_layer = -1;
    });
    return item;
}

void LandEditor::removeSelected()
{
    if (m_layer >= 0) {
        if (m_layers.size() == 1) throw std::runtime_error("A world needs at least one layer. Turn this one off instead.");
        LayerJson layers = m_layers;
        layers.erase(layers.begin() + m_layer);
        Recipe recipe = recipeWith(layers);
        change([&] {
            m_layers = std::move(layers);
            m_recipe = std::move(recipe);
            m_layer = -1;
        });
        return;
    }
    if (!shape(m_selected)) return;
    change([&] {
        const auto at = std::ptrdiff_t(m_selected.index);
        if (m_selected.region) {
            m_land.regions.erase(m_land.regions.begin() + at);
        } else {
            const std::string name = m_land.features[size_t(at)].name;
            const auto letGo = [&](LandShape& s) {
                if (s.along == name) s.along.clear();
            };
            for (LandFeature& f : m_land.features) letGo(f.shape);
            for (LandRegion& r : m_land.regions) letGo(r.shape);
            m_land.features.erase(m_land.features.begin() + at);
            bool named = false;
            for (LayerJson& layer : m_layers) {
                std::vector<std::string> names = maskFeatures(layer);
                if (std::erase(names, name) == 0) continue;
                named = true;
                if (names.empty()) layer["mask"].erase("feature"), layer["enabled"] = false; // (it would be everywhere)
                else layer["mask"]["feature"] = names;
            }
            if (named) m_recipe = recipeWith(m_layers);
        }
        m_selected = {};
    });
}

bool LandEditor::rename(const std::string& name)
{
    if (m_layer >= 0) {
        if (m_layers[size_t(m_layer)].at("id") == name) return true;
        if (name.empty() || freeLayerName(name) != name) return false;
        LayerJson layers = m_layers;
        layers[size_t(m_layer)]["id"] = name;
        setLayers(std::move(layers));
        return true;
    }
    if (!shape(m_selected) || m_selected.region) return false;
    const std::string old = m_land.features[size_t(m_selected.index)].name;
    if (name == old) return true;
    if (name.empty() || freeName(name) != name) return false;
    change([&] {
        m_land.features[size_t(m_selected.index)].name = name;
        const auto follow = [&](LandShape& s) {
            if (s.along == old) s.along = name;
        };
        for (LandFeature& f : m_land.features) follow(f.shape);
        for (LandRegion& r : m_land.regions) follow(r.shape);
        bool named = false;
        for (LayerJson& layer : m_layers) {
            std::vector<std::string> names = maskFeatures(layer);
            const auto at = std::find(names.begin(), names.end(), old);
            if (at == names.end()) continue;
            named = true;
            *at = name;
            if (names.size() == 1) layer["mask"]["feature"] = name;
            else layer["mask"]["feature"] = names;
        }
        if (named) m_recipe = recipeWith(m_layers);
    });
    return true;
}

LandShape* LandEditor::editable()
{
    const LandShape* s = shape(m_selected);
    return s && s->along.empty() && s->kind != Kind::Border ? const_cast<LandShape*>(s) : nullptr;
}

void LandEditor::movePoint(int point, glm::vec2 to)
{
    LandShape* s = editable();
    if (!s || point < 0 || size_t(point) >= s->points.size()) return;
    change([&] { s->points[size_t(point)] = glm::round(to); });
}

void LandEditor::moveSelected(glm::vec2 offset)
{
    if (LandShape* s = editable())
        change([&] {
            for (glm::vec2& p : s->points) p += offset;
        });
}

int LandEditor::insertPoint(glm::vec2 at)
{
    LandShape* s = editable();
    if (!s || s->kind == Kind::Round) return -1;
    const auto [side, along] = nearestSide(*s, at);
    // Beyond an end of a line: it gets longer there.
    int index = side + 1;
    if (s->kind == Kind::Line && side == 0 && along <= 0.0f) index = 0;
    else if (s->kind == Kind::Line && size_t(side) + 2 == s->points.size() && along >= 1.0f) index = side + 2;
    change([&] {
        s->points.insert(s->points.begin() + index, glm::round(at));
        if (m_selected.region) return;
        LandFeature& f = m_land.features[size_t(m_selected.index)];
        if (f.type != Type::Valley) return;
        const auto count = std::ptrdiff_t(f.floor.size());
        const float height = index == 0 ? f.floor.front() : index >= count ? f.floor.back() : glm::mix(f.floor[size_t(side)], f.floor[size_t(side) + 1], along);
        f.floor.insert(f.floor.begin() + index, height);
    });
    return index;
}

bool LandEditor::removePoint(int point)
{
    LandShape* s = editable();
    if (!s || s->kind == Kind::Round || point < 0 || size_t(point) >= s->points.size()) return false;
    if (s->points.size() <= (s->kind == Kind::Outline ? 3u : 2u)) return false;
    change([&] {
        s->points.erase(s->points.begin() + point);
        if (m_selected.region) return;
        LandFeature& f = m_land.features[size_t(m_selected.index)];
        if (f.type == Type::Valley) f.floor.erase(f.floor.begin() + point);
    });
    return true;
}

} // namespace ve::worldgen
