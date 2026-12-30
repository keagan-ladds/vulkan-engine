#include "ve/worldbuilder/WorldBuilder.hpp"

#include "ve/assets/AssetManager.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/Jobs.hpp"
#include "ve/core/Time.hpp"
#include "ve/editor/Editor.hpp"
#include "ve/render/Texture.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Prefab.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/Spline.hpp"
#include "ve/ui/Gui.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/TerrainSpline.hpp"
#include "ve/world/WaterBody.hpp"
#include "ve/worldgen/Bake.hpp"
#include "ve/worldgen/Check.hpp"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <format>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace ve::worldbuilder {

using namespace worldgen;

namespace {

using Type = LandFeature::Type;
using Kind = LandShape::Kind;
using ToolKind = WorldBuilder::Tool::Kind;
namespace fs = std::filesystem;

constexpr const char* kTitle = "World Builder";
constexpr float kPanelWidth = 330.0f; // the list and settings, on the right
constexpr float kRoughCell = 32.0f;   // sample distance (m) of the picture that follows a drag
constexpr float kPause = 0.8f;        // seconds without a change before the eroded picture is made
constexpr float kGrab = 9.0f;         // how near a handle the mouse must be (interface units)
constexpr Type kTypes[] = {Type::Valley, Type::Plain, Type::Hill, Type::Plateau, Type::Mountains, Type::Lake, Type::Area};

const char* typeLabel(Type type)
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

const char* typeHelp(Type type)
{
    switch (type) {
    case Type::Valley: return "Low ground along a line, drawn from its high end to its low end.\nThe land around rises from it. Draw a river along it in the scene.";
    case Type::Plain: return "Level ground at one height, like a marsh just above the water";
    case Type::Hill: return "Rises from the ground around it, round on top";
    case Type::Plateau: return "Rises from the ground around it, flat on top";
    case Type::Mountains: return "High ground with peaks and foothills.\nAlong the map's edge they close the world in.";
    case Type::Lake: return "Ground below the sea level";
    case Type::Area: return "Doesn't change the ground: a place with a name, for a biome\nor for one of the layers in world.json";
    }
    return "";
}

ImU32 typeColour(Type type)
{
    switch (type) {
    case Type::Valley: return IM_COL32(120, 215, 255, 255);
    case Type::Plain: return IM_COL32(170, 235, 150, 255);
    case Type::Hill: return IM_COL32(255, 205, 130, 255);
    case Type::Plateau: return IM_COL32(255, 170, 95, 255);
    case Type::Mountains: return IM_COL32(245, 245, 245, 255);
    case Type::Lake: return IM_COL32(80, 150, 255, 255);
    case Type::Area: return IM_COL32(225, 150, 245, 255);
    }
    return IM_COL32_WHITE;
}

Kind usualShape(Type type)
{
    if (type == Type::Valley) return Kind::Line;
    return type == Type::Hill || type == Type::Lake || type == Type::Area ? Kind::Round : Kind::Outline;
}

ImU32 biomeColour(const Recipe& recipe, const std::string& biome, int alpha)
{
    int index = 0;
    for (const auto& [value, name] : recipe.biomes) {
        if (name == biome) break;
        ++index;
    }
    const glm::vec3 c = worldgen::biomeColour(index) * 255.0f;
    return IM_COL32(int(c.r), int(c.g), int(c.b), alpha);
}

ImVec2 im(glm::vec2 v) { return {v.x, v.y}; }

void tooltip(const char* text)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", text);
}

std::string lengthText(float metres)
{
    return metres < 1000.0f ? std::format("{:.0f} m", metres) : std::format("{:.1f} km", metres / 1000.0f);
}

} // namespace

// What a worker does, and what it hands back once `job` is done.
struct WorldBuilder::Work {
    jobs::Handle job;
    std::atomic<bool> stop{false};
    std::mutex mutex;
    std::string step; // what it is at (mutex)
    uint64_t version = 0;
    bool ok = false;
    std::string error;
    int side = 0;
    std::vector<uint8_t> pictures[2]; // RGBA
    Grid<float> ground;
    double seconds = 0.0;
    std::vector<std::string> findings;
    std::string warning;

    // Both pictures of a map.
    void paint(const Recipe& recipe, const BakeResult& result, int pixels)
    {
        side = pixels;
        for (int k = 0; k < 2; ++k) {
            const std::vector<uint8_t> rgb = previewPixels(recipe, result, pixels, k == 1);
            pictures[k].resize(rgb.size() / 3 * 4);
            for (size_t i = 0; i < rgb.size() / 3; ++i) {
                for (size_t c = 0; c < 3; ++c) pictures[k][4 * i + c] = rgb[3 * i + c];
                pictures[k][4 * i + 3] = 255;
            }
        }
    }
};

WorldBuilder::WorldBuilder(Engine& engine) : m_engine(engine) {}

WorldBuilder::~WorldBuilder()
{
    for (const auto& work : {m_rough, m_eroded, m_bake})
        if (work) work->stop = true, work->job.cancel(); // (they own what they use)
}

void WorldBuilder::say(std::string message, bool bad)
{
    m_message = std::move(message);
    m_bad = bad;
}

// -----------------------------------------------------------------------------
// Worlds
// -----------------------------------------------------------------------------

void WorldBuilder::findWorlds()
{
    m_worlds.clear();
    std::error_code ec;
    for (const fs::path& root : m_engine.assets().searchPaths())
        for (const auto& entry : fs::directory_iterator(root / "worlds", ec))
            if (fs::exists(entry.path() / "world.json", ec)) m_worlds.push_back(entry.path());
    std::sort(m_worlds.begin(), m_worlds.end());
    m_worlds.erase(std::unique(m_worlds.begin(), m_worlds.end(), [](const fs::path& a, const fs::path& b) { return a.filename() == b.filename(); }), m_worlds.end());
}

