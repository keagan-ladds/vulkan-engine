#include "ve/worldgen/Features.hpp"

#include "ve/worldgen/Erosion.hpp"
#include "ve/worldgen/Settings.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <functional>
#include <limits>
#include <queue>
#include <set>
#include <stdexcept>

namespace ve::worldgen {

namespace {

using Line = std::vector<glm::vec2>;
constexpr float kInfinite = std::numeric_limits<float>::infinity();

// ---- Lines ------------------------------------------------------------------

float lengthOf(const Line& line)
{
    float sum = 0.0f;
    for (size_t i = 1; i < line.size(); ++i) sum += glm::distance(line[i - 1], line[i]);
    return sum;
}

// Points every `step` metres (about) along a line, both ends included.
Line evenly(const Line& line, float step)
{
    Line out;
    for (size_t i = 1; i < line.size(); ++i) {
        const int n = std::max(1, int(std::ceil(glm::distance(line[i - 1], line[i]) / step)));
        for (int k = 0; k < n; ++k) out.push_back(glm::mix(line[i - 1], line[i], float(k) / float(n)));
    }
    if (!line.empty()) out.push_back(line.back());
    return out;
}

// Rounds the corners a way over grid cells has; the ends stay.
Line smoothed(Line line, int rounds)
{
    for (int r = 0; r < rounds; ++r) {
        Line next = line;
        for (size_t i = 1; i + 1 < line.size(); ++i) next[i] = 0.25f * line[i - 1] + 0.5f * line[i] + 0.25f * line[i + 1];
        line = std::move(next);
    }
    return line;
}

// The fewest points that stay within `off` metres of the line (Douglas and Peucker).
Line simplified(const Line& line, float off)
{
    if (line.size() < 3) return line;
    std::vector<char> keep(line.size(), 0);
    keep.front() = keep.back() = 1;
    std::vector<std::pair<size_t, size_t>> todo{{0, line.size() - 1}};
    while (!todo.empty()) {
        const auto [a, b] = todo.back();
        todo.pop_back();
        float worst = off;
        size_t at = 0;
        for (size_t i = a + 1; i < b; ++i)
            if (const float d = distanceTo({line[a], line[b]}, line[i]); d > worst) worst = d, at = i;
        if (at == 0) continue;
        keep[at] = 1;
        todo.push_back({a, at});
        todo.push_back({at, b});
    }
    Line out;
    for (size_t i = 0; i < line.size(); ++i)
        if (keep[i]) out.push_back(line[i]);
    return out;
}

// Calls fn(x, z, distance to the line) for the samples within `reach` metres of a line; a sample may come up more than once.
template <class T, class Fn>
void near(const Grid<T>& grid, const Line& line, float reach, const Fn& fn)
{
    const float cell = grid.cell(), half = 0.5f * grid.extent();
    for (size_t i = 1; i < line.size(); ++i) {
        const glm::vec2 lo = (glm::min(line[i - 1], line[i]) - reach + half) / cell, hi = (glm::max(line[i - 1], line[i]) + reach + half) / cell;
        for (int z = std::max(0, int(std::ceil(lo.y))); z <= std::min(grid.side() - 1, int(std::floor(hi.y))); ++z)
            for (int x = std::max(0, int(std::ceil(lo.x))); x <= std::min(grid.side() - 1, int(std::floor(hi.x))); ++x)
                if (const float d = distanceTo({line[i - 1], line[i]}, grid.position(x, z)); d <= reach) fn(x, z, d);
    }
}

template <class T>
glm::ivec2 cellAt(const Grid<T>& grid, glm::vec2 p)
{
    return glm::clamp(glm::ivec2(glm::round((p + 0.5f * grid.extent()) / grid.cell())), glm::ivec2(0), glm::ivec2(grid.side() - 1));
}

// ---- Ways over the grid -----------------------------------------------------

constexpr glm::ivec2 kSteps[16] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}, {2, 1}, {2, -1}, {-2, 1}, {-2, -1}, {1, 2}, {1, -2}, {-1, 2}, {-1, -2}};

// The cheapest way between two samples; empty when there is none.
// cost(a, b, metres) is a step's cost: at least `least` times its length, or
// infinite for a step that can't be taken.
template <class Cost>
Line cheapestWay(const Grid<float>& grid, glm::ivec2 from, glm::ivec2 to, float least, const Cost& cost)
{
    std::vector<float> best(grid.count(), kInfinite);
    std::vector<int32_t> before(grid.count(), -1);
    const auto rest = [&](glm::ivec2 c) { return least * glm::distance(glm::vec2(c), glm::vec2(to)) * grid.cell(); };
    using Entry = std::pair<float, uint32_t>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;
    const auto start = uint32_t(grid.index(from.x, from.y)), goal = uint32_t(grid.index(to.x, to.y));
    best[start] = 0.0f;
    open.push({rest(from), start});
    while (!open.empty()) {
        const auto [estimate, i] = open.top();
        open.pop();
        if (i == goal) break;
        const glm::ivec2 a(int(i) % grid.side(), int(i) / grid.side());
        if (estimate > best[i] + rest(a) + 0.01f) continue; // (an older entry)
        for (const glm::ivec2 step : kSteps) {
            const glm::ivec2 b = a + step;
            if (b.x < 0 || b.y < 0 || b.x >= grid.side() || b.y >= grid.side()) continue;
            const float c = best[i] + cost(a, b, glm::length(glm::vec2(step)) * grid.cell());
            const size_t k = grid.index(b.x, b.y);
            if (c >= best[k]) continue;
            best[k] = c;
            before[k] = int32_t(i);
            open.push({c + rest(b), uint32_t(k)});
        }
    }
    Line way;
    if (best[goal] == kInfinite) return way;
    for (int32_t i = int32_t(goal); i >= 0; i = before[size_t(i)]) way.push_back(grid.position(i % grid.side(), i / grid.side()));
    std::reverse(way.begin(), way.end());
    return way;
}

