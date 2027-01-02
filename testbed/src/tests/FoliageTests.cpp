// FoliageSystem: plants placed by rules over a made-up ground, without a Terrain. The checks read where they stand.

#include "TestUtil.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/assets/DataAsset.hpp>
#include <ve/assets/ModelData.hpp>
#include <ve/core/Engine.hpp>
#include <ve/render/Instancing.hpp>
#include <ve/scene/ObjectRef.hpp>
#include <ve/world/Foliage.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <ve/world/FoliageCook.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/Vegetation.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace tb;
using ve::FoliageInstanceId;
using ve::FoliageSystem;

/// Trees, and stones that keep 3 m from them, on a gentle slope of 200 x 200 m (z < -60 is bare).
class Plants : public Test {
protected:
    enum : uint32_t { kTrees, kStones };
    ve::ObjectRef<FoliageSystem> m_system;
    int m_step = 0, m_since = 0;

    static float height(glm::vec2 p) { return 0.05f * p.x; }
    ve::FoliageWorld world() const
    {
        ve::FoliageWorld w;
        w.boundsMin = glm::vec2(-100.0f);
        w.boundsMax = glm::vec2(100.0f);
        w.height = height;
        return w;
    }
    FoliageSystem& make(Context& ctx, const std::shared_ptr<ve::FoliageCellCache>& files = nullptr)
    {
        ve::Renderer& r = ve::GameObject::renderer();
        FoliageSystem& f = ctx.spawn<FoliageSystem>(world());
        auto look = [&](glm::vec3 size) {
            ve::InstanceLod lod;
            lod.mesh = ve::Mesh::create(r, ve::primitives::cube(size));
            lod.materials = {r.createStandardMaterial()};
            return std::vector<ve::InstanceLod>{lod};
        };
        ve::FoliageLayer trees;
        trees.name = "Trees";
        trees.variants = {look({0.4f, 4.0f, 0.4f})};
        trees.colliders = {ve::Collider::box({0.2f, 2.0f, 0.2f})};
        trees.spacing = 8.0f;
        trees.density = [](const ve::FoliageSample& s) { return s.position.y < -60.0f ? 0.0f : 1.0f; };
        ve::FoliageState stump;
        stump.name = "Stump";
        stump.variants = {look({0.4f, 0.5f, 0.4f})};
        trees.states = {stump};
        trees.promoteDistance = 12.0f;
        trees.promote = [](ve::Scene& s, const ve::FoliageInstanceInfo&) -> ve::GameObject* { return &s.spawn("Grown tree"); };
        ve::FoliageLayer stones;
        stones.name = "Stones";
        stones.variants = {look({0.5f, 0.4f, 0.5f})};
        stones.spacing = 5.0f;
        stones.avoid = {{kTrees, 3.0f}};
        f.addLayer(std::move(trees));
        f.addLayer(std::move(stones));
        if (files) {
            ve::FoliageCooking c;
            c.cache = files;
            c.layerHashes = {1, 2};
            c.groundStamp = [](glm::vec4) -> uint64_t { return 7; };
            f.setCooking(std::move(c));
        }
        m_system = &f;
        return f;
    }
    void setup(Context& ctx) override
    {
        make(ctx);
        ctx.lookAt({0.0f, 8.0f, 0.0f}, {0.0f, 0.0f, -20.0f});
    }
    /// The system, once every cell around the camera is there (null until then).
    FoliageSystem* loaded(Context& ctx)
    {
        FoliageSystem* f = m_system.get(ctx.root().scene());
        return ++m_since > 8 && f && f->stats().pending == 0 && f->stats().cells > 0 ? f : nullptr;
    }
    void next()
    {
        ++m_step;
        m_since = 0;
    }
};

