// The world's building blocks on small terrains: splines and what is laid along them, roads, rivers and lakes, things in
// the water, brushes, heightmaps, and the terrain's cooked files. Nothing is drawn: the checks read what was made.

#include "TestUtil.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/core/Engine.hpp>
#include <ve/scene/ObjectRef.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/SceneSerializer.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/world/SplineInstancer.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/TerrainCook.hpp>
#include <ve/world/TerrainMaps.hpp>
#include <ve/world/TerrainSpline.hpp>
#include <ve/world/WaterBody.hpp>
#include <ve/world/WaterInteraction.hpp>
#include <ve/world/WaterSurface.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace tb;
namespace fs = std::filesystem;

constexpr float kBase = 20.0f; ///< height of the test terrains' plain (m), well above the sea

/// A 256 m terrain at kBase with bumps of `noise` metres and two biomes: Grass everywhere, Dirt only where painted.
ve::Terrain& land(Context& ctx, float noise)
{
    ve::Terrain& t = ctx.spawn<ve::Terrain>();
    t.setName("Terrain");
    t.size = 256.0f;
    t.cellSize = 1.0f;
    t.baseHeight = kBase;
    t.noiseAmplitude = noise;
    t.waves = glm::vec3(0.0f);
    t.borderHeight = 0.0f;
    t.borderNoise = 0.0f;
    ve::TerrainBiome grass, dirt;
    grass.name = "Grass";
    dirt.name = "Dirt";
    t.biomes = {grass, dirt};
    return t;
}

glm::vec3 rightOf(const ve::SplinePath::Sample& s)
{
    return glm::normalize(glm::vec3(-s.tangent.z, 0.0f, s.tangent.x));
}

class Splines : public Test {
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        const glm::vec3 at(100.0f, 5.0f, 100.0f);
        ve::GameObject& line = ctx.spawn("Line");
        line.transform().setPosition(at);
        auto& spline = line.addComponent<ve::Spline>();
        line.persistent = spline.persistent = true;
        spline.setPoints({{{-5.0f, 0.0f, 0.0f}, 1.0f}, {{5.0f, 0.0f, 0.0f}, 3.0f}});
        const auto path = spline.path();
        const auto mid = path->at(path->length() * 0.5f);
        const auto near = path->closest(at + glm::vec3(0.0f, 0.0f, 2.0f), 5.0f);
        ctx.check("a straight line's length and middle", std::abs(path->length() - 10.0f) < 0.01f && glm::distance(mid.position, at) < 0.01f, fmt(path->length(), 2) + " m");
        ctx.check("the width goes from point to point", std::abs(mid.width - 2.0f) < 0.01f, fmt(mid.width, 2));
        ctx.check("the closest place, and on which side", std::abs(near.separation - 2.0f) < 0.01f && near.side > 0.0f, fmt(near.separation, 2) + " m");
        const uint64_t version = spline.version();
        line.transform().setPosition(at + glm::vec3(10.0f, 0.0f, 0.0f));
        ctx.check("it moves with its object", spline.version() != version && std::abs(spline.path()->samples().front().position.x - 105.0f) < 0.01f);
        auto& ring = ctx.spawn("Ring").addComponent<ve::Spline>();
        ring.setPoints({{{10, 0, 0}}, {{0, 0, 10}}, {{-10, 0, 0}}, {{0, 0, -10}}});
        ring.setClosed(true);
        const float around = ring.path()->length(); // (a square's: 56.6, a circle's: 62.8)
        ctx.check("a closed one is a smooth loop", around > 58.0f && around < 64.0f, fmt(around) + " m");
        ve::GameObject* copy = ve::SceneSerializer::createObject(ctx.root().scene(), ve::SceneSerializer::serializeObject(line), nullptr, true);
        const auto* read = copy ? copy->getComponent<ve::Spline>() : nullptr;
        ctx.check("the same from a scene file", read && read->points().size() == 2 && std::abs(read->points()[1].width - 3.0f) < 1e-4f);
        if (copy) copy->destroy();
        ctx.pass();
    }
};
TB_TEST(Splines, "world.spline", "Spline: length, width, closest place, moving with its object, closed loops, scene files");

/// Fence posts with two rails over bumpy ground, and poles at a line's points with one cable.
class Fence : public Test {
    ve::Terrain* m_terrain = nullptr;
    ve::SplineInstancer* m_fence = nullptr;
    ve::SplineInstancer* m_poles = nullptr;
    void setup(Context& ctx) override
    {
        m_terrain = &land(ctx, 4.0f);
        m_fence = &ctx.spawn<ve::SplineInstancer>();
        m_fence->addComponent<ve::Spline>().setPoints({{{-30.0f, 0.0f, 0.0f}}, {{30.0f, 0.0f, 0.0f}}});
        m_fence->spacing = 2.9f; // (stretched to land on both ends: 21 spans)
        m_fence->cableAttach = "0,0.9,0; 0,0.4,0";
        m_poles = &ctx.spawn<ve::SplineInstancer>();
        m_poles->addComponent<ve::Spline>().setPoints({{{-40.0f, 0.0f, 30.0f}}, {{0.0f, 0.0f, 35.0f}}, {{40.0f, 0.0f, 30.0f}}});
        m_poles->atPoints = true;
        m_poles->cableAttach = "0,8,0";
    }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() < 10 || m_terrain->version() == 0) return;
        const auto& posts = m_fence->items();
        ctx.check("posts to both ends", posts.size() == 22 && std::abs(posts.front()[3].x + 30.0f) < 0.05f && std::abs(posts.back()[3].x - 30.0f) < 0.05f,
                  std::to_string(posts.size()) + " posts");
        float off = 0.0f;
        for (const glm::mat4& p : posts) off = std::max(off, std::abs(p[3].y - m_terrain->height(p[3].x, p[3].z)));
        ctx.check("each stands on the ground", off < 0.02f, fmt(off, 3) + " m off");
        ctx.check("two rails from post to post", m_fence->cableCount() == 42, std::to_string(m_fence->cableCount()));
        ctx.check("poles at the points, a cable between", m_poles->items().size() == 3 && m_poles->cableCount() == 2);
        ctx.pass();
    }
};
TB_TEST(Fence, "world.spline_instancer", "SplineInstancer: posts and rails along a line over bumpy ground, poles at its points");

/// A road over bumpy land: level across, painted, and moving its end re-shapes only the land around it.
class Road : public Test {
    static constexpr glm::vec2 kAway{-90.0f, 90.0f};
    ve::Terrain* m_terrain = nullptr;
    ve::TerrainSpline* m_road = nullptr;
    uint64_t m_version = 0;
    float m_away = 0.0f, m_before = 0.0f;
    bool m_moved = false;

