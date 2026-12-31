#pragma once

// =============================================================================
// WorldMap - the World Builder without its panel (docs/28-world-builder.md,
// section 11): the world that is open, its picture and bakes on workers, what
// the mouse does on the map, and the settings of what is selected. A panel
// gives it a place to draw and the mouse:
//
//   map.update(seconds);                  // a few times a second, or every frame
//   map.place(corner, size);              // where the map is
//   map.mouse({.at = p, .over = true, .pressed = true, .down = true});
//   map.paint(canvas);
//   for (auto& s : map.settings()) ...    // a row each; map.change(s, value)
//
// veditor/qt/WorldPanel.cpp is that panel.
// =============================================================================

#include "ve/editor/Canvas.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/worldgen/LandEditor.hpp"
#include "ve/worldgen/NewWorld.hpp"

#include <glm/glm.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ve {
class Engine;
class Terrain;
} // namespace ve

namespace ve::worldbuilder {

/// A world being edited on a map.
class WorldMap {
public:
    /// @param engine the running engine: its scene is drawn over the map
    explicit WorldMap(Engine& engine) : m_engine(engine) {}
    /// Stops what its workers do, without waiting.
    ~WorldMap();
    WorldMap(const WorldMap&) = delete;
    WorldMap& operator=(const WorldMap&) = delete;

    /// Takes over what the workers did and starts what is needed. The first call opens the
    /// scene's world, or the only one there is.
    /// @param seconds since the last call
    void update(float seconds);

    /// Looks for worlds: folders with a world.json in the assets' worlds/.
    void findWorlds();
    /// The ones it found.
    const std::vector<std::filesystem::path>& worlds() const { return m_worlds; }
    /// Opens a world's folder; false when it can't be edited (message() says why).
    bool openWorld(const std::filesystem::path& folder);
    /// The folder new worlds are made in: worlds/ in the project's assets.
    std::filesystem::path worldsFolder() const;
    /// Makes a world and opens it; false when it can't (message() says why).
    bool createWorld(const worldgen::NewWorld& world);
    /// Whether the open world has been baked, so that a scene can use it.
    bool baked() const;
    /// Gives a terrain the open world's ground, size and biome map; its own borders go. Call it when baked().
    void applyTo(Terrain& terrain) const;
    /// The land being edited; null when no world is open.
    worldgen::LandEditor* land() { return m_land.get(); }
    const worldgen::LandEditor* land() const { return m_land.get(); } ///< See above.
    /// Writes land.json, and the layers into world.json; false when it can't (message() says why).
    bool save();
    /// Saves, then bakes the world on a worker: the files its scene loads. False when it can't start.
    bool bake();
    /// Called once the scene took over newly baked land: the terrain's maps (TerrainMaps.hpp) are due. Its rivers
    /// may still be following the ground.
    std::function<void(Terrain&)> onLandBaked;
    /// Whether the open scene's terrain is this world's.
    bool sceneUsesIt() const { return m_sceneUsesIt; }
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

    /// Whether message() is an error.
    bool bad() const { return m_bad && !m_bake; }
    /// What to tell about it now: the layer a bake is at, a change on the disk, or message().
    std::string status() const;
    /// Whether another program changed the files while there are changes here too: openWorld() again drops those.
    bool changedOnDisk() const { return m_diskChanged; }
    /// Stops a bake after the layer it is at.
    void stopBake();
    /// What the last bake found wrong with the world.
    const std::vector<std::string>& findings() const { return m_findings; }