// ---- Names and ids ----------------------------------------------------------

// Part ids: what the name hashes to, 52 bits of it (exact in every JSON reader), never 0.
uint64_t idOf(const std::string& text)
{
    uint64_t h = 1469598103934665603ull;
    for (const char c : text) h = (h ^ uint8_t(c)) * 1099511628211ull;
    h ^= h >> 32;
    return (h & ((uint64_t(1) << 52) - 1)) | 1;
}

KnownFeature named(const std::string& kind, const std::string& name)
{
    return {.kind = kind, .group = name, .name = name, .id = idOf(kind + ":" + name)};
}

// Numbers features that have no name of their own, each like the earlier one that ran where it does.
void number(std::vector<KnownFeature*>& made, const Known& known, std::map<std::string, int>& last)
{
    struct Pair {
        float apart;
        size_t now, then;
    };
    std::vector<Pair> pairs;
    for (size_t i = 0; i < made.size(); ++i)
        for (size_t k = 0; k < known.features.size(); ++k) {
            const KnownFeature& old = known.features[k];
            if (old.kind != made[i]->kind || old.group != made[i]->group || old.number == 0 || old.points.size() < 2) continue;
            float sum = 0.0f;
            const Line line = evenly(made[i]->points, 40.0f);
            for (const glm::vec2 p : line) sum += std::min(distanceTo(old.points, p), 1000.0f);
            const float apart = sum / float(line.size()), end = glm::distance(old.points.back(), made[i]->points.back());
            if (apart < 100.0f && end < 300.0f) pairs.push_back({apart + 0.3f * end, i, k});
        }
    std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return std::tie(a.apart, a.now, a.then) < std::tie(b.apart, b.now, b.then); });
    std::vector<char> taken(known.features.size(), 0);
    for (const Pair& p : pairs)
        if (made[p.now]->number == 0 && !taken[p.then]) made[p.now]->number = known.features[p.then].number, taken[p.then] = 1;
    for (KnownFeature* f : made) {
        const std::string group = f->kind + "/" + f->group;
        int& highest = last[group];
        if (f->number == 0) f->number = highest + 1;
        highest = std::max(highest, f->number);
        f->id = idOf(f->kind + ":" + f->group + ":" + std::to_string(f->number));
        f->name = f->kind == "stream" ? "Stream " + std::to_string(f->number) : f->number == 1 ? f->group : f->group + " (" + std::to_string(f->number) + ")";
    }
}

// ---- Sites ------------------------------------------------------------------

Site finishSite(const SitePlan& plan, const Recipe& recipe, const Grid<float>& ground)
{
    Site s{.key = named("site", plan.name), .at = plan.at, .radius = plan.radius, .falloff = plan.falloff, .natural = ground.sample(plan.at)};
    s.key.points = {plan.at};
    float sum = 0.0f, lowest = kInfinite, highest = -kInfinite;
    int count = 0;
    const auto each = [&](const auto& fn) {
        for (float z = -plan.radius; z <= plan.radius; z += 4.0f)
            for (float x = -plan.radius; x <= plan.radius; x += 4.0f)
                if (x * x + z * z <= plan.radius * plan.radius) fn(ground.sample(plan.at + glm::vec2(x, z)));
    };
    each([&](float h) { sum += h, ++count, lowest = std::min(lowest, h), highest = std::max(highest, h); });
    s.height = plan.height.value_or(sum / float(count));
    if (recipe.seaLevel != kNoSea && !plan.height) s.height = std::max(s.height, recipe.seaLevel + recipe.sites.aboveWater);
    s.earthwork = std::max(highest - s.height, s.height - lowest);
    return s;
}

// The ground with the sites' level places, as the engine's stamps make them.
Grid<float> graded(Grid<float> ground, const std::vector<Site>& sites)
{
    for (const Site& s : sites)
        near(ground, {s.at, s.at}, s.radius + s.falloff, [&](int x, int z, float d) {
            const float w = 1.0f - glm::smoothstep(s.radius, s.radius + std::max(s.falloff, 0.01f), d);
            ground.at(x, z) = glm::mix(ground.at(x, z), s.height, w);
        });
    return ground;
}

// ---- Rivers -----------------------------------------------------------------

struct RiverMaker {
    const Recipe& recipe;
    const Grid<float>& ground;
    const Grid<float>& area;
    Grid<float> filled;     // the ground without hollows: water always finds a way on
    Grid<int16_t> taken;    // which river runs at a sample (its number + 1), a little to each side; 0 = none
    std::vector<River> rivers;

    bool under(size_t i) const { return recipe.seaLevel != kNoSea && ground[i] < recipe.seaLevel; }

