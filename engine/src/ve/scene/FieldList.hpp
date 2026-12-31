#pragma once

// =============================================================================
// FieldList - string fields that hold several items ("audio/a.ogg; audio/b.ogg",
// "Savannah:1, Swamp:0.5") or a name of something (a biome, an object), described
// so the editor shows rows and a list to choose from instead of a line of text.
//
//   t.field("tracks", &MusicMood::tracks).assetList(".wav .ogg");         // files
//   t.field("squads", &Site::squads).list(",").choices(objectChoices<Squad>);
//   t.field("biomes", &Grass::biomes).weights("density", 0, 1).choices(biomeChoices);
//   t.field("mood", &MusicZone::mood).choices(objectChoices<MusicMood>);  // one name
//
// The value stays the same string in scene files and for the code that reads it.
// =============================================================================

#include <functional>
#include <string>
#include <vector>

namespace ve {

struct FieldInfo;

/// A name a field can be set to.
struct FieldChoice {
    std::string value; ///< What the field then holds.
    std::string note;  ///< More about it, shown dimmed ("sub-biome"; "" = nothing).
};
/// Lists what a field can be set to now. `object` is the component or object that has the
/// field, null when it isn't known (a file being edited).
using FieldChoices = std::function<std::vector<FieldChoice>(const void* object)>;

/// How a string holds several items.
struct FieldList {
    /// What follows an item's name.
    enum class Value { None, Number, Text };
    /// What stands between items: the one a value uses already, else the first. "" = the field isn't a list.
    std::string separators;
    Value value = Value::None;  ///< "Savannah:0.5" is a Number, "Picked = a.gltf" a Text.
    char between = ':';         ///< What stands between a name and its value.
    std::string valueName;      ///< What the value means, for people ("density", "m to keep away").
    float min = 0.0f;           ///< Number: the smallest (min == max: unbounded).
    float max = 0.0f;           ///< Number: the largest.
    float standard = 1.0f;      ///< Number: what a new item gets, and one without a value has.
};

/// One item of such a string.
struct FieldItem {
    std::string name;  ///< "Savannah", "audio/a.ogg"
    std::string value; ///< "0.5" as it is written; "" = none.
    bool operator==(const FieldItem&) const = default; ///< Same name and value.
};

/// The items of a list field's text, empty ones left out.
std::vector<FieldItem> splitFieldItems(const FieldList& list, const std::string& text);
/// The text of those items. Items without a name are left out.
/// @param like the text there was: its separator is kept
std::string joinFieldItems(const FieldList& list, const std::vector<FieldItem>& items, const std::string& like = {});

} // namespace ve