bool WorldBuilder::openWorld(const fs::path& folder)
{
    std::unique_ptr<LandEditor> land;
    try {
        land = std::make_unique<LandEditor>(folder);
    } catch (const std::exception& e) {
        say(folder.filename().string() + ": " + e.what(), true);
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
        m_regionBiome = m_land->recipe().biomes.empty() ? "" : m_land->recipe().biomes.begin()->second;
    }
    say("Opened " + folder.filename().string());
    return true;
}

bool WorldBuilder::save()
{
    if (!m_land) return false;
    try {
        m_land->endChange();
        m_land->save();
    } catch (const std::exception& e) {
        say(e.what(), true);
        return false;
    }
    m_diskChanged = false;
    say("Saved land.json");
    return true;
}

// The open scene's terrain, and what stands on it.
void WorldBuilder::readScene()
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

bool WorldBuilder::pictureEroded() const { return m_land && m_erodedVersion == m_land->version(); }
bool WorldBuilder::pictureCurrent() const { return m_land && (m_roughVersion == m_land->version() || pictureEroded()); }

void WorldBuilder::startPicture(bool eroded)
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

bool WorldBuilder::bake()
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

void WorldBuilder::showPicture(Work& work)
{
    for (int k = 0; k < 2; ++k)
        m_pictures[k] = Texture::create2D(m_engine.renderer(), uint32_t(work.side), uint32_t(work.side), VK_FORMAT_R8G8B8A8_SRGB, work.pictures[k].data(),
                                          work.pictures[k].size(), false, SamplerType::LinearClamp, "World Builder map");
    m_ground = std::move(work.ground);
}

void WorldBuilder::updateWork()
{
    const float dt = m_engine.time().unscaledDeltaTime;
    m_marksAge += dt;
    m_diskAge += dt;
    if (m_marksAge > 1.0f) readScene();

    if (m_bake && m_bake->job.done()) {
        const auto work = std::exchange(m_bake, nullptr);
        if (work->ok) {
            m_findings = work->findings;
            say(std::format("Baked in {:.1f} s{}", work->seconds, m_sceneUsesIt ? ": the scene takes it over" : ""));
            if (m_land && work->version == m_land->version()) {
                showPicture(*work);
                m_erodedVersion = m_roughVersion = work->version;
            }
        } else {
            say(work->error == "stopped" ? "Bake stopped: the baked files are as they were" : "The bake failed: " + work->error, work->error != "stopped");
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
            say(work->error, true);
        }
    }
    if (m_eroded && m_eroded->job.done()) {
        const auto work = std::exchange(m_eroded, nullptr);
        if (work->ok && work->version == version) {
            showPicture(*work);
            m_erodedVersion = version;
        } else if (!work->ok && !work->stop) {
            m_failedVersion = work->version; // (not again until something changes)
            say(work->error, true);
        }
    }
    if (m_eroded && m_eroded->version != version) m_eroded->stop = true;
    if (!m_rough && !pictureCurrent()) startPicture(false);
    if (m_autoErode && !m_eroded && !m_bake && !pictureEroded() && m_failedVersion != version && !m_land->changing() && m_drawing.empty() && m_idle > kPause) startPicture(true);

    if (m_diskAge > 1.0f) {
        m_diskAge = 0.0f;
        m_diskChanged = m_land->changedOnDisk();
        if (m_diskChanged && !m_land->unsaved() && !m_land->changing()) {
            // Edited by hand while nothing was changed here: take it over (or say what is wrong with it).
            if (openWorld(fs::path(m_land->folder()))) say("land.json changed on disk: read again");
        }
    }
}

// -----------------------------------------------------------------------------
// The window
// -----------------------------------------------------------------------------

bool WorldBuilder::draw(bool& open)
{
    if (!m_looked) {
        m_looked = true;
        findWorlds();
        if (!m_land) readScene();
        if (!m_land && m_worlds.size() == 1) openWorld(m_worlds.front());
    }
    updateWork();

    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize({std::min(1180.0f, screen.x * 0.8f), std::min(800.0f, screen.y * 0.85f)}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos({screen.x * 0.5f, screen.y * 0.5f}, ImGuiCond_FirstUseEver, {0.5f, 0.5f});
    ImGui::SetNextWindowBgAlpha(1.0f); // (the editor's own windows let the scene through)
    ImGui::SetNextWindowSizeConstraints({640.0f, 420.0f}, {FLT_MAX, FLT_MAX});
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (m_land && m_land->unsaved()) flags |= ImGuiWindowFlags_UnsavedDocument;
    bool focused = false;
    if (ImGui::Begin(kTitle, &open, flags)) {
        drawToolbar();
        if (m_land) {
            drawTools();
            // The settings first: a name being typed is taken over before a click on the map selects something else.
            const ImVec2 at = ImGui::GetCursorPos(), room = ImGui::GetContentRegionAvail();
            ImGui::SetCursorPos({at.x + room.x - kPanelWidth, at.y});
            drawPanel();
            ImGui::SetCursorPos(at);
            m_canvas = {std::max(room.x - kPanelWidth - ImGui::GetStyle().ItemSpacing.x, 64.0f), std::max(room.y, 64.0f)};
            drawMap();
        } else {
            ImGui::TextWrapped("Choose a world above. A world is a folder in the game's assets/worlds with a world.json and a layout/land.json.");
        }
        focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        if (focused && m_land) keys();
    }
    ImGui::End();
    // A settings widget that was being dragged is let go.
    if (m_land && m_land->changing() && m_handle < 0 && !m_moving && !ImGui::IsAnyItemActive()) m_land->endChange();
    return focused;
}

void WorldBuilder::keys()
{
    if (ImGui::GetIO().WantTextInput) return;
    const bool ctrl = ImGui::GetIO().KeyCtrl;
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_S)) save();
    if (m_handle >= 0 || m_moving) return;
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Z)) {
        ImGui::GetIO().KeyShift ? m_land->redo() : m_land->undo();
        m_point = -1;
    }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Y)) m_land->redo(), m_point = -1;
    if (ctrl) return;
    if (m_tool.kind != ToolKind::Select) {
        if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) finishDrawing();
        if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !m_drawing.empty()) m_drawing.pop_back();
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) m_drawing.empty() ? setTool({}) : m_drawing.clear();
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) m_point >= 0 ? void(m_point = -1) : m_land->select({});
    if (ImGui::IsKeyPressed(ImGuiKey_Delete)) {
        if (m_point < 0) m_land->removeSelected();
        else if (m_land->removePoint(m_point)) m_point = -1;
        else say("The shape needs that point: press Esc, then Delete, to remove all of it");
    }
}

