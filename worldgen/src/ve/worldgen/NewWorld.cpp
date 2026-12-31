#include "ve/worldgen/NewWorld.hpp"

#include "ve/worldgen/Land.hpp"
#include "ve/worldgen/Recipe.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <fstream>
#include <set>
#include <stdexcept>

namespace ve::worldgen {

std::string whatIsWrong(const std::filesystem::path& worlds, const NewWorld& world)
{
    const std::string& name = world.name;
    if (name.empty()) return "The world needs a name.";
    for (const char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '_' || c == '-')) return "The name can have letters, digits, spaces, _ and - only.";
    if (name.front() == ' ' || name.back() == ' ') return "The name can't start or end with a space.";
    std::error_code ec;
    if (std::filesystem::exists(worlds / name, ec)) return "There is a world called \"" + name + "\" already.";
    if (!(world.size >= 512.0f && world.size <= 16384.0f) || std::fmod(world.size, 256.0f) != 0.0f) return "The size has to be a multiple of 256 m, from 512 to 16384.";
    if (!(world.highest >= 50.0f && world.highest <= 5000.0f)) return "The highest ground has to be from 50 to 5000 m.";
    if (world.biomes.size() > 255) return "A world has 255 biomes at most.";
    std::set<std::string> seen;
    for (const std::string& b : world.biomes)
        if (b.empty() || !seen.insert(b).second) return b.empty() ? "A biome has no name." : "Two biomes are called \"" + b + "\".";
    return {};
}

std::filesystem::path createWorld(const std::filesystem::path& worlds, const NewWorld& world)
{
    if (const std::string wrong = whatIsWrong(worlds, world); !wrong.empty()) throw std::runtime_error(wrong);
    using Json = nlohmann::ordered_json;
    Json recipe = {{"version", 1}, {"size", int(world.size)}, {"seed", world.seed}, {"heightRange", {-20, world.highest}}, {"seaLevel", 0}, {"lakes", true}};
    for (size_t i = 0; i < world.biomes.size(); ++i) recipe["biomes"][std::to_string(i + 1)] = world.biomes[i];
    recipe["layers"] = Json::array({
        {{"id", "base"}, {"op", "layoutElevation"}, {"v", 1}, {"warp", 60}, {"warpScale", 600}},
        {{"id", "land"}, {"op", "noise"}, {"v", 1}, {"mask", {{"height", {2, 5000}}, {"heightBlend", 6}}}, {"height", 5}, {"scale", 500}, {"octaves", 5}, {"gain", 0.45}},
        {{"id", "valleys"}, {"op", "streamPower"}, {"v", 1}, {"strength", 0.6}, {"maxSlopeDegrees", 40}},
        {{"id", "ground"}, {"op", "noise"}, {"v", 1}, {"mask", {{"height", {2, 5000}}, {"heightBlend", 3}}}, {"height", 1}, {"scale", 60}, {"octaves", 5}, {"gain", 0.5}},
    });
    const Recipe checked = Recipe::parse(nlohmann::json::parse(recipe.dump())); // (throws before anything is written)
    Land land;
    land.height = 20.0f;
    if (!world.biomes.empty()) land.biome = world.biomes.front();

    const std::filesystem::path folder = worlds / world.name;
    std::filesystem::create_directories(folder / "layout");
    land.save(folder / "layout" / "land.json");
    std::ofstream out(folder / "world.json", std::ios::binary);
    if (!(out << recipe.dump(2) << "\n") || !out.flush()) throw std::runtime_error("can't write " + (folder / "world.json").string());
    return folder;
}

} // namespace ve::worldgen
