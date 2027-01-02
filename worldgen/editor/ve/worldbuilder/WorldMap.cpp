#include "ve/worldbuilder/WorldMap.hpp"

#include "ve/assets/AssetManager.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/Jobs.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Prefab.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/Spline.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/TerrainSpline.hpp"
#include "ve/world/WaterBody.hpp"
#include "ve/worldgen/Bake.hpp"
#include "ve/worldgen/Check.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace ve::worldbuilder {

using namespace worldgen;

namespace {

using Type = LandFeature::Type;
using Kind = LandShape::Kind;
using ToolKind = WorldMap::Tool::Kind;
namespace fs = std::filesystem;

constexpr float kRoughCell = 32.0f; // sample distance (m) of the picture that follows a drag
constexpr float kPause = 0.8f;      // seconds without a change before the eroded picture is made
constexpr float kGrab = 9.0f;       // how near a handle the mouse must be (interface units)

constexpr uint32_t rgba(int r, int g, int b, int a) { return uint32_t(a) << 24 | uint32_t(b) << 16 | uint32_t(g) << 8 | uint32_t(r); }
constexpr uint32_t kWhite = rgba(255, 255, 255, 255);
constexpr uint32_t kChosen = rgba(255, 230, 60, 255); // the selected shape, and the one being drawn

uint32_t biomeColour(const Recipe& recipe, const std::string& biome)
{
    int index = 0;
    for (const auto& [value, name] : recipe.biomes) {
        if (name == biome) break;
        ++index;
    }
    const glm::vec3 c = worldgen::biomeColour(index) * 255.0f;
    return rgba(int(c.r), int(c.g), int(c.b), 255);
}

std::string lengthText(float metres)
{
    return metres < 1000.0f ? std::format("{:.0f} m", metres) : std::format("{:.1f} km", metres / 1000.0f);
}

// An error's text as a sentence: "can't read world.json" -> "Can't read world.json."
std::string sentence(std::string text)
{
    const std::string word = text.substr(0, text.find(' '));
    if (!word.empty() && word[0] >= 'a' && word[0] <= 'z' && word.find_first_of("./\\:") == std::string::npos) text[0] = char(text[0] - 'a' + 'A'); // (a path stays as it is)
    if (!text.empty() && text.back() != '.') text += '.';
    return text;
}

} // namespace


const char* WorldMap::typeLabel(Type type)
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
    return "";
}

const char* WorldMap::typeHelp(Type type)
{
    switch (type) {
    case Type::Valley: return "Draws low ground along a line, from its high end to its low end.\nThe land rises on both sides. Add the river itself in the scene.";
    case Type::Plain: return "Draws level ground at one height, such as a marsh just above the water.";
    case Type::Hill: return "Draws a hill with a round top that rises from the ground around it.";
    case Type::Plateau: return "Draws a hill with a flat top that rises from the ground around it.";
    case Type::Mountains: return "Draws high ground with peaks and foothills.\nWith the shape Map border, it closes the world in.";
    case Type::Lake: return "Draws ground below the sea level. Add the water itself in the scene.\nThe world needs a \"seaLevel\" in world.json.";
    case Type::Area: return "Marks a named place without changing the ground.\nUse it to set a biome, or to limit a layer to this place.";
    }
    return "";
}

uint32_t WorldMap::typeColour(Type type)
{
    switch (type) {
    case Type::Valley: return rgba(120, 215, 255, 255);
    case Type::Plain: return rgba(170, 235, 150, 255);
    case Type::Hill: return rgba(255, 205, 130, 255);
    case Type::Plateau: return rgba(255, 170, 95, 255);
    case Type::Mountains: return rgba(245, 245, 245, 255);
    case Type::Lake: return rgba(80, 150, 255, 255);
    case Type::Area: return rgba(225, 150, 245, 255);
    }
    return kWhite;
}

LandShape::Kind WorldMap::usualShape(Type type)
{
    if (type == Type::Valley) return Kind::Line;
    return type == Type::Hill || type == Type::Lake || type == Type::Area ? Kind::Round : Kind::Outline;
}

// What a worker does, and what it hands back once `job` is done.
struct WorldMap::Work {
    jobs::Handle job;
    std::atomic<bool> stop{false};
    std::mutex mutex;
    std::string step; // what it is at (mutex)
    uint64_t version = 0;
    bool ok = false;
    std::string error;
    std::shared_ptr<CanvasImage> pictures[2];
    Grid<float> ground;
    double seconds = 0.0;
    std::vector<std::string> findings;
    std::string warning;

    // Both pictures of a map.
    void paint(const Recipe& recipe, const BakeResult& result, int pixels)
    {
        for (int k = 0; k < 2; ++k) {
            const std::vector<uint8_t> rgb = previewPixels(recipe, result, pixels, k == 1);
            pictures[k] = std::make_shared<CanvasImage>();
            pictures[k]->width = pictures[k]->height = pixels;
            std::vector<uint8_t>& to = pictures[k]->pixels;
            to.resize(rgb.size() / 3 * 4);
            for (size_t i = 0; i < rgb.size() / 3; ++i) {
                for (size_t c = 0; c < 3; ++c) to[4 * i + c] = rgb[3 * i + c];
                to[4 * i + 3] = 255;
            }
        }
    }
};

WorldMap::~WorldMap()
{
    for (const auto& work : {m_rough, m_eroded, m_bake})
        if (work) work->stop = true, work->job.cancel(); // (they own what they use)
}

void WorldMap::say(std::string message, bool bad)
{
    m_message = std::move(message);
    m_bad = bad;
}

// -----------------------------------------------------------------------------
// Worlds
// -----------------------------------------------------------------------------

void WorldMap::findWorlds()
{
    m_worlds.clear();
    std::error_code ec;
    for (const fs::path& root : m_engine.assets().searchPaths())
        for (const auto& entry : fs::directory_iterator(root / "worlds", ec))
            if (fs::exists(entry.path() / "world.json", ec)) m_worlds.push_back(entry.path());
    std::sort(m_worlds.begin(), m_worlds.end());
    m_worlds.erase(std::unique(m_worlds.begin(), m_worlds.end(), [](const fs::path& a, const fs::path& b) { return a.filename() == b.filename(); }), m_worlds.end());
}

bool WorldMap::openWorld(const fs::path& folder)
{
    std::unique_ptr<LandEditor> land;
    try {
        land = std::make_unique<LandEditor>(folder);
    } catch (const std::exception& e) {
        say("Couldn't open " + folder.filename().string() + ". " + sentence(e.what()), true);
        return false;
    }
    for (const auto& work : {m_rough, m_eroded})
        if (work) work->stop = true, work->job.cancel();
    m_rough = m_eroded = nullptr;
    const bool same = m_land && m_land->folder() == folder;
    m_land = std::move(land);
    m_roughVersion = m_erodedVersion = m_failedVersion = m_seenVersion = 0;
    m_point = m_handle = -1;
    m_moving = false;
    m_drawing.clear();
    m_tool = {};
    m_diskChanged = false;
    m_marksAge = 1e9f;
    m_findings.clear();
    if (!same) {
        m_scale = 0.0f;
        for (auto& picture : m_pictures) picture.reset();
        m_ground = {};
        regionBiome = m_land->recipe().biomes.empty() ? "" : m_land->recipe().biomes.begin()->second;
    }
    say("Opened " + folder.filename().string() + ".");
    return true;
}

fs::path WorldMap::worldsFolder() const
{
    const auto& roots = m_engine.assets().searchPaths();
    return (roots.empty() ? fs::path() : roots.front()) / "worlds";
}

