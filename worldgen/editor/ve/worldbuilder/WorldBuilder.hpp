#pragma once

// =============================================================================
// WorldBuilder - the editor's World Builder window (View > World Builder;
// docs/28-world-builder.md, section 11): draw a world's terrain features and
// biome regions on a map, see the ground they make, and bake it for the scene.
//
//   ve::worldbuilder::install(engine);   // once, after the Engine is made
//
// It edits <world>/layout/land.json through ve::worldgen::LandEditor. A rough
// picture follows every change; the eroded one is made on a worker once the
// land has been left alone for a moment. Bake writes what the scene's Terrain
// loads, which picks the new files up by itself.
// =============================================================================

#include "ve/worldgen/LandEditor.hpp"

#include <glm/glm.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace ve {
class Engine;
class Texture;
} // namespace ve

namespace ve::worldbuilder {

/// The window and the world open in it.
class WorldBuilder {
public:
    /// @param engine the running engine: its scene is drawn over the map
    explicit WorldBuilder(Engine& engine);
    /// Stops what its workers do, without waiting.
    ~WorldBuilder();
    WorldBuilder(const WorldBuilder&) = delete;
    WorldBuilder& operator=(const WorldBuilder&) = delete;

    /// Draws the window (EditorWindow::draw). Opens the scene's world, or the only one, by itself.
    bool draw(bool& open);

    /// Opens a world's folder; false when it can't be edited (message() says why).
    bool openWorld(const std::filesystem::path& folder);
    /// The land being edited; null when no world is open.
    worldgen::LandEditor* land() { return m_land.get(); }
    /// Writes land.json; false when it can't (message() says why).
    bool save();
    /// Saves, then bakes the world on a worker: the files its scene loads. False when it can't start.
    bool bake();
    /// Whether a bake is under way.
    bool baking() const { return m_bake != nullptr; }
    /// Whether the picture shows the land as it is now, with erosion (otherwise a rough one, or an older one).
    bool pictureEroded() const;
    /// Whether the rough picture is of the land as it is now.
    bool pictureCurrent() const;
    /// What it last had to say ("Baked in 7.8 s"), or what went wrong.
    const std::string& message() const { return m_message; }
    /// What is wrong with the land as described (worldgen::trappedWater), shown on the map; empty = nothing.
    const std::string& warning() const { return m_warning; }

    /// What a click on the map does.
    struct Tool {
        /// The kinds of tools.
        enum class Kind {
            Select,  ///< Select, drag points and shapes.
            Feature, ///< Draw a terrain feature of `type`.
            Region,  ///< Draw a biome region.
        };
        Kind kind = Kind::Select;                                          ///< What it is.
        worldgen::LandFeature::Type type = worldgen::LandFeature::Type::Hill; ///< Feature: which.
        worldgen::LandShape::Kind shape = worldgen::LandShape::Kind::Outline; ///< The shape it draws.
    };
    /// Picks a tool; what was half drawn is dropped.
    void setTool(Tool tool);
    /// The tool in use.
    const Tool& tool() const { return m_tool; }
    /// Where a place of the world is on the screen (interface units), as last drawn.
    glm::vec2 onScreen(glm::vec2 place) const;

private:
    struct Work;
    /// A line or place of the open scene, in the map's metres.
    struct SceneMark {
        enum class Kind { River, Road, Site, Object };
        Kind kind = Kind::Object;
        std::vector<glm::vec2> points;
        float radius = 0.0f;
    };

    void updateWork();
    void startPicture(bool eroded);
    void showPicture(Work& work);
    void findWorlds();
    void readScene();
    void drawToolbar();
    void drawTools();
    void drawPanel();
    void drawList();
    void drawSettings();
    void drawFeature(int index);
    void drawRegion(int index);
    void drawGround();
    bool drawShape(worldgen::Land& land, worldgen::LandShape& shape, bool valley, int self);
    bool drawBiome(const char* label, std::string& biome, const char* none);
    /// After a settings widget: takes the changed land over, a drag of the widget as one undo step.
    void edited(bool changed, const worldgen::Land& land);
    void drawMap();
    void drawMarks();
    void drawOutline(const worldgen::LandShape& shape, uint32_t colour, float thickness) const;
    void drawDrawing(glm::vec2 mouse);
    void mapMouse(glm::vec2 mouse, bool hovered);
    void keys();
    void finishDrawing();
    void place(worldgen::LandShape shape);
    int handleAt(glm::vec2 screen) const;
    std::vector<glm::vec2> handles() const;
    glm::vec2 onMap(glm::vec2 screen) const;
    void frameAll();
    void say(std::string message, bool bad = false);

    Engine& m_engine;
    std::vector<std::filesystem::path> m_worlds; // folders with a world.json
    std::unique_ptr<worldgen::LandEditor> m_land;
    std::string m_message;
    bool m_bad = false; // the message is an error
    std::string m_warning;
    bool m_looked = false; // looked for a world to open

    Tool m_tool;
    std::string m_regionBiome;
    std::vector<glm::vec2> m_drawing; // points of the shape being drawn
    int m_point = -1;                 // selected point of the selected shape
    int m_handle = -1;                // handle being dragged
    bool m_moving = false;            // the whole shape is being dragged
    glm::vec2 m_grab{0.0f};           // where the drag started (m)
    glm::vec2 m_moved{0.0f};          // how far the shape was moved so far (m)
    bool m_dragged = false;           // ... past the few pixels a click may slip

    glm::vec2 m_centre{0.0f};   // the place in the middle of the map (m)
    float m_scale = 0.0f;       // metres per interface unit; 0 = show the whole world
    glm::vec2 m_corner{0.0f}, m_canvas{1.0f}; // the map on the screen
    bool m_showBiomes = false, m_showNames = true, m_showShapes = true, m_showScene = true, m_autoErode = true;

    std::shared_ptr<Work> m_rough, m_eroded, m_bake; // under way
    std::shared_ptr<Texture> m_pictures[2];          // by height, by biome
    worldgen::Grid<float> m_ground;                  // the heights they show
    uint64_t m_roughVersion = 0, m_erodedVersion = 0, m_failedVersion = 0;
    uint64_t m_seenVersion = 0;
    float m_idle = 0.0f; // seconds since the land changed
    std::vector<std::string> m_findings;

    std::vector<SceneMark> m_marks;
    float m_marksAge = 1e9f, m_diskAge = 0.0f;
    bool m_diskChanged = false;
    bool m_sceneUsesIt = false;
    glm::vec2 m_sceneCentre{0.0f}; // the terrain's middle in the scene

    char m_name[96] = {};
    std::string m_nameOf; // the name in it when it was filled
};

/// Adds the window to the engine's editor (View > World Builder).
/// @return the window's content, for tests; null when the engine has no editor
std::shared_ptr<WorldBuilder> install(Engine& engine);

} // namespace ve::worldbuilder
