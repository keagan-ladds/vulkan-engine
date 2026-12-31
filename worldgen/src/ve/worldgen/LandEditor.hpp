#pragma once

// =============================================================================
// LandEditor - edits a world's land.json (Land.hpp) and the layers of its
// world.json (RecipeLayers.hpp): what the editor's World Builder does to them,
// without the map (ve/worldbuilder/WorldMap.hpp).
//
//   LandEditor land("sandbox/assets/worlds/river_basin");
//   land.addFeature(LandFeature::Type::Plateau, shape);   // selected, one undo step
//   land.beginChange(); ... land.movePoint(2, {310, 95}); ... land.endChange();   // a drag: one step
//   land.undo();
//   land.save();
//
// Places are metres from the middle of the map (x to the east, z to the south).
// =============================================================================

#include "ve/worldgen/Land.hpp"
#include "ve/worldgen/RecipeLayers.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ve::worldgen {

/// One of a land's features or biome regions.
struct LandItem {
    bool region = false; ///< An entry of Land::regions; otherwise of Land::features.
    int index = -1;      ///< Which one; -1 = none.
    /// Whether it is one at all.
    explicit operator bool() const { return index >= 0; }
    /// The same entry.
    bool operator==(const LandItem&) const = default;
};

/// A land being edited: what is selected, undo and redo, and its file.
class LandEditor {
public:
    /// Opens a world; throws std::runtime_error saying what is wrong, also for a
    /// world whose layout is painted (it has no land.json).
    /// @param folder the world's folder, with world.json and layout/land.json
    explicit LandEditor(std::filesystem::path folder);

    const std::filesystem::path& folder() const { return m_folder; } ///< The world's folder.
    std::filesystem::path file() const { return m_folder / "layout" / "land.json"; } ///< Its land.json.
    const Recipe& recipe() const { return m_recipe; }                ///< Its world.json, with the layers as they are now.
    const LayerJson& layers() const { return m_layers; }             ///< The recipe's layers as they are now, applied from the first to the last.
    const Land& land() const { return m_land; }                      ///< The land as it is now.
    uint64_t version() const { return m_version; }                   ///< Another number after every change.

    /// Writes land.json, and world.json if its layers changed (the rest of that file stays as it is on
    /// the disk); throws std::runtime_error if it can't.
    void save();
    /// Whether there are changes since it was read or saved.
    bool unsaved() const { return m_land != m_saved || m_layers != m_savedLayers; }
    /// Whether something else wrote land.json or world.json since it was read or saved.
    bool changedOnDisk() const;

    LandItem selected() const { return m_selected; } ///< The selected feature or region.
    /// Selects one ({} = nothing), instead of a layer.
    void select(LandItem item);
    int selectedLayer() const { return m_layer; } ///< The selected layer's place in layers(); -1 = none.
    /// Selects a layer instead of a feature or region (-1 = nothing).
    void selectLayer(int index);
    /// The item's shape; null for none.
    const LandShape* shape(LandItem item) const;
    /// The item under a place, the smallest one if there are several; an outline
    /// or line is also hit within `slack` metres of it.
    LandItem itemAt(glm::vec2 place, float slack) const;

    /// Adds a feature with the type's usual settings and a new name, and selects
    /// it. A valley's floor follows `ground` down the way its line was drawn.
    /// @param ground heights (m) for a valley's floor; null = the land's base height
    LandItem addFeature(LandFeature::Type type, LandShape shape, const Grid<float>* ground = nullptr);
    /// Adds a biome region over the others and selects it.
    LandItem addRegion(const std::string& biome, LandShape shape);
    /// Removes the selected feature, region or layer. Shapes that follow a feature's line keep the line as
    /// their own; a layer that was only for that feature is turned off. Throws std::runtime_error for the only layer.
    void removeSelected();
    /// Renames the selected feature, with what follows its line and the layers that name it, or the selected
    /// layer. False for an empty name or another one's.
    bool rename(const std::string& name);

    /// Adds a layer with settings that look like something and a new name, and selects it. Erosion goes under
    /// the erosion there is, or before landforms it would wear away; everything else goes last.
    /// @param op an operation of layerTypes(); throws std::runtime_error when the world can't have it (a delta without a sea)
    void addLayer(const std::string& op);
    /// Moves the selected layer by `places` in the list, later is positive; it stops at the ends.
    void moveLayer(int places);
    /// Puts the layers as `layers` (settings changed in a form), one undo step unless a change is under way.
    /// Throws std::runtime_error, and changes nothing, when the recipe can't have them.
    void setLayers(LayerJson layers);

    /// Starts a change made of many small ones, like a drag: one undo step.
    void beginChange();
    /// Ends it. Nothing changed = no undo step.
    void endChange();
    /// Whether one is under way.
    bool changing() const { return m_before.has_value(); }
    /// Puts the land as `land` (settings changed in a form), one undo step unless a change is under way.
    void set(Land land);
    /// Moves a point of the selected shape (not of one that follows another's line).
    void movePoint(int point, glm::vec2 to);
    /// Moves the whole selected shape by `offset` (m; not a border, or one that follows another's line).
    void moveSelected(glm::vec2 offset);
    /// Adds a point to the selected outline or line, on its nearest side; returns its index, -1 when it can't.
    int insertPoint(glm::vec2 at);
    /// Removes a point; false when the shape needs it (an outline 3, a line 2).
    bool removePoint(int point);

    bool canUndo() const { return !m_undo.empty(); } ///< Whether there is something to undo.
    bool canRedo() const { return !m_redo.empty(); } ///< Whether there is something to redo.
    void undo(); ///< Takes back the last change.
    void redo(); ///< Makes the last undone change again.

private:
    struct State {
        Land land;
        LayerJson layers;
        LandItem selected;
        int layer = -1;
    };
    State now() const { return {m_land, m_layers, m_selected, m_layer}; }
    void go(std::vector<State>& from, std::vector<State>& to);
    Recipe recipeWith(const LayerJson& layers) const;
    template <class F>
    void change(F&& f);
    LandShape* editable();
    std::string freeName(const std::string& base) const;
    std::string freeLayerName(const std::string& base) const;

    std::filesystem::path m_folder;
    std::string m_text; // world.json as it was read or saved
    LayerJson m_json;   // ... and what it says
    LayerJson m_layers, m_savedLayers;
    Recipe m_recipe;
    Land m_land, m_saved;
    LandItem m_selected;
    int m_layer = -1;
    std::optional<State> m_before;
    std::vector<State> m_undo, m_redo;
    uint64_t m_version = 1;
    std::filesystem::file_time_type m_landTime{}, m_recipeTime{};
};

} // namespace ve::worldgen
