// ve::worldgen (docs/28-world-builder.md): what the erosion promises, on small grids, and a small bake on a Terrain.

#include "TestUtil.hpp"

#include <ve/scene/Prefab.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/worldgen/Bake.hpp>
#include <ve/worldgen/Check.hpp>
#include <ve/worldgen/LandEditor.hpp>
#include <ve/worldgen/NewWorld.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <stdexcept>
#include <string>

namespace {

using namespace tb;
using namespace ve::worldgen;

/// A hilly island-free test land: a broad slope with hills and, with `pits`, hollows all over it.
Grid<float> hills(int side, float extent, float pits)
{
    Grid<float> g(side, extent);
    const NoiseShape shape{.scale = 500.0f, .octaves = 5, .gain = 0.5f, .warp = 0.0f};
    for (int z = 0; z < side; ++z)
        for (int x = 0; x < side; ++x) {
            const glm::vec2 p = g.position(x, z);
            g.at(x, z) = 200.0f + 0.05f * p.x + pits * fractalNoise(p, shape, 5, g.cell());
        }
    return g;
}

/// Samples inside the map without a lower neighbour: water would stand there.
int hollows(const Grid<float>& g, float seaLevel)
{
    int count = 0;
    for (int z = 1; z < g.side() - 1; ++z)
        for (int x = 1; x < g.side() - 1; ++x) {
            if (g.at(x, z) < seaLevel) continue;
            float lowest = g.at(x, z);
            for (int dz = -1; dz <= 1; ++dz)
                for (int dx = -1; dx <= 1; ++dx) lowest = std::min(lowest, g.at(x + dx, z + dz));
            count += lowest >= g.at(x, z);
        }
    return count;
}

/// Upstream area (km²) of all samples on the map's edge: the water that leaves.
double leaving(const Grid<float>& area)
{
    double sum = 0.0;
    const int last = area.side() - 1;
    for (int z = 0; z <= last; ++z)
        for (int x = 0; x <= last; ++x)
            if (x == 0 || z == 0 || x == last || z == last) sum += double(area.at(x, z));
    return sum;
}

double total(const Grid<float>& g)
{
    double sum = 0.0;
    for (const float v : g.values()) sum += double(v);
    return sum;
}

nlohmann::json smallRecipe()
{
    return nlohmann::json::parse(R"({
        "version": 1, "size": 2048, "seed": 3, "heightRange": [-20, 480],
        "biomes": {"1": "Rock", "2": "Sand"},
        "layers": [
            {"id": "base", "op": "layoutElevation", "warp": 80},
            {"id": "hills", "op": "noise", "height": 60, "scale": 700, "mask": {"biome": "Rock", "blend": 200}},
            {"id": "valleys", "op": "streamPower", "strength": 1.5, "strengthByBiome": {"Sand": 0.1}},
            {"id": "ground", "op": "noise", "height": 2, "scale": 40}
        ]})");
}

/// A painted dome with a sandy east half.
World smallWorld(const nlohmann::json& recipe)
{
    World world(Recipe::parse(recipe));
    Grid<float> elevation(65, world.recipe.size), biomes(65, world.recipe.size);
    for (int z = 0; z < 65; ++z)
        for (int x = 0; x < 65; ++x) {
            const glm::vec2 p = elevation.position(x, z) / 1024.0f;
            elevation.at(x, z) = 20.0f + 300.0f * std::exp(-3.0f * glm::dot(p, p));
            biomes.at(x, z) = p.x > 0.3f ? 2.0f : 1.0f;
        }
    world.layout.setElevation(std::move(elevation));
    world.layout.setBiomes(biomes);
    return world;
}

/// A test that only computes: everything happens in the first frame.
class Computed : public Test {
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        run(ctx);
        ctx.pass();
    }
    virtual void run(Context& ctx) = 0;
};

class Water : public Computed {
    void run(Context& ctx) override
    {
        const Grid<float> rough = hills(257, 2048.0f, 60.0f);
        ctx.check("the land starts with hollows", hollows(rough, kNoSea) > 20, std::to_string(hollows(rough, kNoSea)));
        const Grid<float> filled = fillHollows(rough);
        ctx.check("filling them leaves none", hollows(filled, kNoSea) == 0, std::to_string(hollows(filled, kNoSea)));
        const Grid<float> eroded = streamPower(rough, {.strength = 1.5f});
        ctx.check("after erosion water finds a way down from every sample", hollows(eroded, kNoSea) == 0, std::to_string(hollows(eroded, kNoSea)));
        const Grid<float> area = drainageArea(eroded);
        const double land = double(area.count()) * double(area.cell()) * double(area.cell()) * 1e-6, out = leaving(area);
        ctx.check("all the rain reaches an edge", std::abs(out - land) < 0.001 * land, fmt(float(out)) + " of " + fmt(float(land)) + " km2");
        const float largest = *std::max_element(area.values().begin(), area.values().end());
        ctx.check("streams gather into valleys", largest > 0.25f, "largest " + fmt(largest) + " km2");

        // With a sea: a bay in the west, below 0 m.
        Grid<float> coast = hills(257, 2048.0f, 30.0f);
        for (int z = 0; z < coast.side(); ++z)
            for (int x = 0; x < coast.side(); ++x) coast.at(x, z) += -190.0f + 0.1f * coast.position(x, z).x;
        const Grid<float> bay = streamPower(coast, {.strength = 1.5f, .seaLevel = 0.0f});
        int moved = 0;
        for (int z = 1; z < coast.side() - 1; ++z) moved += coast.at(1, z) < 0.0f && bay.at(1, z) != coast.at(1, z);
        ctx.check("with a sea, water ends there or at an edge", hollows(bay, 0.0f) == 0, std::to_string(hollows(bay, 0.0f)));
        ctx.check("the sea bed stays as painted", moved == 0, std::to_string(moved) + " samples moved");

        // Land closed in by high ground, with a lake in the middle: with `lakes` rivers may end there, without they cut a way out.
        Grid<float> basin = hills(257, 2048.0f, 20.0f);
        for (int z = 0; z < basin.side(); ++z)
            for (int x = 0; x < basin.side(); ++x) {
                const float r = glm::length(basin.position(x, z)) / 1024.0f;
                basin.at(x, z) += -215.0f - 0.05f * basin.position(x, z).x + 200.0f * std::min(r, 1.0f) * r;
            }
        const Grid<float> closed = streamPower(basin, {.strength = 1.5f, .seaLevel = 0.0f, .lakes = true});
        ctx.check("a lake may be where water ends", hollows(closed, 0.0f) == 0 && closed.at(128, 128) == basin.at(128, 128), fmt(closed.at(128, 128), 1) + " m in the lake");
        const Grid<float> inflow = drainageArea(closed, 0.0f, true);
        ctx.check("and most of the rain ends there", leaving(inflow) < 0.6 * land, fmt(float(leaving(inflow))) + " km2 leave the map");
    }
};
TB_TEST(Water, "worldgen.water_reaches_an_edge", "Erosion leaves no hollows: all water finds its way to the map's edge or the sea");

