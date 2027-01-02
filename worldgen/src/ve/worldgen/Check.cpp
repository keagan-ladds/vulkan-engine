#include "ve/worldgen/Check.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <optional>

namespace ve::worldgen {

namespace {

std::string at(glm::vec2 p) { return std::format("at X {:.0f} m, Z {:.0f} m", p.x, p.y); }

// The levellest place for a site within 250 m of where it is, on dry land (nullopt = none is good enough).
std::optional<glm::vec2> betterPlace(const Grid<float>& ground, const Site& s, float driest, float maxEarthwork)
{
    const float reach = 0.5f * ground.extent() - s.radius;
    for (float away = 20.0f; away <= 250.0f; away += 20.0f)
        for (int k = 0; k < 24; ++k) {
            const float turn = glm::radians(15.0f * float(k));
            const glm::vec2 p = s.at + away * glm::vec2(std::cos(turn), std::sin(turn));
            if (std::max(std::abs(p.x), std::abs(p.y)) > reach) continue;
            float lowest = ground.sample(p), highest = lowest;
            for (float z = -s.radius; z <= s.radius; z += 6.0f)
                for (float x = -s.radius; x <= s.radius; x += 6.0f)
                    if (x * x + z * z <= s.radius * s.radius) {
                        const float h = ground.sample(p + glm::vec2(x, z));
                        lowest = std::min(lowest, h), highest = std::max(highest, h);
                    }
            if (lowest >= driest && highest - lowest < maxEarthwork) return p;
        }
    return std::nullopt;
}

} // namespace

bool canLeave(const Grid<float>& ground, glm::vec2 from, float degrees)
{
    const int n = ground.side(), margin = std::max(1, int(64.0f / ground.cell()));
    const float limit = 2.0f * ground.cell() * std::tan(glm::radians(degrees));
    const auto walkable = [&](int x, int z) {
        const float dx = ground.at(x + 1, z) - ground.at(x - 1, z), dz = ground.at(x, z + 1) - ground.at(x, z - 1);
        return dx * dx + dz * dz <= limit * limit;
    };
    std::vector<char> seen(ground.count(), 0);
    std::vector<glm::ivec2> todo{glm::clamp(glm::ivec2(glm::round((from + 0.5f * ground.extent()) / ground.cell())), glm::ivec2(1), glm::ivec2(n - 2))};
    seen[ground.index(todo[0].x, todo[0].y)] = 1;
    while (!todo.empty()) {
        const glm::ivec2 c = todo.back();
        todo.pop_back();
        if (std::min({c.x, c.y, n - 1 - c.x, n - 1 - c.y}) <= margin) return true;
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                char& s = seen[ground.index(c.x + dx, c.y + dz)];
                if (s || !walkable(c.x + dx, c.y + dz)) continue;
                s = 1;
                todo.push_back(c + glm::ivec2(dx, dz));
            }
    }
    return false;
}

std::string trappedWater(const Recipe& recipe, const Grid<float>& ground)
{
    if (std::none_of(recipe.layers.begin(), recipe.layers.end(), [](const Layer& l) { return l.enabled && std::holds_alternative<StreamPowerLayer>(l.op); })) return {};
    const Grid<float> filled = fillHollows(ground, recipe.seaLevel, recipe.lakes);
    size_t deep = 0;
    float level = 0.0f, most = 0.0f;
    for (size_t i = 0; i < ground.count(); ++i) {
        const float up = filled[i] - ground[i];
        deep += up > 5.0f;
        if (up > most) most = up, level = filled[i];
    }
    if (deep * 20 <= ground.count()) return {};
    return std::format("Water can't leave {:.0f}% of the map, so erosion will fill it up to about {:.0f} m. Draw a lake there{}, or leave a gap in the mountains. A valley doesn't cut through them.",
                       100.0 * double(deep) / double(ground.count()), level, recipe.lakes ? "" : " and set \"lakes\" to true in world.json");
}

