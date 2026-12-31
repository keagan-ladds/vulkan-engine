#include "ve/world/WorldStreamer.hpp"
#include "ve/world/Vegetation.hpp"

#include "ve/assets/ModelData.hpp"

#include "ve/gameplay/Placement.hpp"

#include "ve/core/Engine.hpp"
#include "ve/core/Profiler.hpp"

#include "ve/assets/AssetManager.hpp"
#include "ve/assets/DataAsset.hpp"
#include "ve/core/Log.hpp"
#include "ve/core/Strings.hpp"
#include "ve/render/Impostor.hpp"
#include "ve/render/Material.hpp"
#include "ve/render/Mesh.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/render/Texture.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/MeshComponents.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"
#include "ve/world/Grass.hpp"
#include "ve/world/LodModel.hpp"
#include "ve/world/Noise.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/TerrainSpline.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <map>
#include <sstream>

namespace ve {

// -----------------------------------------------------------------------------
// MeshLibrary
// -----------------------------------------------------------------------------

namespace {

// (after a layer's name)
constexpr const char* kNoMaps = "' has environment rules, but the terrain's maps aren't baked: they count as met everywhere (Bake maps on the Terrain)";

struct LibraryEntry {
    MeshLibrary::Builder builder;
    std::shared_ptr<const FoliageMeshes> built;
};
std::map<std::string, LibraryEntry>& library()
{
    static std::map<std::string, LibraryEntry> entries;
    return entries;
}

// Every Component of type T on `root` and its descendants, in hierarchy order.
template <class T>
void collect(GameObject& root, std::vector<T*>& out)
{
    if (!root.activeInHierarchy() || root.isDestroyed()) return;
    for (const auto& c : root.components())
        if (auto* t = dynamic_cast<T*>(c.get()); t && t->enabled) out.push_back(t);
    for (Transform* child : root.transform().children()) collect(child->gameObject(), out);
}

std::string fieldsOf(const char* type, const void* object)
{
    const TypeInfo* t = TypeRegistry::get().find(type);
    return t ? SceneSerializer::serializeFields(*t, object).dump() : std::string();
}

// Default layer seed from its name: FNV-1a (32 bit), the same on every
// platform and standard library (std::hash isn't). Never 0 (= "unset").
uint32_t nameSeed(const std::string& name)
{
    uint32_t h = 2166136261u;
    for (const char c : name) {
        h ^= static_cast<uint8_t>(c);
        h *= 16777619u;
    }
    return h != 0 ? h : 1u;
}

// Active foliage exclusions (ghost previews of building pieces don't count).
// GrassLayer::exclusions() is the grass version.
std::vector<FoliageExclusionShape> exclusionShapes(const Scene& scene)
{
    std::vector<FoliageExclusionShape> out;
    scene.forEach<FoliageExclusion>([&](FoliageExclusion& e) {
        if (!e.isActive() || !e.foliage || PlacementGhost::is(e.gameObject())) return;
        out.push_back(e.shape());
    });
    return out;
}

// The area where two exclusion lists differ (x0, z0, x1, z1), padded; empty (x0 > x1) if they're the same.
glm::vec4 changedArea(const std::vector<FoliageExclusionShape>& a, const std::vector<FoliageExclusionShape>& b, float pad)
{
    glm::vec4 area(1e30f, 1e30f, -1e30f, -1e30f);
    auto add = [&](const std::vector<FoliageExclusionShape>& from, const std::vector<FoliageExclusionShape>& other) {
        for (const auto& e : from) {
            if (std::find(other.begin(), other.end(), e) != other.end()) continue;
            const glm::vec4 bb = e.bounds();
            area = {std::min(area.x, bb.x - pad), std::min(area.y, bb.y - pad), std::max(area.z, bb.z + pad), std::max(area.w, bb.w + pad)};
        }
    };
    add(a, b);
    add(b, a);
    return area;
}
} // namespace

namespace {
// A circle / box / corridor around `c`'s object (FoliageExclusion, FoliageArea).
FoliageExclusionShape objectShape(const Component& c, bool box, bool spline, float width, float radius, glm::vec2 size, glm::vec2 offset)
{
    FoliageExclusionShape e;
    if (spline)
        if (Spline* s = c.gameObject().getComponent<Spline>()) {
            e.path = s->path();
            e.halfWidth = std::max(width, 0.0f) * 0.5f;
            return e;
        }
    const Transform& t = c.transform();
    const glm::vec3 p = t.transformPoint(glm::vec3(offset.x, 0.0f, offset.y));
    e.center = {p.x, p.z};
    e.radius = radius;
    e.box = box;
    const glm::vec3 right = t.rotation() * glm::vec3(1, 0, 0);
    e.yaw = std::atan2(-right.z, right.x);
    const glm::vec3 sc = t.localScale();
    e.halfExtents = size * 0.5f * glm::vec2(std::abs(sc.x), std::abs(sc.z));
    return e;
}
} // namespace

FoliageExclusionShape FoliageArea::shape() const
{
    return objectShape(*this, box, spline, width, radius, size, offset);
}

FoliageExclusionShape FoliageExclusion::shape() const
{
    if (spline && gameObject().getComponent<Spline>()) {
        FoliageExclusionShape e = objectShape(*this, false, true, width, radius, size, offset);
        if (tracks)
            if (const auto* road = dynamic_cast<const TerrainSpline*>(&gameObject()); road && road->tracks > 0) {
                e.lanes = std::min(road->tracks, 8);
                e.laneSpacing = std::max(road->trackSpacing, 0.0f);
                e.halfWidth = std::max(road->trackWidth, 0.0f) * 0.5f;
                e.edgeNoise = std::max(road->trackEdgeNoise, 0.0f);
                e.edgeSeed = uint32_t(road->trackSeed);
            }
        return e;
    }
    return objectShape(*this, box, false, width, radius, size, offset);
}

// "a:1, b:2" -> {{"a", 1}, {"b", 2}}; a bare name means 1.
std::vector<std::pair<std::string, float>> parseNameValues(const std::string& spec)
{
    std::vector<std::pair<std::string, float>> out;
    for (const std::string& item : str::split(spec, ',')) {
        const size_t colon = item.rfind(':');
        float value = 1.0f;
        std::string name = item;
        if (colon != std::string::npos) {
            name = str::trim(std::string_view(item).substr(0, colon));
            try {
                value = std::stof(item.substr(colon + 1));
            } catch (const std::exception&) {
                value = 1.0f;
            }
        }
        out.push_back({name, value});
    }
    return out;
}

void MeshLibrary::add(const std::string& name, Builder builder)
{
    library()[name] = {std::move(builder), {}};
}

std::shared_ptr<const FoliageMeshes> MeshLibrary::get(Renderer& renderer, const std::string& name)
{
    auto it = library().find(name);
    if (it == library().end()) return nullptr;
    if (it->second.built) return it->second.built;
    // The built meshes live in a static table: drop them at Engine shutdown,
    // before the renderer goes (hooked once per Engine, when the first is built).
    static bool releaseHooked = false;
    if (!releaseHooked && Engine::exists()) {
        releaseHooked = true;
        Engine::get().atShutdown([] {
            releaseMeshes();
            releaseHooked = false;
        });
    }
    auto meshes = std::make_shared<const FoliageMeshes>(it->second.builder(renderer));
    it->second.built = meshes;
    return meshes;
}

void MeshLibrary::releaseMeshes()
{
    for (auto& [name, e] : library()) e.built.reset();
}

std::vector<std::string> MeshLibrary::names()
{
    std::vector<std::string> out;
    for (const auto& [name, e] : library()) out.push_back(name);
    return out;
}

std::vector<std::pair<int, float>> parseBiomeWeights(const std::string& spec, const TerrainData& terrain,
                                                     const std::string& owner)
{
    std::vector<std::pair<int, float>> out;
    for (const auto& [name, value] : parseNameValues(spec)) {
        int index = name == "*" ? -1 : terrain.biomeIndex(name);
        if (index < 0 && name != "*") {
            // A sub-biome's name: its weight (index -2 - sub-biome).
            const int sub = terrain.subBiomeIndex(name);
            if (sub < 0) {
                log::warnOnce(owner + ": the terrain has no biome or sub-biome '" + name + "'");
                continue;
            }
            index = -2 - sub;
        }
        out.push_back({index, value});
    }
    return out;
}

float biomeDensity(const std::vector<std::pair<int, float>>& weights, const TerrainData& terrain, glm::vec2 p)
{
    if (weights.empty()) return 1.0f;
    float d = 0.0f;
    for (const auto& [biome, k] : weights)
        d += biome == -1 ? k : biome < -1 ? k * terrain.subBiomeWeight(-2 - biome, p.x, p.y) : k * terrain.biomeWeight(biome, p.x, p.y);
    return std::clamp(d, 0.0f, 1.0f);
}

// -----------------------------------------------------------------------------
// FoliageType
// -----------------------------------------------------------------------------

FoliageType::FoliageType()
{
    // Scene-file defaults (they differ from FoliageLayer's code defaults:
    // finite bounds keep the JSON tidy, and props are usually sparser).
    spacing = 6.0f;
    minHeight = -1e6f;
    maxHeight = 1e6f;
    shadowDistance = 1e6f;
}

std::string FoliageType::meshKey() const
{
    std::ostringstream key;
    key << mesh << '|' << library << '|' << int(lodMode) << '|' << lodThresholds.x << ',' << lodThresholds.y << ','
        << lodThresholds.z << '|' << autoLods << '|' << impostor << '|' << meshLevels << '|' << int(collision) << '|' << colliderSize.x << ','
        << colliderSize.y << ',' << colliderSize.z << '|' << colliderUserValue << '|' << states;
    return key.str();
}

std::shared_ptr<const FoliageMeshes> FoliageType::meshes(Renderer& r)
{
    std::string key = meshKey();
    if (key == m_meshKey) {
        applyWind();
        return m_meshes;
    }
    m_meshKey = std::move(key);
    m_windApplied = glm::vec3(-1.0f); // new materials
    const std::string owner = "FoliageType '" + gameObject().name() + "'";
    m_meshes = buildMeshes(r, mesh, library, owner);
    // Extra states: "Name = library name or glTF path(s)"; a spec with a '.' is a file.
    m_stateMeshes.clear();
    for (const std::string& entry : str::split(states, ';')) {
        const size_t eq = entry.find('=');
        const std::string name = str::trim(std::string_view(entry).substr(0, eq));
        const std::string spec = eq == std::string::npos ? std::string() : str::trim(std::string_view(entry).substr(eq + 1));
        std::shared_ptr<const FoliageMeshes> sm;
        if (!spec.empty()) {
            const bool file = spec.find('.') != std::string::npos;
            sm = buildMeshes(r, file ? spec : std::string(), file ? std::string() : spec, owner + " state '" + name + "'");
            if (!sm) log::warnOnce(owner + ": state '" + name + "' has no meshes (" + spec + ")");
        }
        m_stateMeshes.push_back({name, sm ? sm : std::make_shared<FoliageMeshes>()});
    }
    applyWind();
    return m_meshes;
}

void FoliageType::applyWind()
{
    const glm::vec3 wind(std::max(0.0f, windSway), std::max(0.0f, windFlutter), std::max(0.0f, windBranch));
    if (!m_meshes || wind == m_windApplied) return;
    m_windApplied = wind;
    for (const std::vector<InstanceLod>& chain : m_meshes->variants) {
        if (chain.empty() || !chain.front().mesh) continue;
        // The sway is given at the model's top (setWind's height).
        const float top = std::max(chain.front().mesh->bounds().max.y, 0.1f);
        for (const InstanceLod& lod : chain)
            for (const std::shared_ptr<Material>& m : lod.materials)
                if (auto* sm = dynamic_cast<StandardMaterial*>(m.get())) sm->setWind(wind.x, wind.y, top).setWindBranch(wind.z);
    }
}

std::shared_ptr<const FoliageMeshes> FoliageType::buildMeshes(Renderer& r, const std::string& meshPath, const std::string& libraryName,
                                                              const std::string& owner)
{
    auto out = std::make_shared<FoliageMeshes>();
    std::vector<MeshData> hulls; // per variant, for ConvexHull
    if (!libraryName.empty() && meshPath.empty()) {
        auto lib = MeshLibrary::get(r, libraryName);
        if (!lib) {
            log::warnOnce(owner + ": no MeshLibrary entry '" + libraryName + "'");
            return nullptr;
        }
        *out = *lib;
    } else if (!meshPath.empty()) {
        LodModel model;
        try {
            model = loadLodModel(assets(), meshPath);
        } catch (const std::exception& e) {
            log::warnOnce(owner + ": " + e.what());
            return nullptr;
        }
        auto threshold = [&](size_t level) {
            InstanceLod l;
            const float v = level < 3 ? lodThresholds[int(level)] : 0.0f;
            if (lodMode == LodMode::ScreenSize) l.screenSize = std::max(v, 1e-4f);
            else l.maxDistance = v > 0.0f ? v : FLT_MAX;
            return l;
        };
        std::vector<MeshData> authoredColliders;
        size_t levelCount = 0; // of the first variant (log)
        for (LodVariant& v : model.variants) {
            // Missing materials (untextured exports): plain white.
            for (LodGeometry& g : v.levels)
                for (auto& m : g.materials)
                    if (!m) m = r.createStandardMaterial();
            hulls.push_back(v.levels.front().data);
            LodChainDesc c;
            c.name = v.name;
            // Levels and impostors the model's cooking generated (its .model
            // settings) come first; this component's autoLods / impostor only
            // fill in for models cooked without them (generated at load).
            const bool cookedLevels = v.cooked && !v.cooked->generated.empty();
            if (cookedLevels) {
                for (const ModelLodLevelData& g : v.cooked->generated)
                    v.levels.push_back({g.data, g.submeshes, v.levels.front().materials});
            } else if (v.levels.size() == 1 && autoLods > 0 && v.levels[0].submeshes.size() == 1) {
                for (int k = 1; k <= std::min(autoLods, 2); ++k)
                    c.simplify.push_back({.ratio = std::pow(0.35f, float(k)), .maxError = 0.08f * float(k)});
            }
            c.cookedImpostor = v.cooked && v.cooked->impostor.valid() ? &v.cooked->impostor : nullptr;
            if (impostor && !c.cookedImpostor)
                log::infoOnce(owner + ": the impostor of " + meshPath + " is baked at load: add {\"impostor\": true} to " + meshPath +
                              ".model to cook it");
            if (levelCount == 0) levelCount = v.levels.size() + c.simplify.size();
            c.levels = std::move(v.levels);
            const bool withImpostor = impostor || c.cookedImpostor;
            c.maxLevels = withImpostor ? size_t(std::clamp(meshLevels, 1, 3)) : 4;
            c.impostor = impostor;
            const size_t meshCount = std::min(c.levels.size() + c.simplify.size(), c.maxLevels);
            for (size_t i = 0; i < 4; ++i) c.switches.push_back(threshold(i));
            // Mesh levels cut short (meshLevels): the impostor takes over the
            // last level's range, to the end (as after LOD2).
            if (withImpostor && meshCount == c.maxLevels) c.switches[meshCount] = threshold(3);
            std::vector<InstanceLod> chain = buildLodChain(r, std::move(c));
            out->variants.push_back(std::move(chain));
            if (!v.collider.vertices.empty()) authoredColliders.push_back(v.collider);
        }
        // Authored *_COL shapes: one per variant, or one shared.
        if (collision == Collision::Auto) {
            if (authoredColliders.size() == model.variants.size() || authoredColliders.size() == 1)
                for (const MeshData& c : authoredColliders) out->colliders.push_back(Collider::convexHull(c));
            else if (!authoredColliders.empty())
                log::warnOnce(owner + ": some variants have *_COL shapes and some don't: colliders ignored");
        }
        log::info("{}: {} variant(s) from {}, {} level(s){}, {} authored collider(s)", owner, model.variants.size(), meshPath,
                  levelCount, !model.cooked.empty() ? " (cooked LODs)" : impostor ? " + impostor" : "", authoredColliders.size());
    } else {
        return nullptr;
    }
    if (out->variants.empty()) return nullptr;

    const float radius = std::max(colliderSize.x, 0.01f), height = std::max(colliderSize.y, 0.01f);
    switch (collision) {
    case Collision::Auto:
        break;
    case Collision::None:
        out->colliders.clear();
        break;
    case Collision::Capsule:
        out->colliders = {Collider::capsule(std::max(height * 0.5f - radius, 0.01f), radius).offset({0.0f, height * 0.5f, 0.0f})};
        break;
    case Collision::Cylinder:
        out->colliders = {Collider::cylinder(height * 0.5f, radius).offset({0.0f, height * 0.5f, 0.0f})};
        break;
    case Collision::Sphere:
        out->colliders = {Collider::sphere(radius).offset({0.0f, radius, 0.0f})};
        break;
    case Collision::Box:
        out->colliders = {Collider::box(glm::max(colliderSize, glm::vec3(0.01f)) * 0.5f).offset({0.0f, height * 0.5f, 0.0f})};
        break;
    case Collision::ConvexHull:
        if (hulls.empty()) {
            log::warnOnce(owner + ": ConvexHull needs a glTF meshPath (libraryName meshes bring their own colliders)");
        } else {
            out->colliders.clear();
            for (const MeshData& h : hulls) out->colliders.push_back(Collider::convexHull(h));
        }
        break;
    }
    if (colliderUserValue != 0) out->colliderUserValue = uint32_t(colliderUserValue);
    return out;
}

// -----------------------------------------------------------------------------
// Foliage
// -----------------------------------------------------------------------------

Foliage::Foliage() : GameObject("Foliage")
{
    runInEditor = true;
}

Foliage::~Foliage()
{
    if (m_meshesDone) m_meshesDone->store(true); // (gone mid-load: don't hold the loading screen)
}

void Foliage::start()
{
    rebuild();
}

int Foliage::layerIndex(const std::string& name) const
{
    for (size_t i = 0; i < m_layerNames.size(); ++i)
        if (m_layerNames[i] == name) return int(i);
    return -1;
}

std::string Foliage::state() const
{
    std::string s = fieldsOf("Foliage", this);
    std::vector<FoliageType*> types;
    collect(const_cast<Foliage&>(*this), types);
    for (FoliageType* t : types) s += t->gameObject().name() + fieldsOf("FoliageType", t);
    return s;
}

void Foliage::update(float dt)
{
    VE_PROFILE("Foliage rules");
    m_sinceBuild += dt;
    m_sinceCheck += dt;
    if (m_buildingMeshes) { // (loading: the next layer's meshes, every frame)
        rebuild();
        return;
    }
    if (m_sinceBuild < 0.25f) return;
    // The editor is dragging something: re-place once it's let go (Engine::worldEditsHeld).
    if (engine().worldEditsHeld()) return;
    const Terrain* terrain = Terrain::find(scene());
    const Terrain* builtOn = m_terrain.get(scene());
    FoliageSystem* system = this->system();
    if (terrain != builtOn || (terrain && terrain->version() != m_terrainVersion)) {
        // Brush edits only: re-place around them instead of everything.
        glm::vec4 area{0.0f}; // filled by changedOnlyIn()
        if (!m_dirty && system && terrain == builtOn && terrain->changedOnlyIn(m_terrainVersion, area) && state() == m_state)
            refresh(area);
        else
            m_dirty = true;
    }
    // Serializing every field and scanning the scene is too costly for every
    // frame: edits are picked up within a quarter second (code can markDirty()).
    const bool check = m_sinceCheck >= 0.25f;
    if (check) m_sinceCheck = 0.0f;
    if (check && !m_dirty && state() != m_state) m_dirty = true;
    if (m_dirty) {
        rebuild();
        system = this->system();
    } else if (system && check) {
        // An exclusion appeared, moved or went (a building): re-place only around it.
        auto shapes = exclusionShapes(scene());
        if (shapes != m_exclusions) {
            const glm::vec4 area = changedArea(shapes, m_exclusions, 1.0f);
            m_exclusions = shapes;
            if (area.x <= area.z) system->setExclusions(std::move(shapes), area);
        }
        applyAreasAndEdits(*system, false);
    }

    // The focus is looked up by name (it may be spawned or renamed later); the
    // system remembers its id and follows it every frame.
    if (system && check) system->setColliderFocus(colliderFocus.empty() ? nullptr : scene().find(colliderFocus));
}

void Foliage::applyEditsNow()
{
    if (FoliageSystem* sys = system()) applyAreasAndEdits(*sys, false);
}

void Foliage::applyAreasAndEdits(FoliageSystem& sys, bool force)
{
    auto layerOf = [&](const std::string& name) { return layerIndex(name); };
    // Rule-override areas: per-layer factors by name.
    std::vector<FoliageDensityArea> areas;
    scene().forEach<FoliageArea>([&](FoliageArea& a) {
        if (!a.isActive()) return;
        FoliageDensityArea d;
        d.shape = a.shape();
        d.falloff = std::max(a.falloff, 0.0f);
        for (const auto& [layer, factor] : parseNameValues(a.layers)) {
            const int i = layerOf(layer);
            if (i < 0) {
                log::warnOnce("FoliageArea '" + a.gameObject().name() + "': no layer '" + layer + "'");
                continue;
            }
            if (d.factors.size() <= size_t(i)) d.factors.resize(size_t(i) + 1, 1.0f);
            d.factors[size_t(i)] = factor;
        }
        if (!d.factors.empty()) areas.push_back(std::move(d));
    });
    if (force || areas != m_areas) {
        // Where they differ (bounds + falloff), placed again.
        glm::vec4 area(1e30f, 1e30f, -1e30f, -1e30f);
        auto add = [&](const std::vector<FoliageDensityArea>& from, const std::vector<FoliageDensityArea>& other) {
            for (const auto& a : from) {
                if (std::find(other.begin(), other.end(), a) != other.end()) continue;
                const glm::vec4 b = a.shape.bounds();
                const float pad = a.falloff + 1.0f;
                area = {std::min(area.x, b.x - pad), std::min(area.y, b.y - pad), std::max(area.z, b.z + pad), std::max(area.w, b.w + pad)};
            }
        };
        add(areas, m_areas);
        add(m_areas, areas);
        m_areas = areas;
        sys.setAreas(std::move(areas), area);
    }

    // Hand edits: the scene's FoliageEdits, by layer name.
    std::vector<const FoliageEdits*> all;
    scene().forEach<FoliageEdits>([&](FoliageEdits& e) {
        if (e.isActive()) all.push_back(&e);
    });
    // Compared as they are, four times a second: thousands of plants placed by hand are too many to serialize for it.
    const bool same = std::equal(all.begin(), all.end(), m_edits.begin(), m_edits.end(),
                                 [](const FoliageEdits* e, const Edits& was) { return e->removed == was.removed && e->added == was.added; });
    if (!force && same) return;
    m_edits.clear();
    for (const FoliageEdits* e : all) m_edits.push_back({e->removed, e->added});
    std::vector<uint64_t> removed;
    std::vector<FoliageAddition> added;
    for (const FoliageEdits* e : all) {
        for (const std::string& key : e->removed) {
            const size_t at = key.rfind('@'), comma = key.rfind(',');
            if (at == std::string::npos || comma == std::string::npos || comma < at) continue;
            const int layer = layerOf(key.substr(0, at));
            if (layer < 0) continue;
            try {
                const int gx = std::stoi(key.substr(at + 1, comma - at - 1)), gz = std::stoi(key.substr(comma + 1));
                removed.push_back(FoliageInstanceId{uint32_t(layer), gx, gz}.packed());
            } catch (const std::exception&) {
                log::warnOnce("FoliageEdits: can't read '" + key + "'");
            }
        }
        for (const FoliageEdits::Added& a : e->added) {
            const int layer = layerOf(a.layer);
            if (layer < 0) continue;
            added.push_back({uint32_t(layer), a.position, a.yaw, std::max(a.scale, 0.001f), uint32_t(std::max(a.variant, 0))});
        }
    }
    sys.setEdits(std::move(removed), std::move(added));
}

bool Foliage::buildNextMeshes()
{
    std::vector<FoliageType*> types;
    collect(*this, types);
    for (FoliageType* t : types) {
        if (t->meshesBuilt()) continue;
        t->meshes(renderer()); // LOD chains, impostor bakes: up to a few hundred ms each
        return true;
    }
    return false;
}

void Foliage::rebuild()
{
    // Behind a loading screen: build the layers' meshes one per frame (each
    // frame redraws the screen), then place everything.
    if (engine().loading() && buildNextMeshes()) {
        m_dirty = true;
        if (!m_buildingMeshes) {
            m_buildingMeshes = true;
            m_meshesDone = std::make_shared<std::atomic<bool>>(false);
            engine().addLoadTask("Building vegetation", [done = m_meshesDone] { return done->load() ? 1.0f : 0.0f; });
        }
        return;
    }
    if (m_buildingMeshes) {
        m_buildingMeshes = false;
        m_meshesDone->store(true);
    }
    m_dirty = false;
    m_sinceBuild = 0.0f;
    m_state = state();
    // Instance states (chopped trees, picked bushes) outlive the rebuild,
    // unless a save game handed us its own (loadState before the first build).
    if (FoliageSystem* old = system()) {
        if (!m_hasPendingOverrides) {
            m_pendingOverrides = old->overrides();
            m_hasPendingOverrides = !m_pendingOverrides.empty();
        }
        // Its instance groups go now, not at the end of the frame: the new
        // system's layers need the room.
        old->releaseInstances();
        old->destroy();
    }
    m_system.reset();
    m_layerNames.clear();

    Terrain* terrain = Terrain::find(scene());
    m_terrain = terrain;
    if (!terrain) return;
    m_terrainVersion = terrain->version();
    auto td = terrain->data();

    std::vector<FoliageType*> types;
    collect(*this, types);
    if (types.empty()) return;

    m_densities.clear();
    m_layerHashes.clear();
    m_usesMaps = std::any_of(types.begin(), types.end(), [](const FoliageType* t) { return !t->environment.empty(); });
    const auto maps = m_usesMaps ? terrain->maps() : nullptr;
    const FoliageWorld world = makeWorld(td);
    FoliageSettings settings;
    settings.cellSize = std::max(cellSize, 4.0f);
    settings.instancesPerFrame = uint32_t(std::max(instancesPerFrame, 1));
    settings.bodiesPerFrame = uint32_t(std::max(bodiesPerFrame, 1));

    auto& sys = scene().spawn<FoliageSystem>(world, settings);
    sys.setName(name() + " (system)");
    sys.hideInHierarchy = true;
    sys.runInEditor = true;
    sys.setParent(this, true);
    m_system = &sys;
    ++m_systemBuilds;
    m_exclusions = exclusionShapes(scene());
    for (const FoliageExclusionShape& e : m_exclusions) sys.addExclusion(e);

    const std::string self = "Foliage '" + name() + "'";
    for (FoliageType* t : types) {
        const std::string layerName = t->gameObject().name();
        auto meshes = t->meshes(renderer());
        if (!meshes) {
            if (t->mesh.empty() && t->library.empty()) log::warnOnce(self + ": layer '" + layerName + "' has no mesh or library");
            continue;
        }
        FoliageLayer l;
        l.name = layerName;
        l.variants = meshes->variants;
        l.colliders = meshes->colliders;
        l.colliderUserValue = meshes->colliderUserValue;
        l.colliderSurface = t->colliderSurface;
        for (const auto& [stateName, sm] : t->stateMeshes()) l.states.push_back({stateName, sm->variants, sm->colliders});
        l.promoteDistance = t->promoteDistance;
        if (!t->promoteType.empty()) {
            const std::string type = t->promoteType;
            l.promote = [type, self](Scene& s, const FoliageInstanceInfo&) -> GameObject* {
                const TypeInfo* info = TypeRegistry::get().find(type);
                if (!info || !info->spawn) {
                    log::warnOnce(self + ": promoteType '" + type + "' isn't a registered GameObject type");
                    return &s.spawn(type);
                }
                return info->spawn(s);
            };
        }
        static_cast<FoliageRules&>(l) = *t; // the shared placement / streaming fields
        l.spacing = std::max(l.spacing, 0.1f);
        l.maxScale = std::max(l.maxScale, l.minScale);
        if (l.seed == 0) l.seed = nameSeed(layerName);
        std::string envError;
        LayerDensity density{parseBiomeWeights(t->biomes, *td, "FoliageType '" + layerName + "'"), t->biomeThreshold, layerName,
                             TerrainMapRule::parse(t->environment, &envError)};
        if (!envError.empty()) log::warnOnce(self + ": layer '" + layerName + "' environment: " + envError);
        if (!maps && !density.environment.empty()) log::warnOnce(self + ": layer '" + layerName + kNoMaps);
        l.density = makeDensity(td, maps, density);
        for (const auto& [other, radius] : parseNameValues(t->avoid)) {
            const int index = layerIndex(other);
            if (index < 0) log::warnOnce(self + ": layer '" + layerName + "' avoids '" + other + "', which isn't an earlier layer");
            else l.avoid.push_back({uint32_t(index), radius});
        }
        // What placement depends on (cooked cells): the placement fields, the
        // name (the default seed) and how many variants there are.
        Json fields = Json::parse(fieldsOf("FoliageType", t), nullptr, false);
        if (fields.is_object())
            for (const char* k : {"mesh", "library", "lodThresholds", "autoLods", "impostor", "meshLevels", "lodMode", "lodDistances", "collision",
                                  "colliderSize", "colliderUserValue", "colliderSurface", "viewDistance", "shadowDistance", "castShadows",
                                  "colliderDistance", "maxInstances", "farDistance", "farMaxInstances", "states", "promoteDistance", "promoteType"})
                fields.erase(k);
        const std::string placement = layerName + "|" + std::to_string(l.seed) + "|" + std::to_string(l.variants.size()) + "|" + fields.dump();
        const uint64_t layerHash = terrain_cook::hashBytes(placement.data(), placement.size());
        try {
            sys.addLayer(std::move(l));
            m_layerNames.push_back(layerName);
            m_densities.push_back(density);
            m_layerHashes.push_back(layerHash);
        } catch (const std::exception& e) {
            log::warnOnce(self + ": " + e.what());
        }
    }

    applyAreasAndEdits(sys, true);
    sys.setCooking(makeCooking(td));
    GameObject* focus = colliderFocus.empty() ? nullptr : scene().find(colliderFocus);
    sys.setColliderFocus(focus);
    if (preload && !m_built) {
        if (engine().loading()) {
            // Behind a loading screen: the workers fill the cells over the
            // next frames instead of blocking the main thread.
            const uint64_t id = sys.id();
            Scene* s = &scene();
            engine().addLoadTask("Placing vegetation", [s, id] {
                auto* f = dynamic_cast<FoliageSystem*>(s->findById(id));
                return f ? f->streamProgress() : 1.0f;
            });
        } else {
            glm::vec3 viewer(0.0f);
            if (Camera* cam = scene().mainCamera()) viewer = cam->transform().position();
            if (focus) viewer = focus->transform().position();
            sys.preload(viewer);
        }
    }
    m_built = true;
    if (m_hasPendingOverrides) {
        sys.setOverrides(m_pendingOverrides);
        m_hasPendingOverrides = false;
    }
}

void Foliage::saveState(Json& out) const
{
    Json list = Json::array();
    const FoliageSystem* sys = system();
    auto overrides = sys ? sys->overrides() : m_pendingOverrides;
    std::sort(overrides.begin(), overrides.end()); // (stable output: replication sends differences)
    for (const auto& [id, state] : overrides) list.push_back({id, state});
    out["overrides"] = std::move(list);
}

uint64_t Foliage::saveRevision() const
{
    // (+ a count of rebuilds: a new system starts its own count again)
    const FoliageSystem* sys = system();
    return (sys ? sys->overrideRevision() : 0) + (uint64_t(m_systemBuilds) << 40) + 1;
}

void Foliage::loadState(const Json& in)
{
    std::vector<std::pair<uint64_t, uint32_t>> overrides;
    for (const Json& e : in.value("overrides", Json::array()))
        if (e.is_array() && e.size() == 2) overrides.push_back({e[0].get<uint64_t>(), e[1].get<uint32_t>()});
    if (FoliageSystem* sys = system()) {
        sys->setOverrides(overrides);
    } else {
        m_pendingOverrides = std::move(overrides); // applied when the system is built
        m_hasPendingOverrides = true;
    }
}

FoliageWorld Foliage::makeWorld(const std::shared_ptr<const TerrainData>& td) const
{
    FoliageWorld world;
    const glm::vec2 lo = td->origin, hi = td->origin + glm::vec2(float(td->res - 1) * td->cellSize);
    world.boundsMin = lo + edgeMargin;
    world.boundsMax = glm::max(hi - edgeMargin, world.boundsMin + 1.0f);
    world.height = [td](glm::vec2 p) { return td->height(p.x, p.y); };
    world.normal = [td](glm::vec2 p) { return td->normal(p.x, p.y); };
    return world;
}

std::function<float(const FoliageSample&)> Foliage::makeDensity(const std::shared_ptr<const TerrainData>& td,
                                                                const std::shared_ptr<const TerrainMaps>& maps, const LayerDensity& d)
{
    const bool env = maps && !d.environment.empty();
    if (d.weights.empty() && d.threshold <= 0.0f && !td->hasVegetationFactors() && !env) return {};
    return [td, maps = env ? maps : nullptr, weights = d.weights, threshold = d.threshold, layer = d.layer,
            rules = d.environment](const FoliageSample& s) {
        const float v = biomeDensity(weights, *td, s.position);
        // Sub-biomes (powerline corridors...) scale what the biome rules allow.
        float density = (threshold > 0.0f ? (v >= threshold ? 1.0f : 0.0f) : v) * td->foliageFactor(layer, s.position);
        // Environmental maps (moisture, shade...), only where there's anything left to thin.
        if (maps)
            for (const TerrainMapRule& r : rules) {
                if (density <= 0.0f) break;
                density *= r.factor(maps->value(r.map, s.position));
            }
        return density;
    };
}

void Foliage::refresh(glm::vec4 area)
{
    const Terrain* terrain = m_terrain.get(scene());
    FoliageSystem* sys = system();
    if (!terrain || !sys) { // deleted since the check: rebuild instead
        m_dirty = true;
        return;
    }
    m_terrainVersion = terrain->version();
    auto td = terrain->data();
    const auto maps = m_usesMaps ? terrain->maps() : nullptr;
    std::vector<std::function<float(const FoliageSample&)>> densities;
    for (const LayerDensity& d : m_densities) densities.push_back(makeDensity(td, maps, d));
    sys->refresh(makeWorld(td), densities, area);
    sys->setCooking(makeCooking(td));
}

FoliageCooking Foliage::makeCooking(const std::shared_ptr<const TerrainData>& td) const
{
    FoliageCooking c;
    const std::filesystem::path terrainFolder = td->cookFolder();
    if (terrainFolder.empty()) return c; // (the terrain isn't cooked: neither is what grows on it)
    // A folder per Foliage object, named by its place in the scene (ids of
    // objects BiomeVegetation spawns change every run; names don't).
    std::string path;
    for (const Transform* t = &transform(); t; t = t->parent()) path = t->gameObject().name() + "/" + path;
    char name[32];
    std::snprintf(name, sizeof(name), "foliage-%016llx", static_cast<unsigned long long>(terrain_cook::hashBytes(path.data(), path.size())));
    const std::filesystem::path folder = terrainFolder / name;
    if (!m_cellCache || m_cellCache->folder() != folder) m_cellCache = std::make_shared<FoliageCellCache>(folder);
    const auto& opt = engine().assets().cooking();
    c.cache = m_cellCache;
    c.layerHashes = m_layerHashes;
    if (m_usesMaps) {
        // The maps' stamps too: a layer reads them (they come from the whole world: water upstream).
        const Terrain* terrain = m_terrain.get(scene());
        auto maps = terrain ? terrain->maps() : nullptr;
        c.groundStamp = [td, maps](glm::vec4 area) {
            const uint64_t ground = td->areaStamp(area), env = maps ? maps->areaStamp(area) : 0;
            return ground == 0 || env == 0 ? uint64_t(0) : terrain_cook::hashBytes(&env, sizeof(env), ground);
        };
    } else {
        c.groundStamp = [td](glm::vec4 area) { return td->areaStamp(area); };
    }
    c.read = opt.useCooked;
    c.background = opt.cookOnDemand;
    return c;
}

// -----------------------------------------------------------------------------
// GrassLayer
// -----------------------------------------------------------------------------

GrassLayer::GrassLayer() : GameObject("Grass")
{
    runInEditor = true;
}

GrassLayer::~GrassLayer()
{
    removePass();
}

void GrassLayer::start()
{
    rebuild();
}

void GrassLayer::onDestroy()
{
    removePass();
}

void GrassLayer::removePass()
{
    if (m_pass) renderer().graph().removePass(m_passName);
    m_pass = nullptr;
}

std::string GrassLayer::state() const
{
    // What needs new textures / meshes / shaders (the rest is applied live).
    std::ostringstream s;
    s << mesh << '|' << lodDistances.x << ',' << lodDistances.y << ',' << lodDistances.z << '|' << texture << '|' << cards
      << '|' << bladesPerClump << '|' << bladeSegments << '|' << bladeCurve << '|' << clumpRadius << '|' << fragmentShader << '|' << biomes << '|' << tintBiomes << '|' << biomeThreshold
      << '|' << minGroundHeight << '|' << maxGroundHeight << '|' << maxSlope << '|' << inWater << ',' << minWaterDepth << ','
      << maxWaterDepth << '|' << patchFrequency << '|'
      << patchContrast << '|' << patchOffset << '|' << colorFrequency << '|' << heightFrequency << '|' << heightVariation
      << '|' << seed << '|' << maskResolution << '|' << castShadows << '|' << activeInHierarchy();
    return s.str();
}

void GrassLayer::update(float dt)
{
    VE_PROFILE("Grass layers");
    m_sinceBuild += dt;
    m_sinceCheck += dt;
    if (m_sinceBuild >= 0.25f && !engine().worldEditsHeld()) { // (an editor drag: re-bake once it's let go)
        const Terrain* terrain = Terrain::find(scene());
        const Terrain* builtOn = m_terrain.get(scene());
        if (terrain != builtOn || (terrain && terrain->version() != m_terrainVersion)) {
            // Brush edits only: re-bake the grass textures in the background, keep the pass.
            glm::vec4 area{0.0f}; // filled by changedOnlyIn()
            if (!m_dirty && m_pass && terrain == builtOn && terrain->changedOnlyIn(m_terrainVersion, area) && state() == m_state) {
                m_terrainVersion = terrain->version();
                auto td = terrain->data();
                m_exclusions = exclusions();
                m_pass->refresh([td](glm::vec2 p) { return td->height(p.x, p.y); }, makeMask(td, m_exclusions), makeDetail(m_exclusions));
            } else {
                m_dirty = true;
            }
        }
        // Serializing the settings and scanning the scene is too costly for
        // every frame: edits are picked up within a quarter second.
        const bool check = m_sinceCheck >= 0.25f;
        if (check) m_sinceCheck = 0.0f;
        if (check && !m_dirty && state() != m_state) m_dirty = true;
        if (m_dirty) {
            rebuild();
        } else if (m_pass && builtOn && check) {
            // Exclusions changed (a building placed / removed): re-bake in the background, keep the pass.
            auto current = exclusions();
            if (current != m_exclusions) {
                m_exclusions = std::move(current);
                auto td = builtOn->data();
                m_pass->refresh([td](glm::vec2 p) { return td->height(p.x, p.y); }, makeMask(td, m_exclusions), makeDetail(m_exclusions));
                m_sinceBuild = 0.0f;
            }
        }
    }
    if (!m_pass) return;
    updateCooking(dt);
    // Live parameters.
    GrassDesc& d = m_pass->desc();
    d.colorA = colorA;
    d.colorB = colorB;
    d.tintColor = tintColor;
    d.alphaCutoff = alphaCutoff;
    d.minHeight = minHeight;
    d.maxHeight = std::max(maxHeight, minHeight);
    d.bladeWidth = bladeWidth;
    d.maxTilt = maxTilt;
    d.sway = sway;
    d.spacing = std::max(spacing, 0.05f);
    d.radius = radius;
    d.fadeStart = fadeStart;
    d.farDensity = farDensity;
    d.shadowDistance = shadowDistance;
    d.shadowLod = shadowLod;
    d.selfShade = selfShade;
    d.backlight = backlight;
    d.bladeLight = bladeLight;
    d.lodBlend = lodBlend;
}

void GrassLayer::updateCooking(float dt)
{
    m_sinceCook += dt;
    if (m_sinceCook < 1.0f) return;
    m_sinceCook = 0.0f;
    const auto cook = m_maskCook;
    const auto& opt = engine().assets().cooking();
    if (!cook || !opt.cookOnDemand || engine().worldEditsHeld()) return;
    if (m_cookJob.valid() && !m_cookJob.done()) return;
    // A big world being edited (sector files): only the sectors around the camera.
    const WorldCookScope scope = WorldStreamer::cookScope(scene());
    if (m_cookFor != cook || scope.limited || m_cookScoped) {
        // A new mask (rebuilt, re-baked): every sector, nearest the camera first; the job skips current ones.
        m_cookFor = cook;
        m_cookScoped = scope.limited;
        m_cookOrder.clear();
        const Terrain* terrain = m_terrain.get(scene());
        if (!terrain) return;
        const auto td = terrain->data();
        const glm::ivec2 n = td->sectorCount();
        for (int z = 0; z < n.y; ++z)
            for (int x = 0; x < n.x; ++x)
                if (scope.contains(td->sectorBounds(x, z))) m_cookOrder.push_back({x, z});
        glm::vec3 eye = transform().position();
        if (Camera* cam = scene().mainCamera()) eye = cam->transform().position();
        auto dist = [&](glm::ivec2 s) {
            const glm::vec4 b = td->sectorBounds(s.x, s.y);
            return glm::length(glm::vec2(b.x + b.z, b.y + b.w) * 0.5f - glm::vec2(eye.x, eye.z));
        };
        std::sort(m_cookOrder.begin(), m_cookOrder.end(), [&](glm::ivec2 a, glm::ivec2 b) { return dist(a) < dist(b); });
        m_cookNext = std::make_shared<std::atomic<size_t>>(0);
    }
    if (!m_cookNext || m_cookNext->load() >= m_cookOrder.size()) return;
    // About 50 ms of work per job; it owns what it reads (the mask, the order).
    m_cookJob = jobs::submit(
        [cook, order = m_cookOrder, next = m_cookNext](const std::atomic<bool>& cancelled) {
            const auto t0 = std::chrono::steady_clock::now();
            while (!cancelled && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(50)) {
                const size_t i = next->fetch_add(1);
                if (i >= order.size()) return;
                if (cook->sectorCurrent(order[i].x, order[i].y)) continue;
                std::string error;
                if (!cook->cookSector(order[i].x, order[i].y, &error)) log::warnOnce("GrassLayer: can't write a cooked sector: " + error);
            }
        },
        jobs::Lane::Background);
}

int GrassLayer::cookSectors(bool force, std::string* error)
{
    if (m_dirty || !m_maskCook) rebuild();
    const auto cook = m_maskCook;
    const Terrain* terrain = m_terrain.get(scene());
    if (!cook || !terrain) {
        if (error) *error = "the mask can't be cooked (no terrain cook folder, or the texel size doesn't divide 256 m)";
        return -1;
    }
    const glm::ivec2 n = terrain->data()->sectorCount();
    std::vector<glm::ivec2> todo;
    for (int z = 0; z < n.y; ++z)
        for (int x = 0; x < n.x; ++x)
            if (force || !cook->sectorCurrent(x, z)) todo.push_back({x, z});
    std::atomic<bool> failed{false};
    std::mutex errorLock;
    jobs::parallelFor(todo.size(), [&](size_t i) {
        std::string e;
        if (!cook->cookSector(todo[i].x, todo[i].y, &e)) {
            failed = true;
            std::lock_guard lock(errorLock);
            if (error) *error = e;
        }
    });
    return failed ? -1 : int(todo.size());
}

std::vector<GrassLayer::Exclusion> GrassLayer::exclusions() const
{
    // Like exclusionShapes() for grass, plus each one's falloff (fades the grass).
    std::vector<Exclusion> out;
    scene().forEach<FoliageExclusion>([&](FoliageExclusion& e) {
        if (!e.isActive() || !e.grass || PlacementGhost::is(e.gameObject())) return;
        out.push_back({e.shape(), std::max(e.falloff, 0.01f)});
    });
    return out;
}

std::function<glm::vec4(glm::vec2)> GrassLayer::maskFunction() const
{
    Terrain* terrain = Terrain::find(scene());
    return terrain ? makeMask(terrain->data(), exclusions()) : nullptr;
}

std::function<glm::vec4(glm::vec2)> GrassLayer::makeMask(const std::shared_ptr<const TerrainData>& td,
                                                         std::vector<Exclusion> exclusions) const
{
    const std::string self = "GrassLayer '" + name() + "'";
    auto weights = parseBiomeWeights(biomes, *td, self);
    // The tint's own rules (GrassDesc::tinted is set from the same test in rebuild()).
    const bool tinted = !tintBiomes.empty();
    const auto tintWeights = tinted ? parseBiomeWeights(tintBiomes, *td, self + " tintBiomes") : std::vector<std::pair<int, float>>{};
    std::string envError;
    const std::vector<TerrainMapRule> rules = TerrainMapRule::parse(environment, &envError);
    if (!envError.empty()) log::warnOnce(self + " environment: " + envError);
    std::shared_ptr<const TerrainMaps> maps;
    if (!rules.empty())
        if (const Terrain* terrain = Terrain::find(scene())) {
            maps = terrain->maps();
            if (!maps) log::warnOnce("GrassLayer '" + name() + kNoMaps);
        }
    const auto s = uint32_t(seed);
    // Copies of the settings (not `this`): windowed grass bakes on a worker
    // thread, which must not read a layer being edited or destroyed.
    struct Settings {
        float minGroundHeight, maxGroundHeight, biomeThreshold, maxSlope, patchFrequency, patchContrast, patchOffset,
            colorFrequency, heightFrequency, heightVariation, minWaterDepth, maxWaterDepth;
        bool inWater;
    };
    const Settings c{minGroundHeight, maxGroundHeight, biomeThreshold,  maxSlope,      patchFrequency, patchContrast, patchOffset,
                     colorFrequency,  heightFrequency, heightVariation, minWaterDepth, maxWaterDepth,  inWater};
    // Fine exclusions (wheel tracks) are narrower than a texel: they go into
    // w, as the fraction of the texel they clear (4 x 4 samples where one is
    // near); the detail texture draws them sharply near the camera.
    std::vector<Exclusion> fine;
    std::erase_if(exclusions, [&](const Exclusion& e) {
        if (e.shape.lanes <= 0) return false;
        fine.push_back(e);
        return true;
    });
    const float maskSize = float(td->res - 1) * td->cellSize;
    const float texelSize = maskSize / float(uint32_t(std::clamp(maskSize * maskResolution, 16.0f, 4096.0f))); // (as rebuild() sizes the mask)
    auto fineCleared = [fine, texelSize](glm::vec2 p) {
        float near = FLT_MAX;
        for (const Exclusion& e : fine) near = std::min(near, e.shape.distance(p) - e.falloff);
        if (near > texelSize * 0.75f) return 0.0f;
        float sum = 0.0f;
        for (int j = 0; j < 4; ++j)
            for (int i = 0; i < 4; ++i) {
                const glm::vec2 q = p + (glm::vec2(float(i), float(j)) - 1.5f) * 0.25f * texelSize;
                float keep = 1.0f;
                for (const Exclusion& e : fine) keep *= glm::smoothstep(0.0f, e.falloff, e.shape.distance(q));
                sum += 1.0f - keep;
            }
        return sum / 16.0f;
    };
    auto live = [=](glm::vec2 p) {
        const float h = td->height(p.x, p.y);
        if (h < c.minGroundHeight || h > c.maxGroundHeight) return glm::vec4(0.0f);
        float density = biomeDensity(weights, *td, p);
        if (c.biomeThreshold > 0.0f) density = density >= c.biomeThreshold ? 1.0f : 0.0f;
        if (c.maxSlope < 1.0f) density *= 1.0f - glm::smoothstep(c.maxSlope - 0.05f, c.maxSlope + 0.05f, 1.0f - td->normal(p.x, p.y).y);
        if (c.patchFrequency > 0.0f)
            density *= std::clamp(noise::fbm(p * c.patchFrequency, 2, 61 + s) * c.patchContrast - c.patchOffset, 0.0f, 1.0f);
        for (const Exclusion& e : exclusions) density *= glm::smoothstep(0.0f, e.falloff, e.shape.distance(p));
        if (c.inWater) {
            // Reeds, lilies: only in water within the depth range.
            const WaterSample w = td->waterAt(p, h);
            const float lo = c.minWaterDepth, hi = std::max(c.maxWaterDepth, lo);
            density *= w.wet ? glm::smoothstep(lo - 0.05f, lo + 0.05f, w.depth) * (1.0f - glm::smoothstep(hi - 0.05f, hi + 0.05f, w.depth)) : 0.0f;
        }
        const glm::vec2 sub = td->grassFactors(p, c.inWater); // sub-biomes: thinner / shorter grass; water clearing
        density *= sub.x;
        if (maps)
            for (const TerrainMapRule& r : rules) {
                if (density <= 0.0f) break;
                density *= r.factor(maps->value(r.map, p));
            }
        if (density <= 0.0f) return glm::vec4(0.0f);
        float colorMix = c.colorFrequency > 0.0f ? noise::fbm(p * c.colorFrequency, 3, 31 + s) : 0.5f;
        if (tinted) colorMix = grassColorMix(colorMix, tintWeights.empty() ? 0.0f : biomeDensity(tintWeights, *td, p)); // (no rule parsed: no tint)
        const float heightScale =
            c.heightFrequency > 0.0f ? glm::mix(1.0f - c.heightVariation, 1.0f, noise::fbm(p * c.heightFrequency, 2, 13 + s)) : 1.0f;
        return glm::vec4(density, colorMix, heightScale * sub.y, fine.empty() ? 0.0f : fineCleared(p));
    };
    // Cooked sectors (GrassCook.hpp): the same bytes, without evaluating the rules.
    m_maskCook.reset();
    const std::filesystem::path terrainFolder = td->cookFolder();
    const Terrain* terrain = Terrain::find(scene());
    if (!terrainFolder.empty() && terrain) {
        std::string path;
        for (const Transform* t = &transform(); t; t = t->parent()) path = t->gameObject().name() + "/" + path;
        char folderName[32];
        std::snprintf(folderName, sizeof(folderName), "grass-%016llx",
                      static_cast<unsigned long long>(terrain_cook::hashBytes(path.data(), path.size())));
        if (!m_grassCache || m_grassCache->folder() != terrainFolder / folderName)
            m_grassCache = std::make_shared<GrassCellCache>(terrainFolder / folderName);
        // The settings the mask reads (not the look or the drawing).
        Json fields = Json::parse(fieldsOf("GrassLayer", this), nullptr, false);
        Json kept = Json::object();
        for (const char* k : {"biomes", "tintBiomes", "biomeThreshold", "environment", "minGroundHeight", "maxGroundHeight", "maxSlope", "inWater",
                              "minWaterDepth", "maxWaterDepth", "patchFrequency",
                              "patchContrast", "patchOffset", "colorFrequency", "heightFrequency", "heightVariation", "seed", "maskResolution"})
            if (fields.is_object() && fields.contains(k)) kept[k] = fields[k];
        const std::string text = kept.dump();
        GrassMaskCook::Inputs in;
        in.cache = m_grassCache;
        in.terrain = td;
        in.maps = maps;
        in.layerHash = terrain_cook::hashBytes(text.data(), text.size());
        std::vector<Exclusion> all = exclusions;
        all.insert(all.end(), fine.begin(), fine.end());
        for (const Exclusion& e : all) {
            const glm::vec4 b = e.shape.bounds();
            const float f = std::max(e.falloff, 0.0f);
            const uint64_t eh = terrain_cook::hashBytes(&e.falloff, sizeof(float), e.shape.hash());
            in.exclusions.push_back({b + glm::vec4(-f, -f, f, f), eh});
        }
        in.origin = td->origin;
        in.texel = texelSize;
        in.live = live;
        in.read = engine().assets().cooking().useCooked;
        auto cook = std::make_shared<GrassMaskCook>(std::move(in));
        if (cook->usable()) {
            m_maskCook = cook;
            return [cook](glm::vec2 p) { return cook->mask(p); };
        }
    }
    return live;
}

std::function<void(glm::vec2, float, uint32_t, uint8_t*)> GrassLayer::makeDetail(const std::vector<Exclusion>& exclusions)
{
    std::vector<Exclusion> fine;
    for (const Exclusion& e : exclusions)
        if (e.shape.lanes > 0 && e.shape.path && !e.shape.path->empty()) fine.push_back(e);
    if (fine.empty()) return nullptr;
    return [fine](glm::vec2 lo, float texel, uint32_t res, uint8_t* out) {
        // Walk each track's lanes and mark the texels they could reach, then
        // evaluate only those (a road crossing the window: thousands, not the
        // window's hundreds of thousands).
        const glm::vec2 hi = lo + glm::vec2(float(res) * texel);
        std::vector<uint8_t> candidate(size_t(res) * res, 0);
        for (const Exclusion& e : fine) {
            const FoliageExclusionShape& sh = e.shape;
            const glm::vec4 b = sh.bounds();
            const float pad = e.falloff + texel;
            if (b.x - pad > hi.x || b.z + pad < lo.x || b.y - pad > hi.y || b.w + pad < lo.y) continue;
            const float reach = sh.halfWidth + std::abs(sh.edgeNoise) + e.falloff + texel;
            const float step = texel * 0.5f, len = sh.path->length();
            for (float d = 0.0f; d <= len; d += step) {
                const SplinePath::Sample s = sh.path->at(d);
                if (s.position.x < lo.x - 4.0f || s.position.x > hi.x + 4.0f || s.position.z < lo.y - 4.0f || s.position.z > hi.y + 4.0f) continue;
                glm::vec2 dir(s.tangent.x, s.tangent.z);
                dir = glm::length(dir) > 1e-4f ? glm::normalize(dir) : glm::vec2(1.0f, 0.0f);
                const glm::vec2 right(-dir.y, dir.x);
                for (int lane = 0; lane < sh.lanes; ++lane) {
                    const float centre = FoliageExclusionShape::laneOffset(lane, sh.lanes, sh.laneSpacing);
                    for (float a = -reach; a <= reach; a += step) {
                        const glm::vec2 q = (glm::vec2(s.position.x, s.position.z) + right * (centre + a) - lo) / texel;
                        const int x = int(std::floor(q.x)), z = int(std::floor(q.y));
                        if (x >= 0 && z >= 0 && x < int(res) && z < int(res)) candidate[size_t(z) * res + size_t(x)] = 1;
                    }
                }
            }
        }
        for (uint32_t z = 0; z < res; ++z)
            for (uint32_t x = 0; x < res; ++x) {
                if (!candidate[size_t(z) * res + x]) continue;
                const glm::vec2 p = lo + (glm::vec2(float(x), float(z)) + 0.5f) * texel;
                float keep = 1.0f;
                for (const Exclusion& e : fine) keep *= glm::smoothstep(0.0f, e.falloff, e.shape.distance(p));
                out[size_t(z) * res + x] = uint8_t(std::lround((1.0f - keep) * 255.0f));
            }
    };
}

void GrassLayer::rebuild()
{
    m_dirty = false;
    m_sinceBuild = 0.0f;
    m_state = state();
    removePass();
    Terrain* terrain = Terrain::find(scene());
    m_terrain = terrain;
    if (!terrain || !activeInHierarchy()) return;
    m_terrainVersion = terrain->version();
    auto td = terrain->data();
    const std::string self = "GrassLayer '" + name() + "'";

    GrassDesc d;
    static uint32_t counter = 0;
    m_passName = name() + " #" + std::to_string(++counter);
    d.name = m_passName;
    d.boundsMin = td->origin;
    d.boundsMax = td->origin + glm::vec2(float(td->res - 1) * td->cellSize);
    d.resolution = uint32_t(td->res);
    const float size = d.boundsMax.x - d.boundsMin.x;
    d.maskResolution = uint32_t(std::clamp(size * maskResolution, 16.0f, 4096.0f));
    d.height = [td](glm::vec2 p) { return td->height(p.x, p.y); };
    // Big worlds: bake only a window around the camera (it follows on a worker thread).
    d.window = 4.0f * radius + 64.0f;

    m_exclusions = exclusions();
    d.mask = makeMask(td, m_exclusions);
    d.tinted = !tintBiomes.empty();
    d.tintColor = tintColor;
    d.detail = makeDetail(m_exclusions);
    d.bladesPerClump = uint32_t(std::max(bladesPerClump, 1));
    d.bladeSegments = uint32_t(std::clamp(bladeSegments, 1, 6));
    d.bladeCurve = bladeCurve;
    d.clumpRadius = clumpRadius;
    d.castShadows = castShadows;
    d.fragmentShader = fragmentShader;

    std::shared_ptr<Texture> overrideTexture;
    if (!texture.empty()) {
        try {
            overrideTexture = assets().loadTexture(texture);
        } catch (const std::exception& e) {
            log::warn("{}: {}", self, e.what());
        }
    }
    if (!mesh.empty()) {
        try {
            const LodModel model = loadLodModel(assets(), mesh);
            const LodVariant& v = model.variants.front();
            if (model.variants.size() > 1) log::warnOnce(self + ": " + mesh + " has several variants; grass uses the first");
            log::info("{}: {} LOD(s) from {}", self, v.levels.size(), mesh);
            // Unit height: every level scaled like LOD0 (root at the origin).
            float top = 0.0f;
            for (const Vertex& vx : v.levels.front().data.vertices) top = std::max(top, vx.position.y);
            const float scale = top > 1e-4f ? 1.0f / top : 1.0f;
            for (size_t i = 0; i < v.levels.size(); ++i) {
                const LodGeometry& g = v.levels[i];
                GrassLod lod;
                lod.mesh = g.data;
                // Base colour factors go into the vertex colours (one texture per LOD).
                for (const Submesh& sm : g.submeshes) {
                    const auto& m = g.materials[sm.materialSlot];
                    const glm::vec4 factor = m ? m->vector(0) : glm::vec4(1.0f);
                    for (uint32_t k = 0; k < sm.indexCount; ++k) {
                        Vertex& vx = lod.mesh.vertices[lod.mesh.indices[sm.firstIndex + k]];
                        vx.color = g.data.vertices[g.data.indices[sm.firstIndex + k]].color * factor;
                    }
                }
                for (Vertex& vx : lod.mesh.vertices) vx.position *= scale;
                lod.texture = overrideTexture;
                for (const auto& m : g.materials)
                    if (!lod.texture && m && m->texture(0)) lod.texture = m->texture(0);
                lod.maxDistance = i < 3 ? lodDistances[int(i)] : FLT_MAX;
                d.lods.push_back(std::move(lod));
            }
        } catch (const std::exception& e) {
            log::warnOnce(self + ": " + e.what());
        }
    } else if (cards > 0) {
        d.cardMesh = GrassDesc::cardMeshCrossed(uint32_t(cards), 1.1f);
        d.cardTexture = overrideTexture;
        d.fragmentShader.clear();
    }
    m_pass = &renderer().graph().addPass<GrassPass>(d);
    update(0.0f); // live parameters
}

// -----------------------------------------------------------------------------
// BiomeVegetation
// -----------------------------------------------------------------------------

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

const Json& foliageDefaults()
{
    static const Json j = [] {
        FoliageType d;
        return plantFields("FoliageType", &d);
    }();
    return j;
}

const Json& grassDefaults()
{
    static const Json j = [] {
        GrassLayer d;
        return plantFields("GrassLayer", &d);
    }();
    return j;
}

// "Savannah:1, Swamp:0.2" for one plant file, from every biome that lists it.
struct PlantUse {
    std::string path;
    std::string spec;
};

std::vector<PlantUse> plantUses(const std::vector<TerrainBiome>& biomes, bool grass)
{
    std::vector<PlantUse> out;
    for (const TerrainBiome& b : biomes) {
        for (const BiomePlant& p : grass ? b.grass : b.foliage) {
            auto it = std::find_if(out.begin(), out.end(), [&](const PlantUse& u) { return u.path == p.type; });
            if (it == out.end()) {
                out.push_back({p.type, {}});
                it = out.end() - 1;
            }
            if (!it->spec.empty()) it->spec += ", ";
            it->spec += b.name + ":" + std::to_string(p.density);
        }
    }
    return out;
}

std::string plantName(const std::string& path)
{
    return std::filesystem::path(path).stem().string();
}

} // namespace

