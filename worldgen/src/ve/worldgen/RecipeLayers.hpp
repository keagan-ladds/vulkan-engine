#pragma once

// =============================================================================
// RecipeLayers - what a form needs to edit the layers of a world.json
// (Recipe.hpp reads them): the operations there are, their settings with
// ranges and usual values, and writing the list back into the file without
// touching the rest of it.
//
//   LayerJson dunes = newLayer("dunes", "sand");
//   dunes["mask"]["biome"] = "Desert";
//   text = withLayers(text, layers);
// =============================================================================

#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace ve::worldgen {

/// A layer, or a list of them, as world.json has it: settings stay in the order they are written.
using LayerJson = nlohmann::ordered_json;

/// One setting of a layer, or of its mask (where it applies).
struct LayerSetting {
    /// What its value is.
    enum class Kind {
        Number,   ///< A number.
        Whole,    ///< A whole number.
        Flag,     ///< true or false.
        Choice,   ///< One of `choices`.
        Range,    ///< [from, to], the second larger.
        Biomes,   ///< A biome's name, or a list of them.
        Features, ///< A terrain feature's name, or a list of them.
        ByBiome,  ///< { biome: number }; a biome that isn't listed has the usual value.
        Text,     ///< Any text.
    };
    std::string key;          ///< Its name in the file.
    std::string label;        ///< Its name for people.
    Kind kind = Kind::Number; ///< What it holds.
    std::string unit;         ///< "m", "°"; "" = none.
    float min = 0.0f;         ///< The smallest number world.json may have.
    float max = 0.0f;         ///< The largest.
    int digits = 0;           ///< Shown after the point.
    LayerJson standard;       ///< What it is when the file doesn't say (Range that is `optional`: what it starts with).
    std::string tip;          ///< What it does, in a sentence.
    std::vector<std::string> choices; ///< Choice: the values.
    std::vector<std::string> choiceNames; ///< Choice: what people see for each of `choices`.
    bool optional = false;    ///< Range: a condition that can be left out.
    std::string condition;    ///< Range that is `optional`: the name of the tick box that adds it ("Limit by height").
    std::vector<std::string> needs;   ///< Only means something when one of these settings is there too; empty = always.
};

/// An operation a layer can have.
struct LayerType {
    std::string op;                     ///< Its name in the file ("dunes").
    std::string label;                  ///< Its name for people ("Dunes").
    std::string help;                   ///< What it does.
    std::vector<LayerSetting> settings; ///< Its settings, without the mask's.
};

/// Every operation, in the order a menu has them.
const std::vector<LayerType>& layerTypes();
/// The one called `op` in the file; null for an unknown one.
const LayerType* layerType(const std::string& op);
/// The settings of a layer's "mask": where it applies.
const std::vector<LayerSetting>& maskSettings();

/// A layer with settings that look like something, everywhere on the map.
/// @param op an operation of layerTypes(); throws std::runtime_error for another
/// @param id the layer's name
LayerJson newLayer(const std::string& op, const std::string& id);

/// A number as someone would write it: 0.45, not 0.44999998807907104.
double writtenNumber(float value);

/// A recipe's text with other layers. The rest stays as it is written, layers that didn't change included;
/// changed and new ones are a line each.
/// @param recipe the text of a world.json; throws std::runtime_error if it isn't one with "layers"
std::string withLayers(const std::string& recipe, const LayerJson& layers);

/// Writes a file whole or not at all: a program that stops halfway leaves the old one. Throws std::runtime_error if it can't.
void replaceFile(const std::filesystem::path& file, const std::string& content);

} // namespace ve::worldgen
