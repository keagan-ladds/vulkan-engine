#include "ve/assets/MaterialAsset.hpp"

#include "ve/assets/AssetManager.hpp"
#include "ve/core/Log.hpp"
#include "ve/render/Decals.hpp"
#include "ve/render/Texture.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/SceneSerializer.hpp"

namespace ve {

MaterialAsset MaterialAsset::fromJson(const Json& j)
{
    MaterialAsset m;
    if (!j.is_object()) return m;
    if (const TypeInfo* t = TypeRegistry::get().find("MaterialAsset")) SceneSerializer::applyFields(*t, &m, j);
    return m;
}

MaterialAsset::Json MaterialAsset::toJson() const
{
    Json j = Json::object();
    if (const TypeInfo* t = TypeRegistry::get().find("MaterialAsset")) j = SceneSerializer::serializeFields(*t, this);
    j["version"] = 1;
    return j;
}

void MaterialAsset::apply(StandardMaterial& mat, AssetManager& assets) const
{
    mat.setShader(assets.materialShader(mode, vertexShader, fragmentShader));
    mat.setBaseColor(baseColor)
        .setRoughness(roughness)
        .setMetallic(metallic)
        .setNormalStrength(normalStrength)
        .setAlphaCutoff(mode == StandardMaterial::Mode::Cutout ? alphaCutoff : 0.0f)
        .setEmissive(emissive, emissiveIntensity)
        .setUvScale(uvScale)
        .setVertexColorWeight(vertexColorWeight)
        .setVertexOcclusion(vertexOcclusion)
        .setDecalLayers(receiveDecals ? kDecalLayerAll : 0u)
        .setTranslucency(translucency, translucencyColor)
        .setGlass(glass && mode == StandardMaterial::Mode::Transparent)
        .setParallax(parallaxDepth, parallaxShadow)
        .setRetroReflection(retroReflection, retroSpread, retroRainbow)
        .setIridescence(iridescence, iridescenceThickness);

    // (Colour / data / normal is each image's own TextureSettings.)
    auto load = [&](const std::string& path) -> std::shared_ptr<Texture> {
        if (path.empty()) return nullptr;
        try {
            return assets.loadTexture(path);
        } catch (const std::exception& e) {
            log::warn("Material '{}': {}", mat.name, e.what());
            return nullptr;
        }
    };
    mat.setAlbedoTexture(load(albedo));
    mat.setNormalTexture(load(normal));
    mat.setMetallicRoughnessTexture(load(metallicRoughness));
    mat.setOcclusionTexture(load(occlusion));
    mat.setEmissiveTexture(load(emissiveTexture));
    mat.setTranslucencyTexture(load(translucencyTexture));
    mat.setHeightTexture(load(height));
    mat.setRetroReflectionMask(load(retroMask), retroMaskTiling);

    // Extra inputs for custom shaders. Slots this file doesn't name are cleared,
    // so removing an entry (live edit) takes its texture / value away again.
    bool texSet[kMaterialTextureCount] = {};
    if (textures.is_array()) {
        for (const Json& e : textures) {
            const int slot = e.is_object() ? e.value("slot", -1) : -1;
            if (slot < 5 || slot >= int(StandardMaterial::kRetroMaskTexture)) {
                log::warn("Material '{}': extra texture slots are 5..{} (got {})", mat.name, StandardMaterial::kRetroMaskTexture - 1, slot);
                continue;
            }
            mat.setTexture(uint32_t(slot), load(e.value("path", std::string())));
            texSet[slot] = true;
        }
    }
    for (uint32_t s = 5; s < StandardMaterial::kRetroMaskTexture; ++s)
        if (!texSet[s]) mat.setTexture(s, nullptr);
    bool paramSet[kMaterialParamCount] = {};
    if (params.is_array()) {
        for (const Json& e : params) {
            const int slot = e.is_object() ? e.value("slot", -1) : -1;
            if (slot < 4 || slot >= int(StandardMaterial::kTranslucencyParam)) {
                log::warn("Material '{}': extra param slots are 4..{} (got {})", mat.name, StandardMaterial::kTranslucencyParam - 1, slot);
                continue;
            }
            glm::vec4 v(0.0f);
            if (const auto it = e.find("value"); it != e.end() && it->is_array())
                for (size_t i = 0; i < 4 && i < it->size(); ++i) v[int(i)] = (*it)[i].is_number() ? (*it)[i].get<float>() : 0.0f;
            mat.setVector(uint32_t(slot), v);
            paramSet[slot] = true;
        }
    }
    for (uint32_t s = 4; s < StandardMaterial::kTranslucencyParam; ++s)
        if (!paramSet[s]) mat.setVector(s, glm::vec4(0.0f));
}

void registerAssetTypes(TypeRegistry& r)
{
    r.add<MaterialAsset>("MaterialAsset", [](TypeBuilder<MaterialAsset>& t) {
        t.title("Material").about("How a surface looks: its color, shine, bumps and textures. Shared by every model that uses it.");
        t.category("Rendering").asset({.extension = ".material", .title = "Material"});
        const char* images = ".png .jpg .jpeg .tga";
        t.enumField("mode", &MaterialAsset::mode, {"Opaque", "Cutout", "Transparent", "Ground"})
            .tooltip("Cutout has holes where alpha is low, and two sides. Transparent is see-through and casts no shadow. Ground blends onto what it lies on, for roads.");
        t.field("albedo", &MaterialAsset::albedo).label("Color texture").assets(images).tooltip("The image on the surface. Its alpha is opacity.");
        t.field("baseColor", &MaterialAsset::baseColor).color()
            .tooltip("Color of the surface. It multiplies the color texture. Alpha is opacity in Cutout and Transparent mode.");
        t.field("alphaCutoff", &MaterialAsset::alphaCutoff).usableIf<MaterialAsset>([](const MaterialAsset& m) { return m.mode == StandardMaterial::Mode::Cutout; }).range(0.0f, 1.0f).speed(0.01f).tooltip("Parts with an alpha below this are holes. Cutout mode only.");
        t.field("uvScale", &MaterialAsset::uvScale).label("Texture repeats").tooltip("How many times the textures repeat across the model's texture coordinates.");
        t.field("receiveDecals", &MaterialAsset::receiveDecals).label("Show decals").tooltip("Decals such as dirt, cracks and bullet holes appear on it.");
        t.field("roughness", &MaterialAsset::roughness).header("Surface").range(0.0f, 1.0f).speed(0.01f)
            .tooltip("0 is smooth like a mirror, 1 is completely dull. It multiplies the map.");
        t.field("metallic", &MaterialAsset::metallic).range(0.0f, 1.0f).speed(0.01f).tooltip("0 for anything that isn't metal, 1 for bare metal. It multiplies the map.");
        t.field("metallicRoughness", &MaterialAsset::metallicRoughness).label("Surface map").assets(images).tooltip("Roughness in green, metallic in blue.");
        t.field("occlusion", &MaterialAsset::occlusion).label("Occlusion map").assets(images)
            .tooltip("Red darkens the fill light in cracks and corners. Can be the same file as the surface map.");
        t.field("normal", &MaterialAsset::normal).header("Relief").label("Normal map").assets(images)
            .tooltip("Adds small bumps to the lighting. End the file's name in _normal.");
        t.field("normalStrength", &MaterialAsset::normalStrength).range(0.0f, 4.0f).speed(0.01f).tooltip("How deep the normal map's bumps look. 0 is flat, 1 is as made.");
        t.field("height", &MaterialAsset::height).label("Height map").assets(images)
            .tooltip("Makes the surface look carved. White is the surface, black the deepest. End the file's name in _height.");
        t.field("parallaxDepth", &MaterialAsset::parallaxDepth).label("Relief depth").unit("m").range(0.0f, 0.5f).speed(0.001f)
            .tooltip("How deep the height map's black looks. 0 turns it off. Bricks are 0.01 to 0.03, a pothole 0.1 to 0.2.");
        t.field("parallaxShadow", &MaterialAsset::parallaxShadow).label("Relief shadow").range(0.0f, 1.0f).speed(0.01f)
            .tooltip("How much the height map's relief shades itself from the sun. 0 turns it off.");
        t.field("emissive", &MaterialAsset::emissive).header("Glow").label("Color").color().tooltip("Color the surface gives off by itself. Black is no glow.");
        t.field("emissiveIntensity", &MaterialAsset::emissiveIntensity).label("Brightness").range(0.0f, 100.0f).speed(0.05f)
            .tooltip("Multiplies the glow color. Above 1 can give it a halo.");
        t.field("emissiveTexture", &MaterialAsset::emissiveTexture).label("Texture").assets(images)
            .tooltip("Where the surface glows, and in which color. It is multiplied by the glow color.");
        t.field("translucency", &MaterialAsset::translucency).header("Translucency").label("Strength").range(0.0f, 1.0f).speed(0.01f)
            .tooltip("How much light shines through from behind, for thin things such as leaves, paper and cloth. 0 turns it off.");
        t.field("translucencyColor", &MaterialAsset::translucencyColor).label("Tint").color()
            .tooltip("Multiplies the color of the light that shines through. White keeps the surface's own color.");
        t.field("translucencyTexture", &MaterialAsset::translucencyTexture).label("Map").assets(images)
            .tooltip("Red is where light shines through: white for thin leaf, black for stems. End the file's name in _mask.");
        t.field("glass", &MaterialAsset::glass)
            .tooltip("Transparent mode: keeps reflections at full strength however clear the surface is. For windows and bottles.");
        t.field("vertexColorWeight", &MaterialAsset::vertexColorWeight).header("Vertex colors").label("Color strength").range(0.0f, 1.0f).speed(0.01f)
            .tooltip("How much the colors painted on the model tint the surface. 0 ignores them.");
        t.field("vertexOcclusion", &MaterialAsset::vertexOcclusion).label("Occlusion strength").range(0.0f, 1.0f).speed(0.01f)
            .tooltip("How much the alpha painted on the model darkens the fill light, for the inside of plants. Above 0, that alpha is no longer opacity.");
        t.field("iridescence", &MaterialAsset::iridescence).header("Iridescence", true).label("Strength").range(0.0f, 1.0f).speed(0.01f)
            .tooltip("Colors on metal that shift with the angle, as on beetles and fish scales. 0 turns it off.");
        t.field("iridescenceThickness", &MaterialAsset::iridescenceThickness).label("Film thickness").unit("nm").range(0.0f, 2000.0f).speed(1.0f)
            .tooltip("Decides which colors appear: 150 is bluish, 250 golden, 400 green and pink.");
        t.field("retroReflection", &MaterialAsset::retroReflection).header("Road sign reflection", true).label("Strength").range(0.0f, 2000.0f).speed(1.0f)
            .tooltip("Sends light straight back to where it came from, as road signs do. 100 is a hundred times as bright as a white wall. Signs are 50 to 1000. 0 turns it off.");
        t.field("retroSpread", &MaterialAsset::retroSpread).label("Spread").unit("°").range(0.05f, 45.0f).speed(0.05f)
            .tooltip("How far from the light the viewer can be and still see it shine. Signs are 0.5 to 2, worn tape more.");
        t.field("retroRainbow", &MaterialAsset::retroRainbow).label("Rainbow").range(0.0f, 1.0f).speed(0.01f)
            .tooltip("Splits the edge of the reflection into colors, as prismatic signs do. 0 turns it off.");
        t.field("retroMask", &MaterialAsset::retroMask).label("Pattern mask").assets(images)
            .tooltip("Red is the strength of the reflection, green shifts the rainbow's color in each cell. End the file's name in _mask.");
        t.field("retroMaskTiling", &MaterialAsset::retroMaskTiling).label("Pattern repeats").range(0.001f, 1000.0f).speed(0.5f)
            .tooltip("How many times the pattern mask repeats for each repeat of the other textures.");
        t.field("vertexShader", &MaterialAsset::vertexShader).header("Advanced", true).tooltip("Your own vertex shader. Empty uses the engine's standard.vert.");
        t.field("fragmentShader", &MaterialAsset::fragmentShader)
            .tooltip("Your own fragment shader, with the same inputs as the engine's standard.frag. Empty uses that one.");
        t.property("textures", FieldKind::Json, [](const MaterialAsset& m) { return m.textures; },
                   [](MaterialAsset& m, const Json& j) { m.textures = j.is_array() ? j : Json::array(); })
            .label("Extra textures")
            .tooltip(R"(For your own shader, slots 5 to 12: [{"slot": 5, "path": "textures/x.png"}])");
        t.property("params", FieldKind::Json, [](const MaterialAsset& m) { return m.params; },
                   [](MaterialAsset& m, const Json& j) { m.params = j.is_array() ? j : Json::array(); })
            .label("Extra values")
            .tooltip(R"(For your own shader, slots 4 to 10: [{"slot": 4, "value": [1, 0, 0, 0]}])");
    });
}

} // namespace ve