void WorldBuilder::drawToolbar()
{
    ImGui::SetNextItemWidth(170.0f);
    const std::string current = m_land ? m_land->folder().filename().string() : std::string("(no world)");
    if (ImGui::BeginCombo("##world", current.c_str())) {
        if (ImGui::IsWindowAppearing()) findWorlds();
        for (const fs::path& world : m_worlds) {
            const std::string name = world.filename().string();
            const bool blocked = m_land && m_land->unsaved();
            if (ImGui::Selectable(name.c_str(), name == current, blocked ? ImGuiSelectableFlags_Disabled : 0) && name != current) openWorld(world);
        }
        if (m_worlds.empty()) ImGui::TextDisabled("No worlds in assets/worlds");
        if (m_land && m_land->unsaved()) ImGui::TextDisabled("Save or undo the changes first");
        ImGui::EndCombo();
    }
    if (m_land) {
        ImGui::SameLine();
        ImGui::BeginDisabled(!m_land->unsaved());
        if (ImGui::Button("Save")) save();
        ImGui::EndDisabled();
        tooltip("Writes land.json (Ctrl+S)");
        ImGui::SameLine();
        ImGui::BeginDisabled(!m_land->canUndo());
        if (ImGui::Button("Undo")) m_land->undo(), m_point = -1;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!m_land->canRedo());
        if (ImGui::Button("Redo")) m_land->redo(), m_point = -1;
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (m_bake) {
            if (ImGui::Button("Stop")) m_bake->stop = true;
            tooltip("Stops after the layer it is at");
        } else if (ImGui::Button("Bake")) {
            bake();
        }
        if (!m_bake) tooltip("Saves, then makes the ground and the biome map the scene loads.\nRivers and roads in the scene follow the new ground;\nbuildings and levelled ground stay at their height.");
    }
    ImGui::SameLine();
    std::string text = m_message;
    if (m_bake) {
        const std::lock_guard lock(m_bake->mutex);
        text = m_bake->stop ? "Stopping..." : "Baking... " + m_bake->step;
    }
    if (m_diskChanged) {
        if (ImGui::Button("Read again")) openWorld(fs::path(m_land->folder()));
        ImGui::SameLine();
        text = "land.json or world.json changed on disk: read it again (drops the changes here), or Save over it";
    }
    ImGui::PushStyleColor(ImGuiCol_Text, m_bad && !m_bake ? ImVec4(1.0f, 0.5f, 0.4f, 1.0f) : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopStyleColor();
    if (m_bad) tooltip(text.c_str());
}

void WorldBuilder::setTool(Tool tool)
{
    if (tool.kind == ToolKind::Feature && tool.type == Type::Valley) tool.shape = Kind::Line;
    m_tool = tool;
    m_drawing.clear();
    m_point = -1;
}

void WorldBuilder::drawTools()
{
    const auto button = [&](const char* label, bool on, const char* help) {
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        const bool pressed = ImGui::Button(label);
        if (on) ImGui::PopStyleColor();
        tooltip(help);
        ImGui::SameLine();
        return pressed;
    };
    if (button("Select", m_tool.kind == ToolKind::Select, "Click: select. Drag: move a point or the whole shape.\nCtrl+click: add a point. Delete: remove. Wheel: zoom. Right drag: move the map."))
        setTool({});
    ImGui::TextDisabled("Draw:");
    ImGui::SameLine();
    for (const Type type : kTypes) {
        const bool lake = type == Type::Lake && m_land->recipe().seaLevel == kNoSea;
        ImGui::BeginDisabled(lake);
        if (button(typeLabel(type), m_tool.kind == ToolKind::Feature && m_tool.type == type, typeHelp(type))) setTool({ToolKind::Feature, type, usualShape(type)});
        ImGui::EndDisabled();
    }
    if (!m_land->recipe().biomes.empty()) {
        if (button("Biome region", m_tool.kind == ToolKind::Region, "A part of the map with a biome of its own.\nA feature's biome lies over it.")) setTool({ToolKind::Region, Type::Area, Kind::Outline});
    }
    ImGui::NewLine();

    if (m_tool.kind == ToolKind::Select) {
        ImGui::Checkbox("Biomes", &m_showBiomes);
        tooltip("Colour the map by biome instead of by height");
        ImGui::SameLine();
        ImGui::Checkbox("Shapes", &m_showShapes);
        ImGui::SameLine();
        ImGui::Checkbox("Names", &m_showNames);
        ImGui::SameLine();
        ImGui::Checkbox("Scene", &m_showScene);
        tooltip("The rivers, roads, levelled places (rings) and prefabs (dots) of the open scene");
        ImGui::SameLine();
        ImGui::Checkbox("Erosion", &m_autoErode);
        tooltip("Work out the finished ground once you stop changing things (some seconds)");
        ImGui::SameLine();
        if (ImGui::Button("Whole map")) m_scale = 0.0f;
        return;
    }
    // The shape it draws, and how.
    if (!(m_tool.kind == ToolKind::Feature && m_tool.type == Type::Valley)) {
        static constexpr std::pair<const char*, Kind> kShapes[] = {{"Outline", Kind::Outline}, {"Line", Kind::Line}, {"Circle", Kind::Round}, {"Along the map's edge", Kind::Border}};
        for (const auto& [label, shape] : kShapes) {
            if (ImGui::RadioButton(label, m_tool.shape == shape) && m_tool.shape != shape) {
                m_tool.shape = shape;
                m_drawing.clear();
            }
            ImGui::SameLine();
        }
    }
    if (m_tool.kind == ToolKind::Region) {
        ImGui::SetNextItemWidth(130.0f);
        drawBiome("##regionBiome", m_regionBiome, nullptr);
        ImGui::SameLine();
    }
    const char* how = m_tool.shape == Kind::Round    ? "Drag from the middle outwards. Esc: stop drawing"
                      : m_tool.shape == Kind::Border ? "Click the map to add it; its width is in the settings"
                      : m_tool.shape == Kind::Line   ? "Click along it; double-click or Enter ends it. Backspace: one back. Esc: drop it"
                                                     : "Click its corners; double-click or Enter closes it. Backspace: one back. Esc: drop it";
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", m_tool.kind == ToolKind::Feature && m_tool.type == Type::Valley && m_drawing.empty() ? "Click along it, from the high end to the low end; double-click or Enter ends it" : how);
}