class Slopes : public Computed {
    void run(Context& ctx) override
    {
        Grid<float> cone(129, 256.0f); // 2 m cells, 63 degrees
        for (int z = 0; z < cone.side(); ++z)
            for (int x = 0; x < cone.side(); ++x) cone.at(x, z) = std::max(0.0f, 60.0f - 2.0f * glm::length(cone.position(x, z)));
        const Grid<float> settled = thermal(cone, {.maxSlopeDegrees = 34.0f, .rounds = 3000});
        ctx.check("steep ground settles under its limit", steepestSlope(cone) > 60.0f && steepestSlope(settled) < 34.05f,
                  fmt(steepestSlope(cone), 1) + " -> " + fmt(steepestSlope(settled), 2) + " degrees");
        ctx.check("it slides to the foot, it doesn't vanish", total(settled) > 0.97 * total(cone) && total(settled) < 1.001 * total(cone),
                  fmt(float(100.0 * total(settled) / total(cone)), 1) + " %");
        const Grid<float> cut = thermal(cone, {.maxSlopeDegrees = 34.0f, .rounds = 2});
        ctx.check("the limit holds when there is no time to settle", steepestSlope(cut) < 34.05f, fmt(steepestSlope(cut), 2) + " degrees");
        const Grid<float> gentle = hills(129, 2048.0f, 10.0f);
        ctx.check("gentle ground isn't touched", thermal(gentle, {.maxSlopeDegrees = 34.0f}).values() == gentle.values());

        // (On a high plain: edges, which are never cut, lie level with the ground beside them.)
        const Grid<float> eroded = streamPower(hills(257, 2048.0f, 250.0f), {.strength = 2.0f, .maxSlopeDegrees = 30.0f, .slopeVariation = 0.0f});
        float steepest = 0.0f;
        for (int z = 1; z < eroded.side() - 2; ++z)
            for (int x = 1; x < eroded.side() - 2; ++x)
                steepest = std::max({steepest, std::abs(eroded.at(x + 1, z) - eroded.at(x, z)), std::abs(eroded.at(x, z + 1) - eroded.at(x, z))});
        steepest = glm::degrees(std::atan(steepest / eroded.cell()));
        ctx.check("large erosion keeps slopes under its limit", steepest > 20.0f && steepest < 30.1f, fmt(steepest, 2) + " degrees");
    }
};
TB_TEST(Slopes, "worldgen.settled_slopes", "Slopes settle under their angle of repose, and the material gathers at the foot");

class Repeatable : public Computed {
    void run(Context& ctx) override
    {
        const World world = smallWorld(smallRecipe());
        const BakeResult a = bake(world), b = bake(world);
        ctx.check("the same recipe gives the same ground", a.height.values() == b.height.values());
        ctx.check("at 2 m over the whole map", a.height.side() == 1025 && a.height.cell() == 2.0f, std::to_string(a.height.side()));

        const BakeResult preview = bake(world, {.quality = Quality::Preview});
        float apart = 0.0f;
        for (int z = 0; z < preview.height.side(); ++z)
            for (int x = 0; x < preview.height.side(); ++x) apart = std::max(apart, std::abs(preview.height.at(x, z) - a.height.at(4 * x, 4 * z)));
        ctx.check("a preview has the valleys of the full bake", preview.height.side() == 257 && apart < 4.0f, "at most " + fmt(apart, 2) + " m apart (the 2 m detail)");

        nlohmann::json more = smallRecipe();
        const nlohmann::json extra = nlohmann::json::parse(R"({"id": "extra", "op": "noise", "height": 0})");
        more["layers"].insert(more["layers"].begin() + 1, extra);
        ctx.check("another layer doesn't reshuffle the others", bake(smallWorld(more)).height.values() == a.height.values());
        nlohmann::json other = smallRecipe();
        other["seed"] = 4;
        ctx.check("another seed gives other ground", bake(smallWorld(other)).height.values() != a.height.values());
    }
    float timeout() const override { return 120.0f; }
};
TB_TEST(Repeatable, "worldgen.repeatable", "The same recipe bakes the same ground, and a preview shows the same valleys");

class Mistakes : public Computed {
    void run(Context& ctx) override
    {
        const auto error = [](const std::function<void(nlohmann::json&)>& change) -> std::string {
            nlohmann::json recipe = smallRecipe();
            change(recipe);
            try {
                Recipe::parse(recipe);
            } catch (const std::runtime_error& e) {
                return e.what();
            }
            return "(no error)";
        };
        const auto names = [&](const std::string& what, const std::string& message, const std::string& word) {
            ctx.check(what, message.find(word) != std::string::npos, message);
        };
        names("a sound recipe is read", error([](auto&) {}), "(no error)");
        names("a misspelt setting is named", error([](auto& r) { r["layers"][2]["strenght"] = 1; }), "strenght");
        names("so is its layer", error([](auto& r) { r["layers"][2]["strenght"] = 1; }), "valleys");
        names("an unknown operation", error([](auto& r) { r["layers"][1]["op"] = "volcano"; }), "volcano");
        names("a newer version of an operation", error([](auto& r) { r["layers"][1]["v"] = 9; }), "9");
        names("a value out of range", error([](auto& r) { r["layers"][2]["maxSlopeDegrees"] = 120; }), "maxSlopeDegrees");
        names("a biome that isn't there", error([](auto& r) { r["layers"][1]["mask"]["biome"] = "Moon"; }), "Moon");
        names("a rule for a biome that isn't there", error([](auto& r) { r["biomeMap"]["rules"] = nlohmann::json::parse(R"([{"set": "Moon", "where": {}}])"); }), "Moon");
        names("a delta without a sea level", error([](auto& r) { r["layers"][3] = nlohmann::json::parse(R"({"id": "delta", "op": "delta"})"); }), "seaLevel");
        names("two layers with one name", error([](auto& r) { r["layers"][1]["id"] = "base"; }), "base");
        names("a size the grids can't have", error([](auto& r) { r["size"] = 5000; }), "size");

        const World example = World::load(std::filesystem::path(TB_SANDBOX_ASSETS) / "worlds" / "erosion_example");
        ctx.check("the sandbox's example world loads", example.recipe.size == 8192.0f && example.layout.elevation({2300.0f, -2700.0f}, 8.0f) > 300.0f &&
                                                           example.layout.elevation({-3800.0f, 3800.0f}, 8.0f) < 0.0f,
                  fmt(example.layout.elevation({2300.0f, -2700.0f}, 8.0f), 0) + " m in the mountains");
        const World basin = World::load(std::filesystem::path(TB_SANDBOX_ASSETS) / "worlds" / "river_basin");
        const auto swamp = [&](glm::vec2 p) { return basin.layout.biome("Swamp", 0.0f, basin.recipe.side(8.0f)).sample(p); };
        ctx.check("so does the river basin, with a lake, swamp beside it and mountains around",
                  basin.recipe.lakes && basin.layout.elevation({-2200.0f, 1500.0f}, 8.0f) < 0.0f && swamp({-2200.0f, 1500.0f}) > 0.5f &&
                      basin.layout.elevation({-3500.0f, 0.0f}, 8.0f) > 150.0f && swamp({-3500.0f, 0.0f}) < 0.5f);
    }
};
TB_TEST(Mistakes, "worldgen.recipe_mistakes", "A mistake in world.json is reported with its layer and setting");