    // Ends a way a little into the sea or lake it runs into for good.
    void endInWater(Line& way) const
    {
        const auto wet = [&](glm::vec2 p) { return recipe.seaLevel != kNoSea && ground.sample(p) < recipe.seaLevel; };
        if (way.empty() || !wet(way.back())) return;
        size_t shore = way.size() - 1;
        while (shore > 0 && wet(way[shore - 1])) --shore;
        way.resize(std::min(way.size(), shore + 4));
    }

    // Makes a river of a way over the grid. The way ends on river `into` (-1: it doesn't join one).
    void add(KnownFeature key, Line way, int into)
    {
        glm::vec2 mouth{0.0f};
        if (into >= 0) {
            Line other;
            for (const RiverNode& n : rivers[size_t(into)].nodes) other.push_back(n.at);
            distanceTo(other, way.back(), &mouth);
            way.push_back(mouth);
        }
        way = simplified(smoothed(std::move(way), 10), 2.0f);
        River r{.key = std::move(key)};
        const RiverSettings& s = recipe.rivers;
        float upstream = 0.0f;
        for (const glm::vec2 p : way) {
            // The stream's own cell can be a little beside the smoothed line.
            const glm::ivec2 c = cellAt(area, p);
            const bool atMouth = into >= 0 && p == way.back();
            for (int dz = -2; dz <= 2 && !atMouth; ++dz)
                for (int dx = -2; dx <= 2; ++dx)
                    if (const glm::ivec2 q = c + glm::ivec2(dx, dz); q.x >= 0 && q.y >= 0 && q.x < area.side() && q.y < area.side()) {
                        const int16_t owner = taken.at(q.x, q.y);
                        if (owner == 0) upstream = std::max(upstream, area.at(q.x, q.y));
                    }
            const float width = std::clamp(s.widthAt1Km2 * std::sqrt(upstream), s.width.x, s.width.y);
            r.nodes.push_back({p, ground.sample(p), width, std::clamp(width * s.depthPerWidth, s.depth.x, s.depth.y)});
        }
        float lowest = kInfinite;
        for (const glm::vec2 p : evenly(way, 8.0f)) {
            const float h = std::max(ground.sample(p), recipe.seaLevel);
            lowest = std::min(lowest, h);
            if (h - lowest > r.cut) r.cut = h - lowest, r.cutAt = p;
        }
        r.key.points = way;
        rivers.push_back(std::move(r));
        near(taken, way, 20.0f, [&](int x, int z, float) {
            if (taken.at(x, z) == 0) taken.at(x, z) = int16_t(rivers.size());
        });
    }

    // Where a way first meets a river already made: cut off there; returns that river, -1 = none.
    int cutAtRiver(Line& way) const
    {
        for (size_t i = 0; i < way.size(); ++i) {
            const glm::ivec2 c = cellAt(taken, way[i]);
            if (const int owner = taken.at(c.x, c.y)) {
                way.resize(i + 1);
                return owner - 1;
            }
        }
        return -1;
    }

    void draw(const RiverPlan& plan)
    {
        // The cheapest way near the drawn line: where the water gathers, and never uphill if it can be helped.
        Grid<float> off(ground.side(), ground.extent(), kInfinite);
        const float stray = recipe.rivers.stray;
        near(off, plan.points, stray, [&](int x, int z, float d) { off.at(x, z) = std::min(off.at(x, z), d); });
        Line way;
        const auto cost = [&](glm::ivec2 a, glm::ivec2 b, float metres) {
            const size_t i = ground.index(a.x, a.y), k = ground.index(b.x, b.y);
            if (off[k] > stray) return kInfinite;
            const float dry = under(k) ? 0.0f : std::exp(-area[k] / 0.05f);
            return metres * (1.0f + 4.0f * dry + 1.0f * (off[k] / stray) * (off[k] / stray)) + 40.0f * std::max(0.0f, filled[k] - filled[i]);
        };
        // (By way of each drawn point only roughly: the corridor keeps it on the drawn course.)
        way = cheapestWay(ground, cellAt(ground, plan.points.front()), cellAt(ground, plan.points.back()), 1.0f, cost);
        if (way.size() < 3) throw std::runtime_error("river \"" + plan.name + "\" is too short, or leaves the map");
        endInWater(way);
        // It may start on another river (an arm), but only ends on one further down.
        Line rest(way.begin() + std::ptrdiff_t(std::min<size_t>(6, way.size() - 1)), way.end());
        const size_t head = way.size() - rest.size();
        int into = cutAtRiver(rest);
        way.resize(head + rest.size());
        // Drawn to end as near another river as the lines are exact: it was meant to flow into it.
        if (const glm::ivec2 end = cellAt(ground, way.back()); !under(ground.index(end.x, end.y))) {
            float nearest = stray;
            for (size_t i = 0; into < 0 && i < rivers.size(); ++i) nearest = std::min(nearest, distanceTo(rivers[i].key.points, way.back()));
            for (size_t i = 0; into < 0 && i < rivers.size(); ++i)
                if (nearest < stray && distanceTo(rivers[i].key.points, way.back()) <= nearest) into = int(i);
        }
        add(named("river", plan.name), std::move(way), into);
    }