    void setup(Context& ctx) override
    {
        m_terrain = &land(ctx, 6.0f);
        m_road = &ctx.spawn<ve::TerrainSpline>();
        m_road->width = 6.0f;
        m_road->biome = "Dirt";
        m_road->addComponent<ve::Spline>().setPoints({{{-80.0f, 0.0f, -20.0f}}, {{0.0f, 0.0f, 10.0f}}, {{80.0f, 0.0f, -20.0f}}});
    }
    /// The largest step (m) from the road's middle to 2 m left or right of it, and the least Dirt on it.
    void measure(float& tilt, float& dirt) const
    {
        const auto path = m_road->getComponent<ve::Spline>()->path();
        tilt = 0.0f;
        dirt = 1.0f;
        for (float d = 10.0f; d < path->length() - 10.0f; d += 7.0f) {
            const auto s = path->at(d);
            const float middle = m_terrain->height(s.position.x, s.position.z);
            for (float side : {-2.0f, 2.0f}) {
                const glm::vec3 p = s.position + rightOf(s) * side;
                tilt = std::max(tilt, std::abs(m_terrain->height(p.x, p.z) - middle));
            }
            dirt = std::min(dirt, m_terrain->biomeWeight("Dirt", s.position.x, s.position.z));
        }
    }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() < 5 || m_terrain->version() == m_version) return;
        float tilt = 0.0f, dirt = 0.0f;
        measure(tilt, dirt);
        auto& spline = *m_road->getComponent<ve::Spline>();
        if (!m_moved) {
            ctx.check("level across its width", tilt < 0.08f, "worst " + fmt(tilt, 3) + " m");
            ctx.check("painted with its biome", dirt > 0.9f, fmt(dirt, 2));
            ctx.check("the land beside it isn't", m_terrain->biomeWeight("Dirt", kAway.x, kAway.y) < 0.01f);
            m_away = m_terrain->height(kAway.x, kAway.y);
            m_before = m_terrain->biomeWeight("Dirt", 80.0f, 20.0f);
            m_version = m_terrain->version();
            ve::SplinePoint end = spline.points().back();
            end.position.z = 20.0f;
            spline.setPoint(spline.points().size() - 1, end);
            m_moved = true;
            return;
        }
        ctx.check("a moved point takes the road along", m_before < 0.01f && m_terrain->biomeWeight("Dirt", 79.0f, 20.0f) > 0.9f && tilt < 0.08f, "worst " + fmt(tilt, 3) + " m");
        ctx.check("the land far from it stays as it was", m_terrain->height(kAway.x, kAway.y) == m_away);
        ctx.pass();
    }
};
TB_TEST(Road, "world.road", "TerrainSpline: a road is level across and painted; moving a point re-shapes the land around it");

/// Roads across rivers, deep and shallow, one following the ground and one on its own height: the channel stays as
/// deep as the river dug it, the banks stay above the water, and the road comes down to it gently.
class Ford : public Test {
    ve::Terrain* m_terrain = nullptr;
    struct Crossing {
        float z, width, depth;
    };
    static constexpr Crossing kRivers[] = {{-70.0f, 12.0f, 1.6f}, {0.0f, 5.0f, 0.6f}, {70.0f, 7.0f, 0.25f}};
    static constexpr float kRoads[] = {-50.0f, 50.0f};
    struct Bare {
        float height, surface; ///< of the ground, and of the water there or nearest
        bool wet;
    };
    std::vector<Bare> m_bare; ///< the land without roads, by sample()

    template <class F>
    void sample(F&& f) const
    {
        size_t i = 0;
        for (const Crossing& c : kRivers)
            for (float x : kRoads)
                for (float dz = -14.0f; dz <= 14.0f; dz += 1.0f)
                    for (float dx = -9.0f; dx <= 9.0f; dx += 1.0f) f(i++, c, glm::vec2(x + dx, c.z + dz), dx, dz);
    }
    void setup(Context& ctx) override
    {
        m_terrain = &land(ctx, 6.0f);
        for (const Crossing& c : kRivers) {
            auto& river = ctx.spawn<ve::River>();
            river.width = c.width;
            river.depth = c.depth;
            river.edgeNoise = 0.0f;
            river.addComponent<ve::Spline>().setPoints({{{-120.0f, 0.0f, c.z}}, {{0.0f, 0.0f, c.z + 2.0f}}, {{120.0f, 0.0f, c.z}}});
        }
    }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() < 5 || m_terrain->version() == 0) return;
        if (m_bare.empty()) {
            sample([&](size_t, const Crossing&, glm::vec2 p, float, float) {
                const ve::WaterSample w = m_terrain->water(p.x, p.y);
                m_bare.push_back({m_terrain->height(p.x, p.y), w.surface, w.wet});
            });
            for (float x : kRoads) {
                auto& road = ctx.spawn<ve::TerrainSpline>();
                road.width = 6.0f;
                road.followGround = x < 0.0f;
                road.addComponent<ve::Spline>().setPoints({{{x, kBase + 3.0f, -110.0f}}, {{x, kBase + 3.0f, 0.0f}}, {{x, kBase + 3.0f, 110.0f}}});
            }
            m_version = m_terrain->version();
            return;
        }
        if (m_terrain->version() == m_version) return;
        float dammed[3] = {}, spilt = 0.0f, step = 0.0f;
        sample([&](size_t i, const Crossing& c, glm::vec2 p, float dx, float dz) {
            const size_t river = size_t(&c - kRivers);
            const float h = m_terrain->height(p.x, p.y);
            const Bare& bare = m_bare[i];
            if (bare.wet && std::abs(dz) < 0.5f * c.width - 1.0f) dammed[river] = std::max(dammed[river], h - bare.height);
            else if (!bare.wet && std::abs(dz) < 0.5f * c.width + 4.0f) spilt = std::max(spilt, std::min(bare.surface, bare.height) - h);
            if (std::abs(dx) < 2.0f) step = std::max(step, std::abs(m_terrain->height(p.x, p.y + 1.0f) - h));
        });
        for (size_t k = 0; k < 3; ++k)
            ctx.check("a road doesn't dam a river " + fmt(kRivers[k].depth, 2) + " m deep", dammed[k] < 0.03f, "raises its bed by up to " + fmt(dammed[k], 2) + " m");
        ctx.check("nor opens its banks", spilt < 0.05f, fmt(spilt, 2) + " m below the water");
        ctx.check("it comes down to the water without a wall", step < 1.3f, fmt(step, 2) + " m in a metre");
        ctx.pass();
    }
    uint64_t m_version = 0;
};
TB_TEST(Ford, "world.road_ford", "Roads across rivers of any depth leave the channel open and the banks closed");

/// Areas of a biome: a circle and a corridor, over the land's own biomes and under a road.
class BiomeMask : public Test {
    ve::Terrain* m_terrain = nullptr;
    ve::TerrainMask* m_circle = nullptr;
    uint64_t m_version = 0;
    int m_step = 0;
    void setup(Context& ctx) override
    {
        m_terrain = &land(ctx, 0.0f);
        ve::TerrainBiome sand;
        sand.name = "Sand"; // (all over the land by its own rules)
        sand.coverage = 1.0f;
        sand.coverageFrequency = 0.0f;
        m_terrain->biomes.push_back(sand);
        auto& circle = ctx.spawn("Circle");
        circle.transform().setPosition({-60.0f, kBase, 0.0f});
        m_circle = &circle.addComponent<ve::TerrainMask>();
        m_circle->biome = "Grass";
        m_circle->radius = 20.0f;
        auto& strip = ctx.spawn("Strip");
        strip.addComponent<ve::Spline>().setPoints({{{20.0f, kBase, -80.0f}}, {{20.0f, kBase, 80.0f}}});
        auto& corridor = strip.addComponent<ve::TerrainMask>();
        corridor.biome = "Dirt";
        corridor.strength = 0.5f;
        corridor.width = 20.0f;
    }
    float at(const char* biome, float x, float z) const { return m_terrain->biomeWeight(biome, x, z); }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() < 5 || m_terrain->version() == m_version) return;
        if (m_step++ == 0) {
            ctx.check("the land has its own biome", at("Sand", -100.0f, 60.0f) > 0.99f);
            ctx.check("a circle lays an earlier one over it", at("Grass", -60.0f, 0.0f) > 0.99f && at("Grass", -35.0f, 0.0f) < 0.01f, fmt(at("Grass", -60.0f, 0.0f), 2));
            ctx.check("a corridor half of another", std::abs(at("Dirt", 20.0f, 30.0f) - 0.5f) < 0.02f && std::abs(at("Sand", 20.0f, 30.0f) - 0.5f) < 0.02f, fmt(at("Dirt", 20.0f, 30.0f), 2));
            m_version = m_terrain->version();
            m_circle->transform().setPosition({-60.0f, kBase, 60.0f});
            return;
        }
        ctx.check("it moves with its object", at("Grass", -60.0f, 60.0f) > 0.99f && at("Sand", -60.0f, 0.0f) > 0.99f);
        ctx.pass();
    }
};
TB_TEST(BiomeMask, "world.biome_mask", "TerrainMask: a circle and a corridor of a biome over the land's own");

