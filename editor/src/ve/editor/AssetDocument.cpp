#include "ve/editor/AssetDocument.hpp"

#include "ve/assets/AssetData.hpp"
#include "ve/scene/SceneSerializer.hpp"
#include "ve/world/TerrainPlants.hpp"

#include <filesystem>

namespace ve {

namespace {

std::string stem(const std::string& path) { return std::filesystem::path(path).stem().string(); }

} // namespace

AssetDocument::Kind AssetDocument::kindOf(const std::string& path)
{
    const std::string ext = std::filesystem::path(path).extension().string();
    if (ext == ".biome") return Kind::Biome;
    if (ext == ".subbiome") return Kind::SubBiome;
    if (ext == ".foliage") return Kind::Foliage;
    if (ext == ".grass") return Kind::Grass;
    if (ext == ".material") return Kind::Material;
    const TypeInfo* type = TypeRegistry::get().ofAsset(path);
    return type && type->make ? Kind::Custom : Kind::None;
}

Json AssetDocument::defaults(const std::string& path)
{
    const std::string name = stem(path);
    Json j;
    switch (kindOf(path)) {
    case Kind::Biome: {
        TerrainBiome b;
        b.name = name;
        j = biomeToJson(b);
        break;
    }
    case Kind::SubBiome: {
        TerrainSubBiome s;
        s.name = name;
        j = subBiomeToJson(s);
        break;
    }
    case Kind::Foliage: {
        FoliageType t;
        j = foliageToJson(t);
        break;
    }
    case Kind::Grass: {
        GrassLayer g;
        j = grassToJson(g);
        break;
    }
    case Kind::Material: j = MaterialAsset{}.toJson(); break;
    case Kind::Custom: {
        const TypeInfo* type = TypeRegistry::get().ofAsset(path);
        j = assetToJson(*type, type->make().get());
        break;
    }
    case Kind::None: break;
    }
    j["version"] = 1;
    return j;
}

void AssetDocument::open(const std::string& path)
{
    m_path = path;
    if (!path.empty()) load();
}

bool AssetDocument::refresh()
{
    const bool sameType = kind() != Kind::Custom ? !m_type : m_type == TypeRegistry::get().ofAsset(m_path);
    if (m_path.empty() || (DataAssets::generation() == m_seen && sameType)) return false;
    load();
    return true;
}

void AssetDocument::load()
{
    const Json& j = *DataAssets::get(m_path);
    m_type = nullptr;
    m_data.reset();
    switch (kind()) {
    case Kind::Biome:
        m_biome = biomeFromJson(j, stem(m_path));
        m_biome.asset = m_path;
        break;
    case Kind::SubBiome:
        m_subBiome = subBiomeFromJson(j, stem(m_path));
        m_subBiome.asset = m_path;
        break;
    case Kind::Foliage:
        if (!m_foliage) m_foliage = std::make_unique<FoliageType>();
        applyFoliageJson(*m_foliage, j);
        break;
    case Kind::Grass:
        if (!m_grass) m_grass = std::make_unique<GrassLayer>();
        applyGrassJson(*m_grass, j);
        break;
    case Kind::Material: m_material = MaterialAsset::fromJson(j); break;
    case Kind::Custom:
        m_type = TypeRegistry::get().ofAsset(m_path);
        m_data = m_type->make();
        SceneSerializer::applyFields(*m_type, m_data.get(), j);
        break;
    case Kind::None: break;
    }
    m_seen = DataAssets::generation();
}

void AssetDocument::commit()
{
    Json j;
    switch (kind()) {
    case Kind::Biome: j = biomeToJson(m_biome); break;
    case Kind::SubBiome: j = subBiomeToJson(m_subBiome); break;
    case Kind::Foliage: j = foliageToJson(*m_foliage); break;
    case Kind::Grass: j = grassToJson(*m_grass); break;
    case Kind::Material: j = m_material.toJson(); break;
    case Kind::Custom:
        if (!m_type) return;
        j = *DataAssets::get(m_path); // (what the type doesn't know stays)
        if (!j.is_object()) j = Json::object();
        j.update(assetToJson(*m_type, m_data.get()));
        break;
    case Kind::None: return;
    }
    j["version"] = 1;
    DataAssets::set(m_path, std::move(j));
    m_seen = DataAssets::generation();
}

std::vector<AssetDocument::Part> AssetDocument::parts()
{
    std::vector<Part> all;
    const bool plant = kind() == Kind::Foliage || kind() == Kind::Grass; // (which biomes: from those that list it)
    const bool borrowed = kind() == Kind::SubBiome && !m_subBiome.ownGround; // (its ground is the biome's)
    const auto look = [](const std::string& field) { return field.starts_with("color") || field.starts_with("patch"); };
    const auto addOf = [&](const char* title, const TypeInfo* t, void* object, bool optional = false) {
        Part part{title, {}, object, optional};
        if (t)
            for (const FieldInfo& f : t->fields)
                if (!f.hidden && !(plant && f.name == "biomes") && !(borrowed && look(f.name))) part.fields.push_back(&f);
        all.push_back(std::move(part));
    };
    const auto add = [&](const char* title, const char* type, void* object, bool optional = false) { addOf(title, TypeRegistry::get().find(type), object, optional); };
    switch (kind()) {
    case Kind::Biome:
        add("Look and placement", "TerrainBiome", &m_biome);
        add("Ground material (optional)", "TerrainMaterial", &m_biome.material, true);
        break;
    case Kind::SubBiome:
        add("", "TerrainSubBiome", &m_subBiome);
        if (m_subBiome.ownGround) add("Textures of its ground", "TerrainMaterial", &m_subBiome.material);
        break;
    case Kind::Foliage: add("", "FoliageType", m_foliage.get()); break;
    case Kind::Grass: add("", "GrassLayer", m_grass.get()); break;
    case Kind::Material: add("", "MaterialAsset", &m_material); break;
    case Kind::Custom:
        if (m_data) addOf("", m_type, m_data.get());
        break;
    case Kind::None: break;
    }
    return all;
}

std::vector<BiomePlant>* AssetDocument::plants(bool grass)
{
    if (kind() == Kind::Biome) return grass ? &m_biome.grass : &m_biome.foliage;
    return nullptr;
}

std::vector<SubBiomePlant>* AssetDocument::plantRules(bool grass)
{
    if (kind() != Kind::SubBiome) return nullptr;
    return grass ? &m_subBiome.grass : &m_subBiome.foliage;
}

std::string AssetDocument::about() const
{
    switch (kind()) {
    case Kind::Biome: return "Shared by every terrain that lists it. The terrain grows its plants.";
    case Kind::SubBiome:
        return "What is different in some places of a biome: other plants, another ground. It lies where a TerrainMask, a river or a lake lays it, or by itself with a coverage. Shared by every terrain that lists it.";
    case Kind::Foliage: return "Grows where a terrain's biomes list it. Other plants avoid it by its name: " + stem(m_path);
    case Kind::Grass: return "Grows where a terrain's biomes list it.";
    case Kind::Material:
        return "Shared by every model whose glTF material is named '" + stem(m_path) +
               "' (or names this file in its \"material\" custom property). Same file in metallicRoughness and occlusion = one ORM texture.";
    case Kind::Custom: return m_type ? m_type->asset.about : std::string();
    default: return {};
    }
}

} // namespace ve