    void discover(const Grid<uint8_t>& biomes)
    {
        const RiverSettings& s = recipe.rivers;
        if (s.streamArea <= 0.0f) return;
        std::set<int> refused;
        for (const auto& [value, name] : recipe.biomes)
            if (std::find(s.notFrom.begin(), s.notFrom.end(), name) != s.notFrom.end()) refused.insert(value);
        const int n = ground.side();
        const auto below = [&](int i) { // the next sample downstream, -1 = the way ends
            const int x = i % n, z = i / n;
            if (x == 0 || z == 0 || x == n - 1 || z == n - 1) return -1;
            int next = -1;
            float steepest = 0.0f;
            for (int k = 0; k < 8; ++k) {
                const int j = (z + kSteps[k].y) * n + x + kSteps[k].x;
                const float fall = (filled[size_t(i)] - filled[size_t(j)]) / (k < 4 ? 1.0f : 1.41421356f);
                if (fall > steepest) steepest = fall, next = j;
            }
            return next;
        };
        const auto carries = [&](size_t i) { return area[i] >= s.streamArea && !under(i); };
        std::vector<char> fed(ground.count(), 0); // a stream comes in from above
        for (size_t i = 0; i < ground.count(); ++i)
            if (carries(i))
                if (const int j = below(int(i)); j >= 0) fed[size_t(j)] = 1;
        std::vector<std::pair<float, Line>> ways;
        for (size_t i = 0; i < ground.count(); ++i) {
            if (!carries(i) || fed[i]) continue;
            const glm::vec2 head = ground.position(int(i) % n, int(i) / n);
            if (!refused.empty() && !biomes.empty()) {
                const glm::ivec2 c = cellAt(biomes, head);
                if (refused.contains(biomes.at(c.x, c.y))) continue;
            }
            Line way;
            int wet = 0;
            for (int j = int(i); j >= 0 && wet < 4; j = below(j)) {
                way.push_back(ground.position(j % n, j / n));
                wet = under(size_t(j)) ? wet + 1 : 0;
            }
            const float length = lengthOf(way);
            if (length >= s.minLength) ways.emplace_back(length, std::move(way));
        }
        std::stable_sort(ways.begin(), ways.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (auto& [length, way] : ways) {
            const int into = cutAtRiver(way);
            if (lengthOf(way) >= s.minLength) add({.kind = "stream"}, std::move(way), into);
        }
    }
};

// ---- Roads ------------------------------------------------------------------

struct RoadMaker {
    const Recipe& recipe;
    const Grid<float>& ground; // with the sites' level places
    Grid<float> smooth{};      // what a road would be laid on: bumps of a few metres don't count
    Grid<float> water{};       // depth (m), 0 = dry
    Grid<uint8_t> bank{};      // 1 = beside a river: a road crosses it head on rather than run along it
    Grid<float> bends{};       // ground that is slower to cross for no visible reason (1.. times)
    Grid<uint8_t> laid{};      // 1 = a road runs here
    std::vector<Road> roads{};
    std::vector<Route> routes{};

    void begin(const std::vector<River>& rivers)
    {
        smooth = blur(ground, 16.0f);
        water = Grid<float>(ground.side(), ground.extent(), 0.0f);
        bank = Grid<uint8_t>(ground.side(), ground.extent(), 0);
        bends = Grid<float>(ground.side(), ground.extent(), 1.0f);
        const NoiseShape patches{.scale = 260.0f, .octaves = 2, .gain = 0.5f, .warp = 0.0f};
        const uint32_t seed = layerSeed(recipe.seed, "roads");
        if (recipe.roads.wander > 0.0f)
            for (int z = 0; z < bends.side(); ++z)
                for (int x = 0; x < bends.side(); ++x)
                    bends.at(x, z) += 2.5f * recipe.roads.wander * std::clamp(0.4f + fractalNoise(bends.position(x, z), patches, seed, bends.cell()), 0.0f, 1.0f);
        laid = Grid<uint8_t>(ground.side(), ground.extent(), 0);
        if (recipe.seaLevel != kNoSea)
            for (size_t i = 0; i < water.count(); ++i) water[i] = std::max(0.0f, recipe.seaLevel - ground[i]);
        for (const River& r : rivers)
            for (size_t i = 1; i < r.nodes.size(); ++i) {
                const RiverNode &a = r.nodes[i - 1], &b = r.nodes[i];
                // (At least a cell wide, or a way could step over it.)
                near(water, {a.at, b.at}, std::max(0.5f * std::max(a.width, b.width) + 4.0f, water.cell()), [&](int x, int z, float) { water.at(x, z) = std::max(water.at(x, z), std::max(a.depth, b.depth)); });
                near(bank, {a.at, b.at}, 0.5f * std::max(a.width, b.width) + 22.0f, [&](int x, int z, float) { bank.at(x, z) = 1; });
            }
    }

    float cost(glm::ivec2 a, glm::ivec2 b, float metres) const
    {
        const size_t i = ground.index(a.x, a.y), k = ground.index(b.x, b.y), m = ground.index((a.x + b.x) / 2, (a.y + b.y) / 2);
        if (laid[i] && laid[k]) return 0.4f * metres; // an existing road
        const float grade = std::abs(smooth[k] - smooth[i]) / metres / std::tan(glm::radians(recipe.roads.maxGradeDegrees));
        float c = bends[k] + 2.0f * grade * grade;
        if (grade > 1.0f) c += 20.0f + 80.0f * (grade - 1.0f);
        // Along a steep hillside someone has to dig.
        const int x0 = std::max(b.x - 1, 0), x1 = std::min(b.x + 1, ground.side() - 1), z0 = std::max(b.y - 1, 0), z1 = std::min(b.y + 1, ground.side() - 1);
        const float side = glm::length(glm::vec2((smooth.at(x1, b.y) - smooth.at(x0, b.y)) / float(x1 - x0), (smooth.at(b.x, z1) - smooth.at(b.x, z0)) / float(z1 - z0))) / ground.cell();
        c += std::min(12.0f * side * side, 8.0f);
        if (bank[k]) c += 4.0f;
        if (const float depth = std::max({water[i], water[k], water[m]}); depth > 0.0f) c += depth <= recipe.roads.bridgeDepth ? 8.0f : 8.0f + 60.0f * std::min(depth - recipe.roads.bridgeDepth, 3.0f);
        else if (recipe.seaLevel != kNoSea) c += 2.0f * std::clamp(1.0f - (ground[k] - recipe.seaLevel), 0.0f, 1.0f); // soft ground
        return metres * c;
    }

