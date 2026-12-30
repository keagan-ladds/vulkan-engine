#include "ve/worldgen/Erosion.hpp"

#include "ve/core/Jobs.hpp"
#include "ve/worldgen/Noise.hpp"

#include <glm/gtc/constants.hpp>

#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace ve::worldgen {

namespace {

// The eight neighbours, the straight ones first.
constexpr int kDx[8] = {1, 0, -1, 0, 1, -1, -1, 1};
constexpr int kDz[8] = {0, 1, 0, -1, 1, 1, -1, -1};
constexpr float kSteps[8] = {1.0f, 1.0f, 1.0f, 1.0f, 1.41421356f, 1.41421356f, 1.41421356f, 1.41421356f}; // distance in cells

// A priority queue for keys that never go below the last one taken (a radix
// heap): what a flood rising from the outlets needs, several times faster than
// a binary heap on a million cells.
class RisingQueue {
public:
    void push(uint32_t key, uint32_t cell) { m_buckets[size_t(std::bit_width(key ^ m_last))].push_back({key, cell}); }
    bool pop(uint32_t& key, uint32_t& cell)
    {
        if (m_buckets[0].empty()) {
            size_t b = 1;
            while (b < m_buckets.size() && m_buckets[b].empty()) ++b;
            if (b == m_buckets.size()) return false;
            m_last = std::numeric_limits<uint32_t>::max();
            for (const Entry& e : m_buckets[b]) m_last = std::min(m_last, e.key);
            for (const Entry& e : m_buckets[b]) m_buckets[size_t(std::bit_width(e.key ^ m_last))].push_back(e);
            m_buckets[b].clear();
        }
        key = m_buckets[0].back().key;
        cell = m_buckets[0].back().cell;
        m_buckets[0].pop_back();
        return true;
    }

private:
    struct Entry {
        uint32_t key, cell;
    };
    std::array<std::vector<Entry>, 33> m_buckets;
    uint32_t m_last = 0;
};

// Where water goes. The map is flooded from its outlets inwards, always from
// the lowest shore (priority flood, Barnes and others 2014): cells are reached
// in order of their water level, so everything downstream of a cell comes
// before it. Levels are whole steps of about a micrometre: each is above the
// one it was reached from, so even a lake's surface leads to its outlet.
class Drainage {
public:
    Drainage(const Grid<float>& ground, float seaLevel, bool lakes) : m_side(ground.side()), m_cell(ground.cell())
    {
        const size_t count = ground.count();
        outlet.assign(count, 0);
        sea.assign(count, 0);
        const auto edge = [&](int x, int z) { return x == 0 || z == 0 || x == m_side - 1 || z == m_side - 1; };
        if (lakes)
            for (size_t i = 0; i < count; ++i) outlet[i] = sea[i] = ground[i] < seaLevel;
        std::vector<uint32_t> open;
        for (int z = 0; z < m_side; ++z)
            for (int x = 0; x < m_side; ++x)
                if (edge(x, z)) {
                    outlet[ground.index(x, z)] = 1;
                    if (ground.at(x, z) >= seaLevel) continue;
                    sea[ground.index(x, z)] = 1;
                    open.push_back(uint32_t(ground.index(x, z)));
                }
        // The sea: low ground connected to a low edge.
        while (!open.empty()) {
            const uint32_t i = open.back();
            open.pop_back();
            const int x = int(i) % m_side, z = int(i) / m_side;
            for (int n = 0; n < 4; ++n) {
                const int nx = x + kDx[n], nz = z + kDz[n];
                if (nx < 0 || nz < 0 || nx >= m_side || nz >= m_side) continue;
                const size_t j = ground.index(nx, nz);
                if (outlet[j] || ground[j] >= seaLevel) continue;
                outlet[j] = sea[j] = 1;
                open.push_back(uint32_t(j));
            }
        }
        order.reserve(count);
        level.resize(count);
        weights.resize(count);
    }