// -----------------------------------------------------------------------------
// The panel: what there is, and the settings of the selected one
// -----------------------------------------------------------------------------

void WorldBuilder::drawPanel()
{
    if (ImGui::BeginChild("##panel", {kPanelWidth, 0.0f})) {
        const float room = ImGui::GetContentRegionAvail().y;
        if (ImGui::BeginChild("##list", {0.0f, std::floor(room * 0.38f)}, ImGuiChildFlags_Borders)) drawList();
        ImGui::EndChild();
        if (ImGui::BeginChild("##settings", {0.0f, 0.0f}, ImGuiChildFlags_Borders)) drawSettings();
        ImGui::EndChild();
    }
    ImGui::EndChild();
}

void WorldBuilder::drawList()
{
    const Land& land = m_land->land();
    LandItem pick;
    const auto row = [&](const std::string& label, const char* note, ImU32 colour, LandItem item) {
        ImGui::PushID(item.index + (item.region ? 100000 : 0));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float h = ImGui::GetTextLineHeight();
        ImGui::GetWindowDrawList()->AddRectFilled({at.x + 2.0f, at.y + 2.0f}, {at.x + h - 2.0f, at.y + h - 2.0f}, colour, 2.0f);
        ImGui::Dummy({h, h});
        ImGui::SameLine();
        if (ImGui::Selectable(label.c_str(), m_land->selected() == item)) pick = item;
        ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(note).x);
        ImGui::TextDisabled("%s", note);
        ImGui::PopID();
    };
    ImGui::SeparatorText("Terrain features");
    for (size_t i = 0; i < land.features.size(); ++i) row(land.features[i].name, landTypeName(land.features[i].type), typeColour(land.features[i].type), {false, int(i)});
    if (land.features.empty()) ImGui::TextDisabled("None yet: pick a type above and draw one");
    if (!m_land->recipe().biomes.empty()) {
        ImGui::SeparatorText("Biome regions");
        for (size_t i = 0; i < land.regions.size(); ++i)
            row(land.regions[i].biome + (land.regions[i].shape.along.empty() ? "" : " along " + land.regions[i].shape.along), "region",
                biomeColour(m_land->recipe(), land.regions[i].biome, 255), {true, int(i)});
    }
    if (!pick) return;
    m_land->select(pick);
    m_point = -1;
    setTool({});
    // Bring it into view when it isn't.
    const LandShape& shape = *m_land->shape(pick);
    if (shape.kind == Kind::Border || shape.points.empty()) return;
    glm::vec2 middle(0.0f);
    for (const glm::vec2& p : shape.points) middle += p / float(shape.points.size());
    const glm::vec2 s = onScreen(middle) - m_corner;
    if (s.x < 0.0f || s.y < 0.0f || s.x > m_canvas.x || s.y > m_canvas.y) m_centre = middle;
}

void WorldBuilder::edited(bool changed, const Land& land)
{
    if (ImGui::IsItemActivated()) m_land->beginChange();
    if (changed) m_land->set(land);
}

bool WorldBuilder::drawBiome(const char* label, std::string& biome, const char* none)
{
    bool changed = false;
    if (ImGui::BeginCombo(label, biome.empty() ? (none ? none : "") : biome.c_str())) {
        if (none && ImGui::Selectable(none, biome.empty())) biome.clear(), changed = true;
        for (const auto& [value, name] : m_land->recipe().biomes)
            if (ImGui::Selectable(name.c_str(), name == biome)) biome = name, changed = true;
        ImGui::EndCombo();
    }
    return changed;
}

void WorldBuilder::drawSettings()
{
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.52f);
    const LandItem item = m_land->selected();
    if (!item) drawGround();
    else if (item.region) drawRegion(item.index);
    else drawFeature(item.index);
    ImGui::PopItemWidth();
}