    // Length and steepest stretch, on the ground smoothed along the road as the engine lays it.
    void measure(Route& route, const Line& way) const
    {
        route.found = true;
        route.length = lengthOf(way);
        const Line line = evenly(way, 4.0f);
        std::vector<float> h;
        for (const glm::vec2 p : line) h.push_back(std::max(ground.sample(p), recipe.seaLevel));
        for (int pass = 0; pass < 2; ++pass) {
            std::vector<float> next = h;
            for (size_t i = 0; i < h.size(); ++i) {
                const size_t a = i > 2 ? i - 2 : 0, b = std::min(i + 2, h.size() - 1);
                float sum = 0.0f;
                for (size_t k = a; k <= b; ++k) sum += h[k];
                next[i] = sum / float(b - a + 1);
            }
            h = std::move(next);
        }
        for (size_t i = 6; i < h.size(); ++i) {
            float along = 0.0f;
            for (size_t k = i - 5; k <= i; ++k) along += glm::distance(line[k - 1], line[k]);
            if (const float g = glm::degrees(std::atan(std::abs(h[i] - h[i - 6]) / std::max(along, 1.0f))); g > route.grade) route.grade = g, route.gradeAt = line[i - 3];
        }
    }

    void lay(const RoadPlan& plan, const std::map<std::string, const Site*>& sites)
    {
        const auto place = [&](const RoadStop& stop) { return stop.site.empty() ? stop.at : sites.at(stop.site)->at; };
        for (size_t s = 1; s < plan.through.size(); ++s) {
            const glm::vec2 from = place(plan.through[s - 1]), to = place(plan.through[s]);
            Route route{.road = plan.name, .from = plan.through[s - 1].site, .to = plan.through[s].site};
            const float least = roads.empty() ? 1.0f : 0.4f;
            Line way = cheapestWay(ground, cellAt(ground, from), cellAt(ground, to), least, [&](glm::ivec2 a, glm::ivec2 b, float metres) { return cost(a, b, metres); });
            if (way.size() < 2) {
                routes.push_back(std::move(route));
                continue;
            }
            way.front() = from;
            way.back() = to;
            measure(route, smoothed(way, 8));
            routes.push_back(std::move(route));
            // Only the stretches where no road runs yet are new. They begin and end on the old ones.
            const auto onRoad = [&](size_t i) {
                const glm::ivec2 c = cellAt(laid, way[i]);
                return laid.at(c.x, c.y) != 0;
            };
            std::vector<Line> fresh;
            for (size_t i = 0; i < way.size();) {
                if (onRoad(i)) {
                    ++i;
                    continue;
                }
                size_t end = i;
                while (end + 1 < way.size() && !onRoad(end + 1)) ++end;
                Line piece(way.begin() + std::ptrdiff_t(i), way.begin() + std::ptrdiff_t(end) + 1);
                if (i > 0) piece.insert(piece.begin(), onNearest(way[i - 1]));
                if (end + 1 < way.size()) piece.push_back(onNearest(way[end + 1]));
                // (A short gap between two stretches of road is only a corner cut.)
                if (lengthOf(piece) > 48.0f || i == 0 || end + 1 == way.size()) fresh.push_back(std::move(piece));
                i = end + 1;
            }
            for (Line& piece : fresh) {
                if (piece.size() < 2 || lengthOf(piece) < 8.0f) continue;
                piece = simplified(smoothed(std::move(piece), 10), 1.5f);
                near(laid, piece, 12.0f, [&](int x, int z, float) { laid.at(x, z) = 1; });
                Road road{.key = {.kind = "road", .group = plan.name}, .points = piece};
                road.key.points = std::move(piece);
                roads.push_back(std::move(road));
            }
        }
    }