bool WorldMap::createWorld(const worldgen::NewWorld& world)
{
    fs::path folder;
    try {
        folder = worldgen::createWorld(worldsFolder(), world);
    } catch (const std::exception& e) {
        say(sentence(e.what()), true);
        return false;
    }
    findWorlds();
    if (!openWorld(folder)) return false;
    say("Created " + world.name + ".");
    return true;
}

bool WorldMap::baked() const
{
    std::error_code ec;
    return m_land && fs::exists(m_land->folder() / "baked" / "height.r16", ec);
}

void WorldMap::applyTo(Terrain& terrain) const
{
    if (!m_land) return;
    const worldgen::Recipe& recipe = m_land->recipe();
    const std::string folder = "worlds/" + m_land->folder().filename().generic_string() + "/baked/";
    terrain.heightmap = folder + "height.r16";
    terrain.size = recipe.size;
    terrain.heightRange = recipe.heightRange;
    terrain.proceduralOnHeightmap = 0.0f;
    terrain.borderHeight = terrain.borderNoise = 0.0f;
    terrain.borderStart = terrain.borderRockStart = recipe.size; // (rocky ground at the rim: none)
    terrain.borderEnd = terrain.borderRockEnd = recipe.size + 1.0f;
    terrain.mapsFolder.clear(); // (the world's own, once they are baked)
    terrain.biomeMap = recipe.biomes.empty() ? "" : folder + "biomes.png";
    terrain.biomeMapNames.clear();
    for (const auto& [value, name] : recipe.biomes) terrain.biomeMapNames += (terrain.biomeMapNames.empty() ? "" : ", ") + name + ":" + std::to_string(value);
}

bool WorldMap::save()
{
    if (!m_land) return false;
    try {
        m_land->endChange();
        m_land->save();
    } catch (const std::exception& e) {
        say("Couldn't save the world. " + sentence(e.what()), true);
        return false;
    }
    m_diskChanged = false;
    say("Saved.");
    return true;
}

// The open scene's terrain, and what stands on it.
void WorldMap::readScene()
{
    m_marksAge = 0.0f;
    m_marks.clear();
    m_sceneUsesIt = false;
    Scene& scene = m_engine.scene();
    Terrain* terrain = Terrain::find(scene);
    if (!terrain || terrain->heightmap.empty()) return;
    fs::path folder;
    try {
        folder = m_engine.assets().resolve(terrain->heightmap).parent_path().parent_path();
    } catch (const std::exception&) { // (not baked yet: by its name)
        folder = fs::path(terrain->heightmap).parent_path().parent_path();
    }
    if (!m_land) {
        for (const fs::path& world : m_worlds)
            if (world.filename() == folder.filename()) openWorld(world);
        if (!m_land) return;
    }
    if (folder.filename() != m_land->folder().filename()) return;
    m_sceneUsesIt = true;
    m_sceneCentre = 0.5f * (terrain->boundsMin() + terrain->boundsMax());
    const auto at = [&](const glm::vec3& p) { return glm::vec2(p.x, p.z) - m_sceneCentre; };
    scene.forEachActive<Spline>([&](Spline& spline) {
        const bool river = dynamic_cast<ve::River*>(&spline.gameObject()) != nullptr;
        if (!river && !dynamic_cast<TerrainSpline*>(&spline.gameObject())) return;
        const auto path = spline.path();
        if (!path || path->empty()) return;
        SceneMark mark{river ? SceneMark::Kind::River : SceneMark::Kind::Road, {}, 0.0f};
        for (float d = 0.0f; d < path->length(); d += 12.0f) mark.points.push_back(at(path->at(d).position));
        mark.points.push_back(at(path->samples().back().position));
        m_marks.push_back(std::move(mark));
    });
    scene.forEachActive<TerrainStamp>([&](TerrainStamp& stamp) {
        m_marks.push_back({SceneMark::Kind::Site, {at(stamp.gameObject().transform().position())}, stamp.radius});
    });
    scene.forEachActive<PrefabInstance>([&](PrefabInstance& instance) {
        m_marks.push_back({SceneMark::Kind::Object, {at(instance.gameObject().transform().position())}, 0.0f});
    });
}

// -----------------------------------------------------------------------------
// Pictures and bakes, on workers
// -----------------------------------------------------------------------------

bool WorldMap::pictureEroded() const { return m_land && m_erodedVersion == m_land->version(); }
bool WorldMap::pictureCurrent() const { return m_land && (m_roughVersion == m_land->version() || pictureEroded()); }

void WorldMap::startPicture(bool eroded)
{
    auto work = std::make_shared<Work>();
    work->version = m_land->version();
    work->job = jobs::submit(
        [work = std::weak_ptr(work), eroded, folder = m_land->folder(), recipe = m_land->recipe(), land = m_land->land()](const std::atomic<bool>& cancelled) mutable {
            const auto w = work.lock();
            if (!w) return;
            try {
                if (eroded) {
                    recipe.network = false; // (the scene's own rivers and roads are drawn over the map)
                    World world(recipe);
                    world.folder = folder;
                    world.layout = Layout::described(folder, land, recipe);
                    BakeOptions options;
                    options.quality = Quality::Preview;
                    options.stop = [&] { return cancelled || w->stop; };
                    const BakeResult result = worldgen::bake(world, options);
                    w->paint(recipe, result, result.height.side());
                    w->ground = result.height;
                    w->seconds = result.seconds;
                } else {
                    DrawnLand drawn = drawLand(land, recipe, recipe.side(kRoughCell));
                    BakeResult result;
                    result.height = drawn.elevation;
                    const auto [low, high] = std::minmax_element(result.height.values().begin(), result.height.values().end());
                    result.lowest = *low;
                    result.highest = *high;
                    if (!drawn.biomes.empty()) {
                        result.biomes = Grid<uint8_t>(drawn.biomes.side(), drawn.biomes.extent());
                        for (size_t i = 0; i < drawn.biomes.count(); ++i) result.biomes[i] = uint8_t(std::lround(drawn.biomes[i]));
                    }
                    w->paint(recipe, result, result.height.side());
                    w->warning = trappedWater(recipe, drawn.elevation);
                    w->ground = std::move(drawn.elevation);
                }
                w->ok = true;
            } catch (const std::exception& e) {
                w->error = e.what();
            }
        },
        eroded ? jobs::Lane::Background : jobs::Lane::Normal);
    (eroded ? m_eroded : m_rough) = std::move(work);
}

bool WorldMap::bake()
{
    if (!m_land || m_bake || !save()) return false;
    if (m_eroded) m_eroded->stop = true; // (one at a time: each uses every core)
    auto work = std::make_shared<Work>();
    work->version = m_land->version();
    work->job = jobs::submit(
        [work = std::weak_ptr(work), folder = m_land->folder()](const std::atomic<bool>& cancelled) {
            const auto w = work.lock();
            if (!w) return;
            try {
                const World world = World::load(folder);
                BakeOptions options;
                options.known = Known::load(folder / "baked" / "manifest.json");
                options.stop = [&] { return cancelled || w->stop; };
                options.onLayer = [&](const std::string& name, double) {
                    const std::lock_guard lock(w->mutex);
                    w->step = name;
                };
                const BakeResult result = worldgen::bake(world, options);
                for (const Finding& f : checkWorld(world, result)) w->findings.push_back((f.error ? "Error: " : "Warning: ") + f.text);
                if (options.stop()) throw std::runtime_error("stopped");
                writeBake(world, result, folder / "baked");
                const BakeResult& r = result;
                w->paint(world.recipe, r, world.recipe.side(kErosionCell));
                w->ground = resample(r.height, world.recipe.side(kErosionCell));
                w->seconds = r.seconds;
                w->ok = true;
            } catch (const std::exception& e) {
                w->error = e.what();
            }
        },
        jobs::Lane::Background);
    m_bake = std::move(work);
    m_findings.clear();
    say("Baking...");
    return true;
}

