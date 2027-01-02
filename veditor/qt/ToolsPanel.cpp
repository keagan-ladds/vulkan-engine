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
FormValue toolValue(const char* label, const char* name, T& value, float min, float max, float speed, const char* tip = "", const char* unit = "")
{
    ve::FieldInfo field{.name = name, .kind = std::is_same_v<T, bool> ? FieldKind::Bool : FieldKind::Float, .min = min, .max = max, .speed = speed, .tooltip = tip};
    field.unit = unit;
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
    form.addSection("Coverage preview");
    const auto all = spreads(terrain);
    std::vector<std::string> names;
    for (const auto& s : all) names.push_back(s.first);
    form.addValue(choice("Show coverage of", "spread", std::move(names),
                         [&ed, all] {
                             const auto at = std::find_if(all.begin(), all.end(), [&](const auto& s) { return s.second == ed.tools().spread; });
                             return at == all.end() ? 0 : int(at - all.begin());
                         },
                         [&ed, all](int i) { ed.tools().spread = all[size_t(std::clamp(i, 0, int(all.size()) - 1))].second; }));
    form.addText([&ed] { return ed.tools().spread ? QString::fromStdString(ed.spreadStatus()) : QString(); });
    form.addText([&ed] { return ed.tools().spread ? QString("Yellow is full coverage, blue is sparse, dark is none.") : QString(); });
    form.addText([&shell, &ed] {
        const auto* t = selectedAs<ve::Terrain>(shell);
        return t && ed.tools().spread && !t->maps() && needsMaps(*t, *ed.tools().spread) ? QString("This plant has environment rules, which apply once the terrain maps are baked (see Terrain maps).") : QString();
    }, true);
}