class Landforms : public Computed {
    void run(Context& ctx) override
    {
        const Amount everywhere = [](glm::vec2) { return 1.0f; };
        const Amount west = [](glm::vec2 p) { return p.x < 0.0f ? 1.0f : 0.0f; };
        const auto range = [](const Grid<float>& g) { return std::minmax_element(g.values().begin(), g.values().end()); };

        Grid<float> dunes(513, 1024.0f);
        addDunes(dunes, {.height = 14.0f, .spacing = 160.0f, .windDegrees = 90.0f, .slipDegrees = 30.0f}, everywhere, 9);
        float up = 0.0f, down = 0.0f;
        for (int z = 0; z < 513; ++z)
            for (int x = 1; x < 513; ++x) {
                const float step = dunes.at(x, z) - dunes.at(x - 1, z);
                (step > 0.0f ? up : down) += 1.0f;
            }
        ctx.check("dunes rise to their height, never below the ground", *range(dunes).first >= 0.0f && *range(dunes).second > 9.0f && *range(dunes).second <= 14.01f,
                  fmt(*range(dunes).first, 1) + " to " + fmt(*range(dunes).second, 1) + " m");
        ctx.check("a long way up along the wind, a short slip face down", up > 2.0f * down, fmt(100.0f * up / (up + down), 0) + " % rises");

        Grid<float> kopjes(1025, 2048.0f);
        addKopjes(kopjes, {.perKm2 = 4.0f, .height = {10.0f, 30.0f}}, west, 9);
        float eastern = 0.0f;
        size_t raised = 0;
        for (int z = 0; z < 1025; ++z)
            for (int x = 0; x < 1025; ++x) {
                raised += kopjes.at(x, z) > 1.0f;
                if (kopjes.position(x, z).x > 110.0f) eastern = std::max(eastern, kopjes.at(x, z));
            }
        ctx.check("kopjes stand out of the plain, with room between them", *range(kopjes).second > 10.0f && *range(kopjes).second < 34.0f && raised > 1000 && raised < kopjes.count() / 10,
                  fmt(*range(kopjes).second, 1) + " m, " + fmt(100.0f * float(raised) / float(kopjes.count()), 1) + " % of the land");
        ctx.check("only where they are wanted", eastern == 0.0f);

        Grid<float> delta(513, 1024.0f);
        for (int z = 0; z < 513; ++z)
            for (int x = 0; x < 513; ++x) delta.at(x, z) = 101.0f + 0.03f * std::max(0.0f, delta.position(x, z).x); // level in the west, 116 m in the east
        const Grid<float> before = delta;
        addDelta(delta, {.height = 1.2f, .depth = 1.5f, .scale = 200.0f, .reach = 6.0f}, 100.0f, everywhere, 9);
        size_t wet = 0, low = 0;
        for (int z = 0; z < 513; ++z)
            for (int x = 0; x < 256; ++x) ++low, wet += delta.at(x, z) < 100.0f;
        ctx.check("a delta is part water, part land", wet > low / 5 && wet < 4 * low / 5, fmt(100.0f * float(wet) / float(low), 0) + " % water");
        ctx.check("no deeper and no higher than asked", *range(delta).first >= 98.49f && delta.at(100, 100) <= 101.21f, fmt(*range(delta).first, 2) + " m at the lowest");
        ctx.check("higher ground stays as it was", delta.at(500, 256) == before.at(500, 256));
    }
};
TB_TEST(Landforms, "worldgen.landforms", "Dunes, kopjes and a delta have the sizes asked for and stay where they belong");

class Regions : public Computed {
    void run(Context& ctx) override
    {
        nlohmann::json recipe = smallRecipe();
        recipe["biomes"]["3"] = "Marsh";
        recipe["seaLevel"] = 40.0f;
        recipe["biomeMap"] = nlohmann::json::parse(R"({"wander": 60, "rules": [{"set": "Marsh", "where": {"biome": "Rock", "waterWithin": 100}}]})");
        const World world = smallWorld(recipe);
        const BakeResult r = bake(world, {.quality = Quality::Preview});
        size_t strayed = 0, marsh = 0, dry = 0, sandy = 0;
        bool painted = true;
        for (int z = 0; z < r.biomes.side(); ++z)
            for (int x = 0; x < r.biomes.side(); ++x) {
                const int v = r.biomes.at(x, z);
                const float east = r.biomes.position(x, z).x - 0.3f * 1024.0f; // from the painted border
                const bool sand = v == 2;
                strayed += (east > 0.0f) != sand;
                if (east > 250.0f) painted &= sand;
                if (east < -250.0f) painted &= !sand;
                sandy += sand;
                if (v != 3) continue;
                ++marsh;
                // Some ground below the water within 100 m (and a little for the grid).
                bool near = false;
                for (float dz = -108.0f; dz <= 108.0f && !near; dz += 12.0f)
                    for (float dx = -108.0f; dx <= 108.0f && !near; dx += 12.0f) near = r.height.sample(r.biomes.position(x, z) + glm::vec2(dx, dz)) < 41.0f;
                dry += !near;
            }
        ctx.check("the map is at 4 m", r.biomes.side() == 513, std::to_string(r.biomes.side()));
        ctx.check("the regions are the painted ones", painted && sandy > r.biomes.count() / 4);
        ctx.check("with borders that wander", strayed > 1000 && strayed < r.biomes.count() / 8, std::to_string(strayed) + " samples on the other side");
        ctx.check("a rule makes marsh of rock near the water", marsh > 1000, std::to_string(marsh) + " samples");
        ctx.check("and only there", dry == 0, std::to_string(dry) + " far from it");
        const auto same = bake(world, {.quality = Quality::Preview});
        ctx.check("the same recipe gives the same map", same.biomes.values() == r.biomes.values());
    }
};
TB_TEST(Regions, "worldgen.biome_map", "The painted regions become a biome map with natural borders, changed by the recipe's rules");