void WorldMap::showPicture(Work& work)
{
    for (int k = 0; k < 2; ++k) m_pictures[k] = work.pictures[k];
    m_ground = std::move(work.ground);
}

void WorldMap::update(float dt)
{
    if (!m_looked) {
        m_looked = true;
        findWorlds();
        if (!m_land) readScene();
        if (!m_land && m_worlds.size() == 1) openWorld(m_worlds.front());
    }
    m_marksAge += dt;
    m_diskAge += dt;
    if (m_marksAge > 1.0f) readScene();

    if (m_bake && m_bake->job.done()) {
        const auto work = std::exchange(m_bake, nullptr);
        if (work->ok) {
            m_findings = work->findings;
            if (Terrain* terrain = m_sceneUsesIt ? Terrain::find(m_engine.scene()) : nullptr; terrain && onLandBaked) onLandBaked(*terrain);
            say(std::format("Baked in {:.1f} s.{}", work->seconds, m_sceneUsesIt ? " The open scene now uses the new ground." : ""));
            if (m_land && work->version == m_land->version()) {
                showPicture(*work);
                m_erodedVersion = m_roughVersion = work->version;
            }
        } else {
            say(work->error == "stopped" ? "Bake stopped. The baked files haven't changed." : "Baking failed. " + sentence(work->error), work->error != "stopped");
        }
    }
    if (!m_land) return;
    const uint64_t version = m_land->version();
    if (version != m_seenVersion) m_seenVersion = version, m_idle = 0.0f;
    m_idle += dt;

    if (m_rough && m_rough->job.done()) {
        const auto work = std::exchange(m_rough, nullptr);
        m_warning = work->warning;
        if (work->ok && !(m_erodedVersion == version)) {
            showPicture(*work);
            m_roughVersion = work->version;
        } else if (!work->ok) {
            m_roughVersion = work->version;
            say("Couldn't draw the map. " + sentence(work->error), true);
        }
    }
    if (m_eroded && m_eroded->job.done()) {
        const auto work = std::exchange(m_eroded, nullptr);
        if (work->ok && work->version == version) {
            showPicture(*work);
            m_erodedVersion = version;
        } else if (!work->ok && !work->stop) {
            m_failedVersion = work->version; // (not again until something changes)
            say("Couldn't preview the erosion. " + sentence(work->error), true);
        }
    }
    if (m_eroded && m_eroded->version != version) m_eroded->stop = true;
    if (!m_rough && !pictureCurrent()) startPicture(false);
    if (autoErode && !m_eroded && !m_bake && !pictureEroded() && m_failedVersion != version && !m_land->changing() && m_drawing.empty() && m_idle > kPause) startPicture(true);

    if (m_diskAge > 1.0f) {
        m_diskAge = 0.0f;
        m_diskChanged = m_land->changedOnDisk();
        if (m_diskChanged && !m_land->unsaved() && !m_land->changing()) {
            // Edited by hand while nothing was changed here: take it over (or say what is wrong with it).
            if (openWorld(fs::path(m_land->folder()))) say("This world changed on disk and was reloaded.");
        }
    }
}

std::string WorldMap::status() const
{
    if (m_diskChanged) return "This world changed on disk. Reload to use that version, or Save to replace it.";
    if (!m_bake) return m_message;
    const std::lock_guard lock(m_bake->mutex);
    return m_bake->stop ? "Stopping..." : "Baking... " + m_bake->step;
}

void WorldMap::stopBake()
{
    if (m_bake) m_bake->stop = true;
}

// -----------------------------------------------------------------------------
// What there is, and its settings
// -----------------------------------------------------------------------------

std::vector<WorldMap::Entry> WorldMap::entries() const
{
    std::vector<Entry> all;
    if (!m_land) return all;
    const Land& land = m_land->land();
    for (size_t i = 0; i < land.features.size(); ++i)
        all.push_back({{false, int(i)}, land.features[i].name, typeLabel(land.features[i].type), typeColour(land.features[i].type)});
    for (size_t i = 0; i < land.regions.size(); ++i) {
        const LandRegion& r = land.regions[i];
        all.push_back({{true, int(i)}, r.biome + (r.shape.along.empty() ? "" : " along " + r.shape.along), "Biome region", biomeColour(m_land->recipe(), r.biome)});
    }
    return all;
}

void WorldMap::pick(LandItem item)
{
    m_land->select(item);
    m_point = -1;
    setTool({});
    // Bring it into view when it isn't.
    const LandShape* shape = m_land->shape(item);
    if (!shape || shape->kind == Kind::Border || shape->points.empty()) return;
    glm::vec2 middle(0.0f);
    for (const glm::vec2& p : shape->points) middle += p / float(shape->points.size());
    const glm::vec2 s = onScreen(middle) - m_corner;
    if (s.x < 0.0f || s.y < 0.0f || s.x > m_canvas.x || s.y > m_canvas.y) m_centre = middle;
}

bool WorldMap::rename(const std::string& name)
{
    if (m_land->rename(name)) return true;
    say(name.empty() ? "Enter a name." : "This name is already used.", true);
    return false;
}