void WorldBuilder::drawGround()
{
    Land land = m_land->land();
    ImGui::SeparatorText("The ground between");
    edited(ImGui::DragFloat("Height", &land.height, 0.2f, -500.0f, 5000.0f, "%.1f m"), land);
    tooltip("Where there are no valleys. With valleys, their floors give the height.");
    edited(ImGui::DragFloat("Rises", &land.rise, 0.2f, 0.0f, 1000.0f, "%.1f m"), land);
    tooltip("How much the ground rises from a valley's floor...");
    edited(ImGui::DragFloat("... over", &land.reach, 5.0f, 10.0f, 10000.0f, "%.0f m"), land);
    if (!m_land->recipe().biomes.empty()) edited(drawBiome("Biome", land.biome, "(the first)"), land);
    if (!m_findings.empty()) {
        ImGui::SeparatorText("What the last bake found");
        for (const std::string& f : m_findings) {
            ImGui::Bullet();
            ImGui::TextWrapped("%s", f.c_str());
        }
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Select a feature or region to change it.");
}

bool WorldBuilder::drawShape(Land& land, LandShape& shape, bool valley, int self)
{
    bool any = false;
    const auto done = [&](bool changed) { edited(changed, land), any |= changed; };
    if (shape.kind == Kind::Line) {
        done(ImGui::DragFloat("Width", &shape.width, 1.0f, 1.0f, 20000.0f, "%.0f m"));
        if (!valley && ImGui::BeginCombo("Course", shape.along.empty() ? "its own" : ("along " + shape.along).c_str())) {
            bool changed = false;
            if (ImGui::Selectable("its own", shape.along.empty())) shape.along.clear(), changed = true;
            for (size_t i = 0; i < land.features.size(); ++i) {
                const LandFeature& f = land.features[i];
                if (int(i) == self || f.shape.kind != Kind::Line || !f.shape.along.empty()) continue;
                if (ImGui::Selectable(("along " + f.name).c_str(), shape.along == f.name)) shape.along = f.name, changed = true;
            }
            ImGui::EndCombo();
            // (Whatever followed this one's line can't follow a follower: it keeps its own.)
            if (changed && !shape.along.empty() && self >= 0) {
                const std::string name = land.features[size_t(self)].name;
                for (LandFeature& f : land.features)
                    if (f.shape.along == name) f.shape.along.clear();
                for (LandRegion& r : land.regions)
                    if (r.shape.along == name) r.shape.along.clear();
            }
            done(changed);
        }
    } else if (shape.kind == Kind::Round) {
        done(ImGui::DragFloat2("Radius", &shape.radius.x, 1.0f, 1.0f, 20000.0f, "%.0f m"));
        tooltip("To the east, and to the south");
    } else if (shape.kind == Kind::Border) {
        const float most = 0.5f * m_land->recipe().size;
        const bool changed = ImGui::DragFloat2("From the edge", &shape.border.x, 2.0f, 0.0f, most, "%.0f m");
        shape.border.x = std::clamp(shape.border.x, 0.0f, most - 1.0f);
        shape.border.y = std::clamp(shape.border.y, shape.border.x + 1.0f, most);
        done(changed);
        tooltip("The band starts and ends this far from the map's edge");
    }
    return any;
}

void WorldBuilder::drawFeature(int index)
{
    Land land = m_land->land();
    LandFeature& f = land.features[size_t(index)];
    ImGui::SeparatorText(typeLabel(f.type));
    if (m_nameOf != f.name) {
        m_nameOf = f.name;
        std::snprintf(m_name, sizeof(m_name), "%s", f.name.c_str());
    }
    ImGui::InputText("Name", m_name, sizeof(m_name));
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        if (!m_land->rename(m_name)) say(m_name[0] ? "Another feature is called that" : "A feature needs a name", true);
        m_nameOf.clear();
        return; // (`land` is from before)
    }
    const bool raised = f.type == Type::Hill || f.type == Type::Plateau || f.type == Type::Mountains;
    if (f.type == Type::Plain) edited(ImGui::DragFloat("Height", &f.height, 0.1f, -500.0f, 5000.0f, "%.1f m"), land), tooltip("Above the zero of the heights, like the sea level");
    if (raised) {
        edited(ImGui::DragFloat("Height", &f.height, 0.5f, 0.0f, 5000.0f, "%.0f m"), land);
        tooltip("Above the ground around it");
    }
    if (f.type == Type::Mountains) {
        edited(ImGui::DragFloat("Peaks", &f.peaks, 1.0f, 0.0f, 5000.0f, "%.0f m"), land);
        tooltip("How much higher the peaks are");
        edited(ImGui::DragFloat("Foothills", &f.foothills, 0.5f, 0.0f, 1000.0f, "%.0f m"), land);
    }
    if (f.type == Type::Lake) edited(ImGui::DragFloat("Depth", &f.depth, 0.05f, 0.1f, 500.0f, "%.1f m"), land);
    if (f.type != Type::Valley && f.type != Type::Area && f.type != Type::Hill) {
        edited(ImGui::DragFloat("Slope width", &f.edge, 1.0f, 1.0f, 3000.0f, "%.0f m"), land);
        tooltip("Less is steeper");
    }
    if (f.type != Type::Valley) {
        edited(ImGui::DragFloat("Ragged", &f.ragged, 0.5f, 0.0f, 1000.0f, "%.0f m"), land);
        tooltip("How far its border strays from the shape you drew");
    }
    if (raised) {
        float percent = f.uneven * 100.0f;
        const bool changed = ImGui::SliderFloat("Uneven", &percent, 0.0f, 100.0f, "%.0f %%");
        if (changed) f.uneven = percent / 100.0f;
        edited(changed, land);
        tooltip("How much its height differs from place to place");
    }
    drawShape(land, f.shape, f.type == Type::Valley, index);
    if (!m_land->recipe().biomes.empty()) {
        edited(drawBiome("Biome", f.biome, "(the region's)"), land);
        if (!f.biome.empty()) {
            edited(ImGui::DragFloat("... beyond it", &f.biomeReach, 1.0f, 0.0f, 5000.0f, "%.0f m"), land);
            tooltip("The biome goes on this far beyond the shape");
        }
    }
    if (f.type == Type::Valley) {
        ImGui::SeparatorText("Floor, from the high end");
        for (size_t i = 0; i < f.floor.size(); ++i) {
            ImGui::PushID(int(i));
            const bool climbs = i > 0 && f.floor[i] > f.floor[i - 1];
            if (climbs) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.6f, 0.4f, 1.0f));
            const std::string label = std::format("Point {}", i + 1);
            edited(ImGui::DragFloat(label.c_str(), &f.floor[i], 0.1f, -500.0f, 5000.0f, "%.1f m"), land);
            if (ImGui::IsItemActivated()) m_point = int(i);
            if (climbs) ImGui::PopStyleColor();
            if (climbs) tooltip("Higher than the point before it: a river can't run up");
            ImGui::PopID();
        }
    }
    ImGui::Spacing();
    if (ImGui::Button("Remove")) m_land->removeSelected(), m_point = -1;
}