/// Every kind of terrain feature stands where land.json says, and mistakes in it are named.
class DescribedLand : public Computed {
    static nlohmann::json described()
    {
        return nlohmann::json::parse(R"({"version": 1,
            "ground": {"rise": 10, "reach": 600, "biome": "Rock"},
            "regions": [{"biome": "Sand", "at": [-600, -600], "radius": 150, "ragged": 0}],
            "features": [
                {"name": "Lake", "type": "lake", "at": [-500, 600], "radius": [200, 120], "depth": 6},
                {"name": "Valley", "type": "valley", "line": [[600, -800, 60], [0, 0, 30], [0, 800, 10]], "width": 100, "biome": "Sand"},
                {"name": "Table", "type": "plateau", "outline": [[350, 100], [750, 100], [750, 500], [350, 500]], "height": 80, "uneven": 0, "ragged": 20},
                {"name": "Dome", "type": "hill", "at": [-450, 0], "radius": 200, "height": 50, "uneven": 0, "ragged": 0},
                {"name": "Marsh", "type": "plain", "line": [[300, 800], [700, 800]], "width": 160, "height": 1.5, "ragged": 0},
                {"name": "Ring", "type": "mountains", "border": [0, 90], "height": 150, "edge": 60, "ragged": 0},
                {"name": "Place", "type": "area", "at": [-100, -500], "radius": 100, "ragged": 0}]})");
    }
    void run(Context& ctx) override
    {
        nlohmann::json settings = smallRecipe();
        settings["seaLevel"] = 0;
        const Recipe recipe = Recipe::parse(settings);
        const DrawnLand d = drawLand(Land::parse(described(), recipe), recipe, 129);
        const auto h = [&](float x, float z) { return d.elevation.sample({x, z}); };
        const auto biome = [&](float x, float z) { return int(d.biomes.sample({x, z})); };
        const auto near = [](float a, float b, float by) { return std::abs(a - b) < by; };
        ctx.check("a valley's floor has its heights, falling all the way", near(h(0, 0), 30.0f, 3.0f) && h(300, -400) > h(0, 0) && h(0, 0) > h(0, 400) && h(0, 400) > h(0, 750), fmt(h(0, 0)) + " m");
        ctx.check("a plateau is flat on top", h(550, 300) - h(270, 300) > 60.0f && near(h(500, 250), h(600, 350), 6.0f), fmt(h(550, 300)) + " above " + fmt(h(270, 300)));
        ctx.check("a hill is round", h(-450, 0) > h(-350, 0) + 10.0f && h(-350, 0) > h(-240, 0) + 5.0f, fmt(h(-450, 0)) + ", " + fmt(h(-350, 0)) + ", " + fmt(h(-240, 0)));
        ctx.check("a plain is level, a lake below the sea", near(h(450, 800), 1.5f, 0.1f) && near(h(550, 800), 1.5f, 0.1f) && near(h(-500, 600), -6.0f, 0.1f), fmt(h(-500, 600)));
        bool closed = true;
        for (int i = 0; i < 129; ++i) closed &= d.elevation.at(i, 0) > 120.0f && d.elevation.at(i, 128) > 120.0f && d.elevation.at(0, i) > 120.0f && d.elevation.at(128, i) > 120.0f;
        ctx.check("the ring goes all the way round", closed);
        ctx.check("regions and features bring their biomes", biome(-600, -600) == 2 && biome(0, 400) == 2 && biome(550, 300) == 1);
        ctx.check("an area only marks its place", d.areas.at("Place").sample({-100, -500}) == 1.0f && d.areas.at("Place").sample({100, -500}) == 0.0f);

        nlohmann::json shuffled = described();
        std::reverse(shuffled["features"].begin(), shuffled["features"].end());
        ctx.check("the order in the file doesn't matter", drawLand(Land::parse(shuffled, recipe), recipe, 129).elevation.values() == d.elevation.values());

        // A layer in one feature only.
        settings["layers"] = nlohmann::json::parse(R"([{"id": "base", "op": "layoutElevation"}, {"id": "bumps", "op": "noise", "height": 40, "scale": 100, "mask": {"feature": "Place", "blend": 0}}])");
        World world(Recipe::parse(settings)), plain(Recipe::parse(settings));
        plain.recipe.layers.pop_back();
        for (World* w : {&world, &plain}) w->layout.setLand(Land::parse(described(), w->recipe), w->recipe);
        const Grid<float> a = bake(world, {.quality = Quality::Preview}).height, b = bake(plain, {.quality = Quality::Preview}).height;
        float inside = 0.0f, outside = 0.0f;
        for (int z = 0; z < a.side(); ++z)
            for (int x = 0; x < a.side(); ++x) {
                float& most = glm::distance(a.position(x, z), {-100.0f, -500.0f}) < 130.0f ? inside : outside;
                most = std::max(most, std::abs(a.at(x, z) - b.at(x, z)));
            }
        ctx.check("a layer can work in one feature only", inside > 5.0f && outside < 0.05f, fmt(inside) + " m inside, " + fmt(outside) + " outside");

        const auto names = [&](const std::string& what, const std::string& word, const std::function<void(nlohmann::json&)>& change) {
            nlohmann::json land = described();
            change(land["features"]);
            std::string message = "(no error)";
            try {
                Land::parse(land, recipe);
            } catch (const std::runtime_error& e) {
                message = e.what();
            }
            ctx.check(what, message.find(word) != std::string::npos, message);
        };
        names("an unknown type", "volcano", [](auto& f) { f[2]["type"] = "volcano"; });
        names("a setting the type doesn't have", "peaks", [](auto& f) { f[2]["peaks"] = 5; });
        names("a valley without heights", "Valley", [](auto& f) { f[1]["line"][0] = {1, 2}; });
        names("two shapes at once", "one shape", [](auto& f) { f[2]["at"] = {0, 0}; });
        names("two features with one name", "Dome", [](auto& f) { f[2]["name"] = "Dome"; });
        names("a biome that isn't there", "Moon", [](auto& f) { f[2]["biome"] = "Moon"; });
    }
};
TB_TEST(DescribedLand, "worldgen.land", "Valleys, hills, mountains, lakes and biomes stand where land.json says; its mistakes are named");

/// Two rivers that meet, three sites and two roads, the second on a stretch of the first.
nlohmann::json smallPlan()
{
    return nlohmann::json::parse(R"({"version": 1,
        "rivers": [{"name": "Long", "points": [[450, -650], [700, -100], [650, 500], [900, 1000]]}, {"name": "Side", "points": [[-100, 650], [300, 700], [660, 560]]}],
        "sites": [{"name": "Mill", "at": [900, -600]}, {"name": "East", "at": [900, 150]}, {"name": "South", "at": [250, 880]}],
        "roads": [{"name": "Main", "through": ["Mill", "South"]}, {"name": "Branch", "through": ["East", "South"]}]})");
}

World plannedWorld(const nlohmann::json& plan)
{
    nlohmann::json recipe = smallRecipe();
    recipe["network"] = true;
    recipe["rivers"] = {{"streamArea", 0.25}, {"minLength", 250}, {"valley", 80}, {"stray", 80}, {"widthAt1Km2", 9}};
    recipe["roads"] = {{"maxGradeDegrees", 9}, {"fordDepth", 0.3}};
    World world = smallWorld(recipe);
    world.plan = FeaturePlan::parse(plan, world.recipe);
    return world;
}

