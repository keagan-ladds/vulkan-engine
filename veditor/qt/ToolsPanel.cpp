// The Tools panel: what can be done with the selected object besides changing
// its fields. The brushes and point editing work with the mouse in the view;
// here is what they are set to. Each kind of object adds its own part.

#include "Biomes.hpp"
#include "Form.hpp"
#include "Picker.hpp"
#include "Shell.hpp"
#include "TerrainMapsForm.hpp"

#include <ve/assets/DataAsset.hpp>
#include <ve/core/Engine.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <ve/world/ProbePlacement.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/world/Foliage.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/Vegetation.hpp>
#include <ve/world/WaterBody.hpp>

#include <QVBoxLayout>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <optional>
#include <set>

namespace veditor {

namespace {

using ve::FieldKind;
using ve::GameObject;
using ve::Json;

QString text(const std::string& s) { return QString::fromStdString(s); }

/// The selected object, if it is one of these.
template <class T>
T* selectedAs(Shell& shell) { return dynamic_cast<T*>(shell.editor().selected()); }
template <class T>
T* selectedPart(Shell& shell)
{
    GameObject* o = shell.editor().selected();
    return o ? o->getComponent<T>() : nullptr;
}

/// A value of a tool: it isn't the scene's, so there is nothing to undo.
template <class T>
FormValue toolValue(const char* label, const char* name, T& value, float min, float max, float speed, const char* tip = "")
{
    ve::FieldInfo field{.name = name, .kind = std::is_same_v<T, bool> ? FieldKind::Bool : FieldKind::Float, .min = min, .max = max, .speed = speed, .tooltip = tip};
    return {.label = label, .field = std::move(field), .get = [&value] { return Json(value); }, .set = [&value](const Json& v) { value = v.get<T>(); }};
}

/// One of several names.
FormValue choice(const char* label, const char* name, std::vector<std::string> names, std::function<int()> get, std::function<void(int)> set)
{
    return {.label = label, .field = {.name = name, .kind = FieldKind::Enum, .enumNames = std::move(names)}, .get = [get] { return Json(get()); }, .set = [set](const Json& v) { set(v.get<int>()); }};
}

// -----------------------------------------------------------------------------
// Terrain
// -----------------------------------------------------------------------------

/// Changes the selected terrain, as one undo step.
void changeTerrain(Shell& shell, const std::string& label, const std::function<void(ve::Terrain&)>& fn)
{
    auto* terrain = selectedAs<ve::Terrain>(shell);
    if (!terrain) return;
    shell.editor().beginChange();
    fn(*terrain);
    shell.editor().endChange(label);
}

/// Adds a biome file to the selected terrain (in place of the plain ground it has without any).
void addBiome(Shell& shell, const std::string& path)
{
    changeTerrain(shell, "Add biome " + std::filesystem::path(path).stem().string(), [&](ve::Terrain& t) {
        std::erase_if(t.biomes, [](const ve::TerrainBiome& b) { return b.asset.empty(); });
        t.biomes.push_back(ve::loadBiomeAsset(path));
    });
}

void addSubBiome(Shell& shell, const std::string& path)
{
    changeTerrain(shell, "Add sub-biome " + std::filesystem::path(path).stem().string(), [&](ve::Terrain& t) { t.subBiomes.push_back(ve::loadSubBiomeAsset(path)); });
}

/// "Savannah" -> "Savannah, grows Acacias, Dry grass".
std::string growsOf(std::initializer_list<const std::vector<ve::BiomePlant>*> lists)
{
    std::string grows;
    for (const auto* list : lists)
        for (const ve::BiomePlant& p : *list) grows += (grows.empty() ? "grows " : ", ") + std::filesystem::path(p.type).stem().string();
    return grows;
}

/// "Clearing" -> "own ground, only Aloes, no grass": what it makes different.
std::string changesOf(const ve::TerrainSubBiome& s)
{
    std::string out = s.parent.empty() ? "" : "in " + s.parent;
    const auto add = [&out](const std::string& what) { out += (out.empty() ? "" : ", ") + what; };
    if (s.ownGround) add("own ground");
    for (const bool grass : {false, true}) {
        const auto& rules = grass ? s.grass : s.foliage;
        std::string names;
        bool all = false;
        for (const ve::SubBiomePlant& p : rules) {
            if (p.type == "*") all = true;
            else names += (names.empty() ? "" : ", ") + std::filesystem::path(p.type).stem().string();
        }
        const std::string kind = grass ? "grass" : "foliage";
        if (replacesPlants(rules)) add(names.empty() ? "no " + kind : "only " + names);
        else if (!names.empty()) add("other " + names);
        else if (all) add("other " + kind);
    }
    return out;
}

/// Everything whose place can be shown on the ground, with its name in the list.
std::vector<std::pair<std::string, std::optional<ve::EditorTools::Spread>>> spreads(const ve::Terrain& terrain)
{
    using What = ve::Terrain::Spread;
    std::vector<std::pair<std::string, std::optional<ve::EditorTools::Spread>>> out{{"Nothing", std::nullopt}};
    const auto add = [&out](const char* kind, What what, const std::string& name) { out.push_back({std::string(kind) + ": " + name, ve::EditorTools::Spread{what, name}}); };
    for (const ve::TerrainBiome& b : terrain.biomes) add("Biome", What::Biome, b.name);
    for (const ve::TerrainSubBiome& s : terrain.subBiomes) add("Sub-biome", What::SubBiome, s.name);
    std::set<std::string> foliage, grass;
    const auto stem = [](const std::string& path) { return std::filesystem::path(path).stem().string(); };
    for (const ve::TerrainBiome& b : terrain.biomes) {
        for (const ve::BiomePlant& p : b.foliage) foliage.insert(stem(p.type));
        for (const ve::BiomePlant& p : b.grass) grass.insert(stem(p.type));
    }
    for (const ve::TerrainSubBiome& s : terrain.subBiomes) {
        for (const ve::SubBiomePlant& p : s.foliage) if (p.type != "*") foliage.insert(stem(p.type));
        for (const ve::SubBiomePlant& p : s.grass) if (p.type != "*") grass.insert(stem(p.type));
    }
    for (const std::string& n : foliage) add("Foliage", What::Foliage, n);
    for (const std::string& n : grass) add("Grass", What::Grass, n);
    return out;
}

/// Whether a plant goes by the terrain's maps (its `environment`).
bool needsMaps(const ve::Terrain& terrain, const ve::EditorTools::Spread& spread)
{
    using What = ve::Terrain::Spread;
    if (spread.what != What::Foliage && spread.what != What::Grass) return false;
    const auto asks = [&](const std::string& path) {
        return std::filesystem::path(path).stem().string() == spread.name && !ve::DataAssets::get(path)->value("environment", std::string()).empty();
    };
    const bool grass = spread.what == What::Grass;
    for (const ve::TerrainBiome& b : terrain.biomes)
        for (const ve::BiomePlant& p : grass ? b.grass : b.foliage)
            if (asks(p.type)) return true;
    for (const ve::TerrainSubBiome& s : terrain.subBiomes)
        for (const ve::SubBiomePlant& p : grass ? s.grass : s.foliage)
            if (p.type != "*" && asks(p.type)) return true;
    return false;
}

void addSpread(Shell& shell, const ve::Terrain& terrain, Form& form)
{
    ve::Editor& ed = shell.editor();
    form.addSection("Show where it grows");
    const auto all = spreads(terrain);
    std::vector<std::string> names;
    for (const auto& s : all) names.push_back(s.first);
    form.addValue(choice("Show", "spread", std::move(names),
                         [&ed, all] {
                             const auto at = std::find_if(all.begin(), all.end(), [&](const auto& s) { return s.second == ed.tools().spread; });
                             return at == all.end() ? 0 : int(at - all.begin());
                         },
                         [&ed, all](int i) { ed.tools().spread = all[size_t(std::clamp(i, 0, int(all.size()) - 1))].second; }));
    form.addText([&ed] { return ed.tools().spread ? QString::fromStdString(ed.spreadStatus()) : QString(); });
    form.addText([&ed] { return ed.tools().spread ? QString("Yellow: fully. Blue: a little. Dark: not at all.") : QString(); });
    form.addText([&shell, &ed] {
        const auto* t = selectedAs<ve::Terrain>(shell);
        return t && ed.tools().spread && !t->maps() && needsMaps(*t, *ed.tools().spread) ? QString("It has environment rules, which count once the terrain's maps are baked (below).") : QString();
    }, true);
}

/// Buttons that add a file to the terrain: one there is, or a new one.
void addFileButtons(Shell& shell, Form& form, const char* what, const char* extension, void (*add)(Shell&, const std::string&))
{
    form.addButtons({{QString("Add a %1...").arg(what), "A file, which other scenes may use too",
                      [&shell, what, extension, add] {
                          if (const auto path = pickAsset(&shell, shell.editor(), QString("Add a %1").arg(what), extension)) add(shell, *path);
                      }},
                     {QString("New %1...").arg(what), "Makes a new file and adds it", [&shell, extension, add] {
                          const std::string path = askNewAsset(shell, extension);
                          if (path.empty()) return;
                          add(shell, path);
                          shell.editor().openAsset(path);
                      }}});
}

void fillTerrain(Shell& shell, GameObject& object, Form& form)
{
    auto* terrain = dynamic_cast<ve::Terrain*>(&object);
    if (!terrain) return;
    ve::Editor& ed = shell.editor();
    ve::EditorTools& tools = ed.tools();
    using Mode = ve::Terrain::Brush::Mode;

    form.addSection("Shape and paint");
    std::vector<FormButton> modes;
    const auto mode = [&](const char* name, int m, const char* tip) { modes.push_back({name, tip, [&tools, m] {
        tools.terrain = m;
        if (m >= 0) tools.foliage = -1; // (one of them has the mouse)
    }, {}, [&tools, m] { return tools.terrain == m; }}); };
    mode("Off", -1, "The mouse selects and moves objects");
    mode("Raise", int(Mode::Raise), "Shift: lower instead");
    mode("Lower", int(Mode::Lower), "Shift: raise instead");
    mode("Smooth", int(Mode::Smooth), "Evens out bumps");
    mode("Flatten", int(Mode::Flatten), "Towards one height");
    mode("Paint", int(Mode::Paint), "A biome instead of the one there");
    form.addButtons(std::move(modes), 3);
    if (tools.terrain >= 0) {
        form.addValue(toolValue("Radius (m)", "brush.radius", tools.brush.radius, 1.0f, 200.0f, 0.2f));
        form.addValue(toolValue("Strength", "brush.strength", tools.brush.strength, 0.01f, 1.0f, 0.005f));
        if (tools.terrain == int(Mode::Flatten)) form.addValue(toolValue("Height (m)", "brush.height", tools.brush.height, 0.0f, 0.0f, 0.05f, "Ctrl+click in the view takes the height there"));
        if (tools.terrain == int(Mode::Paint) && !terrain->biomes.empty()) {
            std::vector<std::string> names;
            for (const ve::TerrainBiome& b : terrain->biomes) names.push_back(b.name);
            tools.brush.biome = std::clamp(tools.brush.biome, 0, int(names.size()) - 1);
            form.addValue(choice("Biome", "brush.biome", std::move(names), [&tools] { return tools.brush.biome; }, [&tools](int b) { tools.brush.biome = b; }));
        }
        form.addHint(tools.terrain == int(Mode::Flatten) ? "Drag in the view. Ctrl+click takes the height under the mouse." : "Drag in the view.");
    }
    const auto edited = [&shell] {
        const auto* t = selectedAs<ve::Terrain>(shell);
        return t ? t->editedTiles() : size_t(0);
    };
    form.addText([edited] { return edited() ? QString("Changed by hand: %1 tiles").arg(edited()) : QString("Nothing changed by hand yet"); });
    form.addButtons({{"Clear all edits", "Back to the generated ground (can be undone)",
                      [&shell, &ed] {
                          if (auto* t = selectedAs<ve::Terrain>(shell)) ed.clearTerrainEdits(*t);
                      },
                      [edited] { return edited() > 0; }}});

    addSpread(shell, *terrain, form);

    form.addSection("Biomes");
    form.addHint("Files that scenes share. The first one fills whatever the others leave; later ones lie over earlier ones. Lay puts an area of one where you want it.");
    const size_t count = terrain->biomes.size();
    for (size_t i = 0; i < count; ++i) {
        const ve::TerrainBiome& b = terrain->biomes[i];
        const glm::vec3 c = glm::clamp(b.color, 0.0f, 1.0f) * 255.0f;
        const QColor color(int(c.r), int(c.g), int(c.b));
        if (b.asset.empty()) {
            form.addItem(color, "Plain ground", "until there is a biome", {});
            continue;
        }
        const auto swap = [&shell, i](size_t with) {
            changeTerrain(shell, "Reorder biomes", [i, with](ve::Terrain& t) {
                if (std::max(i, with) < t.biomes.size()) std::swap(t.biomes[i], t.biomes[with]);
            });
        };
        form.addItem(color, text(b.name), text(growsOf({&b.foliage, &b.grass})),
                     {{"Lay", "Makes an area of it in front of the camera, over what the land has there: a TerrainMask, to move and resize", [&ed, name = b.name] { ed.createBiomeArea(name); }},
                      {"Edit", "Opens " + text(b.asset) + ", which every scene shares", [&ed, path = b.asset] { ed.openAsset(path); }},
                      {QString(QChar(0x2191)), "Earlier: under the others", [swap, i] { swap(i - 1); }, [i] { return i > 0; }},
                      {QString(QChar(0x2193)), "Later: over the others", [swap, i] { swap(i + 1); }, [i, count] { return i + 1 < count; }},
                      {QString(QChar(0x00d7)), "Takes it off this terrain", [&shell, i] {
                           changeTerrain(shell, "Remove biome", [i](ve::Terrain& t) {
                               if (i < t.biomes.size()) t.biomes.erase(t.biomes.begin() + std::ptrdiff_t(i));
                               if (t.biomes.empty()) t.biomes.push_back({});
                           });
                       }}});
    }
    addFileButtons(shell, form, "biome", ".biome", addBiome);

    form.addSection("Sub-biomes");
    form.addHint("What is different in some places of a biome: a clearing, an oasis, a river's bank. Lay one in front of the camera, name it in a river or a lake, or give it a coverage to lie by itself.");
    for (size_t i = 0; i < terrain->subBiomes.size(); ++i) {
        const ve::TerrainSubBiome& s = terrain->subBiomes[i];
        form.addItem(QColor(0x70, 0xb8, 0xc0), text(s.name), text(changesOf(s)),
                     {{"Lay", "Makes an area of it in front of the camera: a TerrainMask, to move and resize", [&ed, name = s.name] { ed.createSubBiomeArea(name); }},
                      {"Edit", "Opens " + text(s.asset) + ", which every scene shares", [&ed, path = s.asset] { ed.openAsset(path); }},
                      {QString(QChar(0x00d7)), "Takes it off this terrain", [&shell, i] {
                           changeTerrain(shell, "Remove sub-biome", [i](ve::Terrain& t) {
                               if (i < t.subBiomes.size()) t.subBiomes.erase(t.subBiomes.begin() + std::ptrdiff_t(i));
                           });
                       }}});
    }
    addFileButtons(shell, form, "sub-biome", ".subbiome", addSubBiome);
    addTerrainMaps(shell, form);
}

std::string terrainState(Shell& shell, GameObject& object)
{
    const auto* terrain = dynamic_cast<ve::Terrain*>(&object);
    if (!terrain) return {};
    std::string s = std::to_string(shell.editor().tools().terrain);
    for (const ve::TerrainBiome& b : terrain->biomes) {
        const glm::ivec3 c(b.color * 255.0f);
        s += "\n" + b.name + ":" + b.asset + ":" + std::to_string(c.r << 16 | c.g << 8 | c.b) + growsOf({&b.foliage, &b.grass});
    }
    for (const ve::TerrainSubBiome& b : terrain->subBiomes) s += "\n" + b.name + ":" + b.asset + changesOf(b);
    return s;
}

// -----------------------------------------------------------------------------
// Plants by hand
// -----------------------------------------------------------------------------

void fillFoliage(Shell& shell, GameObject& object, Form& form)
{
    const auto* terrain = dynamic_cast<ve::Terrain*>(&object);
    if (!terrain) return;
    const ve::Foliage* foliage = terrain->foliage();
    ve::Editor& ed = shell.editor();
    ve::EditorTools& tools = ed.tools();
    const std::vector<std::string> names = foliage ? foliage->layerNames() : std::vector<std::string>();
    if (!names.empty() && std::find(names.begin(), names.end(), tools.foliageLayer) == names.end()) tools.foliageLayer = names.front();

    form.addSection("Plants by hand");
    std::vector<FormButton> modes;
    const auto mode = [&](const char* name, int m, const char* tip) { modes.push_back({name, tip, [&tools, m] {
        tools.foliage = m;
        if (m >= 0) tools.terrain = -1;
    }, {}, [&tools, m] { return tools.foliage == m; }}); };
    mode("Off", -1, "The mouse selects and moves objects");
    mode("Place", 0, "Click: one. Drag: a row, as far apart as they usually stand");
    mode("Erase", 1, "Takes out what is under the brush");
    form.addButtons(std::move(modes));
    if (tools.foliage >= 0) {
        if (names.empty()) form.addText([] { return QString("Its biomes list no plants yet: open one with Edit."); }, true);
        if (tools.foliage == 1) form.addValue(toolValue("Every plant", "foliage.all", tools.foliageAllLayers, 0.0f, 0.0f, 0.0f));
        if (!names.empty() && (tools.foliage == 0 || !tools.foliageAllLayers))
            form.addValue(choice("Plant", "foliage.layer", names,
                                 [&tools, names] {
                                     const auto at = std::find(names.begin(), names.end(), tools.foliageLayer);
                                     return at == names.end() ? 0 : int(at - names.begin());
                                 },
                                 [&tools, names](int i) { tools.foliageLayer = names[size_t(i)]; }));
        if (tools.foliage == 1) form.addValue(toolValue("Radius (m)", "foliage.radius", tools.foliageRadius, 0.5f, 100.0f, 0.1f));
        form.addHint(tools.foliage == 0 ? "Click in the view for one, drag for a row." : "Drag in the view.");
    }
    const auto edits = [&shell] {
        const auto* e = selectedPart<ve::FoliageEdits>(shell);
        return e ? std::pair{e->added.size(), e->removed.size()} : std::pair{size_t(0), size_t(0)};
    };
    form.addText([edits] { return QString("%1 placed, %2 taken out").arg(edits().first).arg(edits().second); });
    form.addButtons({{"Clear all hand edits", "Only what grows by itself is left (can be undone)",
                      [&shell, &ed] {
                          if (auto* t = selectedAs<ve::Terrain>(shell)) ed.clearFoliageEdits(*t);
                      },
                      [edits] { return edits().first + edits().second > 0; }}});
}

std::string foliageState(Shell& shell, GameObject& object)
{
    const auto* terrain = dynamic_cast<ve::Terrain*>(&object);
    if (!terrain) return {};
    const ve::EditorTools& tools = shell.editor().tools();
    std::string s = std::to_string(tools.foliage) + (tools.foliageAllLayers ? "a" : "");
    if (const ve::Foliage* foliage = terrain->foliage())
        for (const std::string& n : foliage->layerNames()) s += "\n" + n;
    return s;
}

// -----------------------------------------------------------------------------
// Splines, rivers, lakes
// -----------------------------------------------------------------------------

/// The active selected point of the selected spline, or -1.
int activePoint(Shell& shell, ve::Spline*& spline)
{
    spline = selectedPart<ve::Spline>(shell);
    if (!spline) return -1;
    const std::vector<int> points = shell.editor().selectedSplinePoints(*spline);
    return points.empty() ? -1 : points.front();
}

void fillSpline(Shell& shell, GameObject& object, Form& form)
{
    auto* spline = object.getComponent<ve::Spline>();
    if (!spline) return;
    ve::Editor& ed = shell.editor();
    ve::EditorTools& tools = ed.tools();
    const auto* river = dynamic_cast<ve::River*>(&object);
    const auto on = [&shell](auto fn) {
        return [&shell, fn] {
            if (auto* s = selectedPart<ve::Spline>(shell)) fn(*s);
        };
    };

    form.addSection("Curve");
    form.addButtons({{"Edit points", "Click and drag them in the view  (Tab)", [&tools] { tools.splinePoints = !tools.splinePoints; }, {}, [&tools] { return tools.splinePoints; }}});
    form.addValue(toolValue("Snap to the ground", "spline.snap", tools.splineSnap, 0.0f, 0.0f, 0.0f, "Points that are added or dragged land on it"));
    form.addText([&shell] {
        auto* s = selectedPart<ve::Spline>(shell);
        return s ? QString("%1 points, %2 m").arg(s->points().size()).arg(double(s->path()->length()), 0, 'f', 1) : QString();
    });
    if (tools.splinePoints) form.addHint("Click: select, drag: move (Shift: up and down). Ctrl+click: add a point, on the curve one between. Alt+click: select more. Delete: remove.");
    form.addButtons({{"Select all", "Every point", on([&ed](ve::Spline& s) { ed.selectAllSplinePoints(s); })},
                     {"Reverse", "Its last point becomes the first", on([&ed](ve::Spline& s) { ed.reverseSpline(s); })},
                     {"To ground", "Puts every point on the terrain", on([&ed](ve::Spline& s) { ed.dropSplineToGround(s); })}});

    const std::vector<int> points = ed.selectedSplinePoints(*spline);
    if (!points.empty()) {
        form.addSection("Selected point");
        form.addHint(points.size() == 1 ? QString("Point %1").arg(points[0]) : QString("Point %1 and %2 more: width and the values below change on all of them").arg(points[0]).arg(points.size() - 1));
        const auto value = [&](const std::string& label, const std::string& name, FieldKind kind, float max, float speed, const std::string& tip, int channel, auto get, auto set) {
            return FormValue{.label = text(label), .field = {.name = name, .kind = kind, .min = 0.0f, .max = max, .speed = speed, .tooltip = tip},
                             .get = [&shell, get] {
                                 ve::Spline* s = nullptr;
                                 const int i = activePoint(shell, s);
                                 return i < 0 ? Json() : get(s->points()[size_t(i)]);
                             },
                             .set = [&shell, &ed, set, channel](const Json& v) {
                                 ve::Spline* s = nullptr;
                                 const int i = activePoint(shell, s);
                                 if (i < 0) return;
                                 ve::SplinePoint p = s->points()[size_t(i)];
                                 p.channels.resize(s->channels().size(), 1.0f);
                                 set(p, v);
                                 ed.beginChange();
                                 ed.setSelectedSplinePoints(*s, p, channel);
                             }};
        };
        form.addValue(value("Position", "point.position", FieldKind::Vec3, 0.0f, 0.05f, "From the object (m)", ve::Editor::kSplinePosition,
                            [](const ve::SplinePoint& p) { return Json{p.position.x, p.position.y, p.position.z}; },
                            [](ve::SplinePoint& p, const Json& v) { p.position = {v[0].get<float>(), v[1].get<float>(), v[2].get<float>()}; }));
        FormValue width = value("Width", "point.width", FieldKind::Float, 100.0f, 0.01f, river ? "Times the river's width" : "", ve::Editor::kSplineWidth, [](const ve::SplinePoint& p) { return Json(p.width); },
                                [](ve::SplinePoint& p, const Json& v) { p.width = v.get<float>(); });
        if (river)
            width.note = [&shell] {
                ve::Spline* s = nullptr;
                const int i = activePoint(shell, s);
                const auto* r = selectedAs<ve::River>(shell);
                return i < 0 || !r ? QString() : QString("= %1 m").arg(double(r->width * s->points()[size_t(i)].width), 0, 'f', 1);
            };
        form.addValue(std::move(width));
        for (size_t c = 0; c < spline->channels().size(); ++c) {
            const ve::Editor::SplineChannel info = ve::Editor::splineChannel(*spline, c);
            const auto at = [c](const ve::SplinePoint& p) { return c < p.channels.size() ? p.channels[c] : 1.0f; };
            FormValue v = value(readable(info.name).toStdString(), "point." + info.name, info.toggle ? FieldKind::Bool : FieldKind::Float, info.toggle ? 0.0f : info.max, 0.01f, info.tooltip, int(c),
                                [at, toggle = info.toggle](const ve::SplinePoint& p) { return toggle ? Json(at(p) >= 0.5f) : Json(at(p)); },
                                [c, toggle = info.toggle](ve::SplinePoint& p, const Json& j) { p.channels[c] = toggle ? (j.get<bool>() ? 1.0f : 0.0f) : j.get<float>(); });
            if (info.base >= 0.0f)
                v.note = [&shell, at, c] {
                    ve::Spline* s = nullptr;
                    const int i = activePoint(shell, s);
                    if (i < 0) return QString();
                    const ve::Editor::SplineChannel now = ve::Editor::splineChannel(*s, c);
                    return QString("= %1 %2").arg(double(now.base * at(s->points()[size_t(i)])), 0, 'f', 2).arg(text(now.unit));
                };
            form.addValue(std::move(v));
        }
        form.addButtons({{"Remove point", "Delete, in the view", on([&ed](ve::Spline& s) { ed.removeSelectedSplinePoint(s); })}});
    }

    if (!river) return;
    form.addSection("River");
    for (const bool mouth : {false, true}) {
        const auto join = [&shell, &ed, mouth] {
            const auto* r = selectedAs<ve::River>(shell);
            return r ? ed.riverJoin(*r, mouth) : ve::Editor::RiverJoin{};
        };
        form.addText([join, mouth] {
            const ve::Editor::RiverJoin j = join();
            const QString where = mouth ? "Flows into " : "Leaves ";
            if (j.water.empty()) return where + "nothing. Drag its " + (mouth ? "last" : "first") + " point onto a river or into a lake to join them.";
            return where + text(j.water) + (j.named ? "" : " (they touch)");
        });
        if (join().named)
            form.addButtons({{mouth ? "Unjoin its mouth" : "Unjoin its source", "Its end no longer follows that water", [&shell, &ed, mouth] {
                                  if (auto* r = selectedAs<ve::River>(shell)) ed.unjoinRiver(*r, mouth);
                              }}});
    }
    form.addButtons({{"Profile", "Its heights from the source to the mouth, with its locks", [&shell] { shell.showPanel("river"); }}});
}

std::string splineState(Shell& shell, GameObject& object)
{
    auto* spline = object.getComponent<ve::Spline>();
    if (!spline) return {};
    ve::Editor& ed = shell.editor();
    std::string s = ed.tools().splinePoints ? "edit" : "";
    for (const int i : ed.selectedSplinePoints(*spline)) s += " " + std::to_string(i);
    for (const std::string& c : spline->channels()) s += "\n" + c;
    if (const auto* river = dynamic_cast<ve::River*>(&object))
        for (const bool mouth : {false, true}) s += ed.riverJoin(*river, mouth).named ? "\nnamed" : "\n";
    return s;
}

// -----------------------------------------------------------------------------
// Reflection probes
// -----------------------------------------------------------------------------

void addMirrorBalls(ve::Editor& ed, Form& form)
{
    form.addValue({.label = "Show mirror balls", .field = {.name = "probes.show", .kind = FieldKind::Bool, .tooltip = "One at each capture point near the camera"},
                   .get = [&ed] { return Json(ed.reflectionProbesShown()); }, .set = [&ed](const Json& on) { ed.showReflectionProbes(on.get<bool>()); }});
}

void fillProbe(Shell& shell, GameObject& object, Form& form)
{
    ve::Editor& ed = shell.editor();
    if (object.getComponent<ve::ReflectionProbe>()) {
        const auto about = [&shell, &ed](std::string (ve::Editor::*what)(const ve::ReflectionProbe&) const) {
            return [&shell, &ed, what] {
                const auto* probe = selectedPart<ve::ReflectionProbe>(shell);
                return probe ? text((ed.*what)(*probe)) : QString();
            };
        };
        form.addSection("Reflections");
        form.addText(about(&ve::Editor::probeProblem), true);
        form.addText(about(&ve::Editor::probeState));
        form.addButtons({{"Capture again", "After a change it doesn't notice by itself:\nterrain, foliage, a texture, things that aren't static",
                          [&shell] {
                              if (auto* probe = selectedPart<ve::ReflectionProbe>(shell)) probe->refresh();
                          }},
                         {"Capture all", "Every probe of the scene, each when the camera comes near.\nvecook --world does all of them in one go.", [&ed] { ed.captureProbes(); }}});
        addMirrorBalls(ed, form);
    }
    if (object.getComponent<ve::ReflectionProbeGrid>()) {
        form.addSection("Probe grid");
        form.addButtons({{"Place probes", "Instead of those it placed before.\nThey are ordinary objects under this one: move, fit or delete them.",
                          [&shell, &ed] {
                              if (auto* grid = selectedPart<ve::ReflectionProbeGrid>(shell)) ed.placeProbes(*grid);
                          }},
                         {"Remove placed", "Only the ones it placed", [&shell, &ed] {
                              if (auto* grid = selectedPart<ve::ReflectionProbeGrid>(shell)) ed.removeProbes(*grid);
                          }}});
        addMirrorBalls(ed, form);
    }
}

std::string probeState(Shell&, GameObject& object)
{
    return std::string(object.getComponent<ve::ReflectionProbe>() ? "p" : "") + (object.getComponent<ve::ReflectionProbeGrid>() ? "g" : "");
}

// -----------------------------------------------------------------------------

class ToolsPanel : public QWidget {
public:
    explicit ToolsPanel(Shell& shell) : m_shell(shell), m_editor(shell.editor())
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        m_form = new Form(shell);
        // (What was changed in the scene: one undo step. A tool's own values changed nothing.)
        m_form->onDone = [this] {
            GameObject* o = m_editor.selected();
            if (m_editor.changing()) m_editor.endChange(o && o->getComponent<ve::Spline>() ? "Edit spline point" : "Edit terrain");
        };
        layout->addWidget(m_form);
        shell.every(0.05, this, [this] { refresh(); });
    }

private:
    /// The object the tools are for: one alone.
    GameObject* object() const { return m_editor.selection().size() == 1 && m_editor.mode() == ve::Editor::Mode::Edit ? m_editor.selected() : nullptr; }

