#pragma once

// =============================================================================
// Reflection - runtime descriptions of GameObject / Component types and their
// fields, used by scene files (SceneSerializer) and the editor's inspector.
//
//   // In any game .cpp (the executable's object files are always linked):
//   VE_REGISTER_TYPE(Torch, "Torch")
//   {
//       t.category("Savanna");
//       t.field("flameHeight", &Torch::flameHeight).range(0.2f, 3.0f);
//       t.field("color", &Torch::color).color();
//       t.enumField("mode", &Torch::mode, {"Off", "Flicker", "Steady"});
//       t.onChanged([](Torch& torch) { torch.rebuild(); });   // after an edit or load
//   }
//
// Supported field types: bool, int, uint32_t, float, glm::vec2/3/4, std::string, ve::Curve, ve::Gradient,
// enums (enumField), std::shared_ptr<AudioClip> (stored as its path). Anything
// else: t.property(name, kind, getter, setter) with JSON get/set functions.
//
// A plain struct can be a kind of asset file (AssetData.hpp):
//
//   VE_REGISTER_TYPE(Weapon, "Weapon")
//   {
//       t.category("Gameplay").asset({.extension = ".weapon"});
//       t.field("damage", &Weapon::damage).range(0.0f, 500.0f);
//   }
//
// Types must be default constructible to be created by the editor or a scene
// file (otherwise they're inspect-only). Engine types are registered by
// ve::registerBuiltinTypes() and each module's registerXTypes() (the Engine
// calls them all at startup).
// =============================================================================

#include "ve/core/Curve.hpp"
#include "ve/scene/FieldList.hpp"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <vector>