    /// Floods `ground`: fills `order` and `level`.
    /// @param minSlope how much water levels rise away from the outlet, at least
    void flood(const Grid<float>& ground, float minSlope)
    {
        float lowest = ground[0], highest = ground[0];
        for (const float h : ground.values()) lowest = std::min(lowest, h), highest = std::max(highest, h);
        m_base = lowest;
        const double steps = std::min(1048576.0, 3.0e9 / (double(highest - lowest) + 1.0 + double(minSlope) * double(m_cell) * double(ground.count()) * 1e-3));
        m_step = 1.0 / steps;
        uint32_t rise[8];
        for (int n = 0; n < 8; ++n) rise[n] = uint32_t(std::max(1.0, std::ceil(double(minSlope) * double(m_cell) * double(kSteps[n]) * steps)));
        const auto key = [&](float h) { return uint32_t(double(h - lowest) * steps); };

        order.clear();
        std::vector<uint8_t> reached(ground.count(), 0);
        RisingQueue queue;
        for (size_t i = 0; i < ground.count(); ++i)
            if (outlet[i]) {
                level[i] = key(ground[i]);
                reached[i] = 1;
                queue.push(level[i], uint32_t(i));
            }
        uint32_t k = 0, i = 0;
        while (queue.pop(k, i)) {
            order.push_back(i);
            const int x = int(i) % m_side, z = int(i) / m_side;
            for (int n = 0; n < 8; ++n) {
                const int nx = x + kDx[n], nz = z + kDz[n];
                if (nx < 0 || nz < 0 || nx >= m_side || nz >= m_side) continue;
                const size_t j = ground.index(nx, nz);
                if (reached[j]) continue;
                reached[j] = 1;
                level[j] = std::max(key(ground[j]), k + rise[n]);
                queue.push(level[j], uint32_t(j));
            }
        }
    }

    /// The water level of a cell (m): its ground, or the surface of the lake over it.
    float waterLevel(size_t i) const { return m_base + float(double(level[i]) * m_step); }

    /// Shares each cell's water among its lower neighbours, the steepest way
    /// most: gently spread on hillsides, gathered in one stream where much
    /// passes (`area`, last known; null = everywhere as on hillsides).
    /// Each step between cells counts as a little steeper or less steep than
    /// it is, always the same one alike: streams wander as over uneven
    /// ground instead of running straight along the grid.
    void route(const Grid<float>* area)
    {
        jobs::parallelFor(size_t(m_side), [&](size_t row) {
            const int z = int(row);
            for (int x = 0; x < m_side; ++x) {
                const size_t i = size_t(z) * size_t(m_side) + size_t(x);
                std::array<float, 8>& w = weights[i];
                w.fill(0.0f);
                if (outlet[i]) continue;
                float steepest = 0.0f;
                for (int n = 0; n < 8; ++n) { // (never outside: the edge cells are outlets)
                    const size_t j = size_t(z + kDz[n]) * size_t(m_side) + size_t(x + kDx[n]);
                    if (level[j] >= level[i]) continue;
                    const uint32_t uneven = (uint32_t(i) * 0x9E3779B1u) ^ (uint32_t(n) * 0x85EBCA77u);
                    w[size_t(n)] = float(level[i] - level[j]) / kSteps[n] * (0.55f + 0.9f * float(((uneven ^ (uneven >> 15)) * 0x2C1B3C6Du) >> 20) / 4096.0f);
                    steepest = std::max(steepest, w[size_t(n)]);
                }
                const bool stream = area && (*area)[i] > 0.02f;
                float sum = 0.0f;
                for (float& s : w) {
                    s /= steepest;
                    s *= s;
                    if (stream) s *= s, s *= s;
                    sum += s;
                }
                for (float& s : w) s /= sum;
            }
        });
    }

    /// Sums the water over the land, from the ridges down: each cell's upstream area (km²).
    void gather(Grid<float>& area) const
    {
        const float own = m_cell * m_cell * 1e-6f;
        std::fill(area.values().begin(), area.values().end(), own);
        for (size_t k = order.size(); k-- > 0;) {
            const uint32_t i = order[k];
            if (outlet[i]) continue;
            for (int n = 0; n < 8; ++n)
                if (const float w = weights[i][size_t(n)]; w > 0.0f) area[neighbour(i, n)] += w * area[i];
        }
    }

    size_t neighbour(size_t i, int n) const { return size_t(ptrdiff_t(i) + kDx[n] + ptrdiff_t(kDz[n]) * m_side); }