/// A road whose material takes on the colour of the two biomes it runs through.
class RoadTint : public Test {
    std::filesystem::path m_file = std::filesystem::temp_directory_path() / "ve_testbed_road.material";
    ve::Terrain* m_terrain = nullptr;
    ve::TerrainSpline* m_road = nullptr;
    ~RoadTint() override
    {
        std::error_code ec;
        std::filesystem::remove(m_file, ec);
    }
    void setup(Context& ctx) override
    {
        std::ofstream(m_file) << R"({"version": 1, "mode": "Ground", "baseColor": [0.4, 0.3, 0.2, 1.0], "vertexColorWeight": 1})";
        m_terrain = &land(ctx, 0.0f);
        ve::TerrainBiome red, dark;
        red.name = "Red";
        red.color = red.color2 = {0.6f, 0.3f, 0.1f};
        red.coverage = 1.0f;
        red.coverageFrequency = 0.0f;
        dark.name = "Dark";
        dark.color = dark.color2 = {0.1f, 0.15f, 0.05f};
        dark.coverage = 0.0f;
        m_terrain->biomes.push_back(red); // (all of the land, by its own rules)
        m_terrain->biomes.push_back(dark);
        auto& jungle = ctx.spawn("Jungle");
        jungle.transform().setPosition({60.0f, kBase, 0.0f});
        auto& mask = jungle.addComponent<ve::TerrainMask>();
        mask.biome = "Dark";
        mask.radius = 55.0f;
        mask.falloff = 2.0f;
        m_road = &ctx.spawn<ve::TerrainSpline>();
        m_road->addComponent<ve::Spline>().setPoints({{{-90.0f, kBase, 0.0f}}, {{90.0f, kBase, 0.0f}}});
        m_road->material = m_file.generic_string();
        m_road->biome = "Dirt"; // (its own paint is not the land)
        m_road->landTint = 1.0f;
        m_road->markDirty();
    }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() < 5 || !m_terrain->data()) return;
        const glm::vec3 own(0.4f, 0.3f, 0.2f), red(0.6f, 0.3f, 0.1f), dark(0.1f, 0.15f, 0.05f);
        auto at = [](const std::vector<glm::vec3>& t, float d) { return t[size_t(d / ve::TerrainSpline::kTintStep)]; };
        auto near = [](glm::vec3 a, glm::vec3 b) { return glm::length(a - b) < 0.03f; };
        const std::vector<glm::vec3> full = m_road->landTints();
        if (!ctx.check("one every few metres", full.size() == 46, std::to_string(full.size()))) return ctx.fail("no tints");
        ctx.check("all the way: the first biome's colour", near(at(full, 20.0f) * own, red), fmt((at(full, 20.0f) * own).x, 2));
        ctx.check("and the second's further on", near(at(full, 150.0f) * own, dark), fmt((at(full, 150.0f) * own).x, 2));
        float step = 0.0f;
        for (size_t i = 1; i < full.size(); ++i) step = std::max(step, std::abs(full[i].x - full[i - 1].x));
        ctx.check("without a hard edge between them", step < 0.45f, fmt(step, 2));
        const std::string state = m_road->terrainState();
        m_road->landTint = 0.5f;
        ctx.check("half way: between its own and the land's", near(at(m_road->landTints(), 20.0f) * own, (own + red) * 0.5f));
        m_road->landTint = 0.0f;
        ctx.check("none: as the material is", m_road->landTints().empty());
        ctx.check("the land isn't made again for it", m_road->terrainState() == state);
        ctx.pass();
    }
};
TB_TEST(RoadTint, "world.road_tint", "TerrainSpline::landTint: the road's material takes on the colour of the biomes it runs through");

/// A river to the sea, a stream into it and a pool.
class Rivers : public Test {
    ve::Terrain* m_terrain = nullptr;
    ve::River* m_river = nullptr;
    ve::River* m_stream = nullptr;
    ve::Lake* m_pool = nullptr;
    static constexpr glm::vec2 kPool{-80.0f, 80.0f};

    void setup(Context& ctx) override
    {
        m_terrain = &land(ctx, 3.0f);
        m_river = &ctx.spawn<ve::River>();
        m_river->width = 10.0f;
        m_river->depth = 2.0f;
        m_river->edgeNoise = 0.0f;
        m_river->bedBiome = "Dirt";
        m_river->addComponent<ve::Spline>().setPoints({{{-110.0f, 0.0f, 0.0f}}, {{-30.0f, 0.0f, 10.0f}}, {{40.0f, 0.0f, -10.0f}}, {{110.0f, 0.0f, 0.0f}}});
        m_stream = &ctx.spawn<ve::River>();
        m_stream->width = 4.0f;
        m_stream->depth = 0.8f;
        m_stream->edgeNoise = 0.0f;
        m_stream->addComponent<ve::Spline>().setPoints({{{-30.0f, 0.0f, 90.0f}}, {{-25.0f, 0.0f, 50.0f}}, {{-30.0f, 0.0f, 10.0f}}});
        m_stream->joinsInto = m_river;
        m_pool = &ctx.spawn<ve::Lake>();
        m_pool->transform().setPosition({kPool.x, kBase - 1.0f, kPool.y});
        m_pool->depth = 2.5f;
        m_pool->shelf = 6.0f;
        m_pool->addComponent<ve::Spline>().setPoints({{{16, 0, 0}}, {{0, 0, 16}}, {{-16, 0, 0}}, {{0, 0, -16}}});
    }
    void update(Context& ctx, float) override
    {
        const auto data = m_terrain->data();
        if (ctx.frame() < 5 || !data || data->riverCount() < 2) return;
        float rise = 0.0f, streamEnd = 0.0f;
        for (size_t i = 0; i < data->riverCount(); ++i) {
            const auto& surface = data->riverProfile(i);
            for (size_t k = 1; k < surface.size(); ++k) rise = std::max(rise, surface[k] - surface[k - 1]);
            if (data->riverId(i) == m_stream->id()) streamEnd = surface.back();
        }
        ctx.check("water never runs uphill", rise <= 1e-4f, fmt(rise, 4) + " m");
        const auto path = m_river->spline()->path();
        float wrong = 0.0f, bank = 1e9f, slowest = 1e9f, bed = 1.0f;
        for (float d = 20.0f; d < path->length() - 20.0f; d += 11.0f) {
            const auto s = path->at(d);
            const ve::WaterSample w = m_terrain->water(s.position.x, s.position.z);
            wrong = std::max(wrong, std::abs(w.depth - m_river->depth));
            slowest = std::min(slowest, glm::dot(w.flow, glm::normalize(glm::vec2(s.tangent.x, s.tangent.z))));
            bed = std::min(bed, m_terrain->biomeWeight("Dirt", s.position.x, s.position.z));
            const float closest = m_stream->spline()->path()->closest(s.position, 30.0f).separation;
            if (std::isfinite(closest) && closest < 20.0f) continue; // (the other water cuts the bank)
            for (float side : {-1.0f, 1.0f}) {
                const glm::vec3 b = s.position + rightOf(s) * side * (0.5f * m_river->width + 0.4f * m_river->bankFalloff);
                bank = std::min(bank, m_terrain->height(b.x, b.z) - w.surface);
            }
        }
        ctx.check("the channel is carved to its depth", wrong < 0.3f, "within " + fmt(wrong, 2) + " m");
        ctx.check("the banks hold the water", bank > 0.0f, "lowest " + fmt(bank, 2) + " m above it");
        ctx.check("it flows downstream", slowest > 0.02f, fmt(slowest, 2) + " m/s");
        ctx.check("its bed is painted", bed > 0.5f, fmt(bed, 2));
        const float there = m_terrain->water(-30.0f, 10.0f).surface;
        ctx.check("a stream ends at the river's height", std::abs(streamEnd - there) < 0.05f, fmt(streamEnd, 2) + " and " + fmt(there, 2) + " m");
        const ve::WaterSample pool = m_terrain->water(kPool.x, kPool.y), dry = m_terrain->water(80.0f, 80.0f);
        ctx.check("a lake is as deep as it says, at its level",
                  pool.wet && pool.body == m_pool->id() && std::abs(pool.depth - m_pool->depth) < 0.3f && std::abs(pool.surface - (kBase - 1.0f)) < 0.01f, fmt(pool.depth, 2) + " m");
        ctx.check("the land beside is dry", !dry.wet);
        ctx.pass();
    }
};
TB_TEST(Rivers, "world.rivers", "River and Lake: levels fall downstream, carved beds, banks that hold, joins, flow");