    void refresh()
    {
        GameObject* o = object();
        std::string now = o ? std::to_string(o->id()) : "none";
        for (const ToolPart& part : m_shell.tools())
            if (o && part.state) now += "\f" + part.state(m_shell, *o);
        if (now == m_state) return m_form->refresh();
        const bool same = now.substr(0, now.find('\f')) == m_state.substr(0, m_state.find('\f'));
        if (same && m_form->busy()) return; // (when the edit is done)
        m_state = now;
        m_form->clear(same);
        bool any = false;
        if (o)
            for (const ToolPart& part : m_shell.tools()) {
                part.fill(m_shell, *o, *m_form);
                any |= part.state && !part.state(m_shell, *o).empty();
            }
        if (!any) m_form->addHint("Tools for the selected object: a terrain, a river, lake, road or another curve, a reflection probe.");
        m_form->refresh();
    }

    Shell& m_shell;
    ve::Editor& m_editor;
    Form* m_form;
    std::string m_state; ///< what the form was filled for
};

} // namespace

void addTools(Shell& shell)
{
    shell.addTools({fillTerrain, terrainState});
    shell.addTools({fillFoliage, foliageState});
    shell.addTools({fillSpline, splineState});
    shell.addTools({fillProbe, probeState});
    shell.addPanel({.id = "tools", .title = "Tools", .area = Area::LeftBottom, .make = [](Shell& s) { return new ToolsPanel(s); }});
}

} // namespace veditor
