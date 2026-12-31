#include "ve/editor/AssetDocument.hpp"

#include <filesystem>

namespace ve {

namespace {

std::string stem(const std::string& path) { return std::filesystem::path(path).stem().string(); }

} // namespace

AssetDocument::Kind AssetDocument::kindOf(const std::string& path)
{
    const std::string ext = std::filesystem::path(path).extension().string();
    if (ext == ".biome") return Kind::Biome;
    if (ext == ".foliage") return Kind::Foliage;
    if (ext == ".grass") return Kind::Grass;
    if (ext == ".material") return Kind::Material;
    return Kind::None;
}

// A new file's content: the type's defaults.
Json AssetDocument::defaults(Kind kind, const std::string& name)
{
    Json j;
    switch (kind) {
    case Kind::Biome: {
        TerrainBiome b;
        b.name = name;
        j = biomeToJson(b);
        break;
    }
    case Kind::Foliage: {
        FoliageType t;
        j = BiomeVegetation::foliageJson(t);
        break;
    }
    case Kind::Grass: {
        GrassLayer g;
        j = BiomeVegetation::grassJson(g);
        break;
    }
    case Kind::Material: j = MaterialAsset{}.toJson(); break;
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
    if (m_path.empty() || DataAssets::generation() == m_seen) return false;
    load();
    return true;
}

void AssetDocument::load()
{
    const Json& j = *DataAssets::get(m_path);
    switch (kind()) {
    case Kind::Biome:
        m_biome = biomeFromJson(j, stem(m_path));
        m_biome.asset = m_path;
        break;
    case Kind::Foliage:
        if (!m_foliage) m_foliage = std::make_unique<FoliageType>();
        BiomeVegetation::applyFoliageJson(*m_foliage, j);
        break;
    case Kind::Grass:
        if (!m_grass) m_grass = std::make_unique<GrassLayer>();
        BiomeVegetation::applyGrassJson(*m_grass, j);
        break;
    case Kind::Material: m_material = MaterialAsset::fromJson(j); break;
    case Kind::None: break;
    }
    m_seen = DataAssets::generation();
}

void AssetDocument::commit()
{
    Json j;
    switch (kind()) {
    case Kind::Biome: j = biomeToJson(m_biome); break;
    case Kind::Foliage: j = BiomeVegetation::foliageJson(*m_foliage); break;
    case Kind::Grass: j = BiomeVegetation::grassJson(*m_grass); break;
    case Kind::Material: j = m_material.toJson(); break;
    case Kind::None: return;
    }
    j["version"] = 1;
    DataAssets::set(m_path, std::move(j));
    m_seen = DataAssets::generation();
}

std::vector<AssetDocument::Part> AssetDocument::parts()
{
    std::vector<Part> all;
    const auto add = [&](const char* title, const char* type, void* object, bool optional = false) {
        Part part{title, {}, object, optional};
        if (const TypeInfo* t = TypeRegistry::get().find(type))
            for (const FieldInfo& f : t->fields)
                if (!f.hidden && f.name != "biomes") part.fields.push_back(&f); // (which biomes: from those that list it)
        all.push_back(std::move(part));
    };
    switch (kind()) {
    case Kind::Biome:
        add("Look and placement", "TerrainBiome", &m_biome);
        add("Ground material (optional)", "TerrainMaterial", &m_biome.material, true);
        break;
    case Kind::Foliage: add("", "FoliageType", m_foliage.get()); break;
    case Kind::Grass: add("", "GrassLayer", m_grass.get()); break;
    case Kind::Material: add("", "MaterialAsset", &m_material); break;
    case Kind::None: break;
    }
    return all;
}

std::string AssetDocument::about() const
{
    switch (kind()) {
    case Kind::Biome: return "Shared by every terrain that lists it. A BiomeVegetation object in the scene grows its plants.";
    case Kind::Foliage: return "Layer name (for 'avoid'): " + stem(m_path);
    case Kind::Material:
        return "Shared by every model whose glTF material is named '" + stem(m_path) +
               "' (or names this file in its \"material\" custom property). Same file in metallicRoughness and occlusion = one ORM texture.";
    default: return {};
    }
}

} // namespace ve