namespace ve {

class AudioClip;
class Component;
class GameObject;
class Scene;

using Json = nlohmann::json;

/// Asset: a path string (assetFilter lists extensions). Curve, Gradient: ve::Curve and ve::Gradient (a curve's range is
/// that of its values). Json: anything else, edited as JSON text.
enum class FieldKind { Bool, Int, Float, Vec2, Vec3, Vec4, Color3, Color4, String, Enum, Asset, Curve, Gradient, Json };

/// How a number is shown to people where what is stored is hard to read. Files and code keep the stored value.
enum class FieldShown {
    AsStored, ///< As it is.
    Degrees,  ///< Stored in radians, shown in degrees.
    Size,     ///< Stored as a frequency (per meter), shown as the size of one wave in meters; 0 stays 0.
    Slope,    ///< Stored as 0 (flat) to 1 (vertical), 1 - the normal's y; shown in degrees.
};
/// The number people see for a stored one.
double toShown(FieldShown how, double stored);
/// The stored number for one that people see.
double toStored(FieldShown how, double shown);

/// One reflected field of a type: how to read, write and edit it (scene files, the inspector).
struct FieldInfo {
    std::string name;  ///< The field's name in scene files and the inspector.
    FieldKind kind = FieldKind::Float;  ///< How it's stored and edited.
    std::function<Json(const void*)> get;        ///< object -> JSON value
    std::function<void(void*, const Json&)> set; ///< JSON value -> object
    std::function<void*(void*)> address;         ///< direct pointer for POD kinds (inspector), may be null
    float min = 0.0f;                            ///< Inspector range minimum (min == max: unbounded).
    float max = 0.0f;                            ///< Inspector range maximum (min == max: unbounded).
    float speed = 0.05f;                         ///< drag speed in the inspector
    std::vector<std::string> enumNames;  ///< Enum: the display name of each value (index = the enum's integer value).
    /// Asset fields and string fields marked .assets(): the extensions the
    /// editor's asset picker offers, e.g. ".wav .ogg" (empty on other strings).
    std::string assetFilter;
    FieldList list;       ///< A string of several items (no separators: it isn't one).
    FieldChoices choices; ///< What the string, or each item of the list, can be (empty: anything).
    bool otherNames = false; ///< A name that isn't among the choices may be typed too.
    std::string label;    ///< What people call it ("" = its name in words: "castShadows" is shown as "Cast shadows").
    std::string unit;     ///< What a number is in, shown after it: "m", "°", "m/s", "s" ("" = nothing).
    std::string zero;     ///< What a 0 means, shown instead of it: "Off", "Automatic" ("" = just 0).
    FieldShown shown = FieldShown::AsStored; ///< How the number is shown; min, max and speed are of the stored one.
    std::function<bool(const void*)> usable; ///< Whether the field has an effect with the object's other values (empty: always).
    std::string tooltip;  ///< Shown when hovering the field in the inspector.
    std::string header;   ///< The inspector starts a group with this heading before the field ("" = none).
    bool headerClosed = false; ///< That group is closed until the user opens it (settings few people need).
    bool fromTo = false;  ///< A vec2 that is a range: its numbers are called "from" and "to", not X and Y.
    bool alongGround = false; ///< A vec2 on the ground: its numbers are called X and Z, not X and Y.
    bool saved = true;    ///< false = another way to show what other fields save: not in scene files itself.
    std::string structure; ///< A Json field that holds a registered plain struct: that type's name; the inspector shows its fields ("" = none).
    bool readOnly = false;  ///< Shown in the inspector but not editable.
    bool hidden = false; ///< saved and loaded, not shown in the inspector (e.g. bulk data)
};

/// What makes a type a kind of asset file (TypeBuilder::asset): the editor lists, makes and edits files of it.
struct AssetTypeInfo {
    std::string extension; ///< What its files end in, ".weapon" ("" = the type is no kind of file).
    std::string title;     ///< What one is called, "Weapon" ("" = the type's name).
    std::string folder;    ///< Where the editor suggests to make new ones, "weapons" ("" = the extension and an "s").
    std::string badge;     ///< Three letters for its tiles, "WPN" ("" = the extension's first three).
    glm::vec3 color{0.69f, 0.60f, 0.85f}; ///< Of its tiles (as on the screen, 0..1).
    std::string about;     ///< A line over its values about what such a file is for ("" = none).
    /// The component that uses such a file ("" = none): dragged into the editor's view, the file makes an object with one.
    std::string component;
    std::string field;     ///< That component's field for the file's path.
};

/// A reflected type: its name, how to create it, and its fields (TypeRegistry).
struct TypeInfo {
    std::string name;  ///< The registered name (the "type" in scene files).
    std::string title;    ///< What people call it ("" = its name in words: "SpotLight" is shown as "Spot light").
    std::string about;    ///< A sentence on what it is for, shown in the editor's menus and over its heading ("" = none).
    std::string category = "General";  ///< Where the editor lists it in its Create / Add Component menus.
    std::type_index type = typeid(void);  ///< The C++ type.
    bool isComponent = false;  ///< A Component (else a GameObject class or a data struct).
    /// A plain settings struct (neither GameObject nor Component), e.g. a
    /// TerrainBiome: described for asset files and the editor, never spawned.
    bool isData = false;
    bool creatable = false; ///< default constructible
    AssetTypeInfo asset;    ///< Set if files hold one each (`asset.extension` isn't empty).
    std::function<std::shared_ptr<void>()> make; ///< A new one with its defaults (data structs; else empty).
    std::type_index base = typeid(void);         ///< The class it is one kind of (TypeBuilder::kindOf), void = none.
    std::function<void*(void*)> toBase;          ///< An instance as a pointer to `base` (TypeRegistry::makeKind uses it).
    /// Not empty: only code makes these, not scene files or menus; what to use
    /// instead (TypeBuilder::codeOnly). A scene that has one keeps its data.
    std::string codeOnly;
    std::vector<FieldInfo> fields;  ///< The reflected fields, in registration order.
    std::function<Component*(GameObject&)> addTo;    ///< components
    std::function<GameObject*(Scene&)> spawn;         ///< GameObject classes
    std::function<void(void*)> onChanged;             ///< after an edit / load (may be null)
    int module = 0; ///< The loaded game code it came from (TypeRegistry::beginModule); 0 = part of the program.