std::vector<WorldMap::Setting> WorldMap::settings() const
{
    std::vector<Setting> all;
    if (!m_land) return all;
    if (m_land->selectedLayer() >= 0) return layerSettings();
    const LandItem item = m_land->selected();
    const Recipe& recipe = m_land->recipe();
    std::string section;
    const auto number = [&](const char* label, const char* name, const char* unit, float speed, float min, float max, int digits, const char* tip, auto member) {
        Setting s{section, label, {.name = name, .kind = FieldKind::Float, .min = min, .max = max, .speed = speed, .unit = unit, .tooltip = tip}, digits, {}, {}};
        s.get = [member](const Land& land) { return Json(member(const_cast<Land&>(land))); }; // (only read)
        s.set = [member](Land& land, const Json& v) { member(land) = v.get<float>(); };
        all.push_back(std::move(s));
    };
    // A biome of the world's: `none` is what leaving it open is called ("" = it can't be).
    const auto biome = [&](const std::string& none, const char* tip, auto member) {
        if (recipe.biomes.empty()) return;
        std::vector<std::string> names;
        if (!none.empty()) names.push_back(none);
        for (const auto& [value, name] : recipe.biomes) names.push_back(name);
        Setting s{section, "Biome", {.name = "biome", .kind = FieldKind::Enum, .enumNames = names, .tooltip = tip}, 0, {}, {}};
        s.get = [member, names](const Land& land) {
            const auto at = std::find(names.begin(), names.end(), member(const_cast<Land&>(land)));
            return Json(at == names.end() ? 0 : int(at - names.begin()));
        };
        s.set = [member, names, open = !none.empty()](Land& land, const Json& v) {
            const size_t i = v.get<size_t>();
            member(land) = open && i == 0 ? std::string() : names[i];
        };
        all.push_back(std::move(s));
    };
    const auto shapeOf = [item](Land& land) -> LandShape& { return item.region ? land.regions[size_t(item.index)].shape : land.features[size_t(item.index)].shape; };
    const auto shape = [&](bool valley) {
        const LandShape& now = *m_land->shape(item);
        if (now.kind == Kind::Line) {
            number("Width", "width", "m", 1.0f, 1.0f, 20000.0f, 0, valley ? "Width of the valley's flat floor." : "Width of the band along the line.", [shapeOf](Land& l) -> float& { return shapeOf(l).width; });
            if (valley) return;
            std::vector<std::string> lines{""}, labels{"Own line"};
            const Land& land = m_land->land();
            for (size_t i = 0; i < land.features.size(); ++i) {
                const LandFeature& f = land.features[i];
                if ((!item.region && int(i) == item.index) || f.shape.kind != Kind::Line || !f.shape.along.empty()) continue;
                lines.push_back(f.name);
                labels.push_back("Along " + f.name);
            }
            Setting s{section, "Path", {.name = "course", .kind = FieldKind::Enum, .enumNames = labels,
                                        .tooltip = "Line this shape follows. Along a feature, it moves together with that feature."}, 0, {}, {}};
            s.get = [shapeOf, lines](const Land& in) {
                const auto at = std::find(lines.begin(), lines.end(), shapeOf(const_cast<Land&>(in)).along);
                return Json(at == lines.end() ? 0 : int(at - lines.begin()));
            };
            s.set = [shapeOf, lines, item](Land& to, const Json& v) {
                shapeOf(to).along = lines[v.get<size_t>()];
                if (shapeOf(to).along.empty() || item.region) return;
                // (Whatever followed this one's line can't follow a follower: it keeps its own.)
                const std::string name = to.features[size_t(item.index)].name;
                for (LandFeature& f : to.features)
                    if (f.shape.along == name) f.shape.along.clear();
                for (LandRegion& r : to.regions)
                    if (r.shape.along == name) r.shape.along.clear();
            };
            all.push_back(std::move(s));
        } else if (now.kind == Kind::Round || now.kind == Kind::Border) {
            const bool round = now.kind == Kind::Round;
            const float most = round ? 20000.0f : 0.5f * recipe.size;
            Setting s{section, round ? "Radius" : "Distance from edge",
                      {.name = round ? "radius" : "border", .kind = FieldKind::Vec2, .min = round ? 1.0f : 0.0f, .max = most, .speed = round ? 1.0f : 2.0f,
                       .unit = "m", .tooltip = round ? "Radius from west to east (X) and from north to south (Y)." : "Where the band starts and ends, measured from the edge of the map.", .fromTo = !round},
                      0, {}, {}};
            s.get = [shapeOf, round](const Land& land) {
                const LandShape& sh = shapeOf(const_cast<Land&>(land));
                const glm::vec2 v = round ? sh.radius : sh.border;
                return Json{v.x, v.y};
            };
            s.set = [shapeOf, round, most](Land& land, const Json& v) {
                LandShape& sh = shapeOf(land);
                glm::vec2 to(v[0].get<float>(), v[1].get<float>());
                if (round) {
                    sh.radius = glm::max(to, glm::vec2(1.0f));
                    return;
                }
                to.x = std::clamp(to.x, 0.0f, most - 1.0f);
                to.y = std::clamp(to.y, to.x + 1.0f, most);
                sh.border = to;
            };
            all.push_back(std::move(s));
        }
    };

    if (!item) {
        section = "Base ground";
        number("Height", "height", "m", 0.2f, -500.0f, 5000.0f, 1, "Height of the ground in a world without valleys. With valleys, their floors set the height.", [](Land& l) -> float& { return l.height; });
        number("Valley side height", "rise", "m", 0.2f, 0.0f, 1000.0f, 1, "How far the ground rises from a valley's floor to the land around it.", [](Land& l) -> float& { return l.rise; });
        number("Valley side width", "reach", "m", 5.0f, 10.0f, 10000.0f, 0, "Distance over which the ground rises from a valley's floor. Lower values make steeper sides.", [](Land& l) -> float& { return l.reach; });
        biome(recipe.biomes.empty() ? "" : "Default (" + recipe.biomes.begin()->second + ")", "Biome wherever no region or feature sets another one.", [](Land& l) -> std::string& { return l.biome; });
        return all;
    }
    if (item.region) {
        section = "Biome region";
        const auto r = [i = size_t(item.index)](Land& l) -> LandRegion& { return l.regions[i]; };
        biome("", "Biome of this region.", [r](Land& l) -> std::string& { return r(l).biome; });
        number("Border roughness", "ragged", "m", 0.5f, 0.0f, 1000.0f, 0, "How far the border strays from the drawn shape. 0 keeps it smooth.", [r](Land& l) -> float& { return r(l).ragged; });
        shape(false);
        return all;
    }
    const LandFeature& now = m_land->land().features[size_t(item.index)];
    const Type type = now.type;
    const auto f = [i = size_t(item.index)](Land& l) -> LandFeature& { return l.features[i]; };
    section = typeLabel(type);
    const bool raised = type == Type::Hill || type == Type::Plateau || type == Type::Mountains;
    if (type == Type::Plain) number("Height", "height", "m", 0.1f, -500.0f, 5000.0f, 1, "Height of the plain, measured from the same zero as the sea level.", [f](Land& l) -> float& { return f(l).height; });
    if (raised) number("Height", "height", "m", 0.5f, 0.0f, 5000.0f, 0, "Height above the ground around it.", [f](Land& l) -> float& { return f(l).height; });
    if (type == Type::Mountains) {
        number("Peak height", "peaks", "m", 1.0f, 0.0f, 5000.0f, 0, "How far the peaks rise above the rest of the mountains. 0 makes no peaks.", [f](Land& l) -> float& { return f(l).peaks; });
        number("Foothill height", "foothills", "m", 0.5f, 0.0f, 1000.0f, 0, "Height of the hills at the foot of the mountains. 0 makes no foothills.", [f](Land& l) -> float& { return f(l).foothills; });
    }
    if (type == Type::Lake) number("Depth", "depth", "m", 0.05f, 0.1f, 500.0f, 1, "Depth of the lake below the sea level.", [f](Land& l) -> float& { return f(l).depth; });
    if (type != Type::Valley && type != Type::Area && type != Type::Hill)
        number("Slope width", "edge", "m", 1.0f, 1.0f, 3000.0f, 0, "Width of the slope at the border. Lower values make it steeper.", [f](Land& l) -> float& { return f(l).edge; });
    if (type != Type::Valley)
        number("Border roughness", "ragged", "m", 0.5f, 0.0f, 1000.0f, 0, "How far the border strays from the drawn shape. 0 keeps it smooth.", [f](Land& l) -> float& { return f(l).ragged; });
    if (raised) {
        number("Height variation", "uneven", "%", 0.5f, 0.0f, 100.0f, 0, "How much the height varies from place to place. 0% keeps it even.", [f](Land& l) -> float& { return f(l).uneven; });
        all.back().get = [f](const Land& l) { return Json(f(const_cast<Land&>(l)).uneven * 100.0f); };
        all.back().set = [f](Land& l, const Json& v) { f(l).uneven = v.get<float>() / 100.0f; };
    }
    shape(type == Type::Valley);
    biome("Same as region", "Biome of this feature. It replaces the biome of the regions under it.", [f](Land& l) -> std::string& { return f(l).biome; });
    if (!recipe.biomes.empty() && !now.biome.empty())
        number("Biome margin", "biomeReach", "m", 1.0f, 0.0f, 5000.0f, 0, "How far the biome extends beyond the border of the feature.", [f](Land& l) -> float& { return f(l).biomeReach; });
    if (type == Type::Valley) {
        section = "Floor heights";
        for (size_t i = 0; i < now.floor.size(); ++i) {
            const bool climbs = i > 0 && now.floor[i] > now.floor[i - 1];
            const std::string label = std::format("Point {}", i + 1), name = std::format("floor.{}", i);
            number(label.c_str(), name.c_str(), "m", 0.1f, -500.0f, 5000.0f, 1, climbs ? "This point is higher than the one before it. A river can't flow uphill." : "Height of the valley floor at this point. Point 1 is the high end.",
                   [f, i](Land& l) -> float& { return f(l).floor[i]; });
            all.back().point = int(i);
            all.back().wrong = climbs;
        }
    }
    return all;
}