/// Buttons that add a file to the terrain: one there is, or a new one.
void addFileButtons(Shell& shell, Form& form, const char* what, const char* extension, void (*add)(Shell&, const std::string&))
{
    form.addButtons({{QString("Add %1...").arg(what), "Adds an existing file, which several scenes can share.",
                      [&shell, what, extension, add] {
                          if (const auto path = pickAsset(&shell, shell, QString("Add %1").arg(what), extension)) add(shell, *path);
                      }},
                     {QString("New %1...").arg(what), "Creates a new file and adds it to this terrain.", [&shell, extension, add] {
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

    form.addSection("Sculpt and paint");
    std::vector<FormButton> modes;
    const auto mode = [&](const char* name, int m, const char* tip) { modes.push_back({name, tip, [&tools, m] {
        tools.terrain = m;
        if (m >= 0) tools.foliage = -1; // (one of them has the mouse)
    }, {}, [&tools, m] { return tools.terrain == m; }}); };
    mode("Off", -1, "Selects and moves objects as usual.");
    mode("Raise", int(Mode::Raise), "Raises the ground under the brush. Hold Shift to lower it.");
    mode("Lower", int(Mode::Lower), "Lowers the ground under the brush. Hold Shift to raise it.");
    mode("Smooth", int(Mode::Smooth), "Evens out bumps and steep steps.");
    mode("Flatten", int(Mode::Flatten), "Levels the ground toward a set height.");
    mode("Paint", int(Mode::Paint), "Paints a biome over the one that is there.");
    form.addButtons(std::move(modes), 3);
    if (tools.terrain >= 0) {
        form.addValue(toolValue("Brush radius", "brush.radius", tools.brush.radius, 1.0f, 200.0f, 0.2f, "Distance from the middle of the brush to its edge.", "m"));
        form.addValue(toolValue("Brush strength", "brush.strength", tools.brush.strength, 0.01f, 1.0f, 0.005f, "How fast the brush changes the ground."));
        if (tools.terrain == int(Mode::Flatten)) form.addValue(toolValue("Target height", "brush.height", tools.brush.height, 0.0f, 0.0f, 0.05f, "Height the ground is leveled to. Ctrl+click in the view picks it from the terrain.", "m"));
        if (tools.terrain == int(Mode::Paint) && !terrain->biomes.empty()) {
            std::vector<std::string> names;
            for (const ve::TerrainBiome& b : terrain->biomes) names.push_back(b.name);
            tools.brush.biome = std::clamp(tools.brush.biome, 0, int(names.size()) - 1);
            form.addValue(choice("Biome", "brush.biome", std::move(names), [&tools] { return tools.brush.biome; }, [&tools](int b) { tools.brush.biome = b; }));
        }
        form.addHint(tools.terrain == int(Mode::Flatten) ? "Drag in the view to level the ground. Ctrl+click picks the target height." : "Drag in the view to use the brush.");
    }
    const auto edited = [&shell] {
        const auto* t = selectedAs<ve::Terrain>(shell);
        return t ? t->editedTiles() : size_t(0);
    };
    form.addText([edited] { return edited() ? QString("%1 tiles edited by hand").arg(edited()) : QString("No hand edits yet"); });
    form.addButtons({{"Clear hand edits", "Restores the generated ground. This can be undone.",
                      [&shell, &ed] {
                          if (auto* t = selectedAs<ve::Terrain>(shell)) ed.clearTerrainEdits(*t);
                      },
                      [edited] { return edited() > 0; }}});

    addSpread(shell, *terrain, form);

    form.addSection("Biomes");
    form.addHint("Biomes higher in the list cover the ones below. The last one fills the rest.");
    const size_t count = terrain->biomes.size();
    for (size_t i = count; i-- > 0;) { // (the terrain has the lowest one first)
        const ve::TerrainBiome& b = terrain->biomes[i];
        const glm::vec3 c = glm::clamp(b.color, 0.0f, 1.0f) * 255.0f;
        const QColor color(int(c.r), int(c.g), int(c.b));
        if (b.asset.empty()) {
            form.addItem(color, "Plain ground", "Used until a biome is added.", {});
            continue;
        }
        const auto swap = [&shell, i](size_t with) {
            changeTerrain(shell, "Reorder biomes", [i, with](ve::Terrain& t) {
                if (std::max(i, with) < t.biomes.size()) std::swap(t.biomes[i], t.biomes[with]);
            });
        };
        form.addItem(color, text(b.name), text(growsOf({&b.foliage, &b.grass})),
                     {{"Place area", "Adds an area of this biome in front of the camera, which you can move and resize.", [&ed, name = b.name] { ed.createBiomeArea(name); }},
                      {"Edit", "Opens " + text(b.asset) + ". Changes affect every scene that uses it.", [&ed, path = b.asset] { ed.openAsset(path); }},
                      {QString(QChar(0x2191)), "Moves it up, over the others.", [swap, i] { swap(i + 1); }, [i, count] { return i + 1 < count; }},
                      {QString(QChar(0x2193)), "Moves it down, under the others.", [swap, i] { swap(i - 1); }, [i] { return i > 0; }},
                      {QString(QChar(0x00d7)), "Removes it from this terrain. The file stays.", [&shell, i] {
                           changeTerrain(shell, "Remove biome", [i](ve::Terrain& t) {
                               if (i < t.biomes.size()) t.biomes.erase(t.biomes.begin() + std::ptrdiff_t(i));
                               if (t.biomes.empty()) t.biomes.push_back({});
                           });
                       }}});
    }
    addFileButtons(shell, form, "biome", ".biome", addBiome);

    form.addSection("Sub-biomes");
    form.addHint("Variations inside a biome, such as a clearing or a river bank. Place an area, name one in a river or lake, or give it a coverage to spread by itself.");
    for (size_t i = 0; i < terrain->subBiomes.size(); ++i) {
        const ve::TerrainSubBiome& s = terrain->subBiomes[i];
        form.addItem(QColor(0x70, 0xb8, 0xc0), text(s.name), text(changesOf(s)),
                     {{"Place area", "Adds an area of this sub-biome in front of the camera, which you can move and resize.", [&ed, name = s.name] { ed.createSubBiomeArea(name); }},
                      {"Edit", "Opens " + text(s.asset) + ". Changes affect every scene that uses it.", [&ed, path = s.asset] { ed.openAsset(path); }},
                      {QString(QChar(0x00d7)), "Removes it from this terrain. The file stays.", [&shell, i] {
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

    form.addSection("Place plants");
    std::vector<FormButton> modes;
    const auto mode = [&](const char* name, int m, const char* tip) { modes.push_back({name, tip, [&tools, m] {
        tools.foliage = m;
        if (m >= 0) tools.terrain = -1;
    }, {}, [&tools, m] { return tools.foliage == m; }}); };
    mode("Off", -1, "Selects and moves objects as usual.");
    mode("Place", 0, "Click to place one plant, drag to place a row at natural spacing.");
    mode("Erase", 1, "Removes plants under the brush.");
    form.addButtons(std::move(modes));
    if (tools.foliage >= 0) {
        if (names.empty()) form.addText([] { return QString("This terrain's biomes have no plants yet. Open a biome with Edit to add some."); }, true);
        if (tools.foliage == 1) form.addValue(toolValue("All plants", "foliage.all", tools.foliageAllLayers, 0.0f, 0.0f, 0.0f, "Erases every kind of plant. Off erases only the chosen one."));
        if (!names.empty() && (tools.foliage == 0 || !tools.foliageAllLayers))
            form.addValue(choice("Plant", "foliage.layer", names,
                                 [&tools, names] {
                                     const auto at = std::find(names.begin(), names.end(), tools.foliageLayer);
                                     return at == names.end() ? 0 : int(at - names.begin());
                                 },
                                 [&tools, names](int i) { tools.foliageLayer = names[size_t(i)]; }));
        if (tools.foliage == 1) form.addValue(toolValue("Brush radius", "foliage.radius", tools.foliageRadius, 0.5f, 100.0f, 0.1f, "Distance from the middle of the eraser to its edge.", "m"));
        form.addHint(tools.foliage == 0 ? "Click in the view to place a plant, drag to place a row." : "Drag in the view to erase plants.");
    }
    const auto edits = [&shell] {
        const auto* e = selectedPart<ve::FoliageEdits>(shell);
        return e ? std::pair{e->added.size(), e->removed.size()} : std::pair{size_t(0), size_t(0)};
    };
    form.addText([edits] { return QString("%1 placed, %2 removed").arg(edits().first).arg(edits().second); });
    form.addButtons({{"Clear placed plants", "Restores the plants that grow by themselves. This can be undone.",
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
    form.addButtons({{"Edit points", "Shows the curve's points in the view, to select and move them (Tab).", [&tools] { tools.splinePoints = !tools.splinePoints; }, {}, [&tools] { return tools.splinePoints; }}});
    form.addValue(toolValue("Snap to ground", "spline.snap", tools.splineSnap, 0.0f, 0.0f, 0.0f, "Points you add or drag stay on the terrain."));
    form.addText([&shell] {
        auto* s = selectedPart<ve::Spline>(shell);
        return s ? QString("%1 points, %2 m").arg(s->points().size()).arg(double(s->path()->length()), 0, 'f', 1) : QString();
    });
    if (tools.splinePoints) form.addHint("Drag a point to move it, with Shift up and down. Ctrl+click adds a point, Alt+click selects several, Delete removes them.");
    form.addButtons({{"Select all", "Selects every point.", on([&ed](ve::Spline& s) { ed.selectAllSplinePoints(s); })},
                     {"Reverse", "Swaps the curve's start and end.", on([&ed](ve::Spline& s) { ed.reverseSpline(s); })},
                     {"Drop to ground", "Moves every point onto the terrain.", on([&ed](ve::Spline& s) { ed.dropSplineToGround(s); })}});

    const std::vector<int> points = ed.selectedSplinePoints(*spline);
    if (!points.empty()) {
        form.addSection("Selected point");
        form.addHint(points.size() == 1 ? QString("Point %1").arg(points[0]) : QString("Point %1 and %2 more. Width and the values below change on all of them.").arg(points[0]).arg(points.size() - 1));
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
        FormValue position = value("Position", "point.position", FieldKind::Vec3, 0.0f, 0.05f, "Position relative to the object.", ve::Editor::kSplinePosition,
                            [](const ve::SplinePoint& p) { return Json{p.position.x, p.position.y, p.position.z}; },
                            [](ve::SplinePoint& p, const Json& v) { p.position = {v[0].get<float>(), v[1].get<float>(), v[2].get<float>()}; });
        position.field.unit = "m";
        form.addValue(std::move(position));
        FormValue width = value("Width", "point.width", FieldKind::Float, 100.0f, 0.01f, river ? "Multiplies the river's width at this point." : "Width of the curve at this point.", ve::Editor::kSplineWidth, [](const ve::SplinePoint& p) { return Json(p.width); },
                                [](ve::SplinePoint& p, const Json& v) { p.width = v.get<float>(); });
        if (!river) width.field.unit = "m";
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
        form.addButtons({{"Remove point", "Removes the selected points (Delete in the view).", on([&ed](ve::Spline& s) { ed.removeSelectedSplinePoint(s); })}});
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
            const QString where = mouth ? "Mouth: flows into " : "Source: flows out of ";
            if (j.water.empty()) return where + "nothing. Drag its " + (mouth ? "last" : "first") + " point onto a river or lake to connect them.";
            return where + text(j.water) + (j.named ? "" : " (touching, not connected)");
        });
        if (join().named)
            form.addButtons({{mouth ? "Disconnect mouth" : "Disconnect source", "This end of the river no longer follows that water.", [&shell, &ed, mouth] {
                                  if (auto* r = selectedAs<ve::River>(shell)) ed.unjoinRiver(*r, mouth);
                              }}});
    }
    form.addButtons({{"Show height profile", "Plots the river's height from source to mouth, where you can lock points.", [&shell] { shell.showPanel("river"); }}});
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
    form.addValue({.label = "Show mirror balls", .field = {.name = "probes.show", .kind = FieldKind::Bool, .tooltip = "Shows a mirror ball at each probe near the camera."},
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
        form.addSection("Reflection probe");
        form.addText(about(&ve::Editor::probeProblem), true);
        form.addText(about(&ve::Editor::probeState));
        form.addButtons({{"Capture", "Updates this probe. Needed after changes to terrain, plants, textures or moving objects.",
                          [&shell] {
                              if (auto* probe = selectedPart<ve::ReflectionProbe>(shell)) probe->refresh();
                          }},
                         {"Capture all", "Updates every probe of the scene as the camera comes near it.", [&ed] { ed.captureProbes(); }}});
        addMirrorBalls(ed, form);
    }
    if (object.getComponent<ve::ReflectionProbeGrid>()) {
        form.addSection("Reflection probe grid");
        form.addButtons({{"Place probes", "Fills the area with probes, replacing those placed before. You can move, resize or delete each one.",
                          [&shell, &ed] {
                              if (auto* grid = selectedPart<ve::ReflectionProbeGrid>(shell)) ed.placeProbes(*grid);
                          }},
                         {"Remove probes", "Removes the probes this grid placed.", [&shell, &ed] {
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
        if (!any) m_form->addHint("Select a terrain, river, lake, road, curve or reflection probe to see its tools here.");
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
