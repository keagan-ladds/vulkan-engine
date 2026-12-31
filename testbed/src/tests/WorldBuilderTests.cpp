// The editor's World Builder (docs/28-world-builder.md, section 11).
//
// worldgen.land_file: land.json written and read again is the same land, and the sandbox's own one is kept as it is.
// worldgen.land_editor: drawing, moving, reshaping, renaming and undo, without the map.
// editor.world_builder: the map with a mouse and keys: draw a hill, drag it, undo, bake,
// and a scene's terrain takes the bake over. (Its panel is in tools/test_editor.py.)

#include "TestUtil.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/core/Engine.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/worldbuilder/WorldMap.hpp>
#include <ve/worldgen/Bake.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

using namespace tb;
using namespace ve::worldgen;
namespace fs = std::filesystem;
using Type = LandFeature::Type;
using Kind = LandShape::Kind;

/// A folder name no other run of the testbed uses at the same time.
std::string ownName(const char* name) { return std::string(name) + "_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()); }

constexpr const char* kRecipe = R"({"version": 1, "size": 2048, "seed": 4, "heightRange": [-20, 300], "seaLevel": 0, "lakes": true,
    "biomes": {"1": "Rock", "2": "Sand"},
    "layers": [{"id": "base", "op": "layoutElevation", "v": 1},
               {"id": "valleys", "op": "streamPower", "v": 1, "strength": 0.5}]})";
constexpr const char* kLand = R"({"version": 1, "comment": "A note.",
    "ground": {"height": 20, "biome": "Rock"},
    "regions": [{"biome": "Sand", "along": "Valley", "width": 300}],
    "features": [{"name": "Valley", "type": "valley", "line": [[-1030, -600, 40], [0, -500, 25.5], [1030, -600, 10]], "width": 80, "comment": "The way in."},
                 {"name": "Table", "type": "plateau", "outline": [[-700, 300], [-200, 300], [-200, 700], [-700, 700]], "height": 60, "biome": "Sand", "biomeReach": 20},
                 {"name": "Rim", "type": "mountains", "border": [0, 150], "height": 120, "peaks": 40, "edge": 60},
                 {"name": "Pond", "type": "lake", "at": [700, -480], "radius": 150, "depth": 4}]})";

/// A world folder to write in, removed again at the end.
struct Scratch {
    fs::path folder;
    explicit Scratch(fs::path where) : folder(std::move(where))
    {
        fs::remove_all(folder);
        fs::create_directories(folder / "layout");
        std::ofstream(folder / "world.json") << kRecipe;
        std::ofstream(folder / "layout" / "land.json") << kLand;
    }
    ~Scratch()
    {
        std::error_code ec;
        fs::remove_all(folder, ec);
        if (folder.parent_path().filename() == "worlds") fs::remove(folder.parent_path(), ec); // (only when it is empty)
    }
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;
};

/// A test that only computes.
class Computed : public Test {
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        run(ctx);
        ctx.pass();
    }
    virtual void run(Context& ctx) = 0;
};

class LandFile : public Computed {
    void run(Context& ctx) override
    {
        const Recipe recipe = Recipe::parse(nlohmann::json::parse(kRecipe));
        const Land land = Land::parse(nlohmann::json::parse(kLand), recipe);
        ctx.check("a region follows a valley's line", land.regions[0].shape.points == land.features[0].shape.points);
        const std::string text = land.text();
        const Land again = Land::parse(nlohmann::json::parse(text), recipe);
        ctx.check("written and read again it is the same land, notes included", again == land && again.comment == "A note." && again.features[0].comment == "The way in.");
        ctx.check("and the same text", again.text() == text);
        ctx.check("a feature is one line, without the usual settings", text.find("ragged") == std::string::npos && std::count(text.begin(), text.end(), '\n') < 15, "\n" + text);

        const fs::path world = fs::path(TB_SANDBOX_ASSETS) / "worlds" / "river_basin";
        const Recipe basinRecipe = Recipe::load(world / "world.json");
        const Land basin = Land::load(world / "layout" / "land.json", basinRecipe);
        const Land basinAgain = Land::parse(nlohmann::json::parse(basin.text()), basinRecipe);
        ctx.check("the river basin survives it too", basinAgain == basin && basin.features.size() > 20, std::to_string(basin.features.size()) + " features");

        nlohmann::json wrong = nlohmann::json::parse(kLand);
        wrong["regions"][0]["along"] = "Table";
        std::string message = "(no error)";
        try {
            Land::parse(wrong, recipe);
        } catch (const std::runtime_error& e) {
            message = e.what();
        }
        ctx.check("following something without a line is an error", message.find("Table") != std::string::npos, message);
    }
};
TB_TEST(LandFile, "worldgen.land_file", "land.json written by the editor reads back as the same land, notes included");