    std::vector<uint8_t> outlet;                 // 1 = water leaves here: the map's edge and the sea
    std::vector<uint8_t> sea;                    // 1 = the outlets that are sea
    std::vector<uint32_t> order;                 // cells from the outlets up
    std::vector<uint32_t> level;                 // water level in steps (waterLevel())
    std::vector<std::array<float, 8>> weights;   // share of the water each neighbour gets

private:
    int m_side;
    float m_cell;
    float m_base = 0.0f;
    double m_step = 0.0;
};

// Valley floors: ground beside a stream comes down to little above it, over a width that grows with the stream.
void widenValleys(Grid<float>& ground, const Grid<float>& area, const Drainage& drainage, const StreamPowerSettings& s, const Grid<float>* strength)
{
    if (s.valleyWidth <= 0.0f) return;
    const int n = ground.side();
    const float cell = ground.cell();
    const Grid<float> before = ground;
    const int reach = int(std::ceil(0.5f * s.maxValleyWidth * 1.3f / cell));
    // Streams wide enough to show on this grid, row by row.
    struct Stream {
        int x;
        float half, height;
    };
    std::vector<std::vector<Stream>> rows(static_cast<size_t>(n));
    jobs::parallelFor(size_t(n), [&](size_t z) {
        for (int x = 0; x < n; ++x) {
            const size_t i = z * size_t(n) + size_t(x);
            if (drainage.outlet[i]) continue;
            float width = std::min(s.valleyWidth * std::sqrt(area[i]), s.maxValleyWidth) * (strength ? std::min((*strength)[i], 1.0f) : 1.0f);
            const glm::vec2 p = ground.position(x, int(z));
            width *= 1.0f + 0.6f * gradientNoise(p / 420.0f, s.seed ^ 0x3C6EF372u);
            if (0.5f * width >= cell) rows[z].push_back({x, 0.5f * width, before[i]});
        }
    });
    jobs::parallelFor(size_t(n), [&](size_t row) {
        const int z = int(row);
        for (int sz = std::max(0, z - reach); sz <= std::min(n - 1, z + reach); ++sz)
            for (const Stream& stream : rows[size_t(sz)]) {
                const float dz = float(sz - z) * cell;
                if (std::abs(dz) > stream.half) continue;
                const int across = int(std::sqrt(stream.half * stream.half - dz * dz) / cell);
                for (int x = std::max(0, stream.x - across); x <= std::min(n - 1, stream.x + across); ++x) {
                    const size_t i = row * size_t(n) + size_t(x);
                    if (drainage.outlet[i]) continue;
                    const float dx = float(x - stream.x) * cell, d2 = dx * dx + dz * dz;
                    // A shallow bowl, 2.5 % at its rim.
                    ground[i] = std::min(ground[i], stream.height + 0.0125f * d2 / stream.half);
                }
            }
    });
}

// Soft rounding of crests and hollows (diffusion).
void roundOff(Grid<float>& ground, float amount, const Drainage& drainage)
{
    const int n = ground.side();
    const float cell2 = ground.cell() * ground.cell();
    const int passes = std::max(1, int(std::ceil(amount / (0.2f * cell2))));
    const float share = amount / (cell2 * float(passes));
    Grid<float> next = ground;
    for (int pass = 0; pass < passes; ++pass) {
        jobs::parallelFor(size_t(n - 2), [&](size_t row) {
            const int z = int(row) + 1;
            for (int x = 1; x < n - 1; ++x) {
                const size_t i = ground.index(x, z);
                if (drainage.outlet[i]) continue;
                const float straight = ground[i - 1] + ground[i + 1] + ground[i - size_t(n)] + ground[i + size_t(n)];
                const float diagonal = ground[i - size_t(n) - 1] + ground[i - size_t(n) + 1] + ground[i + size_t(n) - 1] + ground[i + size_t(n) + 1];
                next[i] = ground[i] + share * ((4.0f * straight + diagonal) / 6.0f - 20.0f / 6.0f * ground[i]);
            }
        });
        std::swap(ground.values(), next.values());
    }
}

// The highest a cell may stand when its lower neighbours along x and z are at
// `a` and `b` and the gradient may not exceed `rise` (m per cell). Solving for
// both directions together makes round cones of loose slopes; limiting each
// neighbour by itself would make eight-sided ones.
float coneHeight(float a, float b, float rise)
{
    const float apart = std::abs(a - b); // (huge when only one is known)
    return apart < rise ? 0.5f * (a + b + std::sqrt(2.0f * rise * rise - apart * apart)) : std::min(a, b) + rise;
}

// How high a cell may stand over the neighbours that the flood reached before it.
float highestStanding(const Grid<float>& ground, const Drainage& drainage, size_t i, float rise)
{
    constexpr float kNone = std::numeric_limits<float>::max();
    const auto lower = [&](int n) {
        const size_t j = drainage.neighbour(i, n);
        return drainage.level[j] < drainage.level[i] ? ground[j] : kNone;
    };
    const float a = std::min(lower(0), lower(2)), b = std::min(lower(1), lower(3)), least = std::min(a, b);
    if (least == kNone) { // (only lower diagonally)
        float limit = kNone;
        for (int n = 4; n < 8; ++n)
            if (const float h = lower(n); h != kNone) limit = std::min(limit, h + rise * kSteps[n]);
        return limit;
    }
    return coneHeight(a, b, rise);
}

// The map's rim takes the height of the land just inside it, up to its painted
// height: valleys running along the edge don't leave a wall there.
void followRim(Grid<float>& ground, const Grid<float>& painted, const Drainage& drainage)
{
    const int n = ground.side();
    for (int i = 0; i < n; ++i) {
        const int in = std::clamp(i, 1, n - 2);
        for (const auto& [x, z, ix, iz] : {std::array{i, 0, in, 1}, std::array{i, n - 1, in, n - 2}, std::array{0, i, 1, in}, std::array{n - 1, i, n - 2, in}})
            if (!drainage.sea[ground.index(x, z)]) ground.at(x, z) = std::min(painted.at(x, z), ground.at(ix, iz));
    }
}

// Lowers ground until it is nowhere steeper than `slope` (rise over run, each
// cell's own): no step to one of its eight neighbours, and with `gradient` not
// across a cell either (rounder cones; a little more is cut).
// @param fixed cells left alone (1), or null
void cutSteep(Grid<float>& ground, const Grid<float>& slope, const std::vector<uint8_t>* fixed, bool gradient)
{
    const int n = ground.side();
    const float cell = ground.cell();
    constexpr float kNone = std::numeric_limits<float>::max();
    bool changed = true;
    const auto visit = [&](int x, int z) {
        const size_t i = ground.index(x, z);
        if (fixed && (*fixed)[i]) return;
        const auto h = [&](int k) {
            const int nx = x + kDx[k], nz = z + kDz[k];
            return nx >= 0 && nz >= 0 && nx < n && nz < n ? ground.at(nx, nz) : kNone;
        };
        const float rise = slope[i] * cell;
        float limit = gradient ? coneHeight(std::min(h(0), h(2)), std::min(h(1), h(3)), rise) : kNone;
        for (int k = gradient ? 4 : 0; k < 8; ++k)
            if (const float d = h(k); d != kNone) limit = std::min(limit, d + rise * kSteps[k]);
        if (limit < ground[i] - 1e-4f) ground[i] = limit, changed = true;
    };
    // Sweeps in all four directions carry a limit across the whole map at once: a few rounds are enough.
    for (int round = 0; round < 200 && changed; ++round) {
        changed = false;
        for (int z = 0; z < n; ++z) {
            for (int x = 0; x < n; ++x) visit(x, z);
            for (int x = n - 1; x >= 0; --x) visit(x, z);
        }
        for (int z = n - 1; z >= 0; --z) {
            for (int x = n - 1; x >= 0; --x) visit(x, z);
            for (int x = 0; x < n; ++x) visit(x, z);
        }
    }
}

} // namespace