std::vector<WorldMap::LayerEntry> WorldMap::layers() const
{
    std::vector<LayerEntry> all;
    if (!m_land) return all;
    for (const LayerJson& l : m_land->layers()) {
        const worldgen::LayerType* type = worldgen::layerType(l.at("op").get<std::string>());
        all.push_back({l.at("id").get<std::string>(), type ? type->label : l.at("op").get<std::string>(), l.value("enabled", true)});
    }
    return all;
}

void WorldMap::pickLayer(int index)
{
    m_land->selectLayer(index);
    m_point = -1;
    setTool({});
}

void WorldMap::enableLayer(int index, bool on)
{
    if (!m_land || index < 0 || size_t(index) >= m_land->layers().size()) return;
    LayerJson layers = m_land->layers();
    if (on) layers[size_t(index)].erase("enabled");
    else layers[size_t(index)]["enabled"] = false;
    m_land->setLayers(std::move(layers));
}

std::string WorldMap::cantAdd(const std::string& op) const
{
    if (!m_land) return "No world is open.";
    if (op == "delta" && m_land->recipe().seaLevel == worldgen::kNoSea) return "Add a \"seaLevel\" to world.json to use this layer.";
    if (op == "layoutElevation")
        for (const LayerJson& l : m_land->layers())
            if (l.at("op") == op) return "This world already has this layer. A second one would flatten the layers above it.";
    return {};
}

void WorldMap::addLayer(const std::string& op)
{
    if (!m_land) return;
    try {
        m_land->addLayer(op);
        m_point = -1;
        setTool({});
    } catch (const std::exception& e) {
        say(sentence(e.what()), true);
    }
}

void WorldMap::moveLayer(int places)
{
    if (m_land) m_land->moveLayer(places);
}

std::vector<WorldMap::Setting> WorldMap::layerSettings() const
{
    using worldgen::LayerSetting;
    using SettingKind = LayerSetting::Kind;
    std::vector<Setting> all;
    const LayerJson& layer = m_land->layers()[size_t(m_land->selectedLayer())];
    const worldgen::LayerType* type = worldgen::layerType(layer.at("op").get<std::string>());
    if (!type) return all;
    const Recipe& recipe = m_land->recipe();
    std::vector<std::string> biomes; // (two values of the map may have the same one)
    for (const auto& [value, name] : recipe.biomes)
        if (std::find(biomes.begin(), biomes.end(), name) == biomes.end()) biomes.push_back(name);
    std::vector<std::string> features;
    for (const LandFeature& f : m_land->land().features) features.push_back(f.name);

    const auto add = [&](const std::string& section, const LayerSetting& s, bool mask) {
        const auto find = [mask, key = s.key](const LayerJson& l) -> const LayerJson* {
            const LayerJson* in = &l;
            if (mask) {
                const auto m = l.find("mask");
                if (m == l.end()) return nullptr;
                in = &*m;
            }
            const auto at = in->find(key);
            return at == in->end() ? nullptr : &*at;
        };
        // Null removes it.
        const auto put = [mask, key = s.key](LayerJson& l, LayerJson v) {
            if (!mask) return v.is_null() ? void(l.erase(key)) : void(l[key] = std::move(v));
            if (!v.is_null()) return void(l["mask"][key] = std::move(v));
            if (const auto m = l.find("mask"); m != l.end()) {
                m->erase(key);
                if (m->empty()) l.erase("mask");
            }
        };
        const LayerJson* now = find(layer);
        if (!s.needs.empty() && std::none_of(s.needs.begin(), s.needs.end(), [&](const std::string& key) {
                const LayerJson& in = mask ? layer.value("mask", LayerJson::object()) : layer;
                const auto at = in.find(key);
                return at != in.end() && !(at->is_number() && *at == 0) && !(at->is_structured() && at->empty());
            })) return;
        if (mask && s.key == "waterWithin" && !now && recipe.seaLevel == worldgen::kNoSea) return;

        const LayerJson usual = s.standard;
        Setting made{section, s.label, {.name = (mask ? "where." : "") + s.key, .kind = FieldKind::Float, .min = s.min, .max = s.max, .unit = s.unit, .tooltip = s.tip}, s.digits, {}, {}};
        made.layerGet = [find, usual](const LayerJson& l) {
            const LayerJson* v = find(l);
            return Json(v ? *v : usual);
        };
        const float finest = std::pow(10.0f, -float(s.digits));
        const auto speed = [&](float value) { return std::max(0.01f * std::abs(value), 0.2f * finest); };
        switch (s.kind) {
        case SettingKind::Number:
            made.field.speed = speed(usual.get<float>());
            made.layerSet = [put](LayerJson& l, const Json& v) { put(l, worldgen::writtenNumber(v.get<float>())); };
            made.standard = Json(usual);
            break;
        case SettingKind::Whole:
            made.field.kind = FieldKind::Int;
            made.field.speed = 0.1f;
            made.layerSet = [put](LayerJson& l, const Json& v) { put(l, v.get<int>()); };
            made.standard = Json(usual);
            break;
        case SettingKind::Flag:
            made.field.kind = FieldKind::Bool;
            made.layerSet = [put, usual](LayerJson& l, const Json& v) { put(l, v.get<bool>() == usual.get<bool>() ? LayerJson() : LayerJson(v.get<bool>())); };
            break;
        case SettingKind::Choice:
            made.field.kind = FieldKind::Enum;
            made.field.enumNames = s.choiceNames;
            made.layerGet = [find, usual, choices = s.choices](const LayerJson& l) {
                const LayerJson* v = find(l);
                return Json(int(std::find(choices.begin(), choices.end(), (v ? *v : usual).get<std::string>()) - choices.begin()));
            };
            made.layerSet = [put, choices = s.choices](LayerJson& l, const Json& v) { put(l, choices.at(v.get<size_t>())); };
            break;
        case SettingKind::Range:
            if (s.optional) {
                Setting on = made;
                on.field.name += ".on";
                on.field.kind = FieldKind::Bool;
                on.field.unit.clear();
                on.label = s.condition;
                on.layerGet = [find](const LayerJson& l) { return Json(find(l) != nullptr); };
                on.layerSet = [put, usual](LayerJson& l, const Json& v) { put(l, v.get<bool>() ? usual : LayerJson()); };
                all.push_back(std::move(on));
                if (!now) return;
            } else {
                made.standard = Json(usual);
            }
            made.field.kind = FieldKind::Vec2;
            made.field.fromTo = true;
            made.field.speed = s.unit == "m" ? 0.5f : 0.1f;
            made.layerSet = [put, find, least = finest, min = s.min, max = s.max](LayerJson& l, const Json& v) {
                // The end that wasn't moved stays; the moved one can't pass it.
                float from = std::clamp(v[0].get<float>(), min, max), to = std::clamp(v[1].get<float>(), min, max);
                const LayerJson* before = find(l);
                if (to < from + least) {
                    if (before && (*before)[0].get<float>() == from) to = from + least;
                    else from = to - least;
                }
                if (to > max) to = max, from = max - least;
                if (from < min) from = min, to = std::max(to, min + least);
                put(l, LayerJson::array({worldgen::writtenNumber(from), worldgen::writtenNumber(to)}));
            };
            break;
        case SettingKind::Biomes:
        case SettingKind::Features: {
            if ((s.kind == SettingKind::Biomes ? biomes : features).empty() && !now) return;
            made.field.kind = FieldKind::String;
            made.field.list.separators = ";";
            made.field.choices = [names = s.kind == SettingKind::Biomes ? biomes : features](const void*) {
                std::vector<FieldChoice> choices;
                for (const std::string& name : names) choices.push_back({name, ""});
                return choices;
            };
            const FieldList list = made.field.list;
            made.layerGet = [find, list](const LayerJson& l) {
                const LayerJson* v = find(l);
                std::vector<FieldItem> items;
                if (v && v->is_string()) items.push_back({v->get<std::string>(), ""});
                else if (v)
                    for (const LayerJson& name : *v) items.push_back({name.get<std::string>(), ""});
                return Json(joinFieldItems(list, items));
            };
            made.layerSet = [put, list](LayerJson& l, const Json& v) {
                LayerJson names = LayerJson::array();
                for (const FieldItem& item : splitFieldItems(list, v.get<std::string>())) names.push_back(item.name);
                put(l, names.empty() ? LayerJson() : names.size() == 1 ? LayerJson(names[0]) : names);
            };
            break;
        }
        case SettingKind::ByBiome: {
            // (A biome that isn't listed has the layer's usual value.)
            const float value = s.key == "maxSlopeByBiome" ? layer.value("maxSlopeDegrees", usual.get<float>()) : usual.get<float>();
            for (const std::string& biome : biomes) {
                Setting one = made;
                one.section = s.label;
                one.label = biome;
                one.field.name += "." + biome;
                one.field.speed = speed(usual.get<float>());
                one.standard = Json(worldgen::writtenNumber(value));
                one.layerGet = [find, biome, value](const LayerJson& l) {
                    const LayerJson* v = find(l);
                    return v && v->contains(biome) ? Json((*v)[biome]) : Json(worldgen::writtenNumber(value));
                };
                one.layerSet = [find, put, biome, value](LayerJson& l, const Json& to) {
                    const LayerJson* v = find(l);
                    LayerJson by = v ? *v : LayerJson::object();
                    if (to.get<float>() == value) by.erase(biome);
                    else by[biome] = worldgen::writtenNumber(to.get<float>());
                    put(l, by.empty() ? LayerJson() : by);
                };
                all.push_back(std::move(one));
            }
            return;
        }
        case SettingKind::Text:
            made.field.kind = FieldKind::String;
            made.layerSet = [put](LayerJson& l, const Json& v) { put(l, v.get<std::string>().empty() ? LayerJson() : LayerJson(v.get<std::string>())); };
            break;
        }
        all.push_back(std::move(made));
    };
    for (const LayerSetting& s : type->settings) add(type->label, s, false);
    for (const LayerSetting& s : worldgen::maskSettings()) add("Conditions", s, true);
    return all;
}