class LandEditing : public Computed {
    void run(Context& ctx) override
    {
        const Scratch scratch(fs::temp_directory_path() / ownName("ve_land_editor_test"));
        LandEditor e(scratch.folder);
        const Land first = e.land();
        ctx.check("nothing to save or undo at first", !e.unsaved() && !e.canUndo() && !e.selected());

        // Selecting: the smallest one under the mouse.
        ctx.check("a click finds the plateau", e.itemAt({-450.0f, 500.0f}, 5.0f) == LandItem{false, 1});
        ctx.check("the valley lies over the region along it", e.itemAt({0.0f, -500.0f}, 5.0f) == LandItem{false, 0});
        ctx.check("empty ground is nothing", !e.itemAt({500.0f, 300.0f}, 5.0f));

        // Adding.
        LandShape round;
        round.points = {{500.0f, 300.0f}};
        round.radius = {150.0f, 150.0f};
        const LandItem hill = e.addFeature(Type::Hill, round);
        ctx.check("a new hill is selected and named", e.selected() == hill && e.land().features[size_t(hill.index)].name == "Hill" && e.unsaved());
        e.addFeature(Type::Hill, round);
        ctx.check("a second one gets another name", e.land().features.back().name == "Hill 2");
        Grid<float> ground(33, 2048.0f, 50.0f);
        LandShape line;
        line.kind = Kind::Line;
        line.points = {{0.0f, 0.0f}, {500.0f, 0.0f}, {900.0f, 0.0f}};
        e.addFeature(Type::Valley, line, &ground);
        const std::vector<float> floor = e.land().features.back().floor;
        ctx.check("a drawn valley falls all the way", floor.size() == 3 && floor[0] == 50.0f && floor[1] < floor[0] && floor[2] < floor[1], fmt(floor[1], 1) + ", " + fmt(floor[2], 1));

        // A drag is one step.
        e.select({false, 0});
        const auto steps = [&] {
            LandEditor copy = e;
            int n = 0;
            while (copy.canUndo()) copy.undo(), ++n;
            return n;
        };
        const int before = steps();
        e.beginChange();
        for (int i = 1; i <= 20; ++i) e.movePoint(1, {float(i) * 10.0f, -500.0f});
        e.endChange();
        ctx.check("a drag is one undo step", steps() == before + 1, std::to_string(steps() - before));
        ctx.check("what follows the line moved along", e.land().regions[0].shape.points[1] == glm::vec2(200.0f, -500.0f));
        e.beginChange();
        e.endChange();
        ctx.check("a drag that changed nothing is none", steps() == before + 1);

        // Points.
        const int added = e.insertPoint({-450.0f, -540.0f});
        ctx.check("a point goes in between its neighbours, with a height between theirs",
                  added == 1 && e.land().features[0].floor.size() == 4 && e.land().features[0].floor[1] < 40.0f && e.land().features[0].floor[1] > 25.5f, fmt(e.land().features[0].floor[1], 1) + " m");
        ctx.check("beyond the end the line gets longer", e.insertPoint({1100.0f, -700.0f}) == 4 && e.land().features[0].floor.back() == 10.0f);
        ctx.check("points can go again", e.removePoint(4) && e.removePoint(1) && e.removePoint(1) && e.land().features[0].floor.size() == 2);
        ctx.check("but a line needs two", !e.removePoint(0));

        // Names, and who follows them.
        ctx.check("a taken or empty name is refused", !e.rename("Table") && !e.rename("") && e.land().features[0].name == "Valley");
        ctx.check("a rename keeps what follows the line", e.rename("Heron valley") && e.land().regions[0].shape.along == "Heron valley");
        e.removeSelected();
        ctx.check("removing it leaves the region its line", !e.selected() && e.land().regions[0].shape.along.empty() && e.land().regions[0].shape.points.size() == 2);

        // The file.
        const Land changed = e.land();
        e.save();
        ctx.check("saved: nothing to save any more", !e.unsaved() && LandEditor(scratch.folder).land() == changed);
        while (e.canUndo()) e.undo();
        ctx.check("everything can be undone", e.land() == first && e.unsaved());
        while (e.canRedo()) e.redo();
        ctx.check("and done again", e.land() == changed);
        ctx.check("its own file isn't somebody else's change", !e.changedOnDisk());
        fs::last_write_time(e.file(), fs::last_write_time(e.file()) + std::chrono::seconds(5));
        ctx.check("another program's is", e.changedOnDisk());

        std::string message = "(no error)";
        try {
            LandEditor painted(fs::path(TB_SANDBOX_ASSETS) / "worlds" / "erosion_example");
        } catch (const std::runtime_error& error) {
            message = error.what();
        }
        ctx.check("a painted world says that it is", message.find("painted") != std::string::npos, message);
    }
};
TB_TEST(LandEditing, "worldgen.land_editor", "Features and regions: select, add, drag, points, names, undo, save");