/// Something wading in and out, splashes, a crate afloat in a lake, a barrel carried by a river.
class InWater : public Test {
    static constexpr float kLevel = kBase - 0.5f;
    ve::Terrain* m_terrain = nullptr;
    ve::GameObject* m_wader = nullptr;
    ve::GameObject* m_crate = nullptr;
    ve::GameObject* m_barrel = nullptr;
    int m_enter = 0, m_leave = 0, m_deeper = 0, m_shallower = 0, m_ripples = 0, m_splashes = 0;
    float m_t = 0.0f, m_barrelStart = 0.0f;
    bool m_started = false, m_splashed = false;

    float timeout() const override { return 60.0f; }
    void setup(Context& ctx) override
    {
        m_terrain = &land(ctx, 0.0f);
        ve::Lake& lake = ctx.spawn<ve::Lake>();
        lake.transform().setPosition({0.0f, kLevel, 60.0f});
        lake.depth = 3.0f;
        lake.shelf = 6.0f;
        lake.edgeNoise = 0.0f;
        lake.addComponent<ve::Spline>().setPoints({{{20, 0, 0}}, {{0, 0, 20}}, {{-20, 0, 0}}, {{0, 0, -20}}});
        ve::River& river = ctx.spawn<ve::River>();
        river.width = 12.0f;
        river.depth = 2.0f;
        river.edgeNoise = 0.0f;
        river.flowSpeed = 1.0f;
        river.addComponent<ve::Spline>().setPoints({{{-110.0f, 0.0f, -40.0f}}, {{110.0f, 0.0f, -40.0f}}});
        if (!ctx.root().scene().findFirst<ve::WaterSurface>()) ctx.spawn<ve::WaterSurface>();
        ctx.lookAt({0.0f, kBase + 15.0f, 20.0f}, {0.0f, kBase, 0.0f});
    }
    /// A box (a 0.8 m side) of `mass` kg that floats.
    ve::GameObject& floats(Context& ctx, const char* name, glm::vec3 at, float mass)
    {
        ve::GameObject& o = box(ctx, name, at, glm::vec3(0.4f), {0.8f, 0.6f, 0.4f, 1.0f}, ve::BodyType::Dynamic, false);
        auto& body = o.addComponent<ve::Rigidbody>(ve::Collider{}, ve::BodyType::Dynamic);
        body.shape = ve::ColliderShape::Box;
        body.shapeSize = glm::vec3(0.8f);
        body.mass = mass;
        o.addComponent<ve::Buoyancy>();
        return o;
    }
    void update(Context& ctx, float dt) override
    {
        auto* surface = ctx.root().scene().findFirst<ve::WaterSurface>();
        if (!m_started) {
            const auto data = m_terrain->data();
            if (!surface || !data || data->riverCount() == 0 || !m_terrain->water(0.0f, 60.0f).wet) return;
            m_started = true;
            m_wader = &ctx.spawn("Wader");
            m_wader->transform().setPosition({0.0f, kBase, 30.0f});
            auto& d = m_wader->addComponent<ve::WaterDisturber>();
            d.depthMarks = {0.3f};
            d.onWater = [this](ve::WaterDisturber&, const ve::WaterEvent& e) {
                if (e.kind == ve::WaterEvent::Enter) ++m_enter;
                if (e.kind == ve::WaterEvent::Leave) ++m_leave;
                if (e.kind == ve::WaterEvent::DepthPast) ++(e.deeper ? m_deeper : m_shallower);
            };
            m_crate = &floats(ctx, "Crate", {5.0f, kLevel + 1.0f, 60.0f}, 150.0f); // (150 of 512 kg displaced: 29 % under)
            m_barrel = &floats(ctx, "Barrel", {-60.0f, m_terrain->water(-60.0f, -40.0f).surface, -40.0f}, 150.0f);
            m_barrelStart = m_barrel->transform().position().x;
            return;
        }
        for (const ve::WaterImpulse& i : surface->impulses()) {
            if (std::abs(i.push - 0.27f) < 0.001f) ++m_splashes;
            else if (glm::distance(glm::vec2(i.position.x, i.position.z), glm::vec2(m_wader->transform().position().x, m_wader->transform().position().z)) < 0.5f) ++m_ripples;
        }
        m_t += dt;
        const float in = glm::clamp(m_t < 3.0f ? m_t / 3.0f : 1.0f - (m_t - 3.0f) / 2.0f, 0.0f, 1.0f); // 3 s in, 2 s back out
        const float z = 30.0f + 20.0f * in;
        m_wader->transform().setPosition({0.0f, m_terrain->height(0.0f, z), z});
        if (!m_splashed && m_t > 1.0f) {
            m_splashed = true;
            surface->splash({-5.0f, kLevel, 60.0f}, 0.5f, 0.27f);
            surface->splash({80.0f, kBase, 60.0f}, 0.5f, 0.27f); // (dry land)
        }
        if (m_t < 9.0f) return;
        ctx.check("in, past 0.3 m, back, out: once each", m_enter == 1 && m_leave == 1 && m_deeper == 1 && m_shallower == 1,
                  std::to_string(m_enter) + " " + std::to_string(m_deeper) + " " + std::to_string(m_shallower) + " " + std::to_string(m_leave));
        ctx.check("wading makes ripples", m_ripples > 30, std::to_string(m_ripples));
        ctx.check("a splash in water counts, one on land doesn't", m_splashes == 1, std::to_string(m_splashes));
        const float under = m_crate->getComponent<ve::Buoyancy>()->submerged();
        const float speed = std::abs(m_crate->getComponent<ve::Rigidbody>()->linearVelocity().y);
        ctx.check("a crate floats as deep as its weight", under > 0.15f && under < 0.45f && speed < 0.3f, fmt(under * 100.0f, 0) + " % under, 29 expected");
        const float drifted = m_barrel->transform().position().x - m_barrelStart;
        ctx.check("the river takes a barrel along", drifted > 2.0f && drifted < 12.0f, fmt(drifted) + " m in 9 s at 1 m/s");
        ctx.pass();
    }
};
TB_TEST(InWater, "world.in_water", "WaterDisturber's events and ripples, splashes, Buoyancy: floating and drifting");