Json WorldMap::value(const Setting& setting) const
{
    if (!m_land) return {};
    if (!setting.layerGet) return setting.get(m_land->land());
    const int i = m_land->selectedLayer();
    return i < 0 ? Json() : setting.layerGet(m_land->layers()[size_t(i)]);
}

void WorldMap::change(const Setting& setting, const Json& value)
{
    if (setting.layerSet) {
        const int i = m_land->selectedLayer();
        if (i < 0) return;
        LayerJson layers = m_land->layers();
        setting.layerSet(layers[size_t(i)], value);
        try {
            m_land->setLayers(std::move(layers));
        } catch (const std::exception& e) {
            say(sentence(e.what()), true);
        }
        return;
    }
    Land land = m_land->land();
    setting.set(land, value);
    if (setting.point >= 0) m_point = setting.point;
    m_land->set(std::move(land));
}

// -----------------------------------------------------------------------------
// Drawing shapes, and the map
// -----------------------------------------------------------------------------

void WorldMap::undo() { m_land->undo(), m_point = -1; }
void WorldMap::redo() { m_land->redo(), m_point = -1; }
void WorldMap::removeSelected()
{
    m_point = -1;
    try {
        m_land->removeSelected();
    } catch (const std::exception& e) {
        say(sentence(e.what()), true);
    }
}

void WorldMap::key(Key key)
{
    if (!m_land || dragging()) return;
    if (m_tool.kind != ToolKind::Select) {
        if (key == Key::Finish) finishDrawing();
        if (key == Key::Back && !m_drawing.empty()) m_drawing.pop_back();
        if (key == Key::Escape) m_drawing.empty() ? setTool({}) : m_drawing.clear();
        return;
    }
    if (key == Key::Escape) m_point >= 0 ? void(m_point = -1) : m_land->select({});
    if (key != Key::Delete) return;
    if (m_point < 0) removeSelected();
    else if (m_land->removePoint(m_point)) m_point = -1;
    else say("The shape can't lose this point. To remove the whole shape, press Esc, then Delete.");
}

const char* WorldMap::help() const
{
    if (m_tool.kind == ToolKind::Select) return "Click to select. Drag to move a point or shape. Ctrl+click to add a point. Press Delete to remove. Scroll to zoom. Right-drag to move the map.";
    if (m_tool.kind == ToolKind::Feature && m_tool.type == Type::Valley && m_drawing.empty()) return "Click along the valley from its high end to its low end. Double-click or press Enter to finish.";
    switch (m_tool.shape) {
    case Kind::Round: return "Drag outward from the center. Press Esc to cancel.";
    case Kind::Border: return "Click the map to add a band along its edge. Set its width in the settings.";
    case Kind::Line: return "Click along the line. Double-click or press Enter to finish, Backspace to remove the last point, Esc to cancel.";
    case Kind::Outline: break;
    }
    return "Click each corner. Double-click or press Enter to finish, Backspace to remove the last corner, Esc to cancel.";
}

void WorldMap::setTool(Tool tool)
{
    if (tool.kind == ToolKind::Feature && tool.type == Type::Valley) tool.shape = Kind::Line;
    m_tool = tool;
    m_drawing.clear();
    m_point = -1;
}

glm::vec2 WorldMap::onScreen(glm::vec2 place) const { return m_corner + 0.5f * m_canvas + (place - m_centre) / std::max(m_scale, 1e-3f); }
glm::vec2 WorldMap::onMap(glm::vec2 screen) const { return m_centre + (screen - m_corner - 0.5f * m_canvas) * std::max(m_scale, 1e-3f); }

void WorldMap::frameAll()
{
    m_centre = glm::vec2(0.0f);
    m_scale = m_land->recipe().size * 1.03f / std::min(m_canvas.x, m_canvas.y);
}

// The selected shape's handles: its points; for a circle its middle, east, south and corner.
std::vector<glm::vec2> WorldMap::handles() const
{
    const LandShape* s = m_land->shape(m_land->selected());
    if (!s || !s->along.empty() || s->kind == Kind::Border) return {};
    if (s->kind != Kind::Round) return s->points;
    const glm::vec2 c = s->points.front(), r = s->radius;
    return {c, c + glm::vec2(r.x, 0.0f), c + glm::vec2(0.0f, r.y), c + 0.70711f * r};
}

int WorldMap::handleAt(glm::vec2 screen) const
{
    const std::vector<glm::vec2> all = handles();
    int best = -1;
    float nearest = kGrab;
    for (size_t i = 0; i < all.size(); ++i)
        if (const float d = glm::distance(onScreen(all[i]), screen); d < nearest) nearest = d, best = int(i);
    return best;
}

void WorldMap::addShape(LandShape shape)
{
    if (m_tool.kind == ToolKind::Feature) m_land->addFeature(m_tool.type, std::move(shape), m_ground.empty() ? nullptr : &m_ground);
    else if (m_tool.kind == ToolKind::Region) m_land->addRegion(regionBiome, std::move(shape));
    setTool({});
}

void WorldMap::finishDrawing()
{
    if (m_tool.shape != Kind::Outline && m_tool.shape != Kind::Line) return;
    // (A double-click puts two points in one place.)
    m_drawing.erase(std::unique(m_drawing.begin(), m_drawing.end(), [&](glm::vec2 a, glm::vec2 b) { return glm::distance(a, b) < 3.0f * m_scale; }), m_drawing.end());
    if (m_drawing.size() < (m_tool.shape == Kind::Outline ? 3u : 2u)) {
        say(m_tool.shape == Kind::Outline ? "An outline needs at least three corners." : "A line needs at least two points.");
        return;
    }
    LandShape shape;
    shape.kind = m_tool.shape;
    shape.points = m_drawing;
    if (m_tool.kind == ToolKind::Region) shape.width = 400.0f;
    addShape(std::move(shape));
}