BiomeVegetation::BiomeVegetation() : GameObject("Biome vegetation")
{
    runInEditor = true;
}

Json BiomeVegetation::foliageJson(const FoliageType& type)
{
    return plantFields("FoliageType", &type);
}

void BiomeVegetation::applyFoliageJson(FoliageType& type, const Json& json)
{
    applyPlantFields("FoliageType", &type, foliageDefaults(), json);
}

Json BiomeVegetation::grassJson(const GrassLayer& grass)
{
    return plantFields("GrassLayer", &grass);
}

void BiomeVegetation::applyGrassJson(GrassLayer& grass, const Json& json)
{
    applyPlantFields("GrassLayer", &grass, grassDefaults(), json);
}

void BiomeVegetation::update(float dt)
{
    m_sinceCheck += dt;
    if (m_sinceCheck < 0.25f) return;
    m_sinceCheck = 0.0f;
    sync();
}

void BiomeVegetation::onDestroy()
{
    // (Children go with us; nothing else to release.)
    m_foliage.reset();
    m_grass.clear();
}

void BiomeVegetation::sync()
{
    Terrain* terrain = Terrain::find(scene());
    const std::vector<TerrainBiome> none;
    const std::vector<TerrainBiome>& biomes = terrain ? terrain->biomes : none;
    const auto foliageUses = plantUses(biomes, false);
    const auto grassUses = plantUses(biomes, true);

    // What we build from: the plant lists, our fields, every file's content.
    std::string state = fieldsOf("BiomeVegetation", this) + '|' + std::to_string(terrain ? terrain->id() : 0);
    for (const auto* uses : {&foliageUses, &grassUses}) {
        state += '#';
        for (const PlantUse& u : *uses) state += u.path + '=' + u.spec + '=' + DataAssets::get(u.path)->dump() + ';';
    }
    Foliage* foliage = m_foliage.get(scene());
    bool missing = (!foliageUses.empty() && !foliage);
    for (const auto& g : m_grass) missing |= !g.get(scene()); // (deleted in the editor)
    if (state == m_state && !missing) return;
    m_state = std::move(state);

    // --- Foliage: one hidden-from-files Foliage child, one FoliageType child per file ---
    if (foliageUses.empty()) {
        if (foliage) foliage->destroy();
        m_foliage.reset();
    } else {
        if (!foliage) {
            foliage = &scene().spawn<Foliage>();
            foliage->setName("Foliage (from biomes)");
            foliage->setParent(this, false);
            m_foliage = foliage;
        }
        foliage->edgeMargin = edgeMargin;
        foliage->cellSize = cellSize;
        foliage->colliderFocus = colliderFocus;
        foliage->preload = preload;
        // Layers in order of first mention (avoid refers to earlier layers): if
        // the list of files changed, rebuild the children in order; else update in place.
        std::vector<GameObject*> children;
        for (Transform* c : foliage->transform().children())
            if (c->gameObject().getComponent<FoliageType>() && !c->gameObject().isDestroyed()) children.push_back(&c->gameObject());
        bool sameList = children.size() == foliageUses.size();
        for (size_t i = 0; sameList && i < children.size(); ++i) sameList = children[i]->name() == plantName(foliageUses[i].path);
        if (!sameList) {
            for (GameObject* c : children) c->destroy();
            children.clear();
            for (const PlantUse& u : foliageUses) {
                auto& layer = scene().spawn(plantName(u.path));
                layer.setParent(foliage, false);
                layer.addComponent<FoliageType>();
                children.push_back(&layer);
            }
        }
        for (size_t i = 0; i < children.size(); ++i) {
            FoliageType& t = *children[i]->getComponent<FoliageType>();
            applyFoliageJson(t, *DataAssets::get(foliageUses[i].path));
            t.biomes = foliageUses[i].spec;
        }
        foliage->markDirty();
    }

    // --- Grass: one GrassLayer child per file ---
    std::vector<GrassLayer*> layers;
    for (const auto& g : m_grass)
        if (GrassLayer* l = g.get(scene())) layers.push_back(l);
    bool sameGrass = layers.size() == grassUses.size();
    for (size_t i = 0; sameGrass && i < layers.size(); ++i) sameGrass = layers[i]->name() == plantName(grassUses[i].path);
    if (!sameGrass) {
        for (GrassLayer* l : layers) l->destroy();
        layers.clear();
        m_grass.clear();
        for (const PlantUse& u : grassUses) {
            auto& l = scene().spawn<GrassLayer>();
            l.setName(plantName(u.path));
            l.setParent(this, false);
            layers.push_back(&l);
            m_grass.push_back(&l);
        }
    }
    for (size_t i = 0; i < layers.size(); ++i) {
        applyGrassJson(*layers[i], *DataAssets::get(grassUses[i].path));
        layers[i]->biomes = grassUses[i].spec;
    }
}