Grid<float> streamPower(const Grid<float>& target, const StreamPowerSettings& s, const StreamPowerMaps& maps)
{
    const Grid<float>* const strength = maps.strength;
    if (target.side() < 17) throw std::invalid_argument("streamPower needs at least 17 x 17 samples");
    for (const Grid<float>* map : {maps.strength, maps.maxSlopeDegrees})
        if (map && map->side() != target.side()) throw std::invalid_argument("streamPower: a map's size differs from the ground's");
    // Coarse to fine: the main valleys find their way on a 32 m grid, where
    // water crosses the map in few cells, and each finer grid adds the next
    // smaller ones. (Internal: the result is always on the grid it is given.)
    int levels = 0;
    while (levels < 5 && (target.side() - 1) % (2 << levels) == 0 && (target.side() - 1) / (2 << levels) >= 32 &&
           target.cell() * float(2 << levels) <= 32.0f)
        ++levels;

    Grid<float> ground, area;
    for (int l = levels; l >= 0; --l) {
        const int side = (target.side() - 1) / (1 << l) + 1;
        const Grid<float> painted = resample(target, side);
        const Grid<float> k = strength ? resample(*strength, side) : Grid<float>();
        const Grid<float> stand = maps.maxSlopeDegrees ? resample(*maps.maxSlopeDegrees, side) : Grid<float>(side, target.extent(), s.maxSlopeDegrees);
        if (ground.empty()) {
            // (From uneven ground: on a smooth slope all water would run straight down in parallel.)
            const NoiseShape bumps{.scale = 700.0f, .octaves = 4, .gain = 0.7f, .warp = 0.0f};
            ground = painted;
            for (int z = 0; z < side; ++z)
                for (int x = 0; x < side; ++x) ground.at(x, z) += 60.0f * s.rockVariation * fractalNoise(ground.position(x, z), bumps, s.seed ^ 0x2545F491u, ground.cell());
            area = Grid<float>(side, target.extent());
        } else {
            ground = resample(ground, side);
            area = resample(area, side);
        }
        Drainage drainage(painted, s.seaLevel, s.lakes);
        const size_t count = ground.count();
        for (size_t i = 0; i < count; ++i)
            if (drainage.outlet[i]) ground[i] = painted[i];

        // How steep each place may stand, and how easily its rock is cut.
        Grid<float> steepest(side, target.extent()), softness(side, target.extent());
        jobs::parallelFor(size_t(side), [&](size_t z) {
            for (int x = 0; x < side; ++x) {
                const NoiseShape weak{.scale = 480.0f, .octaves = 5, .gain = 1.0f, .warp = 0.0f};
                const float v = fractalNoise(ground.position(x, int(z)), weak, s.seed ^ 0xD3A2646Cu, ground.cell());
                softness.at(x, int(z)) = std::exp2(9.0f * s.rockVariation * v);
                const NoiseShape rock{.scale = 600.0f, .octaves = 4, .gain = 0.65f, .warp = 0.0f};
                // (In proportion: gentle ground varies less, or lone firm spots would stand out of it as steps.)
                const float firm = 1.5f * s.slopeVariation / s.maxSlopeDegrees * fractalNoise(ground.position(x, int(z)), rock, s.seed, 0.0f);
                const float degrees = stand.at(x, int(z)) * (1.0f + std::clamp(firm, -0.5f, 0.5f));
                steepest.at(x, int(z)) = std::tan(glm::radians(std::clamp(degrees, 5.0f, 80.0f)));
            }
        });

        const int steps = l == levels ? 100 : 25;
        const float dt = 0.15f; // (1 = the time in which land rises most of the way back to its painted height)
        const float cell = ground.cell();
        for (int step = 0; step < steps; ++step) {
            followRim(ground, painted, drainage);
            drainage.flood(ground, 1e-5f);
            drainage.route(step == 0 && l == levels ? nullptr : &area);
            drainage.gather(area);
            // Every cell's new height, from the outlets up: each depends only on lower
            // neighbours, already done, so the step is stable however long it is
            // (Braun and Willett 2013, here with water spread over several neighbours).
            for (const uint32_t i : drainage.order) {
                if (drainage.outlet[i]) continue;
                const float a = area[i];
                const float cut = dt * 1000.0f * s.strength * (strength ? k[i] : 1.0f) * softness[i] * std::sqrt(a) * a / (a + s.minValleyArea) / cell;
                const float now = std::max(ground[i], drainage.waterLevel(i)); // (hollows silt up)
                float up = now + dt * painted[i], down = 1.0f + dt;
                if (painted[i] - now > s.maxUplift) up = now + dt * s.maxUplift, down = 1.0f;
                for (int n = 0; n < 8; ++n) {
                    const float w = drainage.weights[i][size_t(n)];
                    if (w <= 0.0f) continue;
                    up += cut * w / kSteps[n] * ground[drainage.neighbour(i, n)];
                    down += cut * w / kSteps[n];
                }
                ground[i] = std::min(up / down, highestStanding(ground, drainage, i, steepest[i] * cell));
            }
            roundOff(ground, dt * s.ridgeRounding * s.ridgeRounding, drainage);
            if (step % 4 == 3 && step + 1 != steps) widenValleys(ground, area, drainage, s, strength ? &k : nullptr);
        }
        if (l > 0) continue;
        // Lateral cutting and rounding leave some steps too steep: settle them.
        followRim(ground, painted, drainage);
        cutSteep(ground, steepest, &drainage.outlet, true);
    }

    return fillHollows(ground, s.seaLevel, s.lakes);
}

