#pragma once

// =============================================================================
// EffectDocument - an effect file (docs/31-effect-files.md) while it is being
// edited: its layers, modules and controls, which layer is selected, undo.
//
// The file's JSON is the truth, and every change is handed to DataAssets at
// once, so whatever plays the effect shows it. Kinds of layers that the
// program doesn't know stay in the file as they are.
//
// It knows nothing about Qt or about any particular kind of layer: both are
// listed by the TypeRegistry (vfx::EffectLayer, vfx::EffectModule).
// =============================================================================

#include <ve/scene/Reflection.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace veditor {

/// An effect file being edited.
class EffectDocument {
public:
    using Json = ve::Json;

    /// Opens a file; "" closes it. The undo steps of the one before are gone.
    void open(const std::string& path);
    /// The open file's asset path, "" = none.
    const std::string& path() const { return m_path; }
    /// Reads it again if it was changed elsewhere: on the disk, or reverted.
    /// @return whether it was
    bool refresh();
    /// Grows with every change, whoever made it.
    uint32_t version() const { return m_version; }

    /// How many layers it has.
    int layers() const;
    /// A layer as it is in the file.
    const Json& layer(int index) const;
    std::string layerType(int index) const;  ///< Its kind, "Sprites".
    std::string layerName(int index) const;  ///< What its author calls it.
    bool layerKnown(int index) const;        ///< This program has its kind.
    bool takesModules(int index) const;      ///< Whether modules can be added to it.
    /// Its place in vfx::EffectFile::layers, which leaves out kinds it doesn't know; -1 for such a one.
    int playedIndex(int index) const;

    int selected() const { return m_selected; } ///< The selected layer, -1 = none.
    void select(int index);                      ///< Selects a layer, or none (-1).

    /// What an object in the file has fields for: the effect itself, a layer, or one of a layer's modules.
    struct Place {
        int layer = -1;  ///< -1 = the effect.
        int module = -1; ///< -1 = the layer.
    };
    /// Its type, null if this program doesn't know it.
    const ve::TypeInfo* type(Place place) const;
    /// A field's value, its usual one if the file has none.
    Json value(Place place, const ve::FieldInfo& field) const;
    /// What a new one has.
    Json standard(Place place, const ve::FieldInfo& field) const;
    /// Whether a field has an effect with the other values that are there.
    bool usable(Place place, const ve::FieldInfo& field) const;
    /// Changes a field. Changes of the same one are one undo step until finish().
    void setValue(Place place, const ve::FieldInfo& field, const Json& value);

    /// Changes a layer's "name", "enabled", "start" or "length" (one undo step until finish()). A new name follows in the controls.
    void setLayer(int index, const std::string& what, const Json& value);
    /// Adds a layer under the selected one and selects it. Its name is made unique.
    /// @param layer as in the file; {"type": ...} is enough
    void addLayer(Json layer);
    void duplicateLayer(int index);    ///< Adds a copy under it.
    void removeLayer(int index);       ///< Takes it out.
    void moveLayer(int from, int to);  ///< Puts it elsewhere in the list.

    void addModule(int layer, const std::string& type);             ///< Adds a module with its usual values.
    void removeModule(int layer, int module);                       ///< Takes it out.
    void setModuleEnabled(int layer, int module, bool enabled);     ///< Switches it off or on.

    /// The effect's controls as in the file: an array of {name, value, min, max, fields}.
    const Json& controls() const;
    void addControl();                 ///< Adds one that changes nothing yet.
    void removeControl(int index);     ///< Takes it out.
    /// Changes its "name", "value", "min", "max" or "fields" (one undo step until finish()).
    void setControl(int index, const std::string& what, const Json& value);
    /// What a control can change: "Sparks.speed", "Sparks.Wind.amount".
    std::vector<std::string> controllable() const;

    /// Makes the whole effect this one, an example's: layers, length, controls.
    void replace(const Json& content);

    /// The change is finished (the mouse is up): the next one is another undo step.
    void finish() { m_running.clear(); }
    bool canUndo() const { return !m_undo.empty(); } ///< There is something to undo.
    bool canRedo() const { return !m_redo.empty(); } ///< There is something to do again.
    void undo();                                     ///< Takes the last change back.
    void redo();                                     ///< Does it again.

private:
    struct State {
        Json json;
        int selected;
    };
    /// Changes the file: one undo step for each run of changes with the same `what`, one each for "".
    void change(const std::string& what, const std::function<void(Json&)>& fn);
    void hand();
    const Json* object(Place place) const;
    std::shared_ptr<void> made(Place place) const;
    std::string uniqueName(const std::string& wanted) const;

    std::string m_path;
    std::shared_ptr<const Json> m_json;
    uint64_t m_seen = 0;
    uint32_t m_version = 0;
    int m_selected = -1;
    std::string m_running; ///< the change that goes on
    std::vector<State> m_undo, m_redo;
};

/// An effect that comes with the editor, to start from.
struct EffectExample {
    std::string name; ///< "Blood splash"
    ve::Json content; ///< What is in its file.
};
/// The effects that come with the editor, by name: what is in examples/effects next to the program.
const std::vector<EffectExample>& effectExamples();

} // namespace veditor