// -----------------------------------------------------------------------------
// Reflection
// -----------------------------------------------------------------------------

namespace {

std::vector<FieldChoice> libraryChoices()
{
    std::vector<FieldChoice> out;
    for (const std::string& n : MeshLibrary::names()) out.push_back({n, {}});
    return out;
}

std::vector<FieldChoice> environmentChoices()
{
    return {{"moisture", "0..1"}, {"shade", "0..1"}, {"slope", "0..1"}, {"flow", "0..1"}, {"waterDistance", "m"}};
}

std::vector<FieldChoice> classChoices()
{
    std::vector<FieldChoice> out;
    for (const TypeInfo* t : TypeRegistry::get().all(false))
        if (t->creatable) out.push_back({t->name, t->category});
    return out;
}

} // namespace

void registerVegetationTypes(TypeRegistry& r)
{
    // Model marker nodes (MeshComponents.hpp): EXCL (a box) or EXCL_circle.
    registerModelMarker("EXCL", [](ModelMarker& m) {
        const glm::vec3 scale = m.object.transform().localScale();
        auto& e = m.object.addComponent<FoliageExclusion>(); // its box follows the object's scale itself
        e.box = std::find(m.args.begin(), m.args.end(), "circle") == m.args.end();
        e.size = glm::vec2(m.bounds.extents().x, m.bounds.extents().z) * 2.0f;
        e.offset = glm::vec2(m.bounds.center().x, m.bounds.center().z);
        e.radius = std::max(m.bounds.extents().x * std::abs(scale.x), m.bounds.extents().z * std::abs(scale.z));
        e.radius = m.extra("radius", e.radius);
        e.falloff = m.extra("falloff", e.falloff);
        e.grass = m.extra("grass", e.grass);
        e.foliage = m.extra("foliage", e.foliage);
    });

    r.add<FoliageExclusion>("FoliageExclusion", [](TypeBuilder<FoliageExclusion>& t) {
        t.field("box", &FoliageExclusion::box).tooltip("a box (size, turning with the object) instead of a circle (radius)");
        t.field("spline", &FoliageExclusion::spline).tooltip("a corridor along this object's Spline (width): roads, fences, powerlines");
        t.field("width", &FoliageExclusion::width).range(0.0f, 1000.0f).speed(0.05f).tooltip("spline: full corridor width (m)");
        t.field("size", &FoliageExclusion::size).tooltip("box: full extents along the object's local x and z");
        t.field("offset", &FoliageExclusion::offset).tooltip("centre in the object's local x, z");
        t.category("World");
        t.field("radius", &FoliageExclusion::radius).range(0.0f, 1000.0f).speed(0.05f);
        t.field("falloff", &FoliageExclusion::falloff).range(0.0f, 100.0f).speed(0.05f).tooltip("grass thins out over this distance");
        t.field("foliage", &FoliageExclusion::foliage);
        t.field("grass", &FoliageExclusion::grass);
        t.field("tracks", &FoliageExclusion::tracks)
            .tooltip("spline on a TerrainSpline with tracks: clear only its wheel tracks (grass stays on the crown and verges)");
    });
    r.add<FoliageType>("FoliageType", [](TypeBuilder<FoliageType>& t) {
        t.category("World");
        t.field("mesh", &FoliageType::mesh).assets(".gltf .glb").list("|;").tooltip("glTF with *_LOD0, *_LOD1... (and *_COL) nodes; several = more variants. (A value written 'lod0.glb; lod1.glb' is one variant's levels.)");
        t.field("library", &FoliageType::library).choices(libraryChoices).tooltip("MeshLibrary name (meshes built in code); used when mesh is empty");
        t.enumField("lodMode", &FoliageType::lodMode, {"Screen size", "Distance"});
        t.field("lodThresholds", &FoliageType::lodThresholds).tooltip("LOD0->1, 1->2, 2->3: screen fraction or metres");
        t.field("autoLods", &FoliageType::autoLods).range(0.0f, 2.0f).tooltip("one-level meshes: add simplified levels");
        t.field("impostor", &FoliageType::impostor);
        t.field("meshLevels", &FoliageType::meshLevels).range(1.0f, 3.0f).tooltip("with an impostor: mesh levels before it (1 = LOD0, then the impostor)");
        t.field("windSway", &FoliageType::windSway).range(0.0f, 0.5f).speed(0.002f).tooltip("m the top moves per m/s of wind (0 = still)");
        t.field("windFlutter", &FoliageType::windFlutter).range(0.0f, 0.05f).speed(0.0005f).tooltip("quick shaking of the leaves, m per m/s");
        t.field("windBranch", &FoliageType::windBranch).range(0.0f, 0.5f).speed(0.002f).tooltip("m a branch tip swings per m/s of wind (models with painted wind weights)");
        t.enumField("collision", &FoliageType::collision,
                    {"Auto", "None", "Capsule", "Cylinder", "Sphere", "Box", "Convex hull"});
        t.field("colliderSize", &FoliageType::colliderSize).tooltip("capsule/cylinder: radius, height; sphere: radius; box: size");
        t.field("colliderUserValue", &FoliageType::colliderUserValue);
        t.field("colliderSurface", &FoliageType::colliderSurface).tooltip("physics surface: Wood, Stone... (footsteps, impacts)");
        t.field("biomes", &FoliageType::biomes).weights("density", -1.0f, 1.0f).choices(biomeWeightChoices).tooltip("how dense it grows in each terrain biome (none = everywhere)");
        t.field("biomeThreshold", &FoliageType::biomeThreshold).range(0.0f, 1.0f).speed(0.01f)
            .tooltip("0 = biome density is a probability; >0 = all or nothing at this density");
        t.field("spacing", &FoliageType::spacing).range(0.1f, 1000.0f).speed(0.05f);
        t.field("jitter", &FoliageType::jitter).range(0.0f, 1.0f).speed(0.01f);
        t.field("probability", &FoliageType::probability).range(0.0f, 1.0f).speed(0.01f);
        t.field("minHeight", &FoliageType::minHeight);
        t.field("maxHeight", &FoliageType::maxHeight);
        t.field("maxSlope", &FoliageType::maxSlope).range(0.0f, 1.0f).speed(0.01f);
        t.field("clusterFrequency", &FoliageType::clusterFrequency).range(0.0f, 1.0f).speed(0.0005f);
        t.field("clusterCoverage", &FoliageType::clusterCoverage).range(0.0f, 1.0f).speed(0.01f);
        t.field("environment", &FoliageType::environment).texts(",", ':', "from..to, ~ fades over").choices(environmentChoices)
            .tooltip("where it grows by the environment maps: 0.5..1, or 0..80~20 to fade out over 20 more");
        t.field("avoid", &FoliageType::avoid).weights("m to keep away", 0.0f, 1000.0f).choices(objectChoices<FoliageType>, true).tooltip("keep this far from earlier layers");
        t.field("minScale", &FoliageType::minScale).range(0.01f, 100.0f).speed(0.01f);
        t.field("maxScale", &FoliageType::maxScale).range(0.01f, 100.0f).speed(0.01f);
        t.field("tint", &FoliageType::tint).range(0.0f, 1.0f).speed(0.01f);
        t.field("alignToNormal", &FoliageType::alignToNormal).range(0.0f, 1.0f).speed(0.01f);
        t.field("sink", &FoliageType::sink).speed(0.01f);
        t.field("viewDistance", &FoliageType::viewDistance).range(1.0f, 100000.0f);
        t.field("shadowDistance", &FoliageType::shadowDistance).range(0.0f, 1e6f);
        t.field("castShadows", &FoliageType::castShadows);
        t.field("colliderDistance", &FoliageType::colliderDistance).range(0.0f, 10000.0f);
        t.field("maxInstances", &FoliageType::maxInstances).range(0.0f, 1e7f);
        t.field("farDistance", &FoliageType::farDistance).range(0.0f, 100000.0f)
            .tooltip("> viewDistance: drawn on to here (m) as impostors from per-sector far lists (no colliders); 0 = off");
        t.field("farMaxInstances", &FoliageType::farMaxInstances).range(0.0f, 1e7f).tooltip("0 = estimate");
        t.field("seed", &FoliageType::seed).tooltip("0 = from the object name");
        t.field("states", &FoliageType::states).assets(".gltf .glb").texts(";", '=', "model or MeshLibrary name").tooltip("extra looks by name (Stump, Picked): a model file, or a MeshLibrary name");
        t.field("promoteDistance", &FoliageType::promoteDistance).range(0.0f, 200.0f)
            .tooltip("> 0: instances this close to the player become GameObjects (with a FoliageLink)");
        t.field("promoteType", &FoliageType::promoteType).choices(classChoices).tooltip("registered GameObject type to promote to (empty = plain)");
    });
    r.add<Foliage>("Foliage", [](TypeBuilder<Foliage>& t) {
        t.category("World");
        t.field("edgeMargin", &Foliage::edgeMargin).range(0.0f, 10000.0f);
        t.field("cellSize", &Foliage::cellSize).range(4.0f, 1024.0f);
        t.field("instancesPerFrame", &Foliage::instancesPerFrame).range(1.0f, 1e6f);
        t.field("bodiesPerFrame", &Foliage::bodiesPerFrame).range(1.0f, 1e5f);
        t.field("colliderFocus", &Foliage::colliderFocus).choices(objectChoices<GameObject>, true).tooltip("object name; colliders stream around it (else the camera)");
        t.field("preload", &Foliage::preload);
    });
    r.add<FoliageEdits>("FoliageEdits", [](TypeBuilder<FoliageEdits>& t) {
        t.category("World");
        t.property("removed", FieldKind::Json,
                   [](const FoliageEdits& e) { return Json(e.removed); },
                   [](FoliageEdits& e, const Json& j) {
                       e.removed.clear();
                       if (j.is_array())
                           for (const Json& k : j)
                               if (k.is_string()) e.removed.push_back(k.get<std::string>());
                   })
            .tooltip("placed instances taken out: \"Layer@gx,gz\" (the editor's Foliage tools write these)");
        t.property("added", FieldKind::Json,
                   [](const FoliageEdits& e) {
                       Json list = Json::array();
                       for (const auto& a : e.added)
                           list.push_back({{"layer", a.layer}, {"x", a.position.x}, {"z", a.position.y}, {"yaw", a.yaw}, {"scale", a.scale}, {"variant", a.variant}});
                       return list;
                   },
                   [](FoliageEdits& e, const Json& j) {
                       e.added.clear();
                       if (!j.is_array()) return;
                       for (const Json& a : j) {
                           if (!a.is_object()) continue;
                           FoliageEdits::Added x;
                           x.layer = a.value("layer", std::string());
                           x.position = {a.value("x", 0.0f), a.value("z", 0.0f)};
                           x.yaw = a.value("yaw", 0.0f);
                           x.scale = a.value("scale", 1.0f);
                           x.variant = a.value("variant", 0);
                           e.added.push_back(std::move(x));
                       }
                   })
            .tooltip(R"(instances placed by hand: [{"layer": "Baobabs", "x": 10, "z": 20, "yaw": 1.2, "scale": 1, "variant": 0}])");
    });
    r.add<FoliageArea>("FoliageArea", [](TypeBuilder<FoliageArea>& t) {
        t.category("World");
        t.field("box", &FoliageArea::box).tooltip("a box (size, turning with the object) instead of a circle (radius)");
        t.field("spline", &FoliageArea::spline).tooltip("a corridor along this object's Spline (width)");
        t.field("width", &FoliageArea::width).range(0.0f, 10000.0f).speed(0.1f).tooltip("spline: full corridor width (m)");
        t.field("radius", &FoliageArea::radius).range(0.0f, 100000.0f).speed(0.1f);
        t.field("size", &FoliageArea::size).tooltip("box: full extents along the object's local x and z");
        t.field("offset", &FoliageArea::offset).tooltip("centre in the object's local x, z");
        t.field("falloff", &FoliageArea::falloff).range(0.0f, 1000.0f).speed(0.1f).tooltip("m outside the shape over which factors fade to 1");
        t.field("layers", &FoliageArea::layers).weights("times as dense", 0.0f, 10.0f).choices(objectChoices<FoliageType>, true).tooltip("how much denser each layer is here (1 = unchanged, 0 = none)");
    });
    r.add<BiomeVegetation>("BiomeVegetation", [](TypeBuilder<BiomeVegetation>& t) {
        t.category("World");
        t.field("edgeMargin", &BiomeVegetation::edgeMargin).range(0.0f, 10000.0f).tooltip("foliage: keep this far inside the terrain's edges");
        t.field("cellSize", &BiomeVegetation::cellSize).range(4.0f, 1024.0f).tooltip("foliage streaming cell size (m)");
        t.field("colliderFocus", &BiomeVegetation::colliderFocus).choices(objectChoices<GameObject>, true).tooltip("object name; foliage colliders stream around it (else the camera)");
        t.field("preload", &BiomeVegetation::preload);
    });
    r.add<GrassBender>("GrassBender", [](TypeBuilder<GrassBender>& t) {
        t.category("World");
        t.field("radius", &GrassBender::radius).range(0.0f, 20.0f).speed(0.01f).tooltip("grass within this distance of the object leans away");
        t.field("strength", &GrassBender::strength).range(0.0f, 1.0f).speed(0.01f);
    });
    r.add<GrassLayer>("GrassLayer", [](TypeBuilder<GrassLayer>& t) {
        t.category("World");
        t.field("mesh", &GrassLayer::mesh).assets(".gltf .glb").list("|;").tooltip("empty = procedural blades; glTF with *_LOD0, *_LOD1... nodes");
        t.field("lodDistances", &GrassLayer::lodDistances).tooltip("switch distances LOD0->1, 1->2, 2->3 (m)");
        t.field("lodBlend", &GrassLayer::lodBlend).range(0.0f, 50.0f).speed(0.1f);
        t.field("texture", &GrassLayer::texture).assets(".png .jpg .jpeg .tga").tooltip("overrides the mesh texture; card texture");
        t.field("cards", &GrassLayer::cards).range(0.0f, 8.0f).tooltip("no mesh: crossed quads textured with `texture`");
        t.field("colorA", &GrassLayer::colorA).color();
        t.field("colorB", &GrassLayer::colorB).color();
        t.field("tintBiomes", &GrassLayer::tintBiomes)
            .weights("tint", -1.0f, 1.0f)
            .choices(biomeWeightChoices)
            .tooltip("biome rules like `biomes`: the grass is tinted towards tintColor by their summed weight (greener by a river). Empty = no tint");
        t.field("tintColor", &GrassLayer::tintColor).color();
        t.field("alphaCutoff", &GrassLayer::alphaCutoff).range(0.0f, 1.0f).speed(0.01f);
        t.field("minHeight", &GrassLayer::minHeight).range(0.01f, 20.0f).speed(0.01f);
        t.field("maxHeight", &GrassLayer::maxHeight).range(0.01f, 20.0f).speed(0.01f);
        t.field("bladeWidth", &GrassLayer::bladeWidth).range(0.001f, 1.0f).speed(0.001f);
        t.field("bladesPerClump", &GrassLayer::bladesPerClump).range(1.0f, 32.0f);
        t.field("bladeSegments", &GrassLayer::bladeSegments).range(1.0f, 6.0f).tooltip("pieces along each blade: 1 = a straight triangle, 3 arcs smoothly");
        t.field("bladeCurve", &GrassLayer::bladeCurve).range(0.0f, 1.0f).speed(0.01f).tooltip("how far blades arc over, as a fraction of their height");
        t.field("clumpRadius", &GrassLayer::clumpRadius).range(0.0f, 5.0f).speed(0.01f);
        t.field("maxTilt", &GrassLayer::maxTilt).range(0.0f, 1.5f).speed(0.01f);
        t.field("sway", &GrassLayer::sway).range(0.0f, 5.0f).speed(0.01f);
        t.field("fragmentShader", &GrassLayer::fragmentShader).tooltip("blades: custom fragment shader (empty = engine)");
        t.field("environment", &GrassLayer::environment).texts(",", ':', "from..to, ~ fades over").choices(environmentChoices)
            .tooltip("where it grows by the environment maps: 0.5..1, or 0..80~20 to fade out over 20 more");
        t.field("biomes", &GrassLayer::biomes).weights("density", -1.0f, 1.0f).choices(biomeWeightChoices).tooltip("how dense it grows in each terrain biome (none = everywhere)");
        t.field("biomeThreshold", &GrassLayer::biomeThreshold).range(0.0f, 1.0f).speed(0.01f);
        t.field("minGroundHeight", &GrassLayer::minGroundHeight);
        t.field("maxGroundHeight", &GrassLayer::maxGroundHeight);
        t.field("maxSlope", &GrassLayer::maxSlope).range(0.0f, 1.0f).speed(0.01f);
        t.field("inWater", &GrassLayer::inWater).tooltip("grows in water (reeds, lilies), between minWaterDepth and maxWaterDepth");
        t.field("minWaterDepth", &GrassLayer::minWaterDepth).range(0.0f, 20.0f).speed(0.01f).tooltip("inWater: shallowest (m)");
        t.field("maxWaterDepth", &GrassLayer::maxWaterDepth).range(0.0f, 20.0f).speed(0.01f).tooltip("inWater: deepest (m)");
        t.field("patchFrequency", &GrassLayer::patchFrequency).range(0.0f, 1.0f).speed(0.001f);
        t.field("patchContrast", &GrassLayer::patchContrast).range(0.0f, 10.0f).speed(0.01f);
        t.field("patchOffset", &GrassLayer::patchOffset).range(-2.0f, 2.0f).speed(0.01f);
        t.field("colorFrequency", &GrassLayer::colorFrequency).range(0.0f, 1.0f).speed(0.001f);
        t.field("heightFrequency", &GrassLayer::heightFrequency).range(0.0f, 1.0f).speed(0.001f);
        t.field("heightVariation", &GrassLayer::heightVariation).range(0.0f, 1.0f).speed(0.01f);
        t.field("seed", &GrassLayer::seed);
        t.field("spacing", &GrassLayer::spacing).range(0.05f, 10.0f).speed(0.01f);
        t.field("radius", &GrassLayer::radius).range(1.0f, 1000.0f);
        t.field("fadeStart", &GrassLayer::fadeStart).range(0.0f, 1000.0f);
        t.field("farDensity", &GrassLayer::farDensity).range(0.0f, 1.0f).speed(0.01f);
        t.field("maskResolution", &GrassLayer::maskResolution).range(0.05f, 8.0f).speed(0.01f).tooltip("mask texels per metre");
        t.field("castShadows", &GrassLayer::castShadows);
        t.field("shadowDistance", &GrassLayer::shadowDistance).range(0.0f, 500.0f);
        t.field("shadowLod", &GrassLayer::shadowLod).range(0, 3).tooltip("casts shadows from this many LODs further down than the one seen: for tufts with many triangles");
        t.field("selfShade", &GrassLayer::selfShade).range(0.0f, 2.0f).speed(0.01f).tooltip("beyond its shadows: how deep the clumps stand in each other's shade (0 = full sun to the foot)");
        t.field("backlight", &GrassLayer::backlight).range(0.0f, 20.0f).speed(0.05f).tooltip("how strongly the blades glow with the sun behind them: 1 = a faint sheen, 6 to 10 = dry grass at sunset");
        t.field("bladeLight", &GrassLayer::bladeLight).range(0.0f, 1.0f).speed(0.01f).tooltip("0 = the sun lights the field as it does the ground; 1 = as upright blades: a low sun strikes them square and shines through");
    });
}

} // namespace ve