Grid<float> drainageArea(const Grid<float>& ground, float seaLevel, bool lakes)
{
    Drainage drainage(ground, seaLevel, lakes);
    Grid<float> area(ground.side(), ground.extent());
    drainage.flood(ground, 1e-5f);
    drainage.route(nullptr);
    drainage.gather(area);
    drainage.route(&area); // (again, now that it is known where streams run)
    drainage.gather(area);
    return area;
}

Grid<float> fillHollows(const Grid<float>& ground, float seaLevel, bool lakes, float minSlope)
{
    Drainage drainage(ground, seaLevel, lakes);
    drainage.flood(ground, minSlope);
    Grid<float> out = ground;
    for (size_t i = 0; i < out.count(); ++i)
        if (!drainage.outlet[i]) out[i] = std::max(out[i], drainage.waterLevel(i));
    return out;
}

Grid<float> thermal(const Grid<float>& ground, const ThermalSettings& settings)
{
    const int n = ground.side();
    const float slope = std::tan(glm::radians(std::clamp(settings.maxSlopeDegrees, 1.0f, 89.0f))), cell = ground.cell();
    // How far a neighbour lies below what the slope allows (0 = not too steep).
    const auto excess = [&](const Grid<float>& g, int x, int z, int k) {
        const int nx = x + kDx[k], nz = z + kDz[k];
        if (nx < 0 || nz < 0 || nx >= n || nz >= n) return 0.0f;
        return std::max(0.0f, g.at(x, z) - g.at(nx, nz) - slope * cell * kSteps[k]);
    };
    Grid<float> now = ground, next = ground;
    Grid<float> gives(n, ground.extent()); // per metre of excess, what a cell sends down (m)
    for (int round = 0; round < settings.rounds; ++round) {
        std::atomic<bool> any{false};
        jobs::parallelFor(size_t(n), [&](size_t row) {
            bool found = false;
            for (int x = 0; x < n; ++x) {
                float sum = 0.0f, most = 0.0f;
                for (int k = 0; k < 8; ++k) {
                    const float e = excess(now, x, int(row), k);
                    sum += e;
                    most = std::max(most, e);
                }
                gives.at(x, int(row)) = sum > 0.0f ? 0.4f * most / sum : 0.0f; // (most: half the excess would level it; less, as neighbours give too)
                found |= sum > 0.0f;
            }
            if (found) any = true;
        });
        if (!any) break;
        jobs::parallelFor(size_t(n), [&](size_t row) {
            const int z = int(row);
            for (int x = 0; x < n; ++x) {
                float h = now.at(x, z);
                for (int k = 0; k < 8; ++k) {
                    if (gives.at(x, z) > 0.0f) h -= gives.at(x, z) * excess(now, x, z, k);
                    const int nx = x + kDx[k], nz = z + kDz[k], back = k < 4 ? (k + 2) % 4 : 4 + (k - 4 + 2) % 4;
                    if (nx >= 0 && nz >= 0 && nx < n && nz < n && gives.at(nx, nz) > 0.0f) h += gives.at(nx, nz) * excess(now, nx, nz, back);
                }
                next.at(x, z) = h;
            }
        });
        std::swap(now.values(), next.values());
    }
    // (By the same rule as the sliding: by the stricter one, ground that has settled would lose some more.)
    cutSteep(now, Grid<float>(n, ground.extent(), slope), nullptr, false);
    return now;
}

float steepestSlope(const Grid<float>& ground)
{
    float steepest = 0.0f;
    for (int z = 0; z < ground.side(); ++z)
        for (int x = 0; x < ground.side(); ++x)
            for (const int k : {0, 1, 4, 5}) { // (the other four are these from the other end)
                const int nx = x + kDx[k], nz = z + kDz[k];
                if (nx < 0 || nx >= ground.side() || nz >= ground.side()) continue;
                steepest = std::max(steepest, std::abs(ground.at(x, z) - ground.at(nx, nz)) / (ground.cell() * kSteps[k]));
            }
    return glm::degrees(std::atan(steepest));
}

} // namespace ve::worldgen