    // --- What there is ---------------------------------------------------------------
    /// Every type of feature, in the order a list of tools has them.
    static constexpr worldgen::LandFeature::Type kTypes[] = {worldgen::LandFeature::Type::Valley, worldgen::LandFeature::Type::Plain, worldgen::LandFeature::Type::Hill, worldgen::LandFeature::Type::Plateau,
                                                             worldgen::LandFeature::Type::Mountains, worldgen::LandFeature::Type::Lake, worldgen::LandFeature::Type::Area};
    /// The features' types' names, what they are for, their colours (packed ABGR) and the shapes they usually have.
    static const char* typeLabel(worldgen::LandFeature::Type type);
    static const char* typeHelp(worldgen::LandFeature::Type type); ///< See typeLabel().
    static uint32_t typeColour(worldgen::LandFeature::Type type);  ///< See typeLabel().
    static worldgen::LandShape::Kind usualShape(worldgen::LandFeature::Type type); ///< See typeLabel().
    /// A feature or region, for a list.
    struct Entry {
        worldgen::LandItem item; ///< Which one.
        std::string name;        ///< Its name, or a region's biome.
        std::string kind;        ///< "hill", "region".
        uint32_t colour = 0;     ///< Packed ABGR.
    };
    /// The features, then the regions.
    std::vector<Entry> entries() const;
    /// Selects one, and moves the map there if it can't be seen.
    void pick(worldgen::LandItem item);
    /// The recipe's layers, applied from the first to the last (docs/28-world-builder.md, section 5).
    struct LayerEntry {
        std::string name; ///< Its name.
        std::string kind; ///< "Dunes", "Erosion".
        bool on = true;   ///< Off: a bake skips it.
    };
    /// See LayerEntry.
    std::vector<LayerEntry> layers() const;
    /// Selects a layer, by its place in layers().
    void pickLayer(int index);
    /// Turns a layer on or off.
    void enableLayer(int index, bool on);
    /// Why the world can't have (another) layer with an operation of worldgen::layerTypes(); "" = it can.
    std::string cantAdd(const std::string& op) const;
    /// Adds a layer with that operation and selects it.
    void addLayer(const std::string& op);
    /// Moves the selected layer by `places` in the list, later is positive.
    void moveLayer(int places);

    /// Renames the selected feature or layer; false if it can't be called that (message() says why).
    bool rename(const std::string& name);
    /// Removes what is selected.
    void removeSelected();

    /// A value of what is selected, for a row in a form.
    struct Setting {
        std::string section; ///< The heading it is under.
        std::string label;   ///< Its name for people.
        FieldInfo field;     ///< Its name, kind (Float, Int, Bool, Vec2, Enum or String), range and tooltip.
        std::string unit;    ///< "m", "%".
        int digits = 0;      ///< Shown after the point.
        std::function<Json(const worldgen::Land&)> get;        ///< Its value in a land (empty: a layer's). Use value().
        std::function<void(worldgen::Land&, const Json&)> set; ///< Changes it there: use change().
        int point = -1;      ///< The point of the shape it is about (-1: none).
        bool wrong = false;  ///< The value can't be right; the tooltip says why.
        std::function<Json(const worldgen::LayerJson&)> layerGet = {};        ///< Its value in a layer (empty: a land's).
        std::function<void(worldgen::LayerJson&, const Json&)> layerSet = {}; ///< Changes it there.
        Json standard = {};  ///< Its usual value; null = none.
    };
    /// The selected one's settings; with nothing selected, those of the ground between.
    std::vector<Setting> settings() const;
    /// A setting's value now; null when what it is about has gone.
    Json value(const Setting& setting) const;
    /// Gives a setting a value. Between land()->beginChange() and endChange() it is one undo step.
    void change(const Setting& setting, const Json& value);

    // --- The map ---------------------------------------------------------------------
    bool showBiomes = false; ///< Colours by biome instead of by height.
    bool showNames = true;   ///< The features' names.
    bool showShapes = true;  ///< The shapes that were drawn.
    bool showScene = true;   ///< The rivers, roads, levelled places and prefabs of the open scene.
    bool autoErode = true;   ///< Work out the finished ground once nothing changes any more.
    std::string regionBiome; ///< The biome a new region gets.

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