void WorldBuilder::drawRegion(int index)
{
    Land land = m_land->land();
    LandRegion& r = land.regions[size_t(index)];
    ImGui::SeparatorText("Biome region");
    edited(drawBiome("Biome", r.biome, nullptr), land);
    edited(ImGui::DragFloat("Ragged", &r.ragged, 0.5f, 0.0f, 1000.0f, "%.0f m"), land);
    tooltip("How far its border strays from the shape you drew");
    drawShape(land, r.shape, false, -1);
    ImGui::TextDisabled("Lies over the regions listed before it.");
    ImGui::Spacing();
    if (ImGui::Button("Remove")) m_land->removeSelected(), m_point = -1;
}

// -----------------------------------------------------------------------------
// The map
// -----------------------------------------------------------------------------

glm::vec2 WorldBuilder::onScreen(glm::vec2 place) const { return m_corner + 0.5f * m_canvas + (place - m_centre) / std::max(m_scale, 1e-3f); }
glm::vec2 WorldBuilder::onMap(glm::vec2 screen) const { return m_centre + (screen - m_corner - 0.5f * m_canvas) * std::max(m_scale, 1e-3f); }

void WorldBuilder::frameAll()
{
    m_centre = glm::vec2(0.0f);
    m_scale = m_land->recipe().size * 1.03f / std::min(m_canvas.x, m_canvas.y);
}

// The selected shape's handles: its points; for a circle its middle, east, south and corner.
std::vector<glm::vec2> WorldBuilder::handles() const
{
    const LandShape* s = m_land->shape(m_land->selected());
    if (!s || !s->along.empty() || s->kind == Kind::Border) return {};
    if (s->kind != Kind::Round) return s->points;
    const glm::vec2 c = s->points.front(), r = s->radius;
    return {c, c + glm::vec2(r.x, 0.0f), c + glm::vec2(0.0f, r.y), c + 0.70711f * r};
}

int WorldBuilder::handleAt(glm::vec2 screen) const
{
    const std::vector<glm::vec2> all = handles();
    int best = -1;
    float nearest = kGrab;
    for (size_t i = 0; i < all.size(); ++i)
        if (const float d = glm::distance(onScreen(all[i]), screen); d < nearest) nearest = d, best = int(i);
    return best;
}

void WorldBuilder::place(LandShape shape)
{
    if (m_tool.kind == ToolKind::Feature) m_land->addFeature(m_tool.type, std::move(shape), m_ground.empty() ? nullptr : &m_ground);
    else if (m_tool.kind == ToolKind::Region) m_land->addRegion(m_regionBiome, std::move(shape));
    setTool({});
}

void WorldBuilder::finishDrawing()
{
    if (m_tool.shape != Kind::Outline && m_tool.shape != Kind::Line) return;
    // (A double-click puts two points in one place.)
    m_drawing.erase(std::unique(m_drawing.begin(), m_drawing.end(), [&](glm::vec2 a, glm::vec2 b) { return glm::distance(a, b) < 3.0f * m_scale; }), m_drawing.end());
    if (m_drawing.size() < (m_tool.shape == Kind::Outline ? 3u : 2u)) {
        say(m_tool.shape == Kind::Outline ? "An outline needs three corners" : "A line needs two points");
        return;
    }
    LandShape shape;
    shape.kind = m_tool.shape;
    shape.points = m_drawing;
    if (m_tool.kind == ToolKind::Region) shape.width = 400.0f;
    place(std::move(shape));
}