/// Counts what is drawn on it.
class CountingCanvas : public ve::Canvas {
public:
    int shapes = 0, texts = 0, images = 0;
    void rect(glm::vec2, glm::vec2, uint32_t, float) override { ++shapes; }
    void line(const std::vector<glm::vec2>&, uint32_t, float, bool) override { ++shapes; }
    void fill(const std::vector<glm::vec2>&, uint32_t) override { ++shapes; }
    void circle(glm::vec2, float, uint32_t, float) override { ++shapes; }
    glm::vec2 textSize(const std::string& text, float) override { return {7.0f * float(text.size()), 13.0f}; }
    void text(glm::vec2, uint32_t, const std::string&, float) override { ++texts; }
    void image(const ve::CanvasImage& image, glm::vec2, glm::vec2) override { images += image.pixels.size() == size_t(image.width) * size_t(image.height) * 4; }
};

/// The map, used with a mouse and keys as its panel does.
class Map : public Test {
    using WorldMap = ve::worldbuilder::WorldMap;
    std::unique_ptr<Scratch> m_scratch;
    std::unique_ptr<WorldMap> m_map;
    WorldMap::Mouse m_mouse;
    int m_stage = 0, m_wait = 0;
    size_t m_features = 0;
    ve::Terrain* m_terrain = nullptr;
    float m_before = 0.0f;
    int m_tries = 0;

    void setup(Context& ctx) override
    {
        box(ctx, "Ground", {0.0f, -0.5f, 0.0f}, {20.0f, 0.5f, 20.0f}, {0.5f, 0.55f, 0.5f, 1.0f}, ve::BodyType::Static);
        ctx.lookAt({0.0f, 4.0f, 9.0f}, {0.0f, 0.5f, 0.0f});
        ve::Engine& engine = ve::Engine::get();
        m_scratch = std::make_unique<Scratch>(engine.assets().searchPaths().front() / "worlds" / ownName("_builder_test"));
        m_map = std::make_unique<WorldMap>(engine);
        m_mouse.over = true;
    }

    /// The mouse to a place on the map.
    void point(glm::vec2 place) { m_mouse.at = m_map->onScreen(place); }
    void button(bool down)
    {
        m_mouse.pressed = down;
        m_mouse.down = down;
    }

