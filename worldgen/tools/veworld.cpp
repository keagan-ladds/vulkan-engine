// veworld - the world builder's command line (docs/28-world-builder.md).
//
//   veworld bake <world folder> [--out <folder>] [--preview <file.png>]
//   veworld preview <world folder> [--out <file.png>] [--pixels <n>] [--biomes]
//   veworld check <world folder>
//
// `bake` writes the heightmap a scene loads; `preview` a shaded map in a few
// seconds, with the same valleys; `check` says what is wrong with the map as a
// place to play and writes nothing. Exit code 1 if anything failed, or a check
// found an error.

#include <ve/core/Jobs.hpp>
#include <ve/worldgen/Bake.hpp>
#include <ve/worldgen/Check.hpp>

#include <algorithm>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>
#include <vector>

namespace {

using namespace ve::worldgen;

constexpr const char* kUsage = "usage: veworld bake <world folder> [--out <folder>] [--preview <file.png>]\n"
                               "         writes height.r16, biomes.png, network.prefab and manifest.json (default: <world folder>/baked)\n"
                               "       veworld preview <world folder> [--out <file.png>] [--pixels <n>] [--biomes]\n"
                               "         a shaded map (default: <world folder>/baked/preview.png, 8 m per pixel);\n"
                               "         --biomes colours it by painted biome\n"
                               "       veworld check <world folder>\n"
                               "         bakes without writing, and lists what is wrong with the map: sites, roads, rivers, the way out\n"
                               "A world folder holds world.json and layout/land.json or elevation.png (docs/28-world-builder.md).\n";

void report(const World& world, const BakeResult& r)
{
    std::printf("heights %.1f to %.1f m (range %.0f to %.0f), %d x %d samples, %.1f s\n", double(r.lowest), double(r.highest), double(world.recipe.heightRange.x),
                double(world.recipe.heightRange.y), r.height.side(), r.height.side(), r.seconds);
    std::printf("largest stream: %.1f km2 upstream; steepest slope %.1f degrees\n",
                double(*std::max_element(r.area.values().begin(), r.area.values().end())), double(steepestSlope(r.height)));
    const Features& f = r.features;
    if (!f.keys().empty()) {
        float rivers = 0.0f, roads = 0.0f;
        const auto length = [](const std::vector<glm::vec2>& line) {
            float sum = 0.0f;
            for (size_t i = 1; i < line.size(); ++i) sum += glm::distance(line[i - 1], line[i]);
            return sum;
        };
        for (const River& river : f.rivers) rivers += length(river.key.points);
        for (const Road& road : f.roads) roads += length(road.points);
        std::printf("%zu rivers (%.1f km), %zu sites, %zu stretches of road (%.1f km), %zu crossings\n", f.rivers.size(), double(rivers) / 1000.0, f.sites.size(),
                    f.roads.size(), double(roads) / 1000.0, f.crossings.size());
        for (const Route& route : f.routes)
            if (route.found)
                std::printf("  %s: %s - %s  %.0f m, %.1f minutes, at most %.1f degrees\n", route.road.c_str(), route.from.empty() ? "." : route.from.c_str(),
                            route.to.empty() ? "." : route.to.c_str(), double(route.length), double(route.length / world.recipe.checks.driveSpeed / 60.0f), double(route.grade));
    }
}

/// Lists the findings; whether one is an error.
bool list(const std::vector<Finding>& findings)
{
    bool errors = false;
    for (const Finding& f : findings) {
        std::printf("%s: %s\n", f.error ? "error" : "warning", f.text.c_str());
        errors |= f.error;
    }
    return errors;
}

int run(const std::vector<std::string>& args)
{
    std::string command, folder, out, preview;
    int pixels = 0;
    bool biomes = false;
    for (size_t i = 0; i < args.size(); ++i) {
        const auto value = [&]() -> std::string {
            if (i + 1 >= args.size()) throw std::runtime_error(args[i] + " needs a value");
            return args[++i];
        };
        if (args[i] == "--out") out = value();
        else if (args[i] == "--preview") preview = value();
        else if (args[i] == "--pixels") pixels = std::stoi(value());
        else if (args[i] == "--biomes") biomes = true;
        else if (args[i].starts_with("--")) throw std::runtime_error("unknown option " + args[i]);
        else if (command.empty()) command = args[i];
        else if (folder.empty()) folder = args[i];
        else throw std::runtime_error("one world folder at a time");
    }
    if ((command != "bake" && command != "preview" && command != "check") || folder.empty()) {
        std::fputs(kUsage, stderr);
        return 1;
    }
    const World world = World::load(folder);
    BakeOptions options;
    options.quality = command == "preview" ? Quality::Preview : Quality::Full;
    const std::filesystem::path baked = command == "bake" && !out.empty() ? std::filesystem::path(out) : world.folder / "baked";
    options.known = Known::load(baked / "manifest.json");
    options.onLayer = [](const std::string& name, double seconds) {
        std::printf("  %-16s %6.2f s\n", name.c_str(), seconds);
        std::fflush(stdout);
    };
    const BakeResult result = bake(world, options);
    report(world, result);
    const bool errors = list(checkWorld(world, result));
    for (const KnownFeature& f : result.features.gone)
        std::printf("gone since the last bake: %s \"%s\" (hand edits of it in a scene are dropped)\n", f.kind.c_str(), f.name.c_str());
    if (command == "check") {
        if (!errors) std::printf("no errors\n");
        return errors ? 1 : 0;
    }
    if (command == "bake") {
        const std::string id = writeBake(world, result, baked);
        std::printf("wrote %s (bake %s)\n", (baked / "height.r16").string().c_str(), id.c_str());
        if (!preview.empty()) savePreview(world, result, preview, pixels, biomes);
    } else {
        const std::filesystem::path target = out.empty() ? world.folder / "baked" / "preview.png" : std::filesystem::path(out);
        savePreview(world, result, target, pixels, biomes);
        std::printf("wrote %s\n", target.string().c_str());
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    int code = 1;
    try {
        code = run(std::vector<std::string>(argv + 1, argv + argc));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "veworld: %s\n", e.what());
    }
    ve::jobs::shutdown();
    return code;
}