void WorldBuilder::mapMouse(glm::vec2 mouse, bool hovered)
{
    const ImGuiIO& io = ImGui::GetIO();
    const glm::vec2 at = onMap(mouse);
    const float half = 0.5f * m_land->recipe().size;
    const glm::vec2 inside = glm::round(glm::clamp(at, glm::vec2(-half), glm::vec2(half)));
    if (hovered && io.MouseWheel != 0.0f) {
        m_scale = std::clamp(m_scale * std::pow(0.85f, io.MouseWheel), 0.3f, m_land->recipe().size * 1.5f / std::min(m_canvas.x, m_canvas.y));
        m_centre += at - onMap(mouse); // (what is under the mouse stays there)
    }
    if (ImGui::IsItemActive() && (ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0.0f) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f)))
        m_centre = glm::clamp(m_centre - glm::vec2(io.MouseDelta.x, io.MouseDelta.y) * m_scale, glm::vec2(-half), glm::vec2(half));
    const bool pressed = hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);

    if (m_tool.kind != ToolKind::Select) {
        if (m_tool.shape == Kind::Border) {
            if (!pressed) return;
            LandShape shape;
            shape.kind = Kind::Border;
            shape.border = glm::round(glm::vec2(0.0f, 0.12f) * m_land->recipe().size);
            place(std::move(shape));
        } else if (m_tool.shape == Kind::Round) {
            if (pressed) m_drawing = {inside};
            if (!m_drawing.empty() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                LandShape shape;
                shape.points = {m_drawing.front()};
                shape.radius = glm::vec2(std::round(glm::distance(inside, m_drawing.front())));
                m_drawing.clear();
                if (shape.radius.x > 5.0f * m_scale && shape.radius.x >= 1.0f) place(std::move(shape));
            }
        } else if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            finishDrawing();
        } else if (pressed) {
            const bool closes = m_tool.shape == Kind::Outline && m_drawing.size() >= 3 && glm::distance(onScreen(m_drawing.front()), mouse) < kGrab;
            if (closes) finishDrawing();
            else m_drawing.push_back(inside);
        }
        return;
    }

    if (pressed && io.KeyCtrl) {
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
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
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

void WorldBuilder::drawOutline(const LandShape& s, uint32_t colour, float thickness) const
{
    ImDrawList* list = ImGui::GetWindowDrawList();
    std::vector<ImVec2> line;
    const auto add = [&](glm::vec2 p) { line.push_back(im(onScreen(p))); };
    const float half = 0.5f * m_land->recipe().size;
    switch (s.kind) {
    case Kind::Outline:
        for (const glm::vec2& p : s.points) add(p);
        list->AddPolyline(line.data(), int(line.size()), colour, ImDrawFlags_Closed, thickness);
        break;
    case Kind::Line: {
        for (const glm::vec2& p : s.points) add(p);
        const ImU32 band = (colour & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 60);
        list->AddPolyline(line.data(), int(line.size()), band, 0, std::max(s.width / m_scale, thickness));
        list->AddPolyline(line.data(), int(line.size()), colour, 0, thickness);
        break;
    }
    case Kind::Round:
        for (int i = 0; i < 64; ++i) {
            const float a = float(i) / 64.0f * 6.2831853f;
            add(s.points.front() + s.radius * glm::vec2(std::cos(a), std::sin(a)));
        }
        list->AddPolyline(line.data(), int(line.size()), colour, ImDrawFlags_Closed, thickness);
        break;
    case Kind::Border:
        for (const float from : {s.border.x, s.border.y}) {
            line.clear();
            for (int i = 0; i < 128; ++i) {
                const float a = float(i) / 128.0f * 6.2831853f, c = std::cos(a), n = std::sin(a);
                add(glm::vec2(c, n) * (half - from) / std::pow(std::pow(std::abs(c), 5.0f) + std::pow(std::abs(n), 5.0f), 0.2f));
            }
            list->AddPolyline(line.data(), int(line.size()), colour, ImDrawFlags_Closed, thickness);
        }
        break;
    }
}

void WorldBuilder::drawMarks()
{
    ImDrawList* list = ImGui::GetWindowDrawList();
    for (const SceneMark& mark : m_marks) {
        const ImVec2 at = im(onScreen(mark.points.front()));
        switch (mark.kind) {
        case SceneMark::Kind::River:
        case SceneMark::Kind::Road: {
            std::vector<ImVec2> line;
            for (const glm::vec2& p : mark.points) line.push_back(im(onScreen(p)));
            list->AddPolyline(line.data(), int(line.size()), mark.kind == SceneMark::Kind::River ? IM_COL32(40, 95, 165, 255) : IM_COL32(250, 236, 200, 255), 0, 1.8f);
            break;
        }
        case SceneMark::Kind::Site: list->AddCircle(at, std::max(mark.radius / m_scale, 4.0f), IM_COL32(235, 70, 50, 255), 0, 1.8f); break;
        case SceneMark::Kind::Object: list->AddCircleFilled(at, 1.8f, IM_COL32(235, 70, 50, 255)); break;
        }
    }
    if (const Camera* camera = m_engine.scene().mainCamera()) {
        const glm::vec3 p = camera->transform().position(), f = camera->transform().forward();
        const glm::vec2 at = onScreen(glm::vec2(p.x, p.z) - m_sceneCentre), ahead(f.x, f.z);
        if (glm::length(ahead) > 1e-3f) {
            const glm::vec2 d = glm::normalize(ahead), side(-d.y, d.x);
            const ImVec2 a = im(at + 9.0f * d), b = im(at - 5.0f * d + 5.0f * side), c = im(at - 5.0f * d - 5.0f * side);
            list->AddTriangleFilled(a, b, c, IM_COL32(255, 235, 60, 255));
            list->AddTriangle(a, b, c, IM_COL32(30, 30, 30, 255));
        }
    }
}

// The shape under way, up to the mouse.
void WorldBuilder::drawDrawing(glm::vec2 mouse)
{
    if (m_tool.kind == ToolKind::Select || m_drawing.empty()) return;
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImU32 colour = IM_COL32(255, 230, 60, 255);
    if (m_tool.shape == Kind::Round) {
        const glm::vec2 c = onScreen(m_drawing.front());
        const float r = glm::distance(c, mouse);
        list->AddCircle(im(c), r, colour, 0, 2.0f);
        list->AddText({mouse.x + 14.0f, mouse.y}, colour, lengthText(r * m_scale).c_str());
        return;
    }
    std::vector<ImVec2> line;
    for (const glm::vec2& p : m_drawing) line.push_back(im(onScreen(p)));
    line.push_back(im(mouse));
    list->AddPolyline(line.data(), int(line.size()), colour, 0, 2.0f);
    for (size_t i = 0; i + 1 < line.size(); ++i) list->AddCircleFilled(line[i], 4.0f, colour);
    list->AddText({mouse.x + 14.0f, mouse.y}, colour, lengthText(glm::distance(onMap(mouse), m_drawing.back())).c_str());
}

void WorldBuilder::drawMap()
{
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    m_corner = {corner.x, corner.y};
    if (m_scale <= 0.0f) frameAll();
    ImGui::InvisibleButton("##map", im(m_canvas), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    const bool hovered = ImGui::IsItemHovered();
    const glm::vec2 mouse(ImGui::GetIO().MousePos.x, ImGui::GetIO().MousePos.y);
    mapMouse(mouse, hovered);

    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 end = im(m_corner + m_canvas);
    const float half = 0.5f * m_land->recipe().size;
    list->PushClipRect(corner, end, true);
    list->AddRectFilled(corner, end, IM_COL32(5, 6, 8, 255));
    if (const auto& picture = m_pictures[m_showBiomes ? 1 : 0])
        if (void* id = ui::System::get().textureId(picture)) list->AddImage(ImTextureID(id), im(onScreen(glm::vec2(-half))), im(onScreen(glm::vec2(half))));
    if (m_showScene && m_sceneUsesIt) drawMarks();

    const Land& land = m_land->land();
    const LandItem selected = m_land->selected();
    const LandItem under = hovered && m_tool.kind == ToolKind::Select && !m_moving && m_handle < 0 ? m_land->itemAt(onMap(mouse), 5.0f * m_scale) : LandItem{};
    std::vector<ImVec4> taken; // where names stand
    const auto name = [&](const LandShape& s, const std::string& text, ImU32 colour) {
        glm::vec2 middle(0.0f);
        if (s.kind == Kind::Border) middle.y = -half + 0.5f * (s.border.x + s.border.y);
        else if (s.kind == Kind::Line) middle = s.points[s.points.size() / 2];
        else
            for (const glm::vec2& p : s.points) middle += p / float(s.points.size());
        const ImVec2 size = ImGui::CalcTextSize(text.c_str());
        const glm::vec2 at = onScreen(middle) - 0.5f * glm::vec2(size.x, size.y);
        const ImVec4 box(at.x, at.y, at.x + size.x, at.y + size.y);
        if (std::any_of(taken.begin(), taken.end(), [&](const ImVec4& t) { return box.x < t.z && t.x < box.z && box.y < t.w && t.y < box.w; })) return; // (zoom in to see it)
        taken.push_back(box);
        list->AddText({at.x + 1.0f, at.y + 1.0f}, IM_COL32(0, 0, 0, 200), text.c_str());
        list->AddText(im(at), colour, text.c_str());
    };
    if (m_showShapes) {
        for (size_t i = 0; i < land.regions.size(); ++i) {
            if (selected == LandItem{true, int(i)}) continue;
            drawOutline(land.regions[i].shape, biomeColour(m_land->recipe(), land.regions[i].biome, 255), under == LandItem{true, int(i)} ? 2.5f : 1.2f);
        }
        for (size_t i = 0; i < land.features.size(); ++i) {
            if (selected == LandItem{false, int(i)}) continue;
            const bool hot = under == LandItem{false, int(i)};
            drawOutline(land.features[i].shape, typeColour(land.features[i].type) & (hot ? ~0u : IM_COL32(255, 255, 255, 170)), hot ? 2.5f : 1.2f);
        }
        // (The selected one's and the one under the mouse first: where names would overlap, the first one stays.)
        for (const LandItem item : {selected, under})
            if (item && !item.region) name(land.features[size_t(item.index)].shape, land.features[size_t(item.index)].name, IM_COL32(255, 230, 60, 255));
        if (m_showNames)
            for (const LandFeature& f : land.features) name(f.shape, f.name, IM_COL32(255, 255, 255, 235));
    }
    if (const LandShape* s = m_land->shape(selected)) {
        drawOutline(*s, IM_COL32(255, 230, 60, 255), 2.5f);
        const std::vector<glm::vec2> all = handles();
        for (size_t i = 0; i < all.size(); ++i) {
            const ImVec2 at = im(onScreen(all[i]));
            list->AddCircleFilled(at, 5.0f, int(i) == m_point ? IM_COL32(255, 90, 40, 255) : IM_COL32(255, 255, 255, 255));
            list->AddCircle(at, 5.0f, IM_COL32(30, 30, 30, 255));
            if (selected.region || land.features[size_t(selected.index)].type != Type::Valley) continue;
            const std::string height = std::format("{:.1f} m", land.features[size_t(selected.index)].floor[i]);
            list->AddText({at.x + 9.0f, at.y - 7.0f}, IM_COL32(0, 0, 0, 220), height.c_str());
            list->AddText({at.x + 8.0f, at.y - 8.0f}, IM_COL32(255, 245, 170, 255), height.c_str());
        }
    }
    if (hovered) drawDrawing(mouse);

    // Below: a scale, the place under the mouse, and what the picture is.
    float bar = 100.0f;
    while (bar / m_scale < 60.0f) bar *= bar == 100.0f || bar == 1000.0f ? 5.0f : 2.0f;
    const ImVec2 foot(corner.x + 12.0f, end.y - 12.0f);
    list->AddRectFilled({corner.x, end.y - 34.0f}, end, IM_COL32(0, 0, 0, 130));
    list->AddLine(foot, {foot.x + bar / m_scale, foot.y}, IM_COL32_WHITE, 2.0f);
    list->AddText({foot.x, foot.y - 18.0f}, IM_COL32_WHITE, lengthText(bar).c_str());
    std::string status = !m_pictures[0]      ? "Drawing the map..."
                         : pictureEroded()   ? "The finished ground"
                         : m_eroded          ? "Rough shapes; working out the finished ground..."
                         : pictureCurrent()  ? "Rough shapes"
                                             : "Rough shapes, catching up";
    if (hovered) {
        const glm::vec2 p = onMap(mouse);
        if (std::max(std::abs(p.x), std::abs(p.y)) <= half) {
            status = std::format("[{:.0f}, {:.0f}]", p.x, p.y) + (m_ground.empty() ? "" : std::format("  {:.1f} m", m_ground.sample(p))) + "   " + status;
        }
    }
    const ImVec2 size = ImGui::CalcTextSize(status.c_str());
    list->AddText({end.x - size.x - 10.0f, end.y - 25.0f}, IM_COL32_WHITE, status.c_str());
    // Above: what to know about it.
    float y = corner.y + 8.0f;
    const auto note = [&](const std::string& text, ImU32 colour) {
        const float wrap = std::max(m_canvas.x - 24.0f, 60.0f);
        const ImVec2 box = ImGui::CalcTextSize(text.c_str(), nullptr, false, wrap);
        list->AddRectFilled({corner.x + 6.0f, y - 3.0f}, {corner.x + 18.0f + box.x, y + box.y + 3.0f}, IM_COL32(0, 0, 0, 170), 3.0f);
        list->AddText(nullptr, 0.0f, {corner.x + 12.0f, y}, colour, text.c_str(), nullptr, wrap);
        y += box.y + 10.0f;
    };
    if (!m_sceneUsesIt) note("The open scene uses another world: a bake won't show in it", IM_COL32(255, 220, 140, 255));
    if (!m_warning.empty()) note("Careful: " + m_warning, IM_COL32(255, 150, 90, 255));
    list->PopClipRect();
}

std::shared_ptr<WorldBuilder> install(Engine& engine)
{
    Editor* editor = engine.editor();
    if (!editor) return nullptr;
    auto builder = std::make_shared<WorldBuilder>(engine);
    editor->addWindow({kTitle, [builder](bool& open) { return builder->draw(open); }, [builder] { return builder->land() && builder->land()->unsaved(); }, [builder] { return builder->save(); }});
    return builder;
}

} // namespace ve::worldbuilder