/// Brushes: a hill raised, a biome painted; only there; the edits go through JSON and can be cleared.
class Brushes : public Test {
    static constexpr glm::vec2 kHill{40.0f, 40.0f}, kSand{70.0f, 40.0f}, kAway{-60.0f, -60.0f};
    ve::Terrain* m_terrain = nullptr;
    float m_before = 0.0f, m_away = 0.0f, m_raised = 0.0f;
    uint64_t m_version = 0;
    int m_step = 0;
    ve::Json m_edits;

    void setup(Context& ctx) override { m_terrain = &land(ctx, 2.0f); }
    float hill() const { return m_terrain->height(kHill.x, kHill.y) - m_before; }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() < 5 || m_terrain->version() == m_version) return;
        // (A rebuild is throttled: wait for the one that has the last edit.)
        if (m_step == 0) {
            m_before = m_terrain->height(kHill.x, kHill.y);
            m_away = m_terrain->height(kAway.x, kAway.y);
            ve::Terrain::Brush raise, paint;
            raise.radius = 8.0f;
            raise.strength = 1.0f;
            for (int i = 0; i < 30; ++i) m_terrain->applyBrush(raise, kHill, 0.05f);
            paint.mode = ve::Terrain::Brush::Mode::Paint;
            paint.radius = 6.0f;
            paint.strength = 1.0f;
            paint.biome = 1;
            for (int i = 0; i < 10; ++i) m_terrain->applyBrush(paint, kSand, 0.05f);
        } else if (m_step == 1) {
            m_raised = hill();
            ctx.check("the ground rises under the brush", m_raised > 5.0f, fmt(m_raised) + " m");
            ctx.check("the biome is painted", m_terrain->biomeWeight("Dirt", kSand.x, kSand.y) > 0.9f, fmt(m_terrain->biomeWeight("Dirt", kSand.x, kSand.y), 2));
            ctx.check("nothing changes elsewhere", m_terrain->height(kAway.x, kAway.y) == m_away && m_terrain->editedTiles() > 0);
            glm::vec4 area(0.0f);
            const bool local = m_terrain->changedOnlyIn(m_version, area);
            ctx.check("it says which part changed", local && area.x > 0.0f && area.y > 0.0f && area.z > kSand.x && area.z < 120.0f,
                      fmt(area.x) + ", " + fmt(area.y) + " to " + fmt(area.z) + ", " + fmt(area.w));
            m_edits = m_terrain->editsJson();
            m_terrain->clearEdits();
        } else if (m_step == 2) {
            ctx.check("cleared: the land is as before", std::abs(hill()) < 0.01f && m_terrain->editedTiles() == 0, fmt(hill(), 2) + " m");
            m_terrain->setEditsJson(m_edits);
        } else {
            ctx.check("the same edits from a file", std::abs(hill() - m_raised) < 0.05f && m_terrain->biomeWeight("Dirt", kSand.x, kSand.y) > 0.9f, fmt(hill()) + " m");
            ctx.pass();
        }
        m_version = m_terrain->version();
        ++m_step;
    }
};
TB_TEST(Brushes, "world.brushes", "Terrain::applyBrush: raising and painting change only their area; edits saved, cleared and restored");

class Heightmap : public Test {
    void setup(Context&) override {}
    fs::path m_file = fs::temp_directory_path() / "ve_testbed_heightmap.r16";
    ~Heightmap() override
    {
        std::error_code ec;
        fs::remove(m_file, ec);
    }
    void update(Context& ctx, float) override
    {
        { // black at -x to white at +x
            std::ofstream out(m_file, std::ios::binary);
            for (int j = 0; j < 65; ++j)
                for (int i = 0; i < 65; ++i) {
                    const auto v = uint16_t(std::lround(double(i) / 64.0 * 65535.0));
                    out.put(char(v & 0xff)).put(char(v >> 8));
                }
        }
        ve::TerrainShape shape;
        shape.size = 128.0f;
        shape.borderStart = shape.borderEnd = 1e6f;
        shape.heightmap = m_file.string();
        shape.heightRange = {0.0f, 100.0f};
        shape.heightmapData = ve::TerrainHeightmap::load(shape.heightmap);
        ctx.check("read", shape.heightmapData && shape.heightmapData->width == 65);
        const auto at = [&](float x, float z) { return ve::TerrainData(shape, glm::vec3(0.0f), {ve::TerrainBiome{}}, {}, 8u << 20).height(x, z); };
        const float west = at(-32.0f, 0.0f), east = at(32.0f, 10.0f);
        ctx.check("its greys are the ground's heights", std::abs(west - 25.0f) < 0.05f && std::abs(east - 75.0f) < 0.05f, fmt(west, 2) + " and " + fmt(east, 2) + " m");
        shape.proceduralOnHeightmap = 1.0f;
        shape.noiseAmplitude = 8.0f;
        const float moved = std::abs(at(-32.0f, 0.0f) - west);
        ctx.check("detail can be laid on top", moved > 0.01f && moved < 8.0f, fmt(moved, 2) + " m");
        ctx.pass();
    }
};
TB_TEST(Heightmap, "world.heightmap", "TerrainShape::heightmap: a 16-bit file's greys as heights, with procedural detail on top");

/// Sectors written to files and read back are the land that is generated; a moved stamp outdates those it touched.
class CookedSectors : public Test {
    void setup(Context&) override {}
    fs::path m_dir = fs::temp_directory_path() / "ve_testbed_sectors";
    ~CookedSectors() override
    {
        std::error_code ec;
        fs::remove_all(m_dir, ec);
    }
    std::shared_ptr<ve::TerrainData> make(glm::vec3 hillAt, bool files) const
    {
        ve::TerrainShape shape;
        shape.size = 512.0f;
        shape.borderStart = 150.0f;
        shape.borderEnd = 240.0f;
        ve::TerrainBiome grass, rock;
        grass.name = "Grass";
        rock.name = "Rock";
        rock.minHeight = 12.0f;
        ve::TerrainStampShape hill;
        hill.mode = ve::TerrainStampShape::Mode::Raise;
        hill.radius = 20.0f;
        hill.height = 25.0f;
        auto data = std::make_shared<ve::TerrainData>(shape, glm::vec3(0.0f), std::vector<ve::TerrainBiome>{grass, rock},
                                                      std::vector<std::pair<glm::vec3, ve::TerrainStampShape>>{{hillAt, hill}}, 8u << 20);
        ve::TerrainData::Cooking c;
        if (files) c.cache = std::make_shared<ve::TerrainSectorCache>(m_dir);
        c.shapeHash = 1234;
        const float r = hill.radius + hill.falloff + 4.0f;
        c.sources.push_back({{hillAt.x - r, hillAt.z - r, hillAt.x + r, hillAt.z + r}, uint64_t(hillAt.x * 1000.0f) + 7u});
        data->setCooking(std::move(c));
        return data;
    }
    void update(Context& ctx, float) override
    {
        const glm::vec3 at(100.0f, 0.0f, 100.0f), moved(-100.0f, 0.0f, -100.0f);
        const auto cooker = make(at, true);
        const glm::ivec2 n = cooker->sectorCount();
        bool wrote = n == glm::ivec2(2, 2);
        for (int z = 0; z < n.y; ++z)
            for (int x = 0; x < n.x; ++x) wrote = cooker->cookSector(x, z) && wrote;
        ctx.check("2 x 2 sectors written", wrote);
        const auto cooked = make(at, true), live = make(at, false);
        float height = 0.0f, biome = 0.0f;
        for (float z = -250.0f; z <= 250.0f; z += 7.3f)
            for (float x = -250.0f; x <= 250.0f; x += 7.3f) {
                height = std::max(height, std::abs(cooked->height(x, z) - live->height(x, z)));
                biome = std::max(biome, std::abs(cooked->biomeWeight(1, x, z) - live->biomeWeight(1, x, z)));
            }
        ctx.check("read from the files, none generated", cooked->tilesFromCooked() > 0 && cooked->tilesGenerated() == 0);
        ctx.check("the same land", height < 0.01f && biome < 0.01f, fmt(height, 4) + " m, biomes " + fmt(biome, 4));
        const auto after = make(moved, true);
        std::string stale;
        for (int z = 0; z < n.y; ++z)
            for (int x = 0; x < n.x; ++x)
                if (!after->sectorCurrent(x, z)) stale += std::to_string(x) + std::to_string(z) + " ";
        ctx.check("a moved stamp outdates where it was and is", stale == "00 11 ", stale);
        ctx.pass();
    }
};
TB_TEST(CookedSectors, "world.cooked_sectors", "The terrain's sector files: the same land as generated, outdated only where something moved");