class Placement : public Plants {
    FoliageInstanceId m_tree;
    ve::FoliageInstanceInfo m_near;
    void update(Context& ctx, float) override
    {
        FoliageSystem* f = loaded(ctx);
        if (!f) return;
        if (m_step == 0) {
            const auto trees = f->query(kTrees, {0.0f, 0.0f}, 90.0f), stones = f->query(kStones, {0.0f, 0.0f}, 90.0f);
            ctx.check("one tree to a square of its spacing", trees.size() > 250 && trees.size() < 400, std::to_string(trees.size()));
            float off = 0.0f, closest = 1e9f, bare = 0.0f;
            for (const glm::vec3& t : trees) {
                off = std::max(off, std::abs(t.y - height({t.x, t.z})));
                bare = std::min(bare, t.z);
                for (const glm::vec3& s : stones) closest = std::min(closest, glm::distance(glm::vec2(t.x, t.z), glm::vec2(s.x, s.z)));
            }
            ctx.check("they stand on the ground", off < 0.01f, fmt(off, 4) + " m off");
            ctx.check("none where the density is 0", bare >= -60.0f, "the last at z " + fmt(bare));
            ctx.check("stones keep away from trees", !stones.empty() && closest >= 3.0f, std::to_string(stones.size()) + " stones, " + fmt(closest, 2) + " m");
            const auto near = f->nearest(kTrees, {40.0f, 0.0f}, 20.0f);
            if (!ctx.check("the nearest one", near && f->isLoaded(near->id))) return ctx.fail("no tree");
            m_near = *near;
            m_tree = near->id;
            f->setState(m_tree, "Stump" == f->stateName(kTrees, 1) ? 1u : 0u);
            next();
        } else if (m_step == 1) {
            ctx.check("a tree's state", f->state(m_tree) == 1 && f->stateIndex(kTrees, "Stump") == 1 && f->overrides().size() == 1);
            const auto same = f->instance(FoliageInstanceId::unpack(m_tree.packed()));
            ctx.check("its id finds it again, where it was", same && glm::distance(same->position, m_near.position) < 1e-4f);
            f->remove(m_tree);
            ctx.check("removed: not found any more", [&] {
                const auto n = f->nearest(kTrees, {m_near.position.x, m_near.position.z}, 0.5f);
                return !n || !(n->id == m_tree);
            }());
            // Someone walks up to it: colliders and objects are made around them.
            f->setState(m_tree, 0);
            ve::GameObject& walker = ctx.spawn("Walker");
            walker.transform().setPosition(m_near.position + glm::vec3(3.0f, 0.0f, 0.0f));
            f->setColliderFocus(&walker);
            next();
        } else if (m_step == 2) {
            const ve::GameObject* grown = f->promoted(m_tree);
            const auto* link = grown ? grown->getComponent<ve::FoliageLink>() : nullptr;
            ctx.check("one close by becomes an object that knows its instance", link && link->info.id == m_tree);
            ctx.check("colliders around the one who walks", f->stats().bodies > 20, std::to_string(f->stats().bodies));
            f->colliderFocus.reset();
            for (const auto& o : ctx.root().scene().objects())
                if (o->name() == "Walker") o->destroy();
            ve::FoliageExclusionShape clearing;
            clearing.center = {m_near.position.x, m_near.position.z};
            clearing.radius = 15.0f;
            f->setExclusions({clearing}, {m_near.position.x - 15.0f, m_near.position.z - 15.0f, m_near.position.x + 15.0f, m_near.position.z + 15.0f});
            next();
        } else {
            const glm::vec2 at(m_near.position.x, m_near.position.z);
            ctx.check("a clearing is empty, the land around isn't", f->query(kTrees, at, 14.9f).empty() && f->query(kStones, at, 14.9f).empty() && !f->query(kTrees, at, 40.0f).empty());
            ctx.pass();
        }
    }
};
TB_TEST(Placement, "world.foliage", "FoliageSystem: rules for where plants stand, states, removal, objects and colliders near someone, clearings");

