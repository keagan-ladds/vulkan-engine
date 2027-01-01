#pragma once

// =============================================================================
// MaterialAsset - a material described by a JSON file (*.material), shared by
// every model that uses it.
//
//   materials/concrete.material
//   {
//     "version": 1,
//     "albedo": "textures/concrete_albedo.png",
//     "normal": "textures/concrete_normal.png",
//     "metallicRoughness": "textures/concrete_orm.png",   // glTF: G = roughness, B = metallic
//     "occlusion": "textures/concrete_orm.png",           // R = AO (same file = one ORM texture)
//     "roughness": 1.0, "metallic": 1.0,                  // multiply the texture
//     "uvScale": [2, 2],
//     "translucency": 0.4, "translucencyColor": [1, 1, 0.8],  // leaves: sunlight through the back
//     "translucencyTexture": "textures/leaf_translucency.png"  // R = where it gets through (optional)
//   }
// A road sign: "retroReflection": 300, "retroSpread": 1, "retroRainbow": 0.6,
//   "retroMask": "textures/prism_hex_mask.png", "retroMaskTiling": 80
//
// How models pick them up (AssetManager::loadModel): a glTF material uses a
// material file instead of its own textures and values when
//   1. it has a custom property (glTF extras) "material" naming the file
//      (Blender: Material Properties > Custom Properties; export with
//      Include > Custom Properties), or
//   2. a file named after it exists in AssetManager::materialFolder
//      ("materials/Concrete.material" or "materials/concrete.material" for a
//      material called "Concrete").
// Every model using the file then shares ONE Material: one set of GPU
// textures, one place to tune it, and static renderers of different models
// can share instance batches. From code: assets().loadMaterial(path).
//
// Live: editing the file on disk, or in the editor (Assets > Materials),
// updates every model using it within half a second. Switching a material
// that static renderers use to or from Transparent needs a level reload.
//
// Custom shaders: `fragment` (and optionally `vertex`) replace standard.frag /
// standard.vert but keep StandardMaterial's layout (params 0-3 and 11-15,
// textures 0-4 and 15), so a copy of standard.frag works as a starting point.
// Extra inputs for it (each image's TextureSettings decide colour / data / normal):
//   "textures": [{"slot": 5, "path": "textures/grunge.png"}],   // slots 5-14
//   "params":   [{"slot": 4, "value": [1, 0.5, 0, 0]}]                          // slots 4-10
// =============================================================================

#include "ve/render/Material.hpp"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <memory>
#include <string>

namespace ve {

class AssetManager;
class Renderer;
class TypeRegistry;

/// A `.material` file's contents (see the top of this file): a StandardMaterial
/// described as data. AssetManager::loadMaterial loads and applies it.
struct MaterialAsset {
    using Json = nlohmann::json; ///< (nlohmann::json)

    StandardMaterial::Mode mode = StandardMaterial::Mode::Opaque; ///< Cutout: alpha test, double sided; Transparent: blended; Ground: blended onto the surface it lies on (roads, mesh decals), under water
    std::string vertexShader;   ///< empty = standard.vert
    std::string fragmentShader; ///< empty = standard.frag

    glm::vec4 baseColor{1.0f};    ///< Linear RGBA multiplier of the albedo (alpha: cutout / transparency).
    float roughness = 0.8f;       ///< 0 = mirror-like, 1 = fully rough (multiplies the texture's G).
    float metallic = 0.0f;        ///< 0 = dielectric, 1 = metal (multiplies the texture's B).
    float normalStrength = 1.0f;  ///< Normal-map strength (0 = flat, 1 = as authored).
    float alphaCutoff = 0.5f; ///< Cutout only
    glm::vec3 emissive{0.0f};        ///< Emitted light colour (linear RGB).
    float emissiveIntensity = 1.0f;  ///< Multiplier on emissive (HDR: > 1 glows / blooms).
    glm::vec2 uvScale{1.0f};         ///< Texture repeats across the mesh's UVs.
    float vertexColorWeight = 1.0f; ///< multiply albedo by vertex colour (0 = ignore it, e.g. colours used as paint masks)
    /// Occlusion baked into the vertex colours' alpha, 0..1 (foliage: the
    /// inside of a tuft or a crown): how far alpha dims the fill light at a
    /// vertex. 0 = off, alpha is opacity. StandardMaterial::setVertexOcclusion.
    float vertexOcclusion = 0.0f;
    bool receiveDecals = true;      ///< Decals project onto it.
    /// Light passing through thin surfaces (leaves, paper, cloth), 0..1:
    /// StandardMaterial::setTranslucency. 0 = off.
    float translucency = 0.0f;
    glm::vec3 translucencyColor{1.0f}; ///< Linear tint of the light passing through (white = the albedo's colour).
    /// Transparent mode: glass (StandardMaterial::setGlass). Alpha is then how
    /// opaque the sheet's body is, and the reflection keeps its full strength.
    bool glass = false;

    /// Asset paths (empty = none). Colour textures load as sRGB, the rest linear.
    std::string albedo;
    std::string normal;            ///< Tangent-space normal map.
    std::string metallicRoughness; ///< G = roughness, B = metallic
    std::string occlusion;         ///< R = AO
    std::string emissiveTexture;   ///< Emission colour map (times emissive * emissiveIntensity).
    std::string translucencyTexture; ///< R = where light gets through (times translucency); linear: name it *_mask or add a .texture file.
    std::string height;            ///< Parallax height map (R: 1 = the surface, 0 = parallaxDepth below); linear: name it *_height.
    float parallaxDepth = 0.0f;    ///< Parallax occlusion depth in metres (0 = off; StandardMaterial::setParallax).
    float parallaxShadow = 1.0f;   ///< 0..1: how much the parallax relief shades itself from the sun.
    float retroReflection = 0.0f;  ///< Retro-reflection gain, x a white matte surface (0 = off; StandardMaterial::setRetroReflection).
    float retroSpread = 1.0f;      ///< Retro-reflection lobe width in degrees (light-to-eye angle where it is down to 1/e).
    float retroRainbow = 0.0f;     ///< 0..1: colour splitting in the retro-reflection's halo.
    std::string retroMask;         ///< Retro-reflection mask (R strength, G hue offset per cell); linear: name it *_mask.
    float iridescence = 0.0f;      ///< Interference colours in a metal's reflection, 0..1 (StandardMaterial::setIridescence).
    float iridescenceThickness = 250.0f; ///< The film's thickness in nm: which colours.
    float retroMaskTiling = 1.0f;  ///< How many times retroMask repeats across the UV 0..1.

    Json textures = Json::array(); ///< extra slots for custom shaders: [{"slot", "path", "srgb"}]
    Json params = Json::array();   ///< extra slots for custom shaders: [{"slot", "value": [x, y, z, w]}]

    /// Reads a material file's JSON (fields it leaves out keep their defaults).
    static MaterialAsset fromJson(const Json& j);
    /// The material as a material file's JSON.
    Json toJson() const;
    /// Sets `material` up as described (shader, values, textures loaded through `assets`).
    void apply(StandardMaterial& material, AssetManager& assets) const;
};

/// Registers MaterialAsset with the reflection (editor asset window, JSON fields).
void registerAssetTypes(TypeRegistry& registry);

} // namespace ve