    /// The field called `n`, or null.
    const FieldInfo* field(const std::string& n) const
    {
        for (const auto& f : fields) {
            if (f.name == n) return &f;
        }
        return nullptr;
    }
};

class TypeRegistry;

/// The names of the open scene's objects that are a T or have the component T, for FieldRef::choices.
template <class T>
std::vector<FieldChoice> objectChoices();
/// The names of the objects under `root` (a model's nodes, its joints), itself left out.
std::vector<FieldChoice> childChoices(const GameObject& root);

/// Fluent field options returned by TypeBuilder::field().
class FieldRef {
public:
    /// Made by TypeBuilder::field() and friends.
    FieldRef(TypeInfo& info, size_t index) : m_info(&info), m_index(index) {}
    /// Clamps edits in the inspector to [min, max].
    FieldRef& range(float min, float max) { f().min = min; f().max = max; return *this; }
    /// Inspector drag speed (value change per pixel dragged).
    FieldRef& speed(float s) { f().speed = s; return *this; }
    /// Shows a vec3 / vec4 field as a colour picker (values are linear RGB(A)).
    FieldRef& color()
    {
        if (f().kind == FieldKind::Vec3) f().kind = FieldKind::Color3;
        if (f().kind == FieldKind::Vec4) f().kind = FieldKind::Color4;
        return *this;
    }
    /// Hover text for the field in the inspector.
    FieldRef& tooltip(std::string t) { f().tooltip = std::move(t); return *this; }
    /// Marks a vec2 as a range: the smallest and the largest value.
    FieldRef& fromTo() { f().fromTo = true; return *this; }
    /// What people call the field, where its name in words isn't clear ("fovDegrees": "Field of view").
    /// Scene files and code keep the name.
    FieldRef& label(std::string text) { f().label = std::move(text); return *this; }
    /// What the number is in, shown after it: "m", "°", "m/s", "s", "%".
    FieldRef& unit(std::string text) { f().unit = std::move(text); return *this; }
    /// What a 0 means, shown instead of it: "Off", "Automatic", "No limit".
    FieldRef& zero(std::string text) { f().zero = std::move(text); return *this; }
    /// The value is in radians; people see and type degrees.
    FieldRef& radians() { f().shown = FieldShown::Degrees; f().unit = "°"; return *this; }
    /// The value is a frequency per meter; people see and type the size of one wave in meters ("Patch size 250 m").
    FieldRef& asSize() { f().shown = FieldShown::Size; f().unit = "m"; return *this; }
    /// The value is a slope from 0 (flat) to 1 (vertical); people see and type degrees.
    FieldRef& asSlope() { f().shown = FieldShown::Slope; f().unit = "°"; return *this; }
    /// Grays the field out while it has no effect.
    /// @param fn gets the object whose field it is: whether its other values make this one count
    template <class T>
    FieldRef& usableIf(bool (*fn)(const T&))
    {
        f().usable = [fn](const void* object) { return !object || fn(*static_cast<const T*>(object)); };
        return *this;
    }
    /// Starts a group of fields in the inspector: a heading above this one, which opens and closes the group.
    /// @param closed it is closed until the user opens it: for settings few people need ("Advanced")
    FieldRef& header(std::string text, bool closed = false)
    {
        f().header = std::move(text);
        f().headerClosed = closed;
        return *this;
    }
    /// Marks a string field as an asset path; `extensions` filters the picker, e.g. ".png .jpg".
    FieldRef& assets(std::string extensions) { f().assetFilter = std::move(extensions); return *this; }
    /// Marks a string field as a list of asset paths separated by "; ", e.g.
    /// "audio/a.wav; audio/b.wav"; `extensions` filters the picker.
    FieldRef& assetList(std::string extensions)
    {
        f().assetFilter = std::move(extensions);
        f().list.separators = ";";
        return *this;
    }
    /// Marks a string field as a list.
    /// @param separators what may stand between its items (",", "|;"); a new list gets the first
    FieldRef& list(std::string separators) { f().list.separators = std::move(separators); return *this; }
    /// Marks a string field as names with a number each: "Savannah:1, Swamp:0.5".
    /// @param valueName what the number means, for people ("density")
    /// @param min,max its range (equal: any number)
    /// @param standard what a new item gets
    FieldRef& weights(std::string valueName, float min = 0.0f, float max = 0.0f, float standard = 1.0f)
    {
        f().list = {.separators = ",", .value = FieldList::Value::Number, .valueName = std::move(valueName), .min = min, .max = max, .standard = standard};
        return *this;
    }
    /// Marks a string field as names with a text each: "Picked = a.gltf; Burnt = b.gltf".
    /// With .assets(), a file can be chosen for the text.
    /// @param between what stands between a name and its text
    FieldRef& texts(std::string separators, char between, std::string valueName)
    {
        f().list = {.separators = std::move(separators), .value = FieldList::Value::Text, .between = between, .valueName = std::move(valueName)};
        return *this;
    }
    /// Marks a string field as names with a range each, which holds or must not:
    /// "moisture:0.5..1, !slope:0.3..1~0.1" (FieldRange). With .choices(), whose
    /// FieldChoice::min, max and unit say what the numbers can be.
    /// @param valueName what the ranges together mean, for people ("all must hold")
    FieldRef& ranges(std::string valueName)
    {
        f().list = {.separators = ",", .value = FieldList::Value::Range, .valueName = std::move(valueName)};
        return *this;
    }
    /// Has the string, or each item of a list, chosen from these names. Without a parameter `fn`
    /// lists what the open scene has (objectChoices<Spline>, biomeChoices).
    /// @param others a name that isn't listed may be typed too (one that game code adds later)
    FieldRef& choices(std::function<std::vector<FieldChoice>()> fn, bool others = false)
    {
        f().choices = [fn = std::move(fn)](const void*) { return fn(); };
        f().otherNames = others;
        return *this;
    }
    /// The same for names that depend on the object: `fn` gets the T whose field it is.
    template <class T>
    FieldRef& choicesOf(std::vector<FieldChoice> (*fn)(const T&), bool others = false)
    {
        f().choices = [fn](const void* object) { return object ? fn(*static_cast<const T*>(object)) : std::vector<FieldChoice>{}; };
        f().otherNames = others;
        return *this;
    }
    /// The names of an Enum property()'s values, in value order (enumField() sets them itself).
    FieldRef& enumNames(std::vector<std::string> names) { f().enumNames = std::move(names); return *this; }
    /// A vec2 along the ground: its numbers are called X and Z.
    FieldRef& alongGround() { f().alongGround = true; return *this; }
    /// Not written to scene files: a handier view of something that another, hidden() field saves.
    FieldRef& notSaved() { f().saved = false; return *this; }
    /// For a property() of kind Json with the values of a plain struct: the inspector shows that struct's fields, as a group.
    /// @param type the struct's registered name; the JSON has its fields by their names
    FieldRef& structure(std::string type) { f().structure = std::move(type); return *this; }
    /// Shown but not editable in the inspector.
    FieldRef& readOnly() { f().readOnly = true; return *this; }
    /// Saved and loaded, not shown in the inspector.
    FieldRef& hidden() { f().hidden = true; return *this; }

private:
    FieldInfo& f() { return m_info->fields[m_index]; }
    TypeInfo* m_info;
    size_t m_index;
};

namespace detail {
std::shared_ptr<AudioClip> loadAudioClip(const std::string& path);
std::string audioClipPath(const std::shared_ptr<AudioClip>& clip);
/// Curves and gradients as in files; what can't be read leaves them as they are.
Json toJson(const Curve& curve);
Json toJson(const Gradient& gradient);
void fromJson(const Json& j, Curve& curve);
void fromJson(const Json& j, Gradient& gradient);

template <class V>
Json vecToJson(const V& v)
{
    Json a = Json::array();
    for (int i = 0; i < V::length(); ++i) a.push_back(v[i]);
    return a;
}
/// Whether a JSON value can be read as a scalar field of type M.
template <class M>
bool jsonHolds(const Json& j)
{
    if constexpr (std::is_same_v<M, bool>) return j.is_boolean();
    else if constexpr (std::is_same_v<M, std::string>) return j.is_string();
    else return j.is_number();
}
template <class V>
V vecFromJson(const Json& j, const V& fallback)
{
    V v = fallback;
    if (!j.is_array()) return v;
    for (int i = 0; i < V::length() && i < static_cast<int>(j.size()); ++i) v[i] = j[i].get<float>();
    return v;
}
} // namespace detail

template <class T>
/// Describes type T's fields for TypeRegistry::add's build function:
///     registry.add<Torch>("Torch", [](ve::TypeBuilder<Torch>& t) {
///         t.category("Lights");
///         t.field("intensity", &Torch::intensity).range(0, 20);
///     });
class TypeBuilder {
public:
    /// Made by the TypeRegistry.
    explicit TypeBuilder(TypeInfo& info) : m_info(info) {}