std::vector<Finding> checkWorld(const World& world, const BakeResult& result)
{
    const Recipe& recipe = world.recipe;
    const CheckSettings& accept = recipe.checks;
    const Features& f = result.features;
    std::vector<Finding> out;
    const auto error = [&](std::string text) { out.push_back({true, std::move(text)}); };
    const auto warn = [&](std::string text) { out.push_back({false, std::move(text)}); };

    if (const size_t cut = result.clippedLow + result.clippedHigh)
        warn(std::format("{} samples ({:.2f}% of the map) are outside the world's height range and were cut off flat. Change \"heightRange\" in world.json to keep them.", cut, 100.0 * double(cut) / double(result.height.count())));

    // The land as it is described, before the erosion.
    Grid<float> described(recipe.side(32.0f), recipe.size);
    for (int z = 0; z < described.side(); ++z)
        for (int x = 0; x < described.side(); ++x) described.at(x, z) = world.layout.elevation(described.position(x, z), described.cell());
    if (std::string trapped = trappedWater(recipe, described); !trapped.empty()) warn(std::move(trapped));

    // Sites.
    for (const Site& s : f.sites) {
        const bool wet = recipe.seaLevel != kNoSea && s.natural < recipe.seaLevel;
        std::string instead;
        if (wet || s.earthwork > accept.maxEarthwork)
            if (const auto p = betterPlace(result.height, s, recipe.seaLevel, accept.maxEarthwork)) instead = std::format(" A place that works is at X {:.0f} m, Z {:.0f} m.", p->x, p->y);
        if (wet) error(std::format("Site \"{}\" is in the water: its center is {:.1f} m deep, {}.{}", s.key.name, recipe.seaLevel - s.natural, at(s.at), instead));
        else if (s.earthwork > accept.maxEarthwork) error(std::format("Site \"{}\" is on uneven ground: leveling it moves {:.1f} m of earth, more than the limit of {:.1f} m, {}.{}", s.key.name, s.earthwork, accept.maxEarthwork, at(s.at), instead));
        for (const River& r : f.rivers)
            for (size_t i = 1; i < r.nodes.size(); ++i)
                if (distanceTo({r.nodes[i - 1].at, r.nodes[i].at}, s.at) < 0.8f * s.radius + 0.5f * r.nodes[i].width) {
                    error(std::format("River \"{}\" runs through site \"{}\" {}.", r.key.name, s.key.name, at(s.at)));
                    break;
                }
    }
    // Can every site be reached by road from the first one?
    if (!f.sites.empty()) {
        std::map<std::string, std::string> parent;
        for (const Site& s : f.sites) parent[s.key.name] = s.key.name;
        const auto root = [&](std::string s) {
            while (parent[s] != s) s = parent[s];
            return s;
        };
        std::map<std::string, std::string> previous; // a road's last site, across places without a name
        for (const Route& r : f.routes) {
            if (!r.from.empty()) previous[r.road] = r.from;
            if (!r.found) previous.erase(r.road);
            else if (!r.to.empty() && previous.contains(r.road)) parent[root(r.to)] = root(previous[r.road]);
        }
        for (const Site& s : f.sites)
            if (f.sites.size() > 1 && root(s.key.name) != root(f.sites.front().key.name)) error(std::format("No road leads from site \"{}\" to site \"{}\".", f.sites.front().key.name, s.key.name));
    }

    // Roads.
    const auto stop = [](const std::string& name) { return name.empty() ? std::string("a place on the way") : "\"" + name + "\""; };
    for (const Route& r : f.routes) {
        const std::string which = std::format("Road \"{}\" from {} to {}", r.road, stop(r.from), stop(r.to));
        if (!r.found) error(which + " can't find a way.");
        if (r.grade > recipe.roads.maxGradeDegrees) error(std::format("{} climbs {:.1f}°, more than the limit of {:.1f}°, {}.", which, r.grade, recipe.roads.maxGradeDegrees, at(r.gradeAt)));
        const float minutes = r.length / accept.driveSpeed / 60.0f;
        if (r.found && !r.from.empty() && !r.to.empty() && (minutes < accept.driveMinutes.x || minutes > accept.driveMinutes.y))
            warn(std::format("{} takes {:.1f} minutes to drive ({:.0f} m). It should take {:.1f} to {:.1f} minutes.", which, minutes, r.length, accept.driveMinutes.x, accept.driveMinutes.y));
    }
    for (const Crossing& c : f.crossings)
        if (c.bridge) warn(std::format("Road \"{}\" needs a bridge over {}: {:.0f} m of water, {:.1f} m deep, {}.", c.road, c.river.empty() ? "a lake" : "\"" + c.river + "\"", c.width, c.depth, at(c.at)));

    // Rivers.
    for (const River& r : f.rivers)
        if (r.cut > accept.maxRiverCut) error(std::format("River \"{}\" would run uphill: it cuts {:.1f} m deep through a rise, more than the limit of {:.1f} m, {}.", r.key.name, r.cut, accept.maxRiverCut, at(r.cutAt)));

    // Biomes.
    if (!result.biomes.empty())
        for (const auto& [name, percent] : accept.minPercent) {
            size_t count = 0;
            for (const uint8_t v : result.biomes.values()) count += recipe.biomes.at(v) == name;
            if (const float share = 100.0f * float(count) / float(result.biomes.count()); share < percent) warn(std::format("{} covers {:.1f}% of the map, less than the {:.1f}% it should.", name, share, percent));
        }

    // The ring.
    if (accept.closedToDegrees > 0.0f && result.height.cell() <= kExportCell) {
        const glm::vec2 from = f.sites.empty() ? glm::vec2(0.0f) : f.sites.front().at;
        if (canLeave(result.height, from, accept.closedToDegrees)) error(std::format("The map isn't closed: slopes of up to {:.0f}° lead from X {:.0f} m, Z {:.0f} m to its edge.", accept.closedToDegrees, from.x, from.y));
    }
    std::stable_sort(out.begin(), out.end(), [](const Finding& a, const Finding& b) { return a.error > b.error; });
    return out;
}

} // namespace ve::worldgen
