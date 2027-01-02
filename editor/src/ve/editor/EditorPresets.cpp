// Editor: the Create menu's presets (decals, splines, roads, water, sounds), and saving prefabs. See Editor.hpp.

#include "ve/core/Engine.hpp"
#include "ve/editor/Editor.hpp"
#include "ve/scene/Prefab.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/world/Terrain.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <initializer_list>

namespace ve {

namespace {

/// What a preset makes: a class with fields, and its components.
struct Recipe {
    std::string type = "GameObject";
    Json fields = Json();
    Json components = Json::array();
    Json more = Json::object(); ///< other keys of the object ("rotation")
    int editPoint = -1;         ///< the spline point selected at first (-1: it has no spline)
};

/// The terrain's biomes: a preset only names one that the scene's terrain has.
class Biomes {
public:
    explicit Biomes(const Terrain* terrain) : m_terrain(terrain) {}
    /// The first of `names` there is, else "".
    std::string biome(std::initializer_list<const char*> names) const { return m_terrain ? first(m_terrain->biomes, names) : std::string(); }
    std::string subBiome(std::initializer_list<const char*> names) const { return m_terrain ? first(m_terrain->subBiomes, names) : std::string(); }

private:
    template <class List>
    static std::string first(const List& list, std::initializer_list<const char*> names)
    {
        for (const char* n : names)
            if (std::any_of(list.begin(), list.end(), [&](const auto& b) { return b.name == n; })) return n;
        return {};
    }
    const Terrain* m_terrain;
};

Json component(const char* type, Json fields = Json::object()) { return Json{{"type", type}, {"fields", std::move(fields)}}; }

/// Keeps plants away along a spline.
Json clearing(float width, float falloff, bool foliage, bool grass)
{
    return component("FoliageExclusion", {{"spline", true}, {"width", width}, {"falloff", falloff}, {"foliage", foliage}, {"grass", grass}});
}

/// Something along a short straight spline, ready to edit (Ctrl+click adds points).
Recipe along(const char* type, float halfLength, Json fields = Json(), std::initializer_list<Json> extra = {})
{
    Recipe r{type, std::move(fields)};
    r.components.push_back(component("Spline", {{"points", Json::array({{-halfLength, 0.0f, 0.0f, 1.0f}, {halfLength, 0.0f, 0.0f, 1.0f}})}}));
    for (const Json& c : extra) r.components.push_back(c);
    r.editPoint = 1;
    return r;
}

void waterColors(Json& f, glm::vec3 deep, glm::vec3 shallow)
{
    f["deepColor"] = {deep.x, deep.y, deep.z, 1.0f};
    f["shallowColor"] = {shallow.x, shallow.y, shallow.z, 1.0f};
}

// Rivers are drawn from source to mouth, lakes are a closed shoreline at the object's height (docs/11-rivers.md).
Recipe river(Json fields, float halfLength, glm::vec3 deep, glm::vec3 shallow)
{
    waterColors(fields, deep, shallow);
    Recipe r{"River", std::move(fields)};
    // Three points with a gentle bend (source first: the river flows along +x).
    r.components.push_back(component("Spline", {{"points", Json::array({{-halfLength, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, halfLength * 0.3f, 1.0f}, {halfLength, 0.0f, 0.0f, 1.0f}})}}));
    r.editPoint = 2;
    return r;
}

Recipe lake(Json fields, float radius, glm::vec3 deep, glm::vec3 shallow)
{
    waterColors(fields, deep, shallow);
    Recipe r{"Lake", std::move(fields)};
    Json points = Json::array();
    for (int i = 0; i < 8; ++i) {
        const float a = float(i) / 8.0f * 6.2831853f;
        const float at = radius * (i % 2 ? 0.85f : 1.0f); // (a little irregular)
        points.push_back({std::cos(a) * at, 0.0f, std::sin(a) * at, 1.0f});
    }
    r.components.push_back(component("Spline", {{"closed", true}, {"points", std::move(points)}}));
    r.editPoint = 0;
    return r;
}

struct Entry {
    CreatePreset preset;
    Recipe (*make)(const Biomes&);
};

const std::vector<Entry>& entries()
{
    static const std::vector<Entry> all{
        {{"", "Decal", "A picture projected down onto the ground, 2 x 2 m"},
         [](const Biomes&) {
             Recipe r;
             const float h = 0.70710678f; // (-90 degrees about X)
             r.more = {{"rotation", {-h, 0.0f, 0.0f, h}}, {"scale", {2.0f, 2.0f, 1.0f}}};
             r.components.push_back(component("DecalProjector"));
             return r;
         }},
        {{"Spline", "Spline", "A line of points, for whatever follows one"}, [](const Biomes&) { return along("GameObject", 5.0f); }},
        {{"Spline", "Fence", "Posts every 2.5 m with two rails; trees cleared 3 m wide. Pick the post's mesh in the inspector"},
         [](const Biomes&) {
             return along("SplineInstancer", 10.0f,
                          {{"spacing", 2.5f}, {"collision", true}, {"cableAttach", "0,1.0,0; 0,0.55,0"}, {"cableRadius", 0.04f}, {"cableColor", {0.30f, 0.21f, 0.13f}}},
                          {clearing(3.0f, 0.5f, true, false)});
         }},
        {{"Spline", "Powerline", "Poles every 45 m with three sagging cables, in a 14 m corridor without trees"},
         [](const Biomes&) {
             return along("SplineInstancer", 45.0f,
                          {{"spacing", 45.0f}, {"cableAttach", "0,8.65,-1.0; 0,8.65,0; 0,8.65,1.0"}, {"cableSag", 0.03f}, {"cableRadius", 0.012f}, {"viewDistance", 2500.0f}},
                          {clearing(14.0f, 2.0f, true, false)});
         }},
        {{"Spline", "Road", "6 m wide on flattened land with embankments, trees and grass cleared. Pick a biome or a surface in the inspector"},
         [](const Biomes&) {
             return along("TerrainSpline", 20.0f, {{"width", 6.0f}, {"falloff", 6.0f}}, {clearing(16.0f, 1.0f, true, false), clearing(8.0f, 1.5f, false, true)});
         }},
        {{"Spline", "Two-track", "A dirt track: two ruts, grass kept between them, trees cleared 7 m wide"},
         [](const Biomes&) {
             return along("TerrainSpline", 20.0f,
                          {{"width", 3.4f}, {"falloff", 4.0f}, {"smoothing", 20.0f}, {"biomeStrength", 0.3f}, {"tracks", 2}, {"uvLength", 3.0f}},
                          {clearing(7.0f, 1.0f, true, false),
                           component("FoliageExclusion", {{"spline", true}, {"falloff", 0.12f}, {"foliage", false}, {"grass", true}, {"tracks", true}})});
         }},
        {{"Spline", "Path", "A 2 m footpath following the ground, its grass worn away"},
         [](const Biomes&) {
             return along("TerrainSpline", 10.0f, {{"width", 2.0f}, {"falloff", 2.0f}, {"smoothing", 8.0f}}, {clearing(3.0f, 1.0f, true, true)});
         }},
        {{"Water", "River", "14 m wide and 2 m deep: mud on the banks, gravel below, reeds along the shore"},
         [](const Biomes& b) {
             return river({{"width", 14.0f}, {"depth", 2.0f}, {"bankFalloff", 8.0f}, {"edgeNoise", 1.5f}, {"edgeNoiseScale", 20.0f},
                           {"biome", b.biome({"Riverbank", "Mud", "Swamp", "Marsh", "Wetland"})}, {"biomeStrength", 0.6f}, {"biomeFalloff", 6.0f},
                           {"bedBiome", b.biome({"Rocky", "Gravel", "Stone"})}, {"bedBiomeStrength", 0.6f},
                           {"bankSubBiome", b.subBiome({"Riverbank", "Reeds", "Reedbed"})}, {"bankSubBiomeWidth", 6.0f}, {"shoreMargin", 1.5f}},
                          40.0f, {0.04f, 0.08f, 0.06f}, {0.20f, 0.24f, 0.15f});
         }},
        {{"Water", "Stream", "3 m wide, half a metre deep, clear and quick over stones"},
         [](const Biomes& b) {
             return river({{"width", 3.0f}, {"depth", 0.5f}, {"bankFalloff", 3.0f}, {"edgeNoise", 0.4f}, {"edgeNoiseScale", 6.0f}, {"smoothing", 30.0f},
                           {"bedBiome", b.biome({"Rocky", "Gravel", "Stone"})}, {"bedBiomeStrength", 0.8f}, {"shoreMargin", 0.5f},
                           {"absorption", 2.5f}, {"rapidsFoam", 1.4f}, {"flowScale", 2.0f}, {"flowStrength", 0.6f}},
                          15.0f, {0.05f, 0.10f, 0.09f}, {0.30f, 0.33f, 0.25f});
         }},
        {{"Water", "Lake", "4 m deep with a 20 m shelf; sand on the shore, reeds round it"},
         [](const Biomes& b) {
             return lake({{"depth", 4.0f}, {"shelf", 20.0f}, {"bankFalloff", 8.0f}, {"edgeNoise", 2.0f}, {"edgeNoiseScale", 24.0f},
                          {"biome", b.biome({"Sand", "Beach", "Riverbank", "Mud"})}, {"biomeStrength", 0.5f}, {"biomeFalloff", 5.0f},
                          {"bankSubBiome", b.subBiome({"Riverbank", "Reeds", "Reedbed"})}, {"bankSubBiomeWidth", 5.0f}, {"shoreMargin", 2.0f},
                          {"rippleStrength", 0.15f}},
                         60.0f, {0.03f, 0.07f, 0.08f}, {0.18f, 0.24f, 0.18f});
         }},
        {{"Water", "Pond", "Small, shallow and murky: a waterhole"},
         [](const Biomes& b) {
             return lake({{"depth", 1.2f}, {"shelf", 5.0f}, {"bankFalloff", 3.0f}, {"edgeNoise", 0.6f}, {"edgeNoiseScale", 8.0f},
                          {"biome", b.biome({"Mud", "Riverbank", "Swamp"})}, {"biomeStrength", 0.7f}, {"biomeFalloff", 3.0f},
                          {"bankSubBiome", b.subBiome({"Reeds", "Reedbed", "Riverbank"})}, {"bankSubBiomeWidth", 3.0f}, {"shoreMargin", 0.5f},
                          {"absorption", 2.0f}, {"rippleStrength", 0.08f}, {"caustics", 0.4f}},
                         12.0f, {0.07f, 0.08f, 0.04f}, {0.25f, 0.24f, 0.14f});
         }},
        {{"Water", "Swamp", "Shallow water with islands and a ragged shore, plants growing into it"},
         [](const Biomes& b) {
             return lake({{"depth", 0.8f}, {"shelf", 6.0f}, {"bedNoise", 0.7f}, {"bedNoiseScale", 18.0f}, {"edgeNoise", 4.0f}, {"edgeNoiseScale", 25.0f},
                          {"bankFalloff", 6.0f}, {"biome", b.biome({"Swamp", "Marsh", "Wetland", "Mud"})}, {"biomeStrength", 0.8f},
                          {"biomeFalloff", 15.0f}, {"bankSubBiome", b.subBiome({"Riverbank", "Reeds", "Reedbed"})}, {"bankSubBiomeWidth", 8.0f},
                          {"shoreMargin", -2.0f}, {"absorption", 3.0f}, {"shoreFoam", 0.1f}, {"rippleStrength", 0.05f}, {"caustics", 0.2f}},
                         50.0f, {0.06f, 0.07f, 0.03f}, {0.20f, 0.20f, 0.10f});
         }},
        {{"Audio", "Audio source", "Plays a sound from where it is"},
         [](const Biomes&) {
             Recipe r;
             r.components.push_back(component("AudioSource"));
             return r;
         }},
        {{"Audio", "Music player", "The scene's music: lists the moods it has (.mood files) and the one it starts with"},
         [](const Biomes&) {
             Recipe r;
             r.components.push_back(component("MusicPlayer"));
             return r;
         }},
        {{"Audio", "Ambience player", "The scene's ambience: lists the layers it has (.ambience files), each heard at its hours and in its biomes"},
         [](const Biomes&) {
             Recipe r;
             r.components.push_back(component("AmbiencePlayer"));
             return r;
         }},
        {{"Audio", "Music zone", "Another mood of the scene's music player while the listener is near"},
         [](const Biomes&) {
             Recipe r;
             r.components.push_back(component("MusicZone"));
             return r;
         }},
        {{"Audio", "Audio zone", "Changes what is heard inside it: this one quietens the weather, as indoors"},
         [](const Biomes&) {
             Recipe r;
             r.components.push_back(component("AudioZone", {{"effects", Json::array({{{"bus", "Weather"}, {"volume", 0.3f}, {"lowpass", 450.0f}}})}}));
             return r;
         }},
    };
    return all;
}

} // namespace

const std::vector<CreatePreset>& Editor::createPresets()
{
    static const std::vector<CreatePreset> list = [] {
        std::vector<CreatePreset> out;
        for (const Entry& e : entries()) out.push_back(e.preset);
        return out;
    }();
    return list;
}

GameObject* Editor::createSubBiomeArea(const std::string& subBiome)
{
    const glm::vec3 p = placePoint();
    return createObject({{"type", "GameObject"}, {"name", subBiome}, {"position", {p.x, p.y, p.z}},
                         {"components", Json::array({component("TerrainMask", {{"subBiome", subBiome}, {"radius", 20.0f}})})}},
                        nullptr, "Lay " + subBiome);
}

GameObject* Editor::createBiomeArea(const std::string& biome)
{
    const glm::vec3 p = placePoint();
    return createObject({{"type", "GameObject"}, {"name", biome}, {"position", {p.x, p.y, p.z}},
                         {"components", Json::array({component("TerrainMask", {{"biome", biome}, {"radius", 30.0f}, {"falloff", 10.0f}})})}},
                        nullptr, "Lay " + biome);
}

GameObject* Editor::createPreset(const std::string& name)
{
    const auto entry = std::find_if(entries().begin(), entries().end(), [&](const Entry& e) { return e.preset.name == name; });
    if (entry == entries().end()) return nullptr;
    Recipe r = entry->make(Biomes(Terrain::find(m_engine->scene())));
    const glm::vec3 p = placePoint();
    Json j = std::move(r.more);
    j["type"] = r.type;
    j["name"] = name;
    j["position"] = {p.x, p.y, p.z};
    j["components"] = std::move(r.components);
    if (!r.fields.is_null()) j["fields"] = std::move(r.fields);
    GameObject* made = createObject(j, nullptr, "Create " + name);
    if (!made) return nullptr;
    select(made);
    if (r.editPoint >= 0) {
        m_tools.splinePoints = true;
        m_splinePoint = r.editPoint;
        m_splineMore.clear();
    }
    return made;
}

std::string Editor::prefabPathFor(const GameObject& object)
{
    std::string name = object.name();
    for (char& c : name) c = std::isalnum(static_cast<unsigned char>(c)) ? char(std::tolower(static_cast<unsigned char>(c))) : '_';
    return "prefabs/" + (name.empty() ? "object" : name) + ".prefab";
}

bool Editor::savePrefab(GameObject& object, const std::string& path)
{
    const bool ok = prefab::save(object, path);
    // The object becomes an instance of it (its parts matched to the file's).
    if (ok && object.persistent && !object.getComponent<PrefabInstance>()) {
        const ObjectState before = snapshot(object.id());
        auto& link = object.addComponent<PrefabInstance>();
        link.persistent = true;
        link.prefab = path;
        prefab::adoptParts(object);
        pushUndo({"Save as prefab", {before}, {snapshot(object.id())}});
    }
    showStatus(ok ? "Saved prefab " + path : "Prefab: can't write the file");
    m_browserScanAge = 1e9f; // list it
    return ok;
}

} // namespace ve
