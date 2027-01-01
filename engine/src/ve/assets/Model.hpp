#pragma once

// =============================================================================
// Model - an imported glTF file: meshes, their materials, textures, the node
// hierarchy, skins and animation clips. It's an *asset*; put it in the world
// with scene.instantiate(*model) (skinned meshes get a SkinnedMeshRenderer,
// animated models an Animator; see ve/anim/Animation.hpp).
// =============================================================================

#include "ve/render/Mesh.hpp"

#include <memory>
#include <string>
#include <vector>

namespace ve {

class Mesh;
class Material;
class Texture;
class AnimationClip;
struct SkinnedMeshSource;
struct ModelSettings;
struct ModelVariantLods;
struct MeshLodChain;

/// One node of a model's hierarchy (a glTF node).
struct ModelNode {
    std::string name;          ///< The node's name (from the modelling tool).
    glm::mat4 local{1.0f};     ///< Transform relative to its parent node.
    int mesh = -1; ///< index into Model::meshes, or -1
    int skin = -1; ///< index into Model::skins: the mesh is deformed by those joints
    std::vector<int> children; ///< Indices of its child nodes in Model::nodes.
    std::string extras; ///< the node's glTF "extras" as JSON text (Blender: custom properties), or empty
};

/// What Scene::instantiate makes of a node besides a plain object, from the
/// names of its sibling nodes (Blender's ".001" suffixes ignored):
///   `<name>_LOD0` with siblings `<name>_LOD1`, `_LOD2`... (or bare `LOD0`,
///   `LOD1`...): one object drawing `_LOD0`, with the others as its coarser
///   levels (MeshRenderer::lods). They are drawn with `_LOD0`'s transform.
///   `<name>_COL` / `UCX_<name>` next to `<name>` or `<name>_LOD0` (bare `COL`
///   next to `LOD0`): that node's collision mesh when the model is placed
///   with static colliders, instead of its own triangles.
/// Nodes used up this way aren't spawned and their children are ignored.
struct ModelNodeRole {
    std::shared_ptr<const MeshLodChain> lods; ///< A `_LOD0` node's coarser levels; null for every other node.
    int collider = -1;    ///< Index into Model::meshes of the node's collision mesh, or -1: its own mesh.
    bool consumed = false; ///< A coarser level or collision shape of a sibling: not spawned.
};

/// "Hut_LOD2" -> 2 with `base` "Hut"; "LOD0" -> 0 with an empty base; -1 when
/// the name has no LOD suffix. Blender's ".001" suffix is ignored.
int modelNodeLodLevel(const std::string& nodeName, std::string* base = nullptr);
/// Whether a node is a collision shape by its name ("Hut_COL", "COL",
/// "UCX_Hut", "Hut_collision"...); `base` gets the name it belongs to ("Hut", or empty).
bool modelNodeIsCollider(const std::string& nodeName, std::string* base = nullptr);

/// A skeleton: the nodes that deform a skinned mesh.
struct ModelSkin {
    std::string name;                   ///< The skin's name.
    std::vector<int> joints;            ///< node indices
    std::vector<glm::mat4> inverseBind; ///< per joint
};

/// An imported model (glTF): meshes, materials, textures, the node hierarchy,
/// skins and animations. AssetManager::loadModel caches one per file; spawn it
/// with Scene::instantiate or a ModelInstance component.
class Model {
public:
    std::string name;                           ///< The file's name.
    std::vector<std::shared_ptr<Mesh>> meshes;  ///< GPU meshes; ModelNode::mesh indexes them.
    /// meshMaterials[m][slot] = material for submeshes of mesh m with materialSlot == slot
    std::vector<std::vector<std::shared_ptr<Material>>> meshMaterials;
    std::vector<std::shared_ptr<Texture>> textures; ///< Textures its materials use (kept alive with the model).
    /// CPU copy of each mesh's geometry (for colliders, picking, ...).
    std::vector<MeshData> meshData;
    std::vector<ModelNode> nodes;  ///< Every node; children refer to each other by index.
    std::vector<int> roots;        ///< Indices of the top-level nodes.
    /// Per node (same indices as `nodes`): its LOD levels and collision shape.
    /// Empty for models without `_LOD` / `_COL` nodes that pair up.
    std::vector<ModelNodeRole> nodeRoles;
    std::vector<ModelSkin> skins;  ///< Skeletons (ModelNode::skin indexes them).
    /// Per mesh: its skinned version (rest pose + joint weights), null if it has no joints.
    std::vector<std::shared_ptr<const SkinnedMeshSource>> skinnedMeshes;
    std::vector<std::shared_ptr<const AnimationClip>> animations; ///< The file's animation clips.
    /// The file's materials, in file order (null where a mesh slot uses the default).
    std::vector<std::shared_ptr<Material>> materials;
    /// Per mesh, per material slot: index into `materials` (-1 = a default material).
    std::vector<std::vector<int>> meshMaterialIds;
    /// LOD levels and impostors generated when the model was cooked (ModelSettings), per
    /// variant; null when nothing was generated. Read by loadLodModel (world/LodModel.hpp).
    std::shared_ptr<const std::vector<ModelVariantLods>> cookedLods;
    /// The settings it was loaded with (its `.model` file, or defaults); null for a Model made in code.
    std::shared_ptr<const ModelSettings> settings;
};

} // namespace ve
