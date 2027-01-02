#include "ve/world/TerrainPlants.hpp"

#include "ve/assets/DataAsset.hpp"
#include "ve/core/Engine.hpp"
#include "ve/core/Log.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/TerrainCook.hpp"
#include "ve/world/Vegetation.hpp"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <map>

namespace ve {

namespace {

// A type's fields as JSON, minus `biomes` (biome files decide where it grows).
Json plantFields(const char* typeName, const void* object)
{
    const TypeInfo* t = TypeRegistry::get().find(typeName);
    if (!t) return Json::object();
    Json j = SceneSerializer::serializeFields(*t, object);
    j.erase("biomes");
    return j;
}

// Applies a file's fields over the defaults (keys missing from the file reset).
void applyPlantFields(const char* typeName, void* object, const Json& defaults, const Json& file)
{
    const TypeInfo* t = TypeRegistry::get().find(typeName);
    if (!t) return;
    Json merged = defaults;
    if (file.is_object()) merged.update(file);
    merged.erase("biomes");
    merged.erase("version");
    SceneSerializer::applyFields(*t, object, merged);
}

// Says once per file that it has settings that are the model's now.
void warnOfOldLods(const std::string& path, const Json& file)
{
    for (const char* k : {"lodThresholds", "lodMode", "autoLods", "impostor", "meshLevels", "lodDistances"})
        if (file.contains(k))
            return log::warnOnce(path + ": '" + k + "' isn't read any more: LODs and impostors are set on the model (its .model file). " +
                                 "tools/convert_lods.py <assets folder> moves them");
}

// One plant file and what every biome of the terrain gives it. (Sub-biomes: TerrainData::foliageDensity, grassDensity.)
struct PlantUse {
    std::string path;
    std::string name; ///< the layer's: the file's, without folder and extension
    std::vector<float> biomes;

