#pragma once

// =============================================================================
// FieldList - string fields that hold several items ("audio/a.ogg; audio/b.ogg",
// "Savannah:1, Swamp:0.5") or a name of something (a biome, an object), described
// so the editor shows rows and a list to choose from instead of a line of text.
//
//   t.field("moods", &MusicPlayer::moods).assetList(".mood");         // files
//   t.field("squads", &Site::squads).list(",").choices(objectChoices<Squad>);
//   t.field("biomes", &Grass::biomes).weights("density", 0, 1).choices(biomeChoices);
//   t.field("environment", &Plant::environment).ranges("all must hold").choices(mapChoices);
//   t.field("mood", &MusicZone::mood).choices(musicMoodChoices);  // one name
//
// The value stays the same string in scene files and for the code that reads it.
// =============================================================================

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ve {

struct FieldInfo;

/// A name a field can be set to.
struct FieldChoice {
    std::string value; ///< What the field then holds.
    std::string note;  ///< More about it, shown dimmed ("sub-biome"; "" = nothing).
    float min = 0.0f;  ///< FieldList::Value::Range: the smallest value there is of it (min == max: unbounded).
    float max = 0.0f;  ///< Range: the largest.
    std::string unit;  ///< Range: what it's measured in ("m"; "" = just a number).
    std::string asset; ///< The file it is the name of ("biomes/savannah.biome"; "" = none): the editor can open it.
};
/// Lists what a field can be set to now. `object` is the component or object that has the
/// field, null when it isn't known (a file being edited).
using FieldChoices = std::function<std::vector<FieldChoice>(const void* object)>;

/// How a string holds several items.
struct FieldList {
    /// What follows an item's name.
    /// Range: FieldRange's text, and a '!' before the name turns it round ("!moisture:0.5..1").
    enum class Value { None, Number, Text, Range };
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

/// From one number to another, as a list field writes it: "0.5..1", or "0..80~20" with its fade.
struct FieldRange {
    float low = 0.0f;   ///< Where it starts.
    float high = 1.0f;  ///< Where it ends (>= low).
    float soft = -1.0f; ///< How far beyond either end it fades out (same units); < 0 = not said, the reader's usual.
    /// Reads such a text; nullopt when it isn't one. Ends in the wrong order are swapped.
    static std::optional<FieldRange> parse(const std::string& text);
    /// Its text, which parse() reads.
    std::string text() const;
    bool operator==(const FieldRange&) const = default; ///< Same numbers.
};

/// The items of a list field's text, empty ones left out.
std::vector<FieldItem> splitFieldItems(const FieldList& list, const std::string& text);
/// The text of those items. Items without a name are left out.
/// @param like the text there was: its separator is kept
std::string joinFieldItems(const FieldList& list, const std::vector<FieldItem>& items, const std::string& like = {});

} // namespace ve