/// The sectors without a current file, by place: "00 31 " is (0, 0) and (3, 1).
std::string staleSectors(const ve::Terrain& terrain)
{
    const auto data = terrain.data();
    const glm::ivec2 n = data->sectorCount();
    std::string out;
    for (int z = 0; z < n.y; ++z)
        for (int x = 0; x < n.x; ++x)
            if (!data->sectorCurrent(x, z)) out += std::to_string(x) + std::to_string(z) + " ";
    return out;
}

/// The most two terrains of 1024 m differ anywhere: height (m), and weight of biome 1.
glm::vec2 landApart(const ve::Terrain& first, const ve::Terrain& second)
{
    const auto a = first.data(), b = second.data();
    glm::vec2 d(0.0f);
    for (float z = -510.0f; z <= 510.0f; z += 5.3f)
        for (float x = -510.0f; x <= 510.0f; x += 5.3f)
            d = glm::max(d, glm::abs(glm::vec2(a->height(x, z) - b->height(x, z), a->biomeWeight(1, x, z) - b->biomeWeight(1, x, z))));
    return d;
}

/// A heightmap or biome map written again outdates only the sectors that read what changed in it, and those that a river
/// or a road brings the change to; read together with what is generated again, the land is what it is without files.
class ImageSectors : public Test {
    fs::path m_dir = fs::temp_directory_path() / "ve_testbed_image_sectors";
    ve::AssetManager::CookOptions m_before;
    ve::Terrain* m_terrain = nullptr;
    ve::Terrain* m_live = nullptr; ///< the same land, never cooked
    std::vector<uint16_t> m_heights = std::vector<uint16_t>(kSide * kSide), m_regions = std::vector<uint16_t>(kPixels * kPixels);
    uint64_t m_version = 0, m_liveVersion = 0, m_far = 0;
    size_t m_step = 0;
    int m_writes = 0;
    static constexpr size_t kSide = 513, kPixels = 257; ///< every 2 m and every 4 m of 1024 m: 4 x 4 sectors
    static constexpr float kRange = 100.0f;

    struct Change {
        const char* what;
        glm::vec2 at;
        float radius;      ///< m; 0 = one sample
        bool region;       ///< the biome map, not the heightmap
        const char* stale; ///< the sectors (x, z) it outdates
    };
    static constexpr Change kChanges[] = {
        {"a hill outdates the sector it is in", {128.0f, 128.0f}, 40.0f, false, "22 "},
        {"one sample by a border outdates both sides", {254.0f, 128.0f}, 0.0f, false, "22 32 "},
        {"so does a patch of another biome", {128.0f, 128.0f}, 40.0f, true, "22 "},
        {"and a pixel of it by a border", {252.0f, 128.0f}, 0.0f, true, "22 32 "},
        {"a hill at a river's source outdates all of it, and the stream into it", {-470.0f, -400.0f}, 20.0f, false, "00 10 20 30 11 21 "},
        {"a hill under a road outdates the whole road", {-390.0f, 400.0f}, 20.0f, false, "03 13 23 33 "},
    };

    void write(const char* name, const std::vector<uint16_t>& values)
    {
        std::ofstream(m_dir / name, std::ios::binary).write(reinterpret_cast<const char*>(values.data()), std::streamsize(values.size() * 2));
        std::error_code ec;
        fs::last_write_time(m_dir / name, fs::file_time_type::clock::now() + std::chrono::seconds(5 * ++m_writes), ec);
    }
    void apply(const Change& c)
    {
        auto& values = c.region ? m_regions : m_heights;
        const size_t side = c.region ? kPixels : kSide;
        const float cell = 1024.0f / float(side - 1);
        for (size_t j = 0; j < side; ++j)
            for (size_t i = 0; i < side; ++i) {
                const float away = glm::distance(glm::vec2(float(i), float(j)) * cell - 512.0f, c.at);
                if (away > std::max(c.radius, 0.1f)) continue;
                uint16_t& v = values[j * side + i];
                v = c.region ? uint16_t(2 * 257) : uint16_t(v + uint16_t(8.0f / kRange * 65535.0f * (c.radius > 0.0f ? 1.0f - away / c.radius : 1.0f)));
            }
        write(c.region ? "biomes.r16" : "height.r16", values);
    }
    ve::Terrain& make(Context& ctx, const char* name) const
    {
        ve::Terrain& t = land(ctx, 0.0f);
        t.setName(name);
        t.size = 1024.0f;
        t.cellSize = 2.0f;
        t.backgroundCook = false;
        t.heightmap = (m_dir / "height.r16").string();
        t.heightRange = {0.0f, kRange};
        t.biomeMap = (m_dir / "biomes.r16").string();
        t.biomeMapNames = "Grass:1, Dirt:2";
        t.biomeMapBlend = 0.0f;
        return t;
    }
    void setup(Context& ctx) override
    {
        auto& assets = ve::GameObject::engine().assets();
        m_before = assets.cooking();
        std::error_code ec;
        fs::remove_all(m_dir, ec);
        fs::create_directories(m_dir, ec);
        assets.setCooking({.cacheDir = m_dir / "cooked", .useCooked = true, .cookOnDemand = false, .synchronous = false});
        for (size_t j = 0; j < kSide; ++j)
            for (size_t i = 0; i < kSide; ++i)
                m_heights[j * kSide + i] = uint16_t((0.5 + 0.08 * std::sin(double(i) * 0.05) * std::cos(double(j) * 0.04)) * 65535.0);
        std::fill(m_regions.begin(), m_regions.end(), uint16_t(257));
        write("height.r16", m_heights);
        write("biomes.r16", m_regions);
        m_terrain = &make(ctx, "Terrain");
        m_live = &make(ctx, "Live terrain");
        auto& river = ctx.spawn<ve::River>();
        river.addComponent<ve::Spline>().setPoints({{{-480.0f, 0.0f, -400.0f}}, {{0.0f, 0.0f, -400.0f}}, {{400.0f, 0.0f, -400.0f}}});
        auto& stream = ctx.spawn<ve::River>();
        stream.width = 4.0f;
        stream.addComponent<ve::Spline>().setPoints({{{0.0f, 0.0f, -60.0f}}, {{10.0f, 0.0f, -200.0f}}, {{0.0f, 0.0f, -400.0f}}});
        stream.joinsInto = &river;
        auto& road = ctx.spawn<ve::TerrainSpline>();
        road.addComponent<ve::Spline>().setPoints({{{-400.0f, 0.0f, 400.0f}}, {{0.0f, 0.0f, 390.0f}}, {{400.0f, 0.0f, 400.0f}}});
    }
    ~ImageSectors() override
    {
        ve::GameObject::engine().assets().setCooking(m_before);
        std::error_code ec;
        fs::remove_all(m_dir, ec);
    }
    void next()
    {
        m_version = m_terrain->version();
        m_liveVersion = m_live->version();
        apply(kChanges[m_step++]);
    }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() < 5) return;
        const glm::vec4 farAway(-500.0f, 10.0f, -270.0f, 240.0f); // (in sector 0, 2)
        std::string error;
        if (m_step == 0) {
            const int cooked = m_terrain->cookSectors(false, &error);
            ctx.check("every sector is cooked", cooked == 16 && staleSectors(*m_terrain).empty(), std::to_string(cooked) + " " + error);
            m_far = m_terrain->data()->areaStamp(farAway);
            return next();
        }
        if (m_terrain->version() == m_version || m_live->version() == m_liveVersion) return; // (until both have the new file)
        const Change& c = kChanges[m_step - 1];
        const std::string old = staleSectors(*m_terrain);
        ctx.check(c.what, old == c.stale, old);
        const glm::vec2 d = landApart(*m_terrain, *m_live);
        ctx.check("  with the rest from files, the same land", d.x < 0.01f && d.y < 0.01f && m_terrain->data()->tilesFromCooked() > 0 && m_live->data()->tilesFromCooked() == 0,
                  fmt(d.x, 4) + " m, biomes " + fmt(d.y, 4));
        ctx.check("  and what grows far from it stays", m_terrain->data()->areaStamp(farAway) == m_far);
        const int cooked = m_terrain->cookSectors(false, &error);
        ctx.check("  cooked again: only those", cooked == int(old.size() / 3) && staleSectors(*m_terrain).empty(), std::to_string(cooked) + " " + error);
        if (m_step == std::size(kChanges)) return ctx.pass();
        next();
    }
    float timeout() const override { return 60.0f; }
};
TB_TEST(ImageSectors, "world.image_sectors", "A changed heightmap or biome map outdates the cooked sectors it reaches, rivers and roads included, and no others");

