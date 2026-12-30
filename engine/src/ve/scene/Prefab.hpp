#pragma once

// =============================================================================
// Prefabs - an object (its type, fields, persistent components and children)
// saved as a reusable asset file, and instances that stay linked to it.
//
//   ve::prefab::save(hut, "prefabs/hut.prefab");                  // the editor: Edit > Save as prefab
//   ve::GameObject* h = ve::prefab::instantiate(scene, "prefabs/hut.prefab", pos, rot);
//
// A .prefab file is JSON: {"version": 2, "object": <the object as a scene file
// stores it, at the origin>}. Every object below the root has a "pid": its
// part id within the prefab, kept when the prefab is saved again (files
// without them get them from their order, the way old ids were derived).
//
// Instances: a PrefabInstance component on the root links the copy to its
// file. Instance children get ids derived from the root's id and their pid,
// so a save game (or a reference) finds them again after a rebuild.
//
// Overrides and propagation: a scene file stores an instance as
//   {"id", "prefab": "prefabs/hut.prefab", "position", "rotation", "scale",
//    "overrides": {...}}
// where the overrides are what differs from the prefab (overridesOf): fields,
// names, active flags, child transforms, components added / removed /
// changed, children added / removed. Loading instantiates the prefab as it
// is now and applies them, so editing a prefab changes every instance in
// every scene, except where an instance overrides it. In the editor (the
// inspector of an instance), Apply writes an instance back as its prefab and
// rebuilds the scene's other instances keeping their overrides; Revert drops
// an instance's overrides; Unpack cuts the link (a plain copy, saved whole).
// Nested prefabs (an instance inside a prefab) are stored the same way, so
// they follow their own prefab too.
//
// Generated prefabs: a file a tool writes says so ("generated": true beside
// "object"; the world builder's rivers and roads, docs/28-world-builder.md).
// It can't be saved over or applied to; hand edits stay overrides in the
// scene, and survive the tool writing the file again (reloadChanged, which
// the editor calls while editing).
// =============================================================================

#include "ve/scene/Components.hpp"
#include "ve/scene/Reflection.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <string>
#include <vector>

namespace ve {

class Scene;

/// Marks an object as an instance of a prefab file (prefab::instantiate adds it):
/// the editor and save games use it to know where the object came from.
class PrefabInstance : public Component {
public:
    std::string prefab;      ///< asset path of the source
    bool saveInGame = true;  ///< runtime-spawned instances are recreated by save games
};

namespace prefab {

/// The object (+ persistent children/components) at the origin, as prefab
/// JSON: part ids (pid) kept where the objects have them, new ones numbered
/// after the largest.
Json toJson(const GameObject& object);
/// Writes `object` as the prefab file `path` (an asset path) and updates the cache. False if it can't be written, or is generated.
bool save(const GameObject& object, const std::string& path);
/// The prefab's JSON (cached after the first load; pids filled in); null if it can't be read.
const Json* load(const std::string& path);
/// Whether a tool writes this file ("generated": true in it): nothing here may save over it.
bool isGenerated(const std::string& path);
/// Reads again every loaded prefab whose file changed on disk, and rebuilds
/// the scene's instances of it, each keeping its own overrides. A file that
/// can't be read is left as it was. Cheap when nothing changed (one look at
/// each loaded file's time): the editor calls it once a second.
/// @return how many instances were rebuilt
size_t reloadChanged(Scene& scene);
/// Forgets every loaded prefab (they're read again on the next load()).
void clearCache();

/// A new instance. id: the root's id (0 = a fresh one); children get ids derived from it.
GameObject* instantiate(Scene& scene, const std::string& path, const glm::vec3& position = glm::vec3(0.0f),
                        const glm::quat& rotation = glm::quat(1, 0, 0, 0), GameObject* parent = nullptr, uint64_t id = 0);
/// Same, from prefab JSON already in hand (e.g. the editor's undo snapshots).
/// @param overrides what this instance changes (overridesOf()); null = none.
/// @param scale the root's local scale (null: the prefab's).
GameObject* instantiateJson(Scene& scene, const Json& prefabJson, const std::string& path, const glm::vec3& position,
                            const glm::quat& rotation, GameObject* parent = nullptr, uint64_t id = 0,
                            const Json* overrides = nullptr, const glm::vec3* scale = nullptr);

// --- Overrides ------------------------------------------------------------------------

/// What `instanceObject` (an instance's whole object tree, as
/// SceneSerializer::serializeObject(o, false, true) writes it) changes from
/// `prefabObject` (a prefab file's "object"). Objects are matched by pid,
/// components by type and order. The root's own transform isn't an override.
/// An empty object = none.
Json overridesOf(const Json& prefabObject, const Json& instanceObject);
/// The overrides of a live instance root against its prefab file (empty if
/// none, or if the prefab can't be read).
Json overridesOf(const GameObject& instanceRoot);
/// `prefabObject` with `overrides` applied (an instance's object tree, ids
/// not assigned yet). Overrides of parts the prefab no longer has are dropped.
Json applyOverrides(const Json& prefabObject, const Json& overrides);
/// The whole object tree a stored instance node ({"id", "prefab", transform,
/// "overrides"}, as scene files hold it) stands for: ids assigned, the
/// PrefabInstance link included. Null if the prefab can't be read. For code
/// that updates live objects in place from scene JSON (the editor's undo).
Json expand(const Json& instanceNode);
/// How many things `overrides` changes (fields, objects, components): for the editor.
size_t countOverrides(const Json& overrides);

// --- Instances in a scene (editor) ---------------------------------------------------------

/// The instance roots in `scene` linked to `path`.
std::vector<GameObject*> instancesOf(Scene& scene, const std::string& path);
/// The instance root `object` belongs to (itself, or the nearest ancestor with a
/// PrefabInstance); null if none.
GameObject* instanceRootOf(GameObject& object);
/// Rebuilds an instance from `prefabJson` + `overrides`: same root id (so the
/// same child ids), parent, local transform and saveInGame. The old object is
/// destroyed. Returns the new root.
GameObject* rebuild(GameObject& instanceRoot, const Json& prefabJson, const Json& overrides);
/// Apply: writes the instance as its prefab file, then rebuilds every instance
/// of it in the scene (this one without overrides, the others keeping theirs).
/// Returns this instance's new root (null if the file couldn't be written, or is generated).
GameObject* applyToPrefab(GameObject& instanceRoot);
/// Revert: back to exactly the prefab (its overrides dropped). Returns the new root.
GameObject* revert(GameObject& instanceRoot);
/// Unpack: no longer linked (the PrefabInstance and part ids go); scene files
/// then store it whole.
void unpack(GameObject& instanceRoot);
/// Matches a legacy full-copy instance's objects to its prefab by their place
/// in the tree (same structure), so they get part ids. SceneSerializer calls
/// it for instances written before prefabs had part ids.
void adoptParts(GameObject& instanceRoot);

} // namespace prefab
} // namespace ve