/// Rivers run downhill and meet, roads keep to their grade and share ground, crossings are fords.
class FeatureShapes : public Computed {
    void run(Context& ctx) override
    {
        const World world = plannedWorld(smallPlan());
        const BakeResult r = bake(world, {.quality = Quality::Preview});
        const Features& f = r.features;
        float rise = 0.0f;
        bool falls = true, grows = true;
        for (const River& river : f.rivers) {
            rise = std::max(rise, river.cut);
            falls &= river.nodes.back().ground < river.nodes.front().ground;
            grows &= river.nodes.back().width >= river.nodes.front().width;
        }
        const auto river = [&](const std::string& name) -> const River* {
            for (const River& x : f.rivers)
                if (x.key.name == name) return &x;
            return nullptr;
        };
        const River *longer = river("Long"), *side = river("Side");
        if (!longer || !side) return ctx.fail("a drawn river is missing");
        ctx.check("the drawn rivers are there, and streams nobody drew", f.rivers.size() > 2, std::to_string(f.rivers.size()) + " rivers");
        ctx.check("rivers run downhill", falls && rise < 4.0f, "cutting through at most " + fmt(rise) + " m");
        ctx.check("and widen towards the mouth", grows && longer->nodes.back().width > longer->nodes.front().width + 1.0f, fmt(longer->nodes.front().width) + " to " + fmt(longer->nodes.back().width) + " m");
        ctx.check("a drawn river stays near its line", distanceTo(world.plan.rivers[0].points, longer->nodes[longer->nodes.size() / 2].at) < 90.0f);
        ctx.check("one flows into the other", distanceTo(longer->key.points, side->nodes.back().at) < 12.0f, fmt(distanceTo(longer->key.points, side->nodes.back().at)) + " m away");

        World without = plannedWorld(smallPlan());
        without.recipe.network = false;
        without.recipe.rivers.valley = 0.0f;
        World with = without;
        with.recipe.network = true;
        const BakeResult land = bake(without, {.quality = Quality::Preview});
        ctx.check("without \"network\" there are none, and the ground is the same",
                  land.features.keys().empty() && land.height.values() == bake(with, {.quality = Quality::Preview}).height.values());

        ctx.check("every road found its way", f.routes.size() == 2 && f.routes[0].found && f.routes[1].found);
        for (const Route& route : f.routes) ctx.check(route.road + " keeps to its grade", route.grade < 9.0f, fmt(route.grade) + " degrees at " + fmt(route.gradeAt.x, 0) + ", " + fmt(route.gradeAt.y, 0));
        float stretches = 0.0f, routes = 0.0f;
        for (const Road& road : f.roads)
            for (size_t i = 1; i < road.points.size(); ++i) stretches += glm::distance(road.points[i - 1], road.points[i]);
        for (const Route& route : f.routes) routes += route.length;
        ctx.check("the second road uses a stretch of the first", stretches < routes - 200.0f, fmt(stretches, 0) + " m of road for " + fmt(routes, 0) + " m of routes");

        int fords = 0;
        for (const Crossing& c : f.crossings) fords += !c.bridge && c.depth <= 0.31f;
        ctx.check("rivers are shallow where a road crosses", fords > 0 && fords == int(f.crossings.size()), std::to_string(fords) + " fords of " + std::to_string(f.crossings.size()));
        for (const Site& site : f.sites) ctx.check(site.key.name + " lies on its ground", std::abs(site.height - site.natural) < 5.0f, fmt(site.height - site.natural) + " m");
    }
};
TB_TEST(FeatureShapes, "worldgen.features", "Rivers run downhill into each other; roads keep to their grade, share stretches and ford rivers");

/// The next bake gives the same things the same ids, whatever else was added or taken away.
class FeatureIds : public Computed {
    static Known known(const Features& f)
    {
        const auto file = std::filesystem::temp_directory_path() / "ve_testbed_manifest.json";
        std::ofstream(file) << nlohmann::json{{"features", featuresManifest(f)}};
        const Known k = Known::load(file);
        std::error_code ec;
        std::filesystem::remove(file, ec);
        return k;
    }
    void run(Context& ctx) override
    {
        const Features first = bake(plannedWorld(smallPlan()), {.quality = Quality::Preview}).features;
        std::set<uint64_t> ids;
        for (const KnownFeature* k : first.keys()) ids.insert(k->id);
        ctx.check("every feature has an id of its own", ids.size() == first.keys().size() && !ids.contains(0));

        const Features again = bake(plannedWorld(smallPlan()), {.quality = Quality::Preview, .known = known(first)}).features;
        int same = 0;
        for (size_t i = 0; i < std::min(first.keys().size(), again.keys().size()); ++i) same += first.keys()[i]->id == again.keys()[i]->id;
        ctx.check("the same plan gives the same ids", same == int(first.keys().size()) && again.gone.empty(), std::to_string(same) + " of " + std::to_string(first.keys().size()));

        nlohmann::json plan = smallPlan();
        plan["sites"].erase(0);                                                  // Mill goes...
        plan["sites"].push_back({{"name", "North"}, {"at", {900, -850}}});      // ...North comes
        plan["roads"][0]["through"] = {"North", "South"};
        plan["rivers"].erase(1);
        const Features changed = bake(plannedWorld(plan), {.quality = Quality::Preview, .known = known(first)}).features;
        const auto idOf = [](const Features& f, const std::string& name) {
            for (const KnownFeature* k : f.keys())
                if (k->name == name) return k->id;
            return uint64_t(0);
        };
        ctx.check("another plan keeps the ids of what stayed", idOf(changed, "Long") == idOf(first, "Long") && idOf(changed, "South") == idOf(first, "South") && idOf(changed, "East") != 0);
        ctx.check("a new site gets an unused one", idOf(changed, "North") != 0 && !ids.contains(idOf(changed, "North")));
        bool mill = false, side = false;
        for (const KnownFeature& k : changed.gone) mill |= k.name == "Mill", side |= k.name == "Side";
        ctx.check("what is gone is reported", mill && side, std::to_string(changed.gone.size()) + " gone");
    }
};
TB_TEST(FeatureIds, "worldgen.feature_ids", "Rivers, roads and sites keep their ids when the world is baked again");