    /// What people call the type, where its name in words isn't clear. Scene files and code keep the name.
    TypeBuilder& title(std::string text)
    {
        m_info.title = std::move(text);
        return *this;
    }
    /// A sentence on what it is for: the editor shows it in its menus and over the type's heading.
    TypeBuilder& about(std::string text)
    {
        m_info.about = std::move(text);
        return *this;
    }
    /// Menu category in the editor ("Lights", "Gameplay"...).
    TypeBuilder& category(std::string c)
    {
        m_info.category = std::move(c);
        return *this;
    }

    /// Makes T a kind of asset file: the editor lists such files, makes them (Assets > New, under
    /// category()) and edits their fields; code reads them with assetData<T>() (AssetData.hpp).
    /// For plain structs: `t.category("Gameplay").asset({.extension = ".weapon", .title = "Weapon"});`
    TypeBuilder& asset(AssetTypeInfo info)
    {
        if (info.title.empty()) info.title = m_info.name;
        const std::string stem = info.extension.empty() ? std::string() : info.extension.substr(1);
        if (info.folder.empty()) info.folder = stem + "s";
        if (info.badge.empty())
            for (const char c : stem.substr(0, 3)) info.badge += char(std::toupper(static_cast<unsigned char>(c)));
        m_info.asset = std::move(info);
        return *this;
    }

