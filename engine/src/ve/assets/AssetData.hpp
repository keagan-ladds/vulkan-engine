#pragma once

// =============================================================================
// Asset files that hold one of a struct: an item, a weapon, a music mood. The
// struct is registered like any type, with an extension (TypeBuilder::asset):
//
//   struct Weapon { float damage = 10.0f; std::string model; };
//
//   VE_REGISTER_TYPE(Weapon, "Weapon")
//   {
//       t.category("Gameplay").asset({.extension = ".weapon", .title = "Weapon"});
//       t.field("damage", &Weapon::damage).range(0.0f, 500.0f);
//       t.field("model", &Weapon::model).assets(".gltf .glb");
//   }
//
// The editor then has Assets > New > Gameplay > Weapon, lists the files and
// edits them. Components name one by its path, and read it where they use it:
//
//   t.field("weapon", &Archer::weapon).assets(".weapon");   // std::string weapon;
//   const float damage = ve::assetData<Weapon>(weapon)->damage;
//
// Asking each frame is fine: the struct is made once, and again when the file
// changes (on the disk or in the editor). Main thread only.
// =============================================================================

#include "ve/scene/Reflection.hpp"

#include <memory>
#include <string>

namespace ve {

namespace detail {
/// The struct a file holds, made by its type; never null for a type that can be made.
std::shared_ptr<const void> assetData(const TypeInfo& type, const std::string& path);
} // namespace detail

/// What an asset file holds.
/// @param path its asset path, "weapons/bow.weapon"
/// @return never null: T's defaults for what the file leaves out, or for all of it if there is no such file (logged once; "" isn't).
///         The same one until the file changes, so comparing pointers tells whether it did.
template <class T>
std::shared_ptr<const T> assetData(const std::string& path)
{
    static_assert(!std::is_base_of_v<GameObject, T> && !std::is_base_of_v<Component, T>, "assetData: for plain structs");
    if (const TypeInfo* type = TypeRegistry::get().find(std::type_index(typeid(T))))
        if (auto data = detail::assetData(*type, path)) return std::static_pointer_cast<const T>(data);
    return std::make_shared<const T>(); // (not registered)
}

/// A struct as its file's content: its fields and a version.
/// @param object an instance of `type`
Json assetToJson(const TypeInfo& type, const void* object);

/// An asset file's name without folder and extension, "bow": what moods, layers and plants are called by.
std::string assetStem(const std::string& path);

} // namespace ve
