#pragma once

// =============================================================================
// LandEditor - edits a world's land.json (Land.hpp): what the editor's World
// Builder window does to it, without the window (ve/worldbuilder/WorldBuilder.hpp).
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
    const Recipe& recipe() const { return m_recipe; }                ///< Its world.json.
    const Land& land() const { return m_land; }                      ///< The land as it is now.
    uint64_t version() const { return m_version; }                   ///< Another number after every change.

    /// Writes land.json; throws std::runtime_error if it can't.
    void save();
    /// Whether there are changes since it was read or saved.
    bool unsaved() const { return m_land != m_saved; }
    /// Whether something else wrote land.json or world.json since it was read or saved.
    bool changedOnDisk() const;

    LandItem selected() const { return m_selected; } ///< The selected feature or region.
    /// Selects one ({} = nothing).
    void select(LandItem item);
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
    /// Removes the selected one. Shapes that follow its line keep the line as their own.
    void removeSelected();
    /// Renames the selected feature, and what follows its line. False for an empty name or another feature's.
    bool rename(const std::string& name);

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
        LandItem selected;
    };
    template <class F>
    void change(F&& f);
    LandShape* editable();
    std::string freeName(const std::string& base) const;

    std::filesystem::path m_folder;
    Recipe m_recipe;
    Land m_land, m_saved;
    LandItem m_selected;
    std::optional<State> m_before;
    std::vector<State> m_undo, m_redo;
    uint64_t m_version = 1;
    std::filesystem::file_time_type m_landTime{}, m_recipeTime{};
};

} // namespace ve::worldgen