    /// Makes T one of the kinds of Base, an abstract class for things that code it doesn't know can add to
    /// (the layers of an effect): TypeRegistry::kindsOf<Base>() lists them, makeKind<Base>() makes one.
    template <class Base>
    TypeBuilder& kindOf()
    {
        static_assert(std::is_base_of_v<Base, T>, "kindOf(): T has to derive from Base");
        m_info.base = typeid(Base);
        m_info.toBase = [](void* o) -> void* { return static_cast<Base*>(static_cast<T*>(o)); };
        return *this;
    }

    /// `member` may belong to T or to a base of T (shared settings structs).
    template <class M, class C>
    FieldRef field(const char* name, M C::*member)
    {
        static_assert(std::is_base_of_v<C, T>, "field(): member of an unrelated class");
        FieldInfo fi;
        fi.name = name;
        auto addr = [member](void* o) -> void* { return &(static_cast<T*>(o)->*member); };
        auto ref = [member](const void* o) -> const M& { return static_cast<const T*>(o)->*member; };
        auto mut = [member](void* o) -> M& { return static_cast<T*>(o)->*member; };
        if constexpr (std::is_same_v<M, bool> || std::is_same_v<M, int> || std::is_same_v<M, float> ||
                      std::is_same_v<M, std::string>) {
            fi.kind = std::is_same_v<M, bool>  ? FieldKind::Bool
                    : std::is_same_v<M, int>   ? FieldKind::Int
                    : std::is_same_v<M, float> ? FieldKind::Float
                                               : FieldKind::String;
            if constexpr (std::is_same_v<M, int>) fi.speed = 0.2f;
            fi.address = addr;
            fi.get = [ref](const void* o) { return Json(ref(o)); };
            fi.set = [mut](void* o, const Json& j) { if (detail::jsonHolds<M>(j)) mut(o) = j.get<M>(); };
        } else if constexpr (std::is_same_v<M, uint32_t>) {
            // No `address`: the inspector edits it through get/set as a clamped int.
            fi.kind = FieldKind::Int;
            fi.min = 0.0f;
            fi.max = 1e9f;
            fi.speed = 0.2f;
            fi.get = [ref](const void* o) { return Json(ref(o)); };
            fi.set = [mut](void* o, const Json& j) { if (j.is_number()) mut(o) = static_cast<uint32_t>(std::max(0, j.get<int>())); };
        } else if constexpr (std::is_same_v<M, glm::vec2> || std::is_same_v<M, glm::vec3> || std::is_same_v<M, glm::vec4>) {
            fi.kind = M::length() == 2 ? FieldKind::Vec2 : M::length() == 3 ? FieldKind::Vec3 : FieldKind::Vec4;
            fi.address = addr;
            fi.get = [ref](const void* o) { return detail::vecToJson(ref(o)); };
            fi.set = [mut](void* o, const Json& j) { mut(o) = detail::vecFromJson(j, mut(o)); };
        } else if constexpr (std::is_same_v<M, Curve> || std::is_same_v<M, Gradient>) {
            fi.kind = std::is_same_v<M, Curve> ? FieldKind::Curve : FieldKind::Gradient;
            fi.get = [ref](const void* o) { return detail::toJson(ref(o)); };
            fi.set = [mut](void* o, const Json& j) { detail::fromJson(j, mut(o)); };
        } else if constexpr (std::is_same_v<M, std::shared_ptr<AudioClip>>) {
            fi.kind = FieldKind::Asset;
            fi.assetFilter = ".wav .ogg .mp3 .flac";
            fi.get = [ref](const void* o) { return Json(detail::audioClipPath(ref(o))); };
            fi.set = [mut](void* o, const Json& j) {
                if (j.is_string()) mut(o) = j.get<std::string>().empty() ? nullptr : detail::loadAudioClip(j.get<std::string>());
            };
        } else {
            static_assert(sizeof(M) == 0, "Unsupported field type: use enumField() or property()");
        }
        return push(std::move(fi));
    }