/// LODs and impostors are the model's settings: a plant and its states have those of their own models, and follow changes.
class ModelLods : public Test {
    std::filesystem::path m_dir = std::filesystem::temp_directory_path() / "ve_testbed_model_lods";
    ~ModelLods() override
    {
        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
    }
    void update(Context&, float) override {}
    void setup(Context& ctx) override
    {
        ve::AssetManager& assets = ve::GameObject::engine().assets();
        const std::filesystem::path source = assets.resolve("models/villager.gltf");
        std::error_code ec;
        std::filesystem::create_directories(m_dir, ec);
        for (const auto& f : std::filesystem::directory_iterator(source.parent_path(), ec))
            if (f.path().stem() == source.stem()) std::filesystem::copy_file(f.path(), m_dir / f.path().filename(), std::filesystem::copy_options::overwrite_existing, ec);
        const std::string model = (m_dir / "villager.gltf").generic_string();
        std::ofstream(m_dir / "villager.gltf.model") << R"({"impostor": true, "impostorFrames": 4, "impostorResolution": 32, "lodSwitches": [0.5, 0.2, 0.1], "meshLevels": 1})";

        auto& type = ctx.spawn("Plant").addComponent<ve::FoliageType>();
        type.mesh = model;
        type.states = "Other = models/villager.gltf; Gone =";
        const auto own = type.meshes(ve::GameObject::renderer());
        const auto states = type.stateMeshes();
        auto impostors = [](const ve::FoliageMeshes& m) {
            size_t n = 0;
            for (const auto& chain : m.variants)
                for (const ve::InstanceLod& lod : chain) n += lod.materials.front()->shader().desc().fragment == "impostor.frag";
            return n;
        };
        if (!ctx.check("the model and its two states load", own && !own->variants.empty() && states.size() == 2)) return ctx.fail("no meshes");
        ctx.check("the plant ends in the impostor its model asks for", impostors(*own) == own->variants.size());
        ctx.check("after one mesh level, at the model's size", own->variants.front().size() == 2 && own->variants.front().front().screenSize == 0.5f);
        ctx.check("a state has its own model's settings: no impostor", impostors(*states[0].second) == 0 && !states[0].second->variants.front().empty());
        ctx.check("a state without a model is invisible", states[1].second->variants.empty());

        std::ofstream(m_dir / "villager.gltf.model") << R"({"lodSwitches": [0.3, 0.2, 0.1]})";
        ctx.check("nothing to build before the change is known", type.meshesBuilt());
        assets.forgetModel(model);
        ctx.check("saved settings make it build again", !type.meshesBuilt());
        const auto now = type.meshes(ve::GameObject::renderer());
        ctx.check("with the new size, and no impostor", now && impostors(*now) == 0 && now->variants.front().front().screenSize == 0.3f);

        ve::ModelSettings a, b;
        b.lodSwitches = {0.4f, 0.3f, 0.2f};
        b.meshLevels = 1;
        ctx.check("switch sizes don't cook a model again", a.cookHash() == b.cookHash());
        b.impostor = true;
        ctx.check("an impostor does", a.cookHash() != b.cookHash());
        ctx.pass();
    }
};
TB_TEST(ModelLods, "world.foliage_model_lods", "LODs and impostors from the model's settings: a plant, its states, and after a change");