    glm::vec2 onNearest(glm::vec2 p) const
    {
        float best = kInfinite;
        glm::vec2 at = p;
        for (const Road& r : roads) {
            glm::vec2 q{0.0f};
            if (const float d = distanceTo(r.points, p, &q); d < best) best = d, at = q;
        }
        return at;
    }
};

// Where two stretches cross: how far along a-b (0..1), -1 = they don't.
float crossingOf(glm::vec2 a, glm::vec2 b, glm::vec2 c, glm::vec2 d)
{
    const glm::vec2 r = b - a, s = d - c;
    const float det = r.x * s.y - r.y * s.x;
    if (std::abs(det) < 1e-6f) return -1.0f;
    const float t = ((c.x - a.x) * s.y - (c.y - a.y) * s.x) / det, u = ((c.x - a.x) * r.y - (c.y - a.y) * r.x) / det;
    return t >= 0.0f && t <= 1.0f && u >= 0.0f && u <= 1.0f ? t : -1.0f;
}

void crossWater(Features& f, const Recipe& recipe, const Grid<float>& ground)
{
    for (const Road& road : f.roads) {
        for (River& river : f.rivers) {
            for (size_t i = 1; i < road.points.size(); ++i)
                for (size_t k = 1; k < river.nodes.size(); ++k) {
                    const RiverNode a = river.nodes[k - 1], b = river.nodes[k];
                    const float t = crossingOf(a.at, b.at, road.points[i - 1], road.points[i]);
                    if (t < 0.0f) continue;
                    const float along = glm::distance(a.at, b.at), width = glm::mix(a.width, b.width, t);
                    const glm::vec2 at = glm::mix(a.at, b.at, t);
                    Crossing c{.road = road.key.group, .river = river.key.name, .at = at, .width = width, .depth = glm::mix(a.depth, b.depth, t)};
                    if (recipe.seaLevel != kNoSea) c.depth = std::max(c.depth, recipe.seaLevel - ground.sample(at)); // (a river's mouth in a lake)
                    c.bridge = c.depth > recipe.roads.bridgeDepth;
                    if (!c.bridge && c.depth > recipe.roads.fordDepth) {
                        // A ford: the river spreads out, shallow over the road's width, and is itself again 25 m on.
                        const float flat = 0.5f * recipe.roads.width + 3.0f, usual = c.depth;
                        c.depth = recipe.roads.fordDepth;
                        std::vector<RiverNode> ford;
                        for (const auto& [metres, shallow] : {std::pair{-flat - 25.0f, false}, {-flat, true}, {flat, true}, {flat + 25.0f, false}}) {
                            const float d = t * along + metres;
                            if (d <= 1.0f || d >= along - 1.0f) continue;
                            const glm::vec2 p = glm::mix(a.at, b.at, d / along);
                            ford.push_back({p, ground.sample(p), shallow ? 1.2f * width : glm::mix(a.width, b.width, d / along), shallow ? c.depth : usual});
                        }
                        // (Its own points this close would be deep: they are made shallow too.)
                        for (const size_t own : {k - 1, k})
                            if (glm::distance(river.nodes[own].at, at) < flat + 1.0f) river.nodes[own].depth = c.depth;
                        river.nodes.insert(river.nodes.begin() + std::ptrdiff_t(k), ford.begin(), ford.end());
                        k += ford.size();
                    }
                    f.crossings.push_back(std::move(c));
                }
        }
        // Lakes and the sea.
        if (recipe.seaLevel == kNoSea) continue;
        const Line line = evenly(road.points, 2.0f);
        for (size_t i = 0; i < line.size(); ++i) {
            if (ground.sample(line[i]) >= recipe.seaLevel) continue;
            Crossing c{.road = road.key.group};
            const size_t start = i;
            for (; i < line.size() && ground.sample(line[i]) < recipe.seaLevel; ++i) c.depth = std::max(c.depth, recipe.seaLevel - ground.sample(line[i]));
            c.at = line[(start + i) / 2];
            c.width = 2.0f * float(i - start);
            c.bridge = c.depth > recipe.roads.bridgeDepth;
            if (c.width > 4.0f) f.crossings.push_back(std::move(c));
        }
    }
}

double rounded(float v) { return std::round(double(v) * 100.0) / 100.0; }

Json object(const KnownFeature& key, const char* type, glm::vec3 position = glm::vec3(0.0f))
{
    return {{"pid", key.id}, {"type", type}, {"name", key.name}, {"active", true}, {"position", {rounded(position.x), rounded(position.y), rounded(position.z)}},
            {"rotation", {0, 0, 0, 1}}, {"scale", {1, 1, 1}}};
}

Json component(const char* type, Json fields) { return {{"type", type}, {"enabled", true}, {"fields", std::move(fields)}}; }

Json with(Json fields, const Json& extra)
{
    for (const auto& [name, value] : extra.items()) fields[name] = value;
    return fields;
}

} // namespace

float distanceTo(const std::vector<glm::vec2>& line, glm::vec2 p, glm::vec2* nearest)
{
    float best = kInfinite;
    for (size_t i = line.size() == 1 ? 0 : 1; i < line.size(); ++i) {
        const glm::vec2 a = line[i > 0 ? i - 1 : 0], ab = line[i] - a;
        const float square = glm::dot(ab, ab), t = square > 0.0f ? std::clamp(glm::dot(p - a, ab) / square, 0.0f, 1.0f) : 0.0f;
        if (const float d = glm::distance(p, a + t * ab); d < best) {
            best = d;
            if (nearest) *nearest = a + t * ab;
        }
    }
    return best;
}

