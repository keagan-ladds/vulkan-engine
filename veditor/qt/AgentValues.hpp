#pragma once

// What the agents' tools share: objects by id, name or path, and reflected fields as JSON an agent can read and write.

#include "AgentServer.hpp"

#include <ve/scene/Reflection.hpp>

#include <glm/glm.hpp>

#include <QString>

#include <filesystem>
#include <string>

namespace ve {
class GameObject;
}

namespace veditor {

/// The object an agent means: an id, a name only one object has, or a path "House/Door". Throws AgentError.
ve::GameObject& agentObject(Shell& shell, const std::string& reference);
/// Its id, as scene files have it.
std::string agentId(const ve::GameObject& object);
/// An object's name, id, class and components, and where it is.
/// @param childrenBelow levels of children listed under it; below that only their number
/// @param code also objects made by the game's code
ve::Json agentSummary(const ve::GameObject& object, int childrenBelow, bool code);

/// A field as an agent needs it to set it: kind, range, names, choices.
/// @param object for choices that depend on it (may be null)
/// @param help also what it does
ve::Json agentField(const ve::FieldInfo& field, const void* object, bool help);
/// The value to give FieldInfo::set, if a field can be `value`: an enum's name becomes its number. Throws AgentError saying what it can be.
ve::Json agentFieldValue(const ve::FieldInfo& field, const ve::Json& value);
/// "float", "enum"...
const char* agentKind(ve::FieldKind kind);

/// Three numbers. Throws AgentError.
/// @param what for the message
glm::vec3 agentVec3(const ve::Json& value, const char* what);
/// Two numbers. Throws AgentError.
glm::vec2 agentVec2(const ve::Json& value, const char* what);
/// A place, or an object's middle.
glm::vec3 agentPlace(Shell& shell, const ve::Json& value, const char* what);
/// As JSON.
ve::Json agentJson(const glm::vec3& v);
/// A menu entry's or button's text without its "&" and shortcut.
std::string agentPlain(const QString& text);
/// What keeps the scene from being complete to look at: it loads, shaders compile, objects stream in; "" = nothing.
std::string agentBusy(Shell& shell);
/// Whether the World Builder is baking a world.
bool worldBaking(Shell& shell);
/// Whether every word of `words` is somewhere in `text` (upper and lower case alike).
bool agentMatches(const std::string& words, const std::string& text);
/// A path inside a folder, the folder itself left out: throws AgentError if it leads out of it, also through links.
/// @param given relative to `folder`, or a full path
std::string agentPathIn(const std::filesystem::path& folder, const std::string& given);

} // namespace veditor