    // As FoliageType::biomes: "*:1, Rocky:-1" for one that is everywhere but in Rocky. (The biomes' weights add up to 1, so
    // what most of them give can be a constant: fewer weights to look up for each plant.)
    std::string spec() const
    {
        std::map<float, int> count;
        for (const float d : biomes) ++count[d];
        const auto most = std::max_element(count.begin(), count.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
        const float base = most == count.end() || most->second < 2 ? 0.0f : most->first;
        std::string out = "*:" + std::to_string(base);
        for (size_t i = 0; i < biomes.size(); ++i)
            if (biomes[i] != base) out += ", " + (*names)[i] + ":" + std::to_string(biomes[i] - base);
        return out;
    }
    const std::vector<std::string>* names = nullptr; ///< the biomes'
};

std::string plantName(const std::string& path) { return std::filesystem::path(path).stem().string(); }

std::vector<PlantUse> plantUses(const Terrain& terrain, bool grass, const std::vector<std::string>& biomeNames)
{
    std::vector<PlantUse> out;
    const auto use = [&](const std::string& path) -> PlantUse& {
        const auto it = std::find_if(out.begin(), out.end(), [&](const PlantUse& u) { return u.path == path; });
        if (it != out.end()) return *it;
        out.push_back({path, plantName(path), std::vector<float>(biomeNames.size(), 0.0f), &biomeNames});
        return out.back();
    };
    for (size_t i = 0; i < terrain.biomes.size(); ++i)
        for (const BiomePlant& p : grass ? terrain.biomes[i].grass : terrain.biomes[i].foliage) use(p.type).biomes[i] += p.density;
    for (const TerrainSubBiome& s : terrain.subBiomes)
        for (const SubBiomePlant& p : grass ? s.grass : s.foliage)
            if (p.type != "*" && p.amount == SubBiomePlant::Amount::Set && p.density > 0.0f) use(p.type); // (it may grow there only)
    // (Names tell layers apart: a second file of the same name can't grow.)
    for (size_t i = 0; i < out.size(); ++i)
        for (size_t k = out.size(); k-- > i + 1;)
            if (out[k].name == out[i].name) {
                log::warnOnce("Terrain '" + terrain.name() + "': its biomes list both " + out[i].path + " and " + out[k].path +
                              ". They have the same name, so only the first grows");
                out.erase(out.begin() + std::ptrdiff_t(k));
            }
    return out;
}

// A plant keeps away from layers before its own: those it avoids come first, the rest stays as listed.
void orderByAvoid(std::vector<PlantUse>& uses)
{
    std::vector<PlantUse> out;
    std::vector<int> state(uses.size(), 0); // 1 = being placed (a circle ends there), 2 = placed
    const std::function<void(size_t)> place = [&](size_t i) {
        if (state[i]) return;
        state[i] = 1;
        const auto file = DataAssets::get(uses[i].path);
        const std::string avoid = file->is_object() ? file->value("avoid", std::string()) : std::string();
        for (const auto& [name, distance] : parseNameValues(avoid))
            for (size_t k = 0; k < uses.size(); ++k)
                if (uses[k].name == name) place(k);
        state[i] = 2;
        out.push_back(uses[i]);
    };
    for (size_t i = 0; i < uses.size(); ++i) place(i);
    uses = std::move(out);
}

std::vector<std::string> biomeNamesOf(const Terrain& terrain)
{
    std::vector<std::string> names;
    for (const TerrainBiome& b : terrain.biomes) names.push_back(b.name);
    return names;
}

std::string stateOf(const std::vector<PlantUse>& uses)
{
    std::string s;
    for (const PlantUse& u : uses) s += u.path + '=' + u.spec() + '=' + DataAssets::get(u.path)->dump() + ';';
    return s;
}

// The layer objects are the same objects in every run and on every machine: networking and save games find them by id.
void setPlantId(GameObject& o, const Terrain& terrain, const std::string& what)
{
    const uint64_t from = terrain.id();
    const uint64_t id = terrain_cook::hashBytes(what.data(), what.size(), terrain_cook::hashBytes(&from, sizeof(from)));
    if (id != 0 && !o.scene().findById(id)) o.setId(id);
}

} // namespace

Json foliageToJson(const FoliageType& type) { return plantFields("FoliageType", &type); }

void applyFoliageJson(FoliageType& type, const Json& json)
{
    static const Json defaults = foliageToJson(FoliageType());
    applyPlantFields("FoliageType", &type, defaults, json);
}

Json grassToJson(const GrassLayer& grass) { return plantFields("GrassLayer", &grass); }

void applyGrassJson(GrassLayer& grass, const Json& json)
{
    static const Json defaults = [] {
        const GrassLayer d;
        return grassToJson(d);
    }();
    applyPlantFields("GrassLayer", &grass, defaults, json);
}

std::vector<FieldChoice> foliageLayerChoices()
{
    std::vector<FieldChoice> out;
    const Terrain* terrain = Terrain::find(Engine::get().scene());
    if (!terrain) return out;
    const std::vector<std::string> names = biomeNamesOf(*terrain);
    for (const PlantUse& u : plantUses(*terrain, false, names)) out.push_back({.value = u.name, .asset = u.path});
    return out;
}

Foliage* TerrainPlants::foliage() const { return m_foliage.get(m_terrain.scene()); }

void TerrainPlants::update()
{
    updateFoliage();
    updateGrass();
}

void TerrainPlants::updateFoliage()
{
    Scene& scene = m_terrain.scene();
    const std::vector<std::string> biomeNames = biomeNamesOf(m_terrain);
    std::vector<PlantUse> uses = plantUses(m_terrain, false, biomeNames);
    // (Rules read one terrain: a second one in a scene grows nothing.)
    if (Terrain::find(scene) != &m_terrain) uses.clear();
    orderByAvoid(uses);
    std::string state = stateOf(uses) + std::to_string(m_terrain.foliageMargin) + '|' + std::to_string(m_terrain.foliageCellSize) + '|' +
                        m_terrain.foliageFocus + '|' + std::to_string(m_terrain.foliagePreload);
    Foliage* foliage = m_foliage.get(scene);
    if (state == m_foliageState && (foliage || uses.empty())) return;
    m_foliageState = std::move(state);
    if (uses.empty()) {
        if (foliage) foliage->destroy();
        m_foliage.reset();
        return;
    }
    if (!foliage) {
        foliage = &scene.spawn<Foliage>();
        foliage->hideInHierarchy = true;
        setPlantId(*foliage, m_terrain, "foliage");
        foliage->setParent(&m_terrain, true);
        m_foliage = foliage;
    }
    foliage->edgeMargin = m_terrain.foliageMargin;
    foliage->cellSize = m_terrain.foliageCellSize;
    foliage->colliderFocus = m_terrain.foliageFocus;
    foliage->preload = m_terrain.foliagePreload;
    // One child per layer, in order. The same files as before: only their values change.
    std::vector<GameObject*> layers;
    for (Transform* c : foliage->transform().children())
        if (c->gameObject().getComponent<FoliageType>() && !c->gameObject().isDestroyed()) layers.push_back(&c->gameObject());
    const bool same = std::equal(layers.begin(), layers.end(), uses.begin(), uses.end(),
                                 [](const GameObject* o, const PlantUse& u) { return o->name() == u.name; });
    if (!same) {
        for (GameObject* o : layers) o->destroy();
        layers.clear();
        for (const PlantUse& u : uses) {
            GameObject& layer = scene.spawn(u.name);
            layer.setParent(foliage, false);
            layer.addComponent<FoliageType>();
            layers.push_back(&layer);
        }
    }
    for (size_t i = 0; i < layers.size(); ++i) {
        FoliageType& t = *layers[i]->getComponent<FoliageType>();
        warnOfOldLods(uses[i].path, *DataAssets::get(uses[i].path));
        applyFoliageJson(t, *DataAssets::get(uses[i].path));
        t.biomes = uses[i].spec();
    }
    foliage->markDirty();
}

void TerrainPlants::updateGrass()
{
    Scene& scene = m_terrain.scene();
    const std::vector<std::string> biomeNames = biomeNamesOf(m_terrain);
    std::vector<PlantUse> uses = plantUses(m_terrain, true, biomeNames);
    if (Terrain::find(scene) != &m_terrain) uses.clear();
    std::vector<GrassLayer*> layers;
    for (const auto& g : m_grass)
        if (GrassLayer* l = g.get(scene)) layers.push_back(l);
    std::string state = stateOf(uses);
    if (state == m_grassState && layers.size() == uses.size()) return;
    m_grassState = std::move(state);
    const bool same = std::equal(layers.begin(), layers.end(), uses.begin(), uses.end(),
                                 [](const GrassLayer* l, const PlantUse& u) { return l->name() == u.name; });
    if (!same) {
        for (GrassLayer* l : layers) l->destroy();
        layers.clear();
        m_grass.clear();
        for (const PlantUse& u : uses) {
            GrassLayer& l = scene.spawn<GrassLayer>();
            l.setName(u.name);
            l.hideInHierarchy = true;
            l.setParent(&m_terrain, true);
            layers.push_back(&l);
            m_grass.push_back(&l);
        }
    }
    for (size_t i = 0; i < layers.size(); ++i) {
        warnOfOldLods(uses[i].path, *DataAssets::get(uses[i].path));
        applyGrassJson(*layers[i], *DataAssets::get(uses[i].path));
        layers[i]->biomes = uses[i].spec();
    }
}

} // namespace ve