/// Hand edits on what the rules placed, and cells written to files and read back.
class CookedAndEdited : public Plants {
    std::filesystem::path m_dir = std::filesystem::temp_directory_path() / "ve_testbed_foliage";
    std::shared_ptr<ve::FoliageCellCache> m_files;
    FoliageInstanceId m_gone, m_added;
    glm::vec2 m_thin{0.0f};
    ~CookedAndEdited() override
    {
        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
    }
    void setup(Context& ctx) override
    {
        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
        m_files = std::make_shared<ve::FoliageCellCache>(m_dir);
        make(ctx, m_files);
        ctx.lookAt({0.0f, 8.0f, 0.0f}, {0.0f, 0.0f, -20.0f});
    }
    int stale(const FoliageSystem& f) const
    {
        const glm::ivec4 r = f.sectorRange();
        int n = 0;
        for (int z = r.y; z <= r.w; ++z)
            for (int x = r.x; x <= r.z; ++x) n += f.sectorCurrent(x, z) ? 0 : 1;
        return n;
    }
    void update(Context& ctx, float) override
    {
        FoliageSystem* f = loaded(ctx);
        if (!f) return;
        if (m_step == 0) {
            std::string error;
            const int written = f->cookSectors(false, &error);
            ctx.check("every sector written", written > 0 && stale(*f) == 0, std::to_string(written) + " " + error);
            f->destroy();
            make(ctx, std::make_shared<ve::FoliageCellCache>(m_dir)); // (reads them afresh)
        } else if (m_step == 1) {
            const auto& s = f->stats();
            ctx.check("cells come from the files", s.cellsFromCooked > 0 && s.cellsGenerated == 0, std::to_string(s.cellsFromCooked) + " read, " + std::to_string(s.cellsGenerated) + " placed");
            ctx.check("the same plants as placed live", f->cellsDifferingFromLive() == 0);
            const auto a = f->nearest(kTrees, {30.0f, 30.0f}, 30.0f), b = f->nearest(kTrees, {-50.0f, 40.0f}, 30.0f);
            if (!a || !b) return ctx.fail("no trees to edit");
            m_gone = a->id;
            const ve::FoliageAddition added{kTrees, glm::vec2(a->position.x, a->position.z) + glm::vec2(3.5f, 2.5f), 0.5f, 1.2f, 0};
            m_added = f->additionId(added);
            f->setEdits({m_gone.packed()}, {added});
            m_thin = {b->position.x, b->position.z};
            ve::FoliageDensityArea area;
            area.shape.center = m_thin;
            area.shape.radius = 20.0f;
            area.factors = {0.0f, 1.0f};
            f->setAreas({area}, {m_thin.x - 20.0f, m_thin.y - 20.0f, m_thin.x + 20.0f, m_thin.y + 20.0f});
        } else {
            ctx.check("one taken out by hand is gone", !f->isLoaded(m_gone) && !f->instance(m_gone));
            const auto added = f->instance(m_added);
            ctx.check("one put in by hand stands there", f->isLoaded(m_added) && added && std::abs(added->scale - 1.2f) < 1e-4f && FoliageSystem::isAddition(m_added));
            f->remove(m_added);
            ctx.check("and can be removed in the game like others", f->state(m_added) == ve::kFoliageRemoved);
            ctx.check("an area thinned to none has no trees, but stones", f->query(kTrees, m_thin, 19.9f).empty() && !f->query(kStones, m_thin, 19.9f).empty());
            ctx.check("the files there are out of date, others aren't", stale(*f) > 0);
            ctx.pass();
        }
        next();
    }
};
TB_TEST(CookedAndEdited, "world.foliage_edits", "FoliageSystem: cells from files are the ones placed live; plants taken out, put in and thinned by hand");

/// A terrain that lists biome files grows the plants they list.
class BiomeFiles : public Test {
    ve::ObjectRef<ve::Terrain> m_terrain;
    ve::ObjectRef<> m_old, m_oldTerrain;
    int m_step = 0, m_frames = 0;
    uint64_t m_version = 0;

    static constexpr glm::vec2 kMeadow{0.0f, 70.0f}, kSand{60.0f, 0.0f}, kClearing{-60.0f, 0.0f};
    static constexpr const char* kFiles[] = {"testbed/Posts.foliage", "testbed/Stones.foliage", "testbed/Lawn.grass", "testbed/meadow.biome", "testbed/sand.biome", "testbed/clearing.subbiome"};

