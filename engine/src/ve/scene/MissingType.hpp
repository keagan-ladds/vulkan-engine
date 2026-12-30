#pragma once

// =============================================================================
// MissingType - what a scene file's object or component becomes when its type
// isn't registered: the game's code didn't build, or the class was renamed or
// deleted. It does nothing, shows as "Missing: <type>" in the inspector and is
// saved back exactly as it was read, so a scene opened without its code loses
// nothing. SceneSerializer makes and writes them.
// =============================================================================

#include "ve/scene/GameObject.hpp"
#include "ve/scene/Reflection.hpp"

#include <string>
#include <utility>

namespace ve {

/// Stands in for a component of an unknown type, or (describesObject) records
/// the unknown class of the plain GameObject it sits on.
class MissingType : public Component {
public:
    /// @param json what the file holds: "type" and "fields" (and "enabled" of a component)
    /// @param describesObject it is the object's own class that is unknown, not a component's
    MissingType(Json json, bool describesObject) : data(std::move(json)), object(describesObject) {}

    Json data;           ///< "type" and "fields" as read, written back on save.
    bool object = false; ///< The object's class is missing (else: a component's).

    /// The name of the missing type.
    std::string typeName() const { return data.value("type", std::string()); }

    /// The record of `o`'s own missing class, or null when its class is known.
    static MissingType* ofObject(const GameObject& o)
    {
        for (const auto& c : o.components())
            if (auto* m = dynamic_cast<MissingType*>(c.get()); m && m->object && !m->isRemoved()) return m;
        return nullptr;
    }
};

} // namespace ve
