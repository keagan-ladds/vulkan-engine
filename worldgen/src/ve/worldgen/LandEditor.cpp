#include "ve/worldgen/LandEditor.hpp"

#include "ve/core/FileSystem.hpp"

#include <algorithm>
#include <cmath>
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
        throw std::runtime_error("the layout of this world is painted (layout/elevation.png), not described: there is no layout/land.json to edit");
    m_land = Land::load(file(), m_recipe);
    m_saved = m_land;
    m_landTime = timeOf(file());
    m_recipeTime = timeOf(m_folder / "world.json");
}

void LandEditor::save()
{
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
    if (!m_before) m_before = State{m_land, m_selected};
}

void LandEditor::endChange()
{
    if (!m_before) return;
    if (m_before->land != m_land) {
        m_undo.push_back(std::move(*m_before));
        if (m_undo.size() > kUndoSteps) m_undo.erase(m_undo.begin());
        m_redo.clear();
    }
    m_before.reset();
}

void LandEditor::undo()
{
    endChange();
    if (m_undo.empty()) return;
    m_redo.push_back({std::exchange(m_land, std::move(m_undo.back().land)), std::exchange(m_selected, m_undo.back().selected)});
    m_undo.pop_back();
    ++m_version;
}

void LandEditor::redo()
{
    endChange();
    if (m_redo.empty()) return;
    m_undo.push_back({std::exchange(m_land, std::move(m_redo.back().land)), std::exchange(m_selected, m_redo.back().selected)});
    m_redo.pop_back();
    ++m_version;
}

void LandEditor::set(Land land)
{
    change([&] { m_land = std::move(land); });
    select(m_selected);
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
    change([&] { m_land.features.push_back(std::move(f)), m_selected = item; });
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
    });
    return item;
}

void LandEditor::removeSelected()
{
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
        }
        m_selected = {};
    });
}

bool LandEditor::rename(const std::string& name)
{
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