    static size_t count(const ve::Foliage& f, const char* layer, glm::vec2 at, float radius) { return f.system()->query(uint32_t(f.layerIndex(layer)), at, radius).size(); }
    static ve::Json plant(const char* file, float density) { return {{"type", std::string("testbed/") + file}, {"density", density}}; }
    static ve::Json object(const char* type, ve::Json fields) { return {{"type", type}, {"name", type}, {"fields", std::move(fields)}}; }

    void setup(Context& ctx) override
    {
        ve::MeshLibrary::add("testbed post", [](ve::Renderer& r) {
            ve::InstanceLod lod;
            lod.mesh = ve::Mesh::create(r, ve::primitives::cube({0.3f, 2.0f, 0.3f}));
            lod.materials = {r.createStandardMaterial()};
            ve::FoliageMeshes m;
            m.variants = {{lod}};
            return m;
        });
        // (Posts keep away from the stones, which are listed after them.)
        ve::DataAssets::set(kFiles[0], {{"library", "testbed post"}, {"spacing", 4.0f}, {"avoid", "Stones:1, Not here:5"}});
        ve::DataAssets::set(kFiles[1], {{"library", "testbed post"}, {"spacing", 6.0f}});
        ve::DataAssets::set(kFiles[2], {{"spacing", 1.0f}});
        ve::DataAssets::set(kFiles[3], {{"name", "Meadow"}, {"foliage", {plant("Posts.foliage", 1.0f), plant("Stones.foliage", 0.2f)}}, {"grass", {plant("Lawn.grass", 1.0f)}}});
        ve::DataAssets::set(kFiles[4], {{"foliage", {plant("Stones.foliage", 1.0f)}}}); // (named by its file)
        ve::DataAssets::set(kFiles[5], {{"name", "Clearing"}, {"foliage", {{{"type", "testbed/Posts.foliage"}, {"density", 0.0f}}}}, {"grass", {{{"type", "testbed/Lawn.grass"}, {"times", 0.5f}, {"height", 0.4f}}}}});
        auto& stamp = ctx.spawn("Sand patch").addComponent<ve::TerrainStamp>();
        stamp.transform().setPosition({kSand.x, 20.0f, kSand.y});
        stamp.biome = "sand";
        stamp.biomeRadius = 30.0f;
        stamp.biomeFalloff = 1.0f;
        auto& mask = ctx.spawn("Clearing").addComponent<ve::TerrainMask>();
        mask.transform().setPosition({kClearing.x, 20.0f, kClearing.y});
        mask.subBiome = "Clearing";
        mask.radius = 25.0f;
        mask.falloff = 1.0f;
        ve::Scene& scene = ctx.root().scene();
        m_terrain = static_cast<ve::Terrain*>(ve::SceneSerializer::createObject(scene, object("Terrain", {
            {"size", 256.0f}, {"baseHeight", 20.0f}, {"noiseAmplitude", 0.0f}, {"waves", {0.0f, 0.0f, 0.0f}}, {"borderHeight", 0.0f}, {"borderNoise", 0.0f},
            {"foliageMargin", 5.0f}, {"foliageFocus", ""}, {"subBiomes", {{{"asset", kFiles[5]}}}}, {"biomes", {{{"asset", kFiles[3]}}, {{"asset", kFiles[4]}}}}}), nullptr, true));
        // How older scenes had them: written out in the terrain, and as objects.
        m_oldTerrain = ve::SceneSerializer::createObject(scene, object("Terrain", {{"size", 64.0f}, {"biomes", {{{"name", "Old"}, {"coverage", 0.5f}}}}}), nullptr, true);
        m_old = ve::SceneSerializer::createObject(scene, object("GrassLayer", {{"biomes", "Old:1"}, {"spacing", 0.7f}}), nullptr, true);
    }
    void update(Context& ctx, float) override
    {
        ve::Scene& scene = ctx.root().scene();
        ve::Terrain* terrain = m_terrain.get(scene);
        if (!terrain) return ctx.fail("no terrain");
        const ve::Foliage* foliage = terrain->foliage();
        const bool built = foliage && foliage->system();
        if (m_step == 0) {
            if (!built && ++m_frames < 120) return;
            if (!ctx.check("it grows them", built)) return finish(ctx);
            const auto& names = foliage->layerNames();
            ctx.check("a layer per file, named by it, after those it avoids", names == std::vector<std::string>{"Stones", "Posts"});
            const size_t posts = count(*foliage, "Posts", kMeadow, 25.0f), stones = count(*foliage, "Stones", kMeadow, 25.0f), dense = count(*foliage, "Stones", kSand, 25.0f);
            ctx.check("each where its biome is", posts > 40 && count(*foliage, "Posts", kSand, 25.0f) == 0, std::to_string(posts) + " in the meadow, " + std::to_string(count(*foliage, "Posts", kSand, 25.0f)) + " on sand");
            ctx.check("as dense as each says", stones > 0 && dense > 2 * stones, std::to_string(stones) + " and " + std::to_string(dense));
            ctx.check("a sub-biome takes some away", count(*foliage, "Posts", kClearing, 20.0f) == 0 && count(*foliage, "Stones", kClearing, 20.0f) > 0);
            const ve::GrassLayer* lawn = nullptr;
            for (ve::Transform* c : terrain->transform().children())
                if (auto* g = dynamic_cast<const ve::GrassLayer*>(&c->gameObject())) lawn = g;
            const auto mask = lawn ? lawn->maskFunction() : nullptr;
            ctx.check("grass too", mask && mask(kMeadow).x > 0.99f && mask(kSand).x < 0.01f && std::abs(mask(kClearing).x - 0.5f) < 0.02f);
            const ve::Json saved = ve::SceneSerializer::serializeObject(*terrain);
            ctx.check("the scene has the files' names, and no plant", saved["fields"]["biomes"].size() == 2 && saved["fields"]["biomes"][0] == ve::Json{{"asset", kFiles[3]}} && saved["fields"]["subBiomes"].size() == 1 &&
                      saved.dump().find("Posts") == std::string::npos && saved.value("children", ve::Json::array()).empty());
            const ve::Json oldTerrain = ve::SceneSerializer::serializeObject(*m_oldTerrain.get(scene)), old = ve::SceneSerializer::serializeObject(*m_old.get(scene));
            ctx.check("what older scenes have written out is kept", oldTerrain["fields"]["biomes"] == ve::Json::array({{{"name", "Old"}, {"coverage", 0.5f}}}) && old["type"] == "GrassLayer" && old["fields"]["biomes"] == "Old:1", old.dump());
            m_version = terrain->version();
            ve::DataAssets::set(kFiles[4], {{"foliage", {plant("Posts.foliage", 1.0f)}}});
            m_frames = 0;
            ++m_step;
            return;
        }
        // Posts on the sand now, and no stones.
        const bool grown = built && foliage->layerIndex("Posts") >= 0 && count(*foliage, "Posts", kSand, 25.0f) > 40;
        if (!grown && ++m_frames < 240) return;
        ctx.check("a changed file shows", grown && count(*foliage, "Stones", kSand, 25.0f) == 0);
        ctx.check("without making the ground again", terrain->version() == m_version);
        finish(ctx);
    }
    void finish(Context& ctx)
    {
        ve::Scene& scene = ctx.root().scene();
        for (ve::GameObject* o : {static_cast<ve::GameObject*>(m_terrain.get(scene)), m_old.get(scene), m_oldTerrain.get(scene)})
            if (o) o->destroy();
        for (const char* f : kFiles) ve::DataAssets::revert(f);
        ctx.pass();
    }
};
TB_TEST(BiomeFiles, "world.biome_files", "Terrain: biomes, sub-biomes and plants from files: what grows where, changes while it runs, what a scene stores, older scenes' own ones kept");

} // namespace