/// Mistakes in network.json are named, and checkWorld finds what doesn't work.
class Checks : public Computed {
    void run(Context& ctx) override
    {
        const auto names = [&](const std::string& what, const std::string& word, const std::function<void(nlohmann::json&)>& change) {
            nlohmann::json plan = smallPlan();
            change(plan);
            std::string message = "(no error)";
            try {
                plannedWorld(plan);
            } catch (const std::runtime_error& e) {
                message = e.what();
            }
            ctx.check(what, message.find(word) != std::string::npos, message);
        };
        names("a road to a site that isn't there", "Nowhere", [](auto& p) { p["roads"][0]["through"][1] = "Nowhere"; });
        names("a misspelt setting", "radios", [](auto& p) { p["sites"][0]["radios"] = 3; });
        names("two sites with one name", "Mill", [](auto& p) { p["sites"][1]["name"] = "Mill"; });
        names("a river of one point", "Side", [](auto& p) { p["rivers"][1]["points"] = nlohmann::json::parse("[[0, 0]]"); });
        names("a place off the map", "East", [](auto& p) { p["sites"][1]["at"] = {5000, 0}; });

        // A bowl with walls of 45 degrees around the middle, with and without a gap.
        for (const bool gap : {false, true}) {
            Grid<float> g(513, 1024.0f);
            for (int z = 0; z < g.side(); ++z)
                for (int x = 0; x < g.side(); ++x) {
                    const glm::vec2 p = g.position(x, z);
                    const float wall = std::max(0.0f, 60.0f - std::abs(glm::length(p) - 300.0f));
                    g.at(x, z) = gap && p.x > 0.0f && std::abs(p.y) < 10.0f ? 0.0f : wall;
                }
            ctx.check(gap ? "a gap in the ring lets the player out" : "a steep ring keeps the player in", canLeave(g, {0.0f, 0.0f}, 40.0f) == gap);
            if (!gap) ctx.check("unless they climb steeper ground", canLeave(g, {0.0f, 0.0f}, 60.0f));
        }

        // Land closed in by a ring fills up with the erosion; a gap, or a lake where water may end, keeps it.
        Recipe recipe = Recipe::parse(nlohmann::json::parse(R"({"version": 1, "size": 2048, "seaLevel": 0, "lakes": true, "heightRange": [-20, 200],
            "layers": [{"id": "valleys", "op": "streamPower", "v": 1}]})"));
        const auto ring = [&](bool gap, bool lake) {
            Grid<float> g(65, 2048.0f, 20.0f);
            for (int z = 0; z < 65; ++z)
                for (int x = 0; x < 65; ++x) {
                    const glm::vec2 p = g.position(x, z);
                    if (std::max(std::abs(p.x), std::abs(p.y)) > 850.0f && !(gap && std::abs(p.y) < 60.0f)) g.at(x, z) = 90.0f;
                    if (lake && glm::length(p) < 150.0f) g.at(x, z) = -4.0f;
                }
            return trappedWater(recipe, g);
        };
        ctx.check("a closed ring without a lake is pointed out", ring(false, false).find("90 m") != std::string::npos, ring(false, false));
        ctx.check("not one with a gap, or with a lake", ring(true, false).empty() && ring(false, true).empty());
        recipe.layers.clear();
        ctx.check("nor one that nothing erodes", ring(false, false).empty());

        World world = plannedWorld(smallPlan());
        world.plan.sites[0].at = {-420.0f, 0.0f}; // on the dome's steep side
        const auto findings = checkWorld(world, bake(world, {.quality = Quality::Preview}));
        ctx.check("a site on a hillside is an error, reported first", !findings.empty() && findings[0].error && findings[0].text.find("Mill") != std::string::npos,
                  findings.empty() ? "nothing found" : findings[0].text);
    }
};
TB_TEST(Checks, "worldgen.checks", "Mistakes in network.json are named; a check finds bad sites and ways out of the map");

/// A bake over an older one leaves heights that only round differently as they are in the file.
class Rebake : public Test {
    std::filesystem::path m_folder = std::filesystem::temp_directory_path() / "ve_testbed_rebake";

    void setup(Context&) override {}
    ~Rebake() override
    {
        std::error_code ec;
        for (const char* file : {"height.r16", "manifest.json"}) std::filesystem::remove(m_folder / file, ec);
        std::filesystem::remove(m_folder, ec);
    }
    std::vector<uint8_t> file() const
    {
        std::ifstream in(m_folder / "height.r16", std::ios::binary);
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }
    void update(Context& ctx, float) override
    {
        const World world = plannedWorld(smallPlan());
        const glm::vec2 range = world.recipe.heightRange;
        const float step = (range.y - range.x) / 65535.0f;
        BakeResult first;
        first.height = Grid<float>(65, world.recipe.size, range.x + 1000.0f * step);
        BakeResult second = first;
        for (size_t i = 0; i < second.height.count(); ++i) second.height[i] += float(int(i % 3) - 1) * step;
        second.height.at(20, 30) += 5.0f * step;
        const std::string id = writeBake(world, first, m_folder);
        const auto before = file();
        const std::string changed = writeBake(world, second, m_folder);
        const auto after = file();
        size_t moved = 0;
        for (size_t i = 0; i < std::min(before.size(), after.size()); i += 2) moved += before[i] != after[i] || before[i + 1] != after[i + 1];
        ctx.check("only the height that moved is written anew", before.size() == size_t(65 * 65 * 2) && after.size() == before.size() && moved == 1, std::to_string(moved));
        ctx.check("the bake id is the recipe's result, whatever was there", changed != id && writeBake(world, first, m_folder) == id, id);
        ctx.pass();
    }
};
TB_TEST(Rebake, "worldgen.rebake", "Baking over an older bake keeps the heights that only round differently");

/// A small world is baked, written and put on a Terrain, which must stand where the bake says.
class OnTerrain : public Test {
    std::filesystem::path m_folder = std::filesystem::temp_directory_path() / "ve_testbed_worldgen";
    BakeResult m_bake;
    ve::Terrain* m_terrain = nullptr;