void WorldMap::mouse(const Mouse& in)
{
    if (!m_land) return;
    m_mouse = in.at;
    m_hovered = in.over;
    const glm::vec2 mouse = in.at;
    const bool pressed = in.over && in.pressed;
    const glm::vec2 at = onMap(mouse);
    const float half = 0.5f * m_land->recipe().size;
    const glm::vec2 inside = glm::round(glm::clamp(at, glm::vec2(-half), glm::vec2(half)));
    if (in.over && in.wheel != 0.0f) {
        m_scale = std::clamp(m_scale * std::pow(0.85f, in.wheel), 0.3f, m_land->recipe().size * 1.5f / std::min(m_canvas.x, m_canvas.y));
        m_centre += at - onMap(mouse); // (what is under the mouse stays there)
    }
    if (in.pan != glm::vec2(0.0f)) m_centre = glm::clamp(m_centre - in.pan * m_scale, glm::vec2(-half), glm::vec2(half));

    if (m_tool.kind != ToolKind::Select) {
        if (m_tool.shape == Kind::Border) {
            if (!pressed) return;
            LandShape shape;
            shape.kind = Kind::Border;
            shape.border = glm::round(glm::vec2(0.0f, 0.12f) * m_land->recipe().size);
            addShape(std::move(shape));
        } else if (m_tool.shape == Kind::Round) {
            if (pressed) m_drawing = {inside};
            if (!m_drawing.empty() && !in.down) {
                LandShape shape;
                shape.points = {m_drawing.front()};
                shape.radius = glm::vec2(std::round(glm::distance(inside, m_drawing.front())));
                m_drawing.clear();
                if (shape.radius.x > 5.0f * m_scale && shape.radius.x >= 1.0f) addShape(std::move(shape));
            }
        } else if (in.over && in.doubleClicked) {
            finishDrawing();
        } else if (pressed) {
            const bool closes = m_tool.shape == Kind::Outline && m_drawing.size() >= 3 && glm::distance(onScreen(m_drawing.front()), mouse) < kGrab;
            if (closes) finishDrawing();
            else m_drawing.push_back(inside);
        }
        return;
    }

    if (pressed && in.ctrl) {
        if (const int added = m_land->insertPoint(inside); added >= 0) m_point = added;
        return;
    }
    if (pressed) {
        m_grab = at;
        m_moved = glm::vec2(0.0f);
        m_dragged = false;
        m_handle = handleAt(mouse);
        if (m_handle >= 0) {
            m_point = m_handle;
        } else {
            const LandItem hit = m_land->itemAt(at, 5.0f * m_scale);
            if (hit != m_land->selected() || !hit) m_land->select(hit);
            m_point = -1;
            m_moving = !handles().empty();
        }
    }
    if (m_handle < 0 && !m_moving) return;
    if (!in.down) {
        m_land->endChange();
        m_handle = -1;
        m_moving = false;
        return;
    }
    // A click may slip a little without moving anything.
    if (!m_dragged && glm::distance(at, m_grab) < 4.0f * m_scale) return;
    if (!m_dragged) m_dragged = true, m_land->beginChange();
    const LandItem item = m_land->selected();
    const LandShape* shape = m_land->shape(item);
    if (!shape) return;
    if (m_moving) {
        const glm::vec2 offset = glm::round(at - m_grab);
        if (offset != m_moved) m_land->moveSelected(offset - m_moved), m_moved = offset;
    } else if (shape->kind != Kind::Round || m_handle == 0) {
        if (handles()[size_t(m_handle)] != inside) m_land->movePoint(m_handle, inside);
    } else {
        Land land = m_land->land();
        LandShape& s = item.region ? land.regions[size_t(item.index)].shape : land.features[size_t(item.index)].shape;
        const glm::vec2 d = glm::max(glm::abs(at - s.points.front()), glm::vec2(1.0f));
        if (m_handle == 1) s.radius.x = std::round(d.x);
        else if (m_handle == 2) s.radius.y = std::round(d.y);
        else s.radius = glm::max(glm::round(s.radius * (glm::length(d) / std::max(glm::length(0.70711f * s.radius), 1.0f))), glm::vec2(1.0f));
        if (s != *shape) m_land->set(std::move(land));
    }
}

void WorldMap::drawOutline(Canvas& canvas, const LandShape& s, uint32_t colour, float thickness) const
{
    std::vector<glm::vec2> line;
    const auto add = [&](glm::vec2 p) { line.push_back(onScreen(p)); };
    const float half = 0.5f * m_land->recipe().size;
    switch (s.kind) {
    case Kind::Outline:
        for (const glm::vec2& p : s.points) add(p);
        canvas.line(line, colour, thickness, true);
        break;
    case Kind::Line: {
        for (const glm::vec2& p : s.points) add(p);
        const uint32_t band = (colour & 0x00ffffffu) | rgba(0, 0, 0, 60);
        canvas.line(line, band, std::max(s.width / m_scale, thickness));
        canvas.line(line, colour, thickness);
        break;
    }
    case Kind::Round:
        for (int i = 0; i < 64; ++i) {
            const float a = float(i) / 64.0f * 6.2831853f;
            add(s.points.front() + s.radius * glm::vec2(std::cos(a), std::sin(a)));
        }
        canvas.line(line, colour, thickness, true);
        break;
    case Kind::Border:
        for (const float from : {s.border.x, s.border.y}) {
            line.clear();
            for (int i = 0; i < 128; ++i) {
                const float a = float(i) / 128.0f * 6.2831853f, c = std::cos(a), n = std::sin(a);
                add(glm::vec2(c, n) * (half - from) / std::pow(std::pow(std::abs(c), 5.0f) + std::pow(std::abs(n), 5.0f), 0.2f));
            }
            canvas.line(line, colour, thickness, true);
        }
        break;
    }
}

void WorldMap::drawMarks(Canvas& canvas) const
{
    for (const SceneMark& mark : m_marks) {
        const glm::vec2 at = onScreen(mark.points.front());
        switch (mark.kind) {
        case SceneMark::Kind::River:
        case SceneMark::Kind::Road: {
            std::vector<glm::vec2> line;
            for (const glm::vec2& p : mark.points) line.push_back(onScreen(p));
            canvas.line(line, mark.kind == SceneMark::Kind::River ? rgba(40, 95, 165, 255) : rgba(250, 236, 200, 255), 1.8f);
            break;
        }
        case SceneMark::Kind::Site: canvas.circle(at, std::max(mark.radius / m_scale, 4.0f), rgba(235, 70, 50, 255), 1.8f); break;
        case SceneMark::Kind::Object: canvas.circle(at, 1.8f, rgba(235, 70, 50, 255)); break;
        }
    }
    if (const Camera* camera = m_engine.scene().mainCamera()) {
        const glm::vec3 p = camera->transform().position(), f = camera->transform().forward();
        const glm::vec2 at = onScreen(glm::vec2(p.x, p.z) - m_sceneCentre), ahead(f.x, f.z);
        if (glm::length(ahead) > 1e-3f) {
            const glm::vec2 d = glm::normalize(ahead), side(-d.y, d.x);
            const std::vector<glm::vec2> arrow{at + 9.0f * d, at - 5.0f * d + 5.0f * side, at - 5.0f * d - 5.0f * side};
            canvas.fill(arrow, rgba(255, 235, 60, 255));
            canvas.line(arrow, rgba(30, 30, 30, 255), 1.0f, true);
        }
    }
}