FeaturePlan FeaturePlan::parse(const Json& json, const Recipe& recipe)
{
    FeaturePlan plan;
    Settings s(json, "features");
    int format = 0;
    s.whole("version", format, 0, 1000);
    if (format != 1) s.fail("\"version\" should be 1");
    s.find("comment");
    const float half = 0.5f * recipe.size;
    const auto each = [&](const char* list, const char* kind, const auto& read) {
        const Json* items = s.find(list);
        if (!items) return;
        if (!items->is_array()) s.fail(std::string("\"") + list + "\" should be a list");
        std::set<std::string> names;
        for (size_t i = 0; i < items->size(); ++i) {
            const Json& item = (*items)[i];
            std::string where = std::string(kind) + " " + std::to_string(i + 1), name;
            if (item.is_object() && item.contains("name") && item["name"].is_string()) name = item["name"].template get<std::string>();
            if (name.empty()) throw std::runtime_error(where + ": needs a \"name\"");
            where += " (\"" + name + "\")";
            Settings one(item, where);
            if (!names.insert(name).second) one.fail("another one has that name");
            one.find("name");
            read(one, name);
            one.finish();
        }
    };
    const auto inside = [&](const Settings& one, glm::vec2 p) {
        if (std::max(std::abs(p.x), std::abs(p.y)) > half) one.fail(std::format("[{}, {}] is outside the map (which reaches {} m from its middle)", p.x, p.y, half));
        return p;
    };
    each("rivers", "river", [&](Settings& one, const std::string& name) {
        RiverPlan r{.name = name};
        const Json* points = one.find("points");
        if (!points || !points->is_array() || points->size() < 2) one.fail("needs \"points\": two or more, from its source to its mouth");
        for (const Json& p : *points) r.points.push_back(inside(one, one.toPlace(p, "points")));
        plan.rivers.push_back(std::move(r));
    });
    each("sites", "site", [&](Settings& one, const std::string& name) {
        SitePlan site{.name = name, .radius = recipe.sites.radius, .falloff = recipe.sites.falloff};
        const Json* at = one.find("at");
        if (!at) one.fail("needs \"at\": its place [x, z]");
        site.at = inside(one, one.toPlace(*at, "at"));
        one.number("radius", site.radius, 2.0f, 1000.0f);
        one.number("falloff", site.falloff, 0.0f, 1000.0f);
        float height = 0.0f;
        one.number("height", height, -20000.0f, 20000.0f);
        if (one.find("height")) site.height = height;
        plan.sites.push_back(std::move(site));
    });
    each("roads", "road", [&](Settings& one, const std::string& name) {
        RoadPlan road{.name = name};
        const Json* through = one.find("through");
        if (!through || !through->is_array() || through->size() < 2) one.fail("needs \"through\": two or more sites or places [x, z]");
        for (const Json& stop : *through) {
            if (!stop.is_string()) {
                road.through.push_back({.at = inside(one, one.toPlace(stop, "through"))});
                continue;
            }
            const auto site = std::find_if(plan.sites.begin(), plan.sites.end(), [&](const SitePlan& p) { return p.name == stop.get<std::string>(); });
            if (site == plan.sites.end()) one.fail("no site is called \"" + stop.get<std::string>() + "\"");
            road.through.push_back({site->name, site->at});
        }
        plan.roads.push_back(std::move(road));
    });
    s.finish();
    return plan;
}

FeaturePlan FeaturePlan::load(const std::filesystem::path& file, const Recipe& recipe)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("can't read " + file.string());
    try {
        return parse(Json::parse(in), recipe);
    } catch (const std::exception& e) {
        throw std::runtime_error(file.string() + ": " + e.what());
    }
}

Known Known::load(const std::filesystem::path& manifest)
{
    Known known;
    std::ifstream in(manifest, std::ios::binary);
    if (!in) return known;
    try {
        const Json all = Json::parse(in);
        const auto it = all.find("features");
        if (it == all.end()) return known;
        known.last = it->at("last").get<std::map<std::string, int>>();
        for (const Json& j : it->at("list")) {
            KnownFeature f{.kind = j.at("kind"), .group = j.at("group"), .number = j.at("number"), .name = j.at("name"), .id = j.at("id")};
            for (const Json& p : j.at("points")) f.points.push_back({p.at(0).get<float>(), p.at(1).get<float>()});
            known.features.push_back(std::move(f));
        }
    } catch (const Json::exception& e) {
        // Going on without it would give features other ids, and hand edits would lose their object.
        throw std::runtime_error(manifest.string() + ": " + e.what() + " (restore it, or delete it to start over)");
    }
    return known;
}

std::vector<const KnownFeature*> Features::keys() const
{
    std::vector<const KnownFeature*> all;
    for (const River& r : rivers) all.push_back(&r.key);
    for (const Site& s : sites) all.push_back(&s.key);
    for (const Road& r : roads) all.push_back(&r.key);
    return all;
}

void carveValleys(Grid<float>& ground, const FeaturePlan& plan, const Recipe& recipe)
{
    const float reach = recipe.rivers.valley;
    if (reach <= 0.0f) return;
    for (const RiverPlan& river : plan.rivers) {
        const Line line = evenly(river.points, ground.cell());
        // How high the valley floor may be along the river: the ground so far, never rising, always falling a little.
        std::vector<float> floor(line.size());
        for (size_t i = 0; i < line.size(); ++i) floor[i] = i == 0 ? ground.sample(line[i]) : std::min(ground.sample(line[i]), floor[i - 1] - 0.0005f * glm::distance(line[i - 1], line[i]));
        if (recipe.seaLevel != kNoSea) // (a lake is as low as it needs to be)
            for (float& h : floor) h = std::max(h, recipe.seaLevel - 1.0f);
        Grid<float> lowest(ground.side(), ground.extent(), kInfinite);
        for (size_t i = 1; i < line.size(); ++i)
            near(ground, {line[i - 1], line[i]}, reach, [&](int x, int z, float d) {
                const float h = glm::mix(floor[i], ground.at(x, z), glm::smoothstep(0.15f * reach, reach, d));
                lowest.at(x, z) = std::min(lowest.at(x, z), h);
            });
        for (size_t i = 0; i < ground.count(); ++i) ground[i] = std::min(ground[i], lowest[i]);
    }
}