    void setup(Context& ctx) override
    {
        const World world = plannedWorld(smallPlan());
        m_bake = bake(world);
        const std::string id = writeBake(world, m_bake, m_folder);
        ctx.check("the bake is written with its manifest", std::filesystem::file_size(m_folder / "height.r16") == size_t(1025) * 1025 * 2 &&
                                                               std::filesystem::exists(m_folder / "manifest.json") && id.size() == 16, id);
        savePreview(world, m_bake, m_folder / "preview.png");
        ctx.check("so is a preview picture", std::filesystem::file_size(m_folder / "preview.png") > 10000);
        m_terrain = &ctx.spawn<ve::Terrain>();
        m_terrain->setName("Terrain");
        m_terrain->size = world.recipe.size;
        m_terrain->cellSize = 2.0f;
        m_terrain->heightmap = (m_folder / "height.r16").string();
        m_terrain->heightRange = world.recipe.heightRange;
        m_terrain->borderHeight = 0.0f;
        m_terrain->borderNoise = 0.0f;
        m_terrain->biomes.resize(2);
        m_terrain->biomes[0].name = "Rock";
        m_terrain->biomes[1].name = "Sand";
        m_terrain->biomeMap = (m_folder / "biomes.png").string();
        m_terrain->biomeMapNames = "Rock:1, Sand:2";
        m_terrain->biomeMapBlend = 0.0f;
        ve::GameObject* features = ve::prefab::instantiate(ctx.root().scene(), (m_folder / "network.prefab").generic_string(), {0.0f, 0.0f, 0.0f});
        if (!features) return ctx.fail("network.prefab can't be read");
        const size_t edits = ve::prefab::countOverrides(ve::prefab::overridesOf(*features));
        ctx.check("the features prefab is an instance without hand edits", edits == 0, std::to_string(edits));
        features->transform().setParent(&ctx.root().transform()); // (goes with the test)
        ctx.lookAt({-900.0f, 420.0f, 900.0f}, {0.0f, 120.0f, 0.0f});
    }
    ~OnTerrain() override
    {
        std::error_code ec;
        for (const char* file : {"height.r16", "biomes.png", "network.prefab", "manifest.json", "preview.png"}) std::filesystem::remove(m_folder / file, ec);
        std::filesystem::remove(m_folder, ec);
    }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 1.0f) return;
        // (The rivers' water comes from a worker thread, when it's ready.)
        const auto wetNodes = [&] {
            return std::ranges::count_if(m_bake.features.rivers[0].nodes, [&](const RiverNode& n) { return m_terrain->water(n.at.x, n.at.y).depth > 0.1f; });
        };
        if (ctx.time() < 20.0f && wetNodes() == 0) return;
        float apart = 0.0f;
        int elsewhere = 0;
        for (int z = 8; z < 1025; z += 56)
            for (int x = 8; x < 1025; x += 56) {
                const glm::vec2 q = m_bake.biomes.position(x / 2, z / 2);
                elsewhere += m_terrain->biomeWeight(m_bake.biomes.at(x / 2, z / 2) == 2 ? "Sand" : "Rock", q.x, q.y) < 0.99f;
                const glm::vec2 p = m_bake.height.position(x, z);
                bool shaped = false; // (rivers, roads and sites change the ground around them)
                for (const KnownFeature* k : m_bake.features.keys()) shaped |= distanceTo(k->points, p) < 90.0f;
                if (shaped) continue;
                apart = std::max(apart, std::abs(m_terrain->height(p.x, p.y) - m_bake.height.at(x, z)));
            }
        ctx.check("the terrain stands where the bake says", apart < 0.02f, "at most " + fmt(apart, 4) + " m apart");
        ctx.check("with the baked biomes", elsewhere == 0, std::to_string(elsewhere) + " places with another");
        const Site& site = m_bake.features.sites[0];
        const float left = m_terrain->height(site.at.x - 15.0f, site.at.y), right = m_terrain->height(site.at.x + 15.0f, site.at.y);
        ctx.check("a site is level at its height", std::abs(left - site.height) < 0.2f && std::abs(right - site.height) < 0.2f,
                  fmt(left) + " and " + fmt(right) + ", wanted " + fmt(site.height));
        int wet = 0, looked = 0;
        for (const RiverNode& n : m_bake.features.rivers[0].nodes)
            if (std::abs(n.at.x) < 950.0f && std::abs(n.at.y) < 950.0f) ++looked, wet += m_terrain->water(n.at.x, n.at.y).depth > 0.1f;
        ctx.check("a river has water along its way", wet > looked * 9 / 10 && looked > 5, std::to_string(wet) + " of " + std::to_string(looked) + " points");
        ctx.check("with relief", m_bake.highest - m_bake.lowest > 100.0f, fmt(m_bake.lowest, 0) + " to " + fmt(m_bake.highest, 0) + " m");
        ctx.screenshot("terrain");
        ctx.pass();
    }
    float timeout() const override { return 60.0f; }
};
/// Layers of a world.json changed by the World Builder.
class EditsLayers : public Test {
    std::filesystem::path m_dir = std::filesystem::temp_directory_path() / "ve_testbed_layers";