    template <class E, class C>
    /// Registers an enum member, shown as a drop-down. Saved as its number;
    /// read from a number or one of `names` (any case: "Cutout", "cutout").
    /// @param names display name of each enum value, in value order (0, 1, 2...).
    FieldRef enumField(const char* name, E C::*member, std::vector<std::string> names)
    {
        static_assert(std::is_enum_v<E>, "enumField needs an enum member");
        static_assert(std::is_base_of_v<C, T>, "enumField(): member of an unrelated class");
        FieldInfo fi;
        fi.name = name;
        fi.kind = FieldKind::Enum;
        fi.enumNames = names;
        fi.get = [member](const void* o) { return Json(static_cast<int>(static_cast<const T*>(o)->*member)); };
        fi.set = [member, names](void* o, const Json& j) {
            if (j.is_number()) {
                static_cast<T*>(o)->*member = static_cast<E>(j.get<int>());
            } else if (j.is_string()) {
                const std::string& s = j.get_ref<const std::string&>();
                for (size_t i = 0; i < names.size(); ++i) {
                    const std::string& n = names[i];
                    if (n.size() == s.size() && std::equal(n.begin(), n.end(), s.begin(), [](char a, char b) {
                            return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
                        })) {
                        static_cast<T*>(o)->*member = static_cast<E>(int(i));
                        return;
                    }
                }
            }
        };
        return push(std::move(fi));
    }