Features makeFeatures(const FeaturePlan& plan, const Recipe& recipe, const Grid<float>& natural, const Grid<float>& area, const Grid<uint8_t>& biomes, const Known& known)
{
    Features f;
    f.last = known.last;
    for (const SitePlan& s : plan.sites) f.sites.push_back(finishSite(s, recipe, natural));
    const Grid<float> ground = graded(natural, f.sites);

    RiverMaker water{recipe, ground, area, fillHollows(ground, recipe.seaLevel, recipe.lakes), Grid<int16_t>(ground.side(), ground.extent(), 0), {}};
    for (const RiverPlan& r : plan.rivers) water.draw(r);
    water.discover(biomes);
    f.rivers = std::move(water.rivers);

    std::map<std::string, const Site*> sites;
    for (const Site& s : f.sites) sites[s.key.name] = &s;
    RoadMaker roads{recipe, ground};
    roads.begin(f.rivers);
    for (const RoadPlan& r : plan.roads) roads.lay(r, sites);
    f.roads = std::move(roads.roads);
    f.routes = std::move(roads.routes);

    std::vector<KnownFeature*> unnamed;
    for (River& r : f.rivers)
        if (r.key.kind == "stream") unnamed.push_back(&r.key);
    for (Road& r : f.roads) unnamed.push_back(&r.key);
    number(unnamed, known, f.last);
    crossWater(f, recipe, ground);

    std::set<uint64_t> ids;
    for (const KnownFeature* key : f.keys())
        if (!ids.insert(key->id).second) throw std::runtime_error("\"" + key->name + "\" gets the same id as another feature: give it another name");
    for (const KnownFeature& old : known.features)
        if (!ids.contains(old.id)) f.gone.push_back(old);
    return f;
}

Json featuresPrefab(const Features& features, const Recipe& recipe)
{
    Json children = Json::array();
    for (const River& r : features.rivers) {
        float width = 0.0f, depth = 0.0f;
        for (const RiverNode& n : r.nodes) width = std::max(width, n.width), depth = std::max(depth, n.depth);
        Json points = Json::array();
        for (const RiverNode& n : r.nodes) points.push_back({rounded(n.at.x), rounded(n.ground), rounded(n.at.y), rounded(n.width / width), rounded(n.depth / depth), 1, 1, 1, 0});
        Json o = object(r.key, "River");
        o["fields"] = with({{"width", rounded(width)}, {"depth", rounded(depth)}}, recipe.rivers.fields);
        // (All the channels a River gives its spline: with fewer, every river would look edited by hand.)
        // (Json::array: one element in plain braces is the element itself with MSVC, a list with GCC.)
        o["components"] = Json::array({component("Spline", {{"closed", false}, {"points", {{"channels", {"depth", "bank", "noise", "speed", "lock"}}, {"points", std::move(points)}}}})});
        children.push_back(std::move(o));
    }
    for (const Site& s : features.sites) {
        Json o = object(s.key, "GameObject", {s.at.x, s.height, s.at.y});
        o["components"] = {component("TerrainStamp", with({{"mode", 0}, {"radius", rounded(s.radius)}, {"falloff", rounded(s.falloff)}, {"biomeRadius", rounded(0.8f * s.radius)}, {"biomeFalloff", rounded(0.4f * s.radius)}}, recipe.sites.fields)),
                           component("FoliageExclusion", {{"radius", rounded(s.radius)}, {"falloff", 6}})};
        children.push_back(std::move(o));
    }
    const float width = recipe.roads.width;
    for (const Road& r : features.roads) {
        Json points = Json::array();
        for (const glm::vec2 p : r.points) points.push_back({rounded(p.x), 0, rounded(p.y), 1});
        Json o = object(r.key, "TerrainSpline");
        o["fields"] = with({{"width", rounded(width)}, {"smoothing", 30}}, recipe.roads.fields);
        o["components"] = {component("Spline", {{"closed", false}, {"points", std::move(points)}}),
                           component("FoliageExclusion", {{"spline", true}, {"width", rounded(width + 7.0f)}, {"foliage", true}, {"grass", false}}),
                           component("FoliageExclusion", {{"spline", true}, {"width", rounded(width + 1.5f)}, {"falloff", 1.5}, {"foliage", false}, {"grass", true}})};
        children.push_back(std::move(o));
    }
    return {{"version", 2},
            {"generated", true},
            {"object",
             {{"type", "GameObject"}, {"name", "World features"}, {"active", true}, {"position", {0, 0, 0}}, {"rotation", {0, 0, 0, 1}}, {"scale", {1, 1, 1}}, {"children", std::move(children)}}}};
}

Json featuresManifest(const Features& features)
{
    Json list = Json::array();
    for (const KnownFeature* key : features.keys()) {
        Json points = Json::array();
        for (const glm::vec2 p : key->points) points.push_back({std::lround(p.x), std::lround(p.y)});
        list.push_back({{"kind", key->kind}, {"group", key->group}, {"number", key->number}, {"name", key->name}, {"id", key->id}, {"points", std::move(points)}});
    }
    return {{"last", features.last}, {"list", std::move(list)}};
}

} // namespace ve::worldgen