    static std::string read(const std::filesystem::path& file)
    {
        std::ifstream in(file, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }
    // What the recipe reader says about one layer; "" = fine.
    static std::string wrong(const LayerJson& layer)
    {
        try {
            Recipe::parse({{"version", 1}, {"seaLevel", 0}, {"biomes", {{"1", "Rock"}}}, {"layers", {nlohmann::json::parse(layer.dump())}}});
        } catch (const std::exception& e) {
            return e.what();
        }
        return {};
    }
    void setup(Context& ctx) override
    {
        // The forms' settings are the reader's: the same names, the same ranges.
        std::string complaints;
        int tried = 0;
        const auto tryAll = [&](const LayerJson& layer, const std::vector<LayerSetting>& settings, bool mask) {
            for (const LayerSetting& s : settings) {
                using Kind = LayerSetting::Kind;
                const auto with = [&](LayerJson v) {
                    LayerJson l = layer;
                    (mask ? l["mask"] : l)[s.key] = s.kind == Kind::ByBiome ? LayerJson{{"Rock", v}} : v;
                    ++tried;
                    return wrong(l);
                };
                const auto expect = [&](LayerJson v, bool fine) {
                    if (const std::string said = with(v); said.empty() != fine) complaints += layer["op"].get<std::string>() + "." + s.key + "=" + v.dump() + ": " + (fine ? said : "accepted") + "; ";
                };
                expect(s.standard, true);
                if (s.kind == Kind::Choice)
                    for (const std::string& c : s.choices) expect(c, true);
                if (s.kind == Kind::Range) expect({s.min, s.max}, true), expect({s.min - 1.0f, s.max}, false), expect({s.min, s.max + 1.0f}, false);
                if (s.kind != Kind::Number && s.kind != Kind::Whole && s.kind != Kind::ByBiome) continue;
                const bool whole = s.kind == Kind::Whole;
                const auto value = [&](float v) { return whole ? LayerJson(int(v)) : LayerJson(writtenNumber(v)); };
                expect(value(s.min), true), expect(value(s.max), true), expect(value(s.min - 1.0f), false), expect(value(s.max + 1.0f), false);
            }
        };
        for (const LayerType& type : layerTypes()) {
            const LayerJson layer = newLayer(type.op, "one");
            if (const std::string said = wrong(layer); !said.empty()) complaints += said + "; ";
            tryAll(layer, type.settings, false);
        }
        tryAll(newLayer("dunes", "one"), maskSettings(), true);
        ctx.check("every setting a form offers is one the recipe takes, with its range", complaints.empty() && tried > 150, complaints + std::to_string(tried) + " tried");
        ctx.check("numbers are written as people do", LayerJson(writtenNumber(0.45f)).dump() == "0.45");

        std::filesystem::remove_all(m_dir);
        const std::filesystem::path folder = createWorld(m_dir, {.name = "isle", .size = 512.0f, .biomes = {"Rock", "Sand"}}), file = folder / "world.json";
        const std::string text = "{\n  \"version\": 1, \"comment\": \"layers: \\\"[]\\\" of mine\",\n  \"size\": 512, \"seaLevel\": 0, \"biomes\": {\"1\": \"Rock\", \"2\": \"Sand\"},\n  \"layers\": [\n"
                                 "    {\"id\": \"base\", \"op\": \"layoutElevation\",\n     \"warp\":   60},\n    {\"id\": \"valleys\", \"op\": \"streamPower\", \"strength\": 0.60}\n  ],\n  \"lakes\":   true\n}\n";
        std::ofstream(file, std::ios::binary) << text;
        LandEditor e(folder);
        e.addLayer("dunes");
        ctx.check("a new layer goes last and is selected", e.selectedLayer() == 2 && e.recipe().layers.size() == 3 && e.recipe().layers[2].id == "dunes" && e.unsaved());
        e.addLayer("streamPower");
        ctx.check("erosion goes under the erosion there is, not over the dunes", e.selectedLayer() == 2 && e.recipe().layers[3].id == "dunes");
        e.undo();
        LayerJson layers = e.layers();
        layers[2]["mask"]["biome"] = "Sand";
        e.setLayers(layers);
        ctx.check("a setting is changed", e.recipe().layers[2].mask.biomes == std::vector<std::string>{"Sand"});
        layers[2]["mask"]["biome"] = "Moon";
        bool refused = false;
        try {
            e.setLayers(layers);
        } catch (const std::exception&) {
            refused = true;
        }
        ctx.check("one the recipe can't have is refused, and nothing changes", refused && e.layers()[2]["mask"]["biome"] == "Sand" && !e.changing());
        e.save();
        const std::string saved = read(file);
        const size_t added = saved.find(",\n    {\"id\": \"dunes\""), end = saved.find('\n', added + 2);
        std::string rest = saved;
        if (added != std::string::npos) rest.erase(added, end - added);
        ctx.check("saved as a line more: the rest of the file is as it was written", added != std::string::npos && rest == text && !e.unsaved() && !e.changedOnDisk(), "\n" + saved);
        const std::string elsewhere = std::string(saved).replace(saved.find("\"lakes\":   true"), 15, "\"lakes\": false");
        std::ofstream(file, std::ios::binary) << elsewhere;
        std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds(2));
        e.selectLayer(2);
        e.moveLayer(-1);
        ctx.check("moved earlier", e.selectedLayer() == 1 && e.recipe().layers[1].id == "dunes");
        e.save();
        ctx.check("what another program wrote beside the layers stays, and is read again", !Recipe::load(file).lakes && Recipe::load(file).layers[1].id == "dunes" && e.changedOnDisk());
        e.undo();
        ctx.check("undone after saving", e.recipe().layers[2].id == "dunes" && e.selectedLayer() == 2 && e.unsaved());

        // Features that layers name.
        e.addFeature(LandFeature::Type::Hill, {.kind = LandShape::Kind::Round, .points = {{0.0f, 0.0f}}, .radius = glm::vec2(80.0f)});
        ctx.check("a new feature is selected instead of the layer", e.selectedLayer() == -1 && e.selected());
        layers = e.layers();
        layers[2]["mask"] = {{"feature", "Hill"}};
        e.setLayers(layers);
        e.rename("Old hill");
        ctx.check("a layer follows a feature's new name", e.recipe().layers[2].mask.features == std::vector<std::string>{"Old hill"});
        e.removeSelected();
        ctx.check("without the feature it is off, not everywhere", !e.recipe().layers[2].enabled && e.recipe().layers[2].mask.features.empty());
        e.undo();
        ctx.check("one undo step", e.recipe().layers[2].enabled && e.land().features.size() == 1);

        e.selectLayer(2);
        ctx.check("a layer's name is its own", !e.rename("base") && !e.rename("") && e.rename("sand") && e.recipe().layers[2].id == "sand");
        for (int i = 0; i < 2; ++i) e.selectLayer(1), e.removeSelected();
        e.selectLayer(0);
        refused = false;
        try {
            e.removeSelected();
        } catch (const std::exception&) {
            refused = true;
        }
        ctx.check("the last layer stays", refused && e.layers().size() == 1);
        const std::string basin = read(std::filesystem::path(TB_SANDBOX_ASSETS) / "worlds" / "river_basin" / "world.json");
        ctx.check("the river basin's text survives it", withLayers(basin, LayerJson::parse(basin)["layers"]) == basin);
        std::filesystem::remove_all(m_dir);
    }
    void update(Context& ctx, float) override { ctx.pass(); }
};
TB_TEST(EditsLayers, "worldgen.layers", "Layers are added, changed, moved and saved; the rest of world.json stays as it is written");

/// The World Builder's "New world".
class MakesWorld : public Test {
    std::filesystem::path m_dir = std::filesystem::temp_directory_path() / "ve_testbed_new_world";

    void setup(Context& ctx) override
    {
        std::filesystem::remove_all(m_dir);
        const auto refused = [&](NewWorld world) {
            try {
                createWorld(m_dir, world);
            } catch (const std::runtime_error&) {
                return true;
            }
            return false;
        };
        ctx.check("names and settings that can't be are refused",
                  refused({.name = ""}) && refused({.name = "../up"}) && refused({.name = "a", .size = 1000.0f}) && refused({.name = "a", .highest = 0.0f}) && refused({.name = "a", .biomes = {"Sand", "Sand"}}));
        ctx.check("and leave nothing behind", !std::filesystem::exists(m_dir));
        const std::filesystem::path folder = createWorld(m_dir, {.name = "high lands", .size = 1024.0f, .highest = 300.0f, .seed = 7, .biomes = {"Rock", "Sand"}});
        ctx.check("a world there is isn't written over", refused({.name = "high lands"}));
        LandEditor land(folder);
        ctx.check("it opens for editing", land.recipe().size == 1024.0f && land.recipe().heightRange == glm::vec2(-20.0f, 300.0f) && land.recipe().biomes.size() == 2 && land.land().biome == "Rock");
        land.addFeature(LandFeature::Type::Hill, {.kind = LandShape::Kind::Round, .points = {{0.0f, 0.0f}}, .radius = glm::vec2(200.0f)});
        land.save();
        const World world = World::load(folder);
        BakeOptions options;
        options.quality = Quality::Preview;
        const BakeResult result = bake(world, options);
        ctx.check("and bakes: gentle ground with the hill drawn on it", result.lowest > 0.0f && result.highest > 30.0f && result.highest < 300.0f, fmt(result.lowest) + " to " + fmt(result.highest) + " m");
        LandEditor plain(createWorld(m_dir, {.name = "plain", .size = 512.0f}));
        ctx.check("a project without biomes can have one", plain.recipe().biomes.empty());
        std::filesystem::remove_all(m_dir);
    }
    void update(Context& ctx, float) override { ctx.pass(); }
};
TB_TEST(MakesWorld, "worldgen.new_world", "A new world is made, opens, and bakes; bad settings are refused");

TB_TEST(OnTerrain, "worldgen.on_terrain", "A small world is baked, written, and loaded by a Terrain at the right heights");

} // namespace