    /// Custom property with JSON accessors (Asset kind: a path string).
    FieldRef property(const char* name, FieldKind kind, std::function<Json(const T&)> getter,
                      std::function<void(T&, const Json&)> setter)
    {
        FieldInfo fi;
        fi.name = name;
        fi.kind = kind;
        fi.get = [getter](const void* o) { return getter(*static_cast<const T*>(o)); };
        fi.set = [setter](void* o, const Json& j) { setter(*static_cast<T*>(o), j); };
        return push(std::move(fi));
    }

    /// Keeps the type out of scene files and menus: the engine makes its objects itself.
    /// @param instead what a scene uses for it, for the message when an old one still has it
    TypeBuilder& codeOnly(std::string instead)
    {
        m_info.codeOnly = std::move(instead);
        m_info.creatable = false;
        return *this;
    }
    /// Called after the inspector edits a field or a scene file applies fields (rebuild what depends on them).
    TypeBuilder& onChanged(std::function<void(T&)> fn)
    {
        m_info.onChanged = [fn](void* o) { fn(*static_cast<T*>(o)); };
        return *this;
    }

private:
    FieldRef push(FieldInfo fi)
    {
        m_info.fields.push_back(std::move(fi));
        return FieldRef(m_info, m_info.fields.size() - 1);
    }
    TypeInfo& m_info;
};

/// The reflection registry: every type scene files and the editor can create,
/// with its fields. Types register once at startup (registerAllTypes and the
/// game's own registration).
class TypeRegistry {
public:
    /// The registry (one per process).
    static TypeRegistry& get();

    template <class T>
    /// Registers T under `name`; `build` describes its fields (run lazily, on first use).
    /// T must be default constructible to be created from scene files.
    void add(const std::string& name, void (*build)(TypeBuilder<T>&));

    /// The type registered as `name`, or null.
    const TypeInfo* find(const std::string& name);
    /// The registration of a C++ type, or null.
    const TypeInfo* find(std::type_index type);
    /// The most derived registered type of a component, or null.
    const TypeInfo* of(const Component& c);
    /// The most derived registered type of an object, or null.
    const TypeInfo* of(const GameObject& o);
    /// Types registered from here to endModule() belong to one loaded piece of
    /// game code (GameCode) and can be removed together. They win over types
    /// of the same name registered before.
    /// @return its number, for removeModule()
    int beginModule();
    /// Ends beginModule().
    void endModule()
    {
        m_module = 0;
        ++m_version;
    }
    /// Another number after game code was loaded or removed: whoever keeps objects made by make() makes them anew then.
    uint32_t version() const { return m_version; }
    /// Forgets a module's types; ones they had replaced by name are found again.
    /// TypeInfo pointers to them stay valid but no lookup returns them.
    void removeModule(int module);
    /// Every registered Component type (components = true) or GameObject / data type (false).
    std::vector<const TypeInfo*> all(bool components);
    /// Every kind of any base (TypeBuilder::kindOf), sorted by category and name. Main thread only.
    std::vector<const TypeInfo*> allKinds();
    /// Every kind of `Base` (TypeBuilder::kindOf), sorted by category and name. Main thread only.
    template <class Base>
    std::vector<const TypeInfo*> kindsOf() { return kindsOf(std::type_index(typeid(Base))); }
    std::vector<const TypeInfo*> kindsOf(std::type_index base); ///< The same, for a base known at run time.
    /// A new one of a kind of `Base`.
    /// @param name its registered name
    /// @return null if there is no such kind
    template <class Base>
    std::shared_ptr<Base> makeKind(const std::string& name)
    {
        const TypeInfo* type = find(name);
        if (!type || !type->make || type->base != std::type_index(typeid(Base))) return nullptr;
        const std::shared_ptr<void> object = type->make();
        return std::shared_ptr<Base>(object, static_cast<Base*>(type->toBase(object.get())));
    }
    /// Every type that is a kind of asset file (TypeBuilder::asset), sorted by category and title. Main thread only.
    std::vector<const TypeInfo*> assetTypes();
    /// The type of an asset file, by its extension ("weapons/bow.weapon"), or null. Main thread only.
    const TypeInfo* ofAsset(const std::string& path);

private:
    struct Entry {
        TypeInfo info;
        std::function<void(TypeInfo&)> build;
        bool built = false;
    };
    TypeInfo* resolve(Entry& e);
    std::vector<std::unique_ptr<Entry>> m_entries;
    std::unordered_map<std::string, Entry*> m_byName;
    std::unordered_map<std::type_index, Entry*> m_byType;
    std::vector<std::unique_ptr<Entry>> m_removed; ///< removeModule: kept, others may hold a TypeInfo*
    uint32_t m_version = 0; ///< version()
    int m_module = 0, m_modules = 0; ///< the open module (0 = none), how many there were
};

/// The scene module's own types (GameObject, Camera, lights, ModelInstance,
/// PrimitiveRenderer, PrefabInstance). Other modules register theirs with their
/// own registerXTypes(TypeRegistry&) (e.g. registerPhysicsTypes in Physics.hpp).
void registerBuiltinTypes();

} // namespace ve