    /// How the tool in use works, in a line.
    const char* help() const;
    /// Takes back the last change, or makes it again.
    void undo();
    void redo(); ///< See undo().

    /// Where the map is drawn: call it before mouse() and paint(), and when that changes.
    void place(glm::vec2 corner, glm::vec2 size);
    /// Shows the whole world again, from the next place() on.
    void showAll() { m_scale = 0.0f; }
    /// The mouse, at each of its events or every frame.
    struct Mouse {
        glm::vec2 at{0.0f};         ///< Where it is (interface units).
        bool over = false;          ///< It is over the map.
        bool pressed = false;       ///< The left button just went down.
        bool down = false;          ///< The left button is down.
        bool doubleClicked = false; ///< It just went down for the second time.
        bool ctrl = false;          ///< Ctrl is held.
        float wheel = 0.0f;         ///< Turned by this many steps, away from the user is positive.
        glm::vec2 pan{0.0f};        ///< The map was dragged this far (right or middle button).
    };
    /// Selects, drags, draws and zooms.
    void mouse(const Mouse& mouse);
    /// Keys the map knows.
    enum class Key {
        Finish, ///< Enter: ends the line or outline being drawn.
        Back,   ///< Backspace: drops its last point.
        Escape, ///< Drops what is being drawn, or the tool, or the selection.
        Delete, ///< Removes the selected point, or the selected shape.
    };
    /// A key was pressed on the map.
    void key(Key key);
    /// Whether a point or a shape is being dragged.
    bool dragging() const { return m_handle >= 0 || m_moving; }
    /// Draws the map where place() put it.
    void paint(Canvas& canvas) const;

private:
    Engine& m_engine;
    std::unique_ptr<worldgen::LandEditor> m_land;
    Tool m_tool;

    struct Work;
    /// A line or place of the open scene, in the map's metres.
    struct SceneMark {
        enum class Kind { River, Road, Site, Object };
        Kind kind = Kind::Object;
        std::vector<glm::vec2> points;
        float radius = 0.0f;
    };

    std::vector<Setting> layerSettings() const;
    void startPicture(bool eroded);
    void showPicture(Work& work);
    void readScene();
    void drawMarks(Canvas& canvas) const;
    void drawOutline(Canvas& canvas, const worldgen::LandShape& shape, uint32_t colour, float thickness) const;
    void drawDrawing(Canvas& canvas) const;
    void finishDrawing();
    void addShape(worldgen::LandShape shape);
    int handleAt(glm::vec2 screen) const;
    std::vector<glm::vec2> handles() const;
    glm::vec2 onMap(glm::vec2 screen) const;
    void frameAll();
    void say(std::string message, bool bad = false);

    std::vector<std::filesystem::path> m_worlds; // folders with a world.json
    std::string m_message;
    bool m_bad = false; // the message is an error
    std::string m_warning;
    bool m_looked = false; // looked for a world to open

    std::vector<glm::vec2> m_drawing; // points of the shape being drawn
    int m_point = -1;                 // selected point of the selected shape
    int m_handle = -1;                // handle being dragged
    bool m_moving = false;            // the whole shape is being dragged
    glm::vec2 m_grab{0.0f};           // where the drag started (m)
    glm::vec2 m_moved{0.0f};          // how far the shape was moved so far (m)
    bool m_dragged = false;           // ... past the few pixels a click may slip
    glm::vec2 m_mouse{0.0f};          // where it was last
    bool m_hovered = false;           // ... over the map

    glm::vec2 m_centre{0.0f};   // the place in the middle of the map (m)
    float m_scale = 0.0f;       // metres per interface unit; 0 = show the whole world
    glm::vec2 m_corner{0.0f}, m_canvas{1.0f}; // the map on the screen

    std::shared_ptr<Work> m_rough, m_eroded, m_bake; // under way
    std::shared_ptr<CanvasImage> m_pictures[2];      // by height, by biome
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
};

} // namespace ve::worldbuilder