    /// The same stage again: a worker isn't done. In real time, as a test's own clock runs far ahead of it.
    void again()
    {
        --m_stage;
        m_wait = 0;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    void update(Context& ctx, float dt) override
    {
        m_map->update(dt);
        m_map->place({0.0f, 0.0f}, {800.0f, 800.0f});
        if (m_map->land()) m_map->mouse(m_mouse);
        m_mouse.pressed = false;
        LandEditor* land = m_map->land();
        // Every step gives the map some frames to see the event before.
        if (m_wait > 0) {
            --m_wait;
            return;
        }
        m_wait = 3;
        const auto feature = [&](size_t i) -> const LandFeature& { return land->land().features[i]; };
        switch (m_stage++) {
        case 0: break; // (placed once: it knows where things are)
        case 1: ctx.check("the world opens", m_map->openWorld(m_scratch->folder), m_map->message()); break;
        case 2:
            if (!m_map->pictureCurrent()) again();
            else {
                m_features = land->land().features.size();
                ctx.check("water ends in the lake: no warning", m_map->warning().empty(), m_map->warning());
            }
            break;
        case 3: m_map->setTool({WorldMap::Tool::Kind::Feature, Type::Hill, Kind::Round}); break;
        case 4: point({500.0f, 300.0f}); break;
        case 5: button(true); break;
        case 6: point({700.0f, 300.0f}); break;
        case 7: button(false); break;
        case 8: {
            const bool drawn = land->land().features.size() == m_features + 1;
            ctx.check("a drag draws a hill", drawn && land->selected() == LandItem{false, int(m_features)});
            if (!drawn) return ctx.fail("no hill");
            const LandShape& s = feature(m_features).shape;
            ctx.check("where the mouse went", glm::distance(s.points[0], {500.0f, 300.0f}) < 8.0f && std::abs(s.radius.x - 200.0f) < 12.0f,
                      fmt(s.points[0].x, 0) + ", " + fmt(s.points[0].y, 0) + ", radius " + fmt(s.radius.x, 0));
            ctx.check("then the tool is Select again", m_map->tool().kind == WorldMap::Tool::Kind::Select);
            break;
        }
        case 9: point({500.0f, 380.0f}); break; // inside, away from the handles
        case 10: button(true); break;
        case 11: point({450.0f, 300.0f}); break;
        case 12: point({400.0f, 180.0f}); break;
        case 13: button(false); break;
        case 14:
            ctx.check("dragging it moves it", glm::distance(feature(m_features).shape.points[0], {400.0f, 100.0f}) < 12.0f,
                      fmt(feature(m_features).shape.points[0].x, 0) + ", " + fmt(feature(m_features).shape.points[0].y, 0));
            m_map->undo();
            break;
        case 15:
            ctx.check("undo puts it back in one step", glm::distance(feature(m_features).shape.points[0], {500.0f, 300.0f}) < 8.0f);
            break;
        case 16: point({-450.0f, 500.0f}); break;
        case 17: button(true); break;
        case 18: button(false); break;
        case 19:
            ctx.check("a click selects the plateau", land->selected() == LandItem{false, 1});
            m_map->key(WorldMap::Key::Delete);
            break;
        case 20:
            ctx.check("Delete removes it", land->land().features.size() == m_features && feature(1).name == "Rim");
            land->undo();
            // Without the lake the ring of mountains is closed.
            land->select({false, 3});
            land->removeSelected();
            break;
        case 21:
            if (!m_map->pictureCurrent()) {
                again();
                break;
            }
            ctx.check("land that water can't leave is pointed out", m_map->warning().find("water can't leave") != std::string::npos, m_map->warning());
            land->undo();
            land->select({false, 1});
            break;
        case 22:
            // Left alone, the finished ground is worked out by itself.
            if (!m_map->pictureEroded()) again();
            else {
                ctx.check("the eroded picture follows", true);
                CountingCanvas canvas;
                m_map->paint(canvas);
                ctx.check("it is drawn, with the shapes and their names over it", canvas.images == 1 && canvas.shapes >= int(land->land().features.size()) && canvas.texts >= 4,
                          std::to_string(canvas.images) + " images, " + std::to_string(canvas.shapes) + " shapes, " + std::to_string(canvas.texts) + " texts");
            }
            break;
        case 23:
            ctx.check("it knows the changes aren't saved", land->unsaved());
            ctx.check("the bake starts", m_map->bake() && !land->unsaved());
            break;
        case 24:
            if (m_map->baking()) again();
            else {
                const fs::path baked = m_scratch->folder / "baked";
                ctx.check("it wrote what a scene loads", fs::exists(baked / "height.r16") && fs::exists(baked / "biomes.png") && fs::exists(baked / "manifest.json"), m_map->message());
                ctx.check("with the new hill in the file", LandEditor(m_scratch->folder).land().features.size() == m_features + 1);
            }
            break;
        case 25: {
            // A scene with this world: its terrain takes the next bake over by itself.
            m_terrain = &ctx.spawn<ve::Terrain>();
            m_terrain->size = land->recipe().size;
            m_terrain->cellSize = 2.0f;
            m_terrain->heightmap = (m_scratch->folder / "baked" / "height.r16").generic_string();
            m_terrain->heightRange = land->recipe().heightRange;
            m_terrain->borderHeight = 0.0f;
            m_terrain->borderNoise = 0.0f;
            break;
        }
        case 26: {
            const glm::vec2 top = feature(m_features).shape.points[0];
            m_before = m_terrain->height(top.x, top.y);
            Land higher = land->land();
            higher.features[m_features].height += 60.0f;
            land->set(higher);
            m_wait = 5;
            break;
        }
        case 27: std::this_thread::sleep_for(std::chrono::milliseconds(1100)); break; // (the map looks at the scene once a second; files' times differ)
        case 28: ctx.check("another bake starts", m_map->bake()); break;
        case 29:
            if (m_map->baking()) again();
            else ctx.check("the map knows the scene uses this world", m_map->message().find("scene") != std::string::npos, m_map->message());
            break;
        case 30: {
            const glm::vec2 top = feature(m_features).shape.points[0];
            const float now = m_terrain->height(top.x, top.y);
            if (now < m_before + 30.0f && ++m_tries < 1000) again();
            else ctx.check("the scene's terrain has the higher hill", now > m_before + 30.0f, fmt(m_before, 1) + " -> " + fmt(now, 1) + " m");
            break;
        }
        case 31: ctx.pass(); break;
        default: break;
        }
    }
    float timeout() const override { return 200.0f; } // (its clock: 1/30 s a frame)
};
TB_TEST(Map, "editor.world_builder", "The World Builder's map: draw a hill, drag it, undo, delete, bake");

} // namespace