// --- Template implementation (needs GameObject/Scene) ---------------------------
#include "ve/scene/Scene.hpp"

namespace ve {

namespace detail {
/// Sorted, without doubles, those without a name, and the editor's own objects.
std::vector<FieldChoice> namesOf(const std::vector<const GameObject*>& objects);
/// The scene that is open.
Scene& openScene();
} // namespace detail

template <class T>
std::vector<FieldChoice> objectChoices()
{
    std::vector<const GameObject*> found;
    if constexpr (std::is_base_of_v<Component, T>) {
        detail::openScene().forEach<T>([&](T& c) { found.push_back(&c.gameObject()); });
    } else {
        for (const auto& o : detail::openScene().objects())
            if (dynamic_cast<const T*>(o.get())) found.push_back(o.get());
    }
    return detail::namesOf(found);
}

template <class T>
void TypeRegistry::add(const std::string& name, void (*build)(TypeBuilder<T>&))
{
    auto e = std::make_unique<Entry>();
    e->info.name = name;
    e->info.type = typeid(T);
    e->info.module = m_module;
    e->info.isComponent = std::is_base_of_v<Component, T>;
    e->info.isData = !std::is_base_of_v<Component, T> && !std::is_base_of_v<GameObject, T>;
    e->info.creatable = std::is_default_constructible_v<T> && !e->info.isData;
    if constexpr (std::is_default_constructible_v<T>) {
        if constexpr (std::is_base_of_v<Component, T>) {
            e->info.addTo = [](GameObject& go) -> Component* { return &go.addComponent<T>(); };
        } else if constexpr (std::is_base_of_v<GameObject, T>) {
            e->info.spawn = [](Scene& s) -> GameObject* { return &s.spawn<T>(); };
        } else {
            e->info.make = [] { return std::shared_ptr<void>(std::make_shared<T>()); };
        }
    }
    e->build = [build](TypeInfo& info) {
        TypeBuilder<T> b(info);
        if (build) build(b);
    };
    m_byName[name] = e.get();
    m_byType[typeid(T)] = e.get();
    m_entries.push_back(std::move(e));
}

} // namespace ve

#define VE_REFLECT_CONCAT_(a, b) a##b
#define VE_REFLECT_CONCAT(a, b) VE_REFLECT_CONCAT_(a, b)
// Registers a type and opens the body of its build function (parameter `t`).
#define VE_REGISTER_TYPE(T, NAME)                                                                            \
    static void VE_REFLECT_CONCAT(veReflect_, __LINE__)(::ve::TypeBuilder<T>&);                              \
    [[maybe_unused]] static const bool VE_REFLECT_CONCAT(veRegistered_, __LINE__) =                                           \
        (::ve::TypeRegistry::get().add<T>(NAME, &VE_REFLECT_CONCAT(veReflect_, __LINE__)), true);            \
    static void VE_REFLECT_CONCAT(veReflect_, __LINE__)([[maybe_unused]] ::ve::TypeBuilder<T> & t)