/// Rivers that join by position: the first snapshot stamps the sectors as every later one does, and a change to a river
/// or to the ground under it outdates the sectors of the rivers flowing into it (and into those).
class RiverSectors : public Test {
    fs::path m_dir = fs::temp_directory_path() / "ve_testbed_river_sectors";
    ve::AssetManager::CookOptions m_before;
    ve::Terrain* m_terrain = nullptr;
    ve::Terrain* m_live = nullptr; ///< the same land, never cooked
    ve::River* m_river = nullptr;
    uint64_t m_version = 0, m_liveVersion = 0;
    size_t m_step = 0;

    struct Change {
        const char* what;
        glm::vec2 pit;     ///< where the brush digs one, inside one 128 m tile of edits; (0, 0) = the river is lowered instead
        const char* stale; ///< the sectors (x, z) it outdates
    };
    static constexpr Change kChanges[] = {
        {"a pit dug at a river's source outdates it, the stream into it and the brook into that", {-470.0f, -405.0f}, "00 10 20 30 11 21 31 "},
        {"so does lowering the river", {0.0f, 0.0f}, "00 10 20 30 11 21 31 "},
        {"a pit dug under a road outdates the whole road", {-405.0f, 405.0f}, "03 13 23 33 "},
        {"one beside the river outdates the sector it is in", {470.0f, -470.0f}, "30 "},
    };

    ve::Terrain& make(Context& ctx, const char* name) const
    {
        ve::Terrain& t = land(ctx, 4.0f);
        t.setName(name);
        t.size = 1024.0f;
        t.cellSize = 2.0f;
        t.backgroundCook = false;
        t.tileCacheMB = 1.0f; // (so that looking at all of it reads the files again)
        return t;
    }
    void setup(Context& ctx) override
    {
        auto& assets = ve::GameObject::engine().assets();
        m_before = assets.cooking();
        std::error_code ec;
        fs::remove_all(m_dir, ec);
        assets.setCooking({.cacheDir = m_dir / "cooked", .useCooked = true, .cookOnDemand = false, .synchronous = false});
        m_terrain = &make(ctx, "Terrain");
        m_live = &make(ctx, "Live terrain");
        auto& road = ctx.spawn<ve::TerrainSpline>();
        road.addComponent<ve::Spline>().setPoints({{{-400.0f, 0.0f, 400.0f}}, {{0.0f, 0.0f, 390.0f}}, {{400.0f, 0.0f, 400.0f}}});
    }
    /// The rivers arrive after the land, so the snapshot that is cooked is the first one that has them.
    void addRivers(Context& ctx)
    {
        m_version = m_terrain->version();
        m_liveVersion = m_live->version();
        // (No joinsInto: each ends in the next one's water.)
        auto& brook = ctx.spawn<ve::River>();
        brook.width = 3.0f;
        brook.addComponent<ve::Spline>().setPoints({{{450.0f, 0.0f, -100.0f}}, {{200.0f, 0.0f, -150.0f}}, {{10.0f, 0.0f, -200.0f}}});
        auto& stream = ctx.spawn<ve::River>();
        stream.width = 4.0f;
        stream.addComponent<ve::Spline>().setPoints({{{0.0f, 0.0f, -60.0f}}, {{10.0f, 0.0f, -200.0f}}, {{0.0f, 0.0f, -400.0f}}});
        m_river = &ctx.spawn<ve::River>();
        m_river->addComponent<ve::Spline>().setPoints({{{-480.0f, 0.0f, -400.0f}}, {{0.0f, 0.0f, -400.0f}}, {{400.0f, 0.0f, -400.0f}}});
    }
    ~RiverSectors() override
    {
        ve::GameObject::engine().assets().setCooking(m_before);
        std::error_code ec;
        fs::remove_all(m_dir, ec);
    }
    void next()
    {
        m_version = m_terrain->version();
        m_liveVersion = m_live->version();
        const Change& c = kChanges[m_step++];
        if (c.pit == glm::vec2(0.0f)) {
            m_river->surfaceOffset -= 1.5f;
            return;
        }
        ve::Terrain::Brush dig;
        dig.mode = ve::Terrain::Brush::Mode::Lower;
        dig.radius = 18.0f;
        dig.strength = 1.0f;
        for (ve::Terrain* t : {m_terrain, m_live})
            for (int i = 0; i < 20; ++i) t->applyBrush(dig, c.pit, 0.05f);
    }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() < 5) return;
        if (!m_river) return addRivers(ctx);
        if (m_terrain->version() == m_version || m_live->version() == m_liveVersion) return; // (until both have the change)
        std::string error;
        if (m_step == 0) {
            const auto data = m_terrain->data();
            int joined = 0;
            for (size_t i = 0; i < data->riverCount(); ++i) joined += data->riverLinks(i).mouthRiver >= 0 ? 1 : 0;
            ctx.check("the brook and the stream join by position", joined == 2, std::to_string(joined));
            const int cooked = m_terrain->cookSectors(true, &error);
            const std::string stale = staleSectors(*m_terrain);
            ctx.check("every sector is cooked, and current in the next snapshot", cooked == 16 && stale.empty(), std::to_string(cooked) + " " + error + stale);
            return next();
        }
        const Change& c = kChanges[m_step - 1];
        const std::string old = staleSectors(*m_terrain);
        ctx.check(c.what, old == c.stale, old);
        const glm::vec2 d = landApart(*m_terrain, *m_live);
        ctx.check("  with the rest from files, the same land", d.x < 0.01f && d.y < 0.01f && m_terrain->data()->tilesFromCooked() > 0 && m_live->data()->tilesFromCooked() == 0,
                  fmt(d.x, 4) + " m, biomes " + fmt(d.y, 4));
        const int cooked = m_terrain->cookSectors(false, &error);
        const std::string stale = staleSectors(*m_terrain);
        ctx.check("  cooked again: only those", cooked == int(old.size() / 3) && stale.empty(), std::to_string(cooked) + " " + error + stale);
        if (m_step == std::size(kChanges)) return ctx.pass();
        next();
    }
    float timeout() const override { return 60.0f; }
};
TB_TEST(RiverSectors, "world.river_sectors", "Cooked sectors with rivers joined by position: current after cooking, outdated by changes to the rivers they flow into");