// The shape under way, up to the mouse.
void WorldMap::drawDrawing(Canvas& canvas) const
{
    if (m_tool.kind == ToolKind::Select || m_drawing.empty()) return;
    const glm::vec2 beside = m_mouse + glm::vec2(14.0f, 0.0f);
    if (m_tool.shape == Kind::Round) {
        const glm::vec2 c = onScreen(m_drawing.front());
        const float r = glm::distance(c, m_mouse);
        canvas.circle(c, r, kChosen, 2.0f);
        canvas.text(beside, kChosen, lengthText(r * m_scale));
        return;
    }
    std::vector<glm::vec2> line;
    for (const glm::vec2& p : m_drawing) line.push_back(onScreen(p));
    for (const glm::vec2& p : line) canvas.circle(p, 4.0f, kChosen);
    line.push_back(m_mouse);
    canvas.line(line, kChosen, 2.0f);
    canvas.text(beside, kChosen, lengthText(glm::distance(onMap(m_mouse), m_drawing.back())));
}

void WorldMap::place(glm::vec2 corner, glm::vec2 size)
{
    m_corner = corner;
    m_canvas = glm::max(size, glm::vec2(64.0f));
    if (m_land && m_scale <= 0.0f) frameAll();
}

void WorldMap::paint(Canvas& canvas) const
{
    if (!m_land) return;
    const glm::vec2 corner = m_corner, end = m_corner + m_canvas;
    const float half = 0.5f * m_land->recipe().size;
    canvas.rect(corner, end, rgba(5, 6, 8, 255));
    if (const auto& picture = m_pictures[showBiomes ? 1 : 0]) canvas.image(*picture, onScreen(glm::vec2(-half)), onScreen(glm::vec2(half)));
    if (showScene && m_sceneUsesIt) drawMarks(canvas);

    const Land& land = m_land->land();
    const LandItem selected = m_land->selected();
    const LandItem under = m_hovered && m_tool.kind == ToolKind::Select && !dragging() ? m_land->itemAt(onMap(m_mouse), 5.0f * m_scale) : LandItem{};
    std::vector<glm::vec4> taken; // where names stand
    const auto name = [&](const LandShape& s, const std::string& text, uint32_t colour) {
        glm::vec2 middle(0.0f);
        if (s.kind == Kind::Border) middle.y = -half + 0.5f * (s.border.x + s.border.y);
        else if (s.kind == Kind::Line) middle = s.points[s.points.size() / 2];
        else
            for (const glm::vec2& p : s.points) middle += p / float(s.points.size());
        const glm::vec2 size = canvas.textSize(text), at = onScreen(middle) - 0.5f * size;
        const glm::vec4 box(at, at + size);
        if (std::any_of(taken.begin(), taken.end(), [&](const glm::vec4& t) { return box.x < t.z && t.x < box.z && box.y < t.w && t.y < box.w; })) return; // (zoom in to see it)
        taken.push_back(box);
        canvas.text(at + 1.0f, rgba(0, 0, 0, 200), text);
        canvas.text(at, colour, text);
    };
    if (showShapes) {
        for (size_t i = 0; i < land.regions.size(); ++i) {
            if (selected == LandItem{true, int(i)}) continue;
            drawOutline(canvas, land.regions[i].shape, biomeColour(m_land->recipe(), land.regions[i].biome), under == LandItem{true, int(i)} ? 2.5f : 1.2f);
        }
        for (size_t i = 0; i < land.features.size(); ++i) {
            if (selected == LandItem{false, int(i)}) continue;
            const bool hot = under == LandItem{false, int(i)};
            drawOutline(canvas, land.features[i].shape, typeColour(land.features[i].type) & (hot ? ~0u : rgba(255, 255, 255, 170)), hot ? 2.5f : 1.2f);
        }
        // (The selected one's and the one under the mouse first: where names would overlap, the first one stays.)
        for (const LandItem item : {selected, under})
            if (item && !item.region) name(land.features[size_t(item.index)].shape, land.features[size_t(item.index)].name, kChosen);
        if (showNames)
            for (const LandFeature& f : land.features) name(f.shape, f.name, rgba(255, 255, 255, 235));
    }
    if (const LandShape* s = m_land->shape(selected)) {
        drawOutline(canvas, *s, kChosen, 2.5f);
        const std::vector<glm::vec2> all = handles();
        for (size_t i = 0; i < all.size(); ++i) {
            const glm::vec2 at = onScreen(all[i]);
            canvas.circle(at, 5.0f, int(i) == m_point ? rgba(255, 90, 40, 255) : kWhite);
            canvas.circle(at, 5.0f, rgba(30, 30, 30, 255), 1.0f);
            if (selected.region || land.features[size_t(selected.index)].type != Type::Valley) continue;
            const std::string height = std::format("{:.1f} m", land.features[size_t(selected.index)].floor[i]);
            canvas.text(at + glm::vec2(9.0f, -7.0f), rgba(0, 0, 0, 220), height);
            canvas.text(at + glm::vec2(8.0f, -8.0f), rgba(255, 245, 170, 255), height);
        }
    }
    if (m_hovered) drawDrawing(canvas);

    // Below: a scale, the place under the mouse, and what the picture is.
    const float row = canvas.textSize("0").y;
    float bar = 100.0f;
    while (bar / m_scale < 60.0f) bar *= bar == 100.0f || bar == 1000.0f ? 5.0f : 2.0f;
    const glm::vec2 foot(corner.x + 12.0f, end.y - 10.0f);
    canvas.rect({corner.x, foot.y - row - 9.0f}, end, rgba(0, 0, 0, 130));
    canvas.line({foot, {foot.x + bar / m_scale, foot.y}}, kWhite, 2.0f);
    canvas.text({foot.x, foot.y - row - 4.0f}, kWhite, lengthText(bar));
    const std::string status = !m_pictures[0]     ? "Drawing the map..."
                               : pictureEroded()  ? "Eroded preview"
                               : m_eroded         ? "Rough preview, eroding..."
                               : pictureCurrent() ? "Rough preview"
                                                  : "Rough preview, updating...";
    const float statusX = end.x - canvas.textSize(status).x - 10.0f;
    canvas.text({statusX, end.y - row - 8.0f}, kWhite, status);
    if (m_hovered) {
        const glm::vec2 p = glm::round(onMap(m_mouse)) + 0.0f; // (+ 0: no "-0")
        if (std::max(std::abs(p.x), std::abs(p.y)) <= half) {
            const std::string place = std::format("X {:.0f} m, Z {:.0f} m", p.x, p.y) + (m_ground.empty() ? "" : std::format(", height {:.1f} m", m_ground.sample(p)));
            canvas.text({statusX - canvas.textSize(place).x - 28.0f, end.y - row - 8.0f}, kWhite, place);
        }
    }
    // Above: what to know about it.
    float y = corner.y + 8.0f;
    const auto note = [&](const std::string& text, uint32_t colour) {
        const float wrap = std::max(m_canvas.x - 24.0f, 60.0f);
        const glm::vec2 box = canvas.textSize(text, wrap);
        canvas.rect({corner.x + 6.0f, y - 3.0f}, {corner.x + 18.0f + box.x, y + box.y + 3.0f}, rgba(0, 0, 0, 170), 3.0f);
        canvas.text({corner.x + 12.0f, y}, colour, text, wrap);
        y += box.y + 10.0f;
    };
    if (!m_sceneUsesIt) note("The open scene uses a different world, so baking won't change it.", rgba(255, 220, 140, 255));
    if (!m_warning.empty()) note("Warning: " + m_warning, rgba(255, 150, 90, 255));
}

} // namespace ve::worldbuilder