/// Slope, shade, flow, water distance and moisture around a hill and a flooded pit; their files; rules on them.
class EnvironmentMaps : public Test {
    void setup(Context&) override {}
    fs::path m_dir = fs::temp_directory_path() / "ve_testbed_maps";
    ~EnvironmentMaps() override
    {
        std::error_code ec;
        fs::remove_all(m_dir, ec);
    }
    float timeout() const override { return 120.0f; }
    void update(Context& ctx, float) override
    {
        using M = ve::TerrainMap;
        ve::TerrainShape flat;
        flat.size = 1024.0f;
        flat.baseHeight = 50.0f;
        flat.noiseAmplitude = 0.0f;
        flat.waves = glm::vec3(0.0f);
        flat.borderStart = flat.borderEnd = 1e6f;
        ve::TerrainStampShape hill, pit;
        hill.mode = pit.mode = ve::TerrainStampShape::Mode::Raise;
        hill.radius = 40.0f;
        hill.falloff = 260.0f;
        hill.height = 150.0f;
        pit.radius = 50.0f;
        pit.falloff = 60.0f;
        pit.height = -70.0f; // (below the sea: a lake)
        pit.exponent = 1.0f;
        auto data = std::make_shared<ve::TerrainData>(
            flat, glm::vec3(0.0f), std::vector<ve::TerrainBiome>{ve::TerrainBiome{}},
            std::vector<std::pair<glm::vec3, ve::TerrainStampShape>>{{{-250.0f, 0.0f, -250.0f}, hill}, {{250.0f, 0.0f, 250.0f}, pit}}, 8u << 20);
        ve::TerrainData::Cooking cooking;
        cooking.cache = std::make_shared<ve::TerrainSectorCache>(m_dir);
        cooking.shapeHash = 99;
        data->setCooking(std::move(cooking));
        const ve::TerrainMapBake first = ve::bakeTerrainMaps(*data, {}, 0.0f, m_dir / "maps");
        const auto baked = ve::TerrainMaps::open(m_dir / "maps");
        if (!ctx.check("baked into files, 256 m chunks", baked && first.error.empty() && first.chunks == 16 && first.written == 16 && baked->sectorCount() == glm::ivec2(4, 4), first.error)) return ctx.pass();
        const ve::TerrainMaps& maps = *baked;
        const auto compare = [&](const char* what, M map, glm::vec2 high, glm::vec2 low, float by) {
            const float a = maps.value(map, high), b = maps.value(map, low);
            ctx.check(what, a > b + by, fmt(a, 2) + " and " + fmt(b, 2));
        };
        compare("slope: a hillside over the plain", M::Slope, {-250.0f, -100.0f}, {300.0f, -300.0f}, 0.1f);
        compare("shade: a pit over the plain", M::Shade, {250.0f, 250.0f}, {-300.0f, 300.0f}, 0.05f);
        compare("flow: a hill's foot over its top", M::Flow, {-60.0f, -60.0f}, {-250.0f, -250.0f}, 0.1f);
        compare("moisture: a lake's shore over far away", M::Moisture, {250.0f, 320.0f}, {-300.0f, 300.0f}, 0.4f);
        const float near = maps.value(M::WaterDistance, {250.0f, 330.0f}), far = maps.value(M::WaterDistance, {-300.0f, 300.0f});
        ctx.check("distance to water", near < 60.0f && far > 400.0f, fmt(near, 0) + " and " + fmt(far, 0) + " m");
        const ve::TerrainMapBake again = ve::bakeTerrainMaps(*data, {}, 0.0f, m_dir / "maps");
        ctx.check("the same ground: no chunk is written again", again.written == 0 && again.error.empty() && maps.current(*data, {}, 0.0f));
        // A mound in one corner: the maps are out of date, and a bake replaces some chunks.
        ve::TerrainStampShape mound = hill;
        mound.radius = 10.0f;
        mound.falloff = 40.0f;
        mound.height = 12.0f;
        const ve::TerrainData changed(flat, glm::vec3(0.0f), std::vector<ve::TerrainBiome>{ve::TerrainBiome{}},
                                      std::vector<std::pair<glm::vec3, ve::TerrainStampShape>>{{{-250.0f, 0.0f, -250.0f}, hill}, {{250.0f, 0.0f, 250.0f}, pit}, {{430.0f, 0.0f, -430.0f}, mound}}, 8u << 20);
        ve::TerrainMapSettings wet;
        wet.rainfall = 0.6f;
        ctx.check("out of date: other ground, other settings, another water level", !maps.current(changed, {}, 0.0f) && !maps.current(*data, wet, 0.0f) && !maps.current(*data, {}, 3.0f));
        const ve::TerrainMapBake third = ve::bakeTerrainMaps(changed, {}, 0.0f, m_dir / "maps");
        ctx.check("a small change replaces only some chunks", third.written > 0 && third.written < 16, std::to_string(third.written) + " of 16");
        // Settings: beside the maps, or in the world.json they belong to, which keeps its text.
        const fs::path world = m_dir / "world", folder = world / "baked/maps";
        fs::create_directories(world);
        std::ofstream(world / "world.json") << "{\n  \"size\": 1024,\n  \"layers\": [{\"id\": \"base\"}]\n}\n";
        bool kept = wet.save(m_dir / "maps") && ve::TerrainMapSettings::load(m_dir / "maps") == wet && wet.save(folder) && ve::TerrainMapSettings{}.save(folder) && wet.save(folder);
        std::ifstream in(world / "world.json");
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        kept = kept && ve::TerrainMapSettings::load(folder) == wet && text.starts_with("{\n  \"size\": 1024,\n  \"layers\": [{\"id\": \"base\"}],\n  \"maps\": {") && text.ends_with("}\n}\n");
        ctx.check("settings are kept, in world.json too", kept, text);
        std::string error;
        const auto rules = ve::TerrainMapRule::parse("moisture:0.5..1~0.1, waterDistance:0..80, wetness:1..2", &error);
        ctx.check("rules: a range, its fade, an unknown name reported",
                  rules.size() == 2 && !error.empty() && rules[0].factor(0.7f) == 1.0f && rules[0].factor(0.3f) == 0.0f && rules[1].factor(200.0f) == 0.0f, error);
        error.clear();
        const auto turned = ve::TerrainMapRule::parse("!moisture:0.5..1~0.1, ! waterDepth:0.1..32, moisture:wet, slope", &error);
        ctx.check("a rule turned round: nothing within, everything beyond its fade",
                  turned.size() == 2 && turned[0].outside && turned[0].factor(0.7f) == 0.0f && turned[0].factor(0.3f) == 1.0f && std::abs(turned[0].factor(0.45f) - 0.5f) < 1e-4f && turned[1].outside &&
                      turned[1].map == ve::TerrainMap::WaterDepth && error.find("moisture:wet") != std::string::npos && error.find("'slope'") != std::string::npos, error);
        const auto range = ve::FieldRange::parse("80..0~20");
        ctx.check("a range's text", range && *range == ve::FieldRange{0.0f, 80.0f, 20.0f} && range->text() == "0..80~20" && ve::FieldRange{0.25f, 1.0f}.text() == "0.25..1" && !ve::FieldRange::parse("80"));
        ctx.pass();
    }
};
TB_TEST(EnvironmentMaps, "world.environment_maps", "TerrainMaps: slope, shade, flow, moisture and water distance, baked into chunks, out of date when the ground changes, and rules on them");

} // namespace
