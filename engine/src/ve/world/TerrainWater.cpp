// Rivers and lakes in a TerrainData snapshot (docs/11-rivers.md): the
// rivers' water surface profiles (solved once per snapshot), carving their
// channels and lake beds into the ground, and the water(x, z) query.
//
// A river's surface is the ground along its centre line (before any water
// carving), smoothed, then made to never rise downstream; locked points pin
// it; a river that ends in another river or a lake ends at that water's
// height, one that leaves one starts at it. The channel is carved below that
// surface (depth x (1 - (s / half)^bankShape) across), and the banks blend
// back into the land over bankFalloff, raised to at least `freeboard` above
// the water where the land beside is lower.

#include "ve/world/Terrain.hpp"
#include "ve/world/Noise.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>

namespace ve {

namespace {

float smoothW(float e0, float e1, float x) { return glm::smoothstep(e0, e1, x); }

/// How far the water mesh reaches past the shoreline (m): water() calls ground
/// below the surface wet out to here (the visible shore is where they meet).
constexpr float kWaterOverlap = 1.5f;

/// Edge noise in -1..1 along a shoreline (one pattern per side of a river).
float edgeNoise(float distance, float scale, float side, int seed)
{
    const float n = noise::fbm(glm::vec2(distance / std::max(scale, 0.5f), side > 0.0f ? 0.37f : 41.73f), 3, uint32_t(seed));
    return std::clamp((n - 0.5f) * 2.6f, -1.0f, 1.0f);
}

bool inBox(const glm::vec4& b, glm::vec2 p) { return p.x >= b.x && p.x <= b.z && p.y >= b.y && p.y <= b.w; }

/// The paint fields' reach beyond the water line (m): how far out a body must still be found.
float paintReach(const TerrainWaterPaint& p)
{
    return std::max({p.biome.empty() ? 0.0f : p.biomeFalloff, p.bankSubBiome.empty() ? 0.0f : p.bankSubBiomeWidth + 2.0f,
                     p.clearFoliage || p.clearGrass ? p.shoreMargin + 1.0f : 0.0f});
}

} // namespace

float TerrainData::profileAt(const std::vector<float>& v, float step, float distance) const
{
    if (v.empty()) return 0.0f;
    const float u = std::max(distance, 0.0f) / std::max(step, 1e-3f);
    const size_t i = std::min(size_t(u), v.size() - 1), j = std::min(i + 1, v.size() - 1);
    return glm::mix(v[i], v[j], u - float(size_t(u)));
}

void TerrainData::buildWater(TerrainOverlays& overlays)
{
    // How long the set-up and the profile solve take (F1 > Water), however it returns.
    struct Timer {
        float& out;
        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        ~Timer() { out = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count(); }
    } timer{m_waterMs};
    m_seaLevel = overlays.seaLevel;
    // ---- Lakes ----
    for (TerrainOverlays::Lake& in : overlays.lakes) {
        if (!in.path || in.path->empty() || !in.path->closed()) continue;
        LakeData l;
        l.l = std::move(in);
        const SplinePath& path = *l.l.path;
        l.bankCh = path.channelIndex("bank");
        l.noiseCh = path.channelIndex("noise");
        float maxBank = 1.0f, maxNoise = 1.0f;
        for (size_t i = 0; i < path.pointCount(); ++i) {
            maxBank = std::max(maxBank, path.pointChannel(i, l.bankCh));
            maxNoise = std::max(maxNoise, path.pointChannel(i, l.noiseCh));
        }
        const TerrainLakeShape& s = l.l.shape;
        const float noiseReach = std::max(s.edgeNoise, 0.0f) * maxNoise;
        l.reach = std::max(std::max(s.bankFalloff, 0.01f) * maxBank, paintReach(s)) + noiseReach + cellSize;
        l.inner = std::max(s.shelf, 1.0f) + noiseReach + cellSize;
        // Winding: with positive signed area (x, z), the inside is on the side
        // SplinePath::Closest::side calls positive (right of travel).
        const auto& smp = path.samples();
        double area = 0.0;
        for (size_t i = 0; i + 1 < smp.size(); ++i)
            area += double(smp[i].position.x) * smp[i + 1].position.z - double(smp[i + 1].position.x) * smp[i].position.z;
        l.winding = area >= 0.0 ? 1.0f : -1.0f;
        const float r = std::max(l.reach, l.inner);
        l.box = {path.boundsMin().x - r, path.boundsMin().z - r, path.boundsMax().x + r, path.boundsMax().z + r};
        // Inside / outside on a coarse grid (scanlines through the polyline).
        l.gridCell = 4.0f;
        l.gridOrigin = {path.boundsMin().x, path.boundsMin().z};
        l.gridW = std::max(1, int(std::ceil((path.boundsMax().x - path.boundsMin().x) / l.gridCell)) + 1);
        l.gridH = std::max(1, int(std::ceil((path.boundsMax().z - path.boundsMin().z) / l.gridCell)) + 1);
        l.inside.assign(size_t(l.gridW) * size_t(l.gridH), 0);
        std::vector<float> xs;
        for (int j = 0; j < l.gridH; ++j) {
            const float z = l.gridOrigin.y + (float(j) + 0.5f) * l.gridCell;
            xs.clear();
            for (size_t i = 0; i + 1 < smp.size(); ++i) {
                const glm::vec3 a = smp[i].position, b = smp[i + 1].position;
                if ((a.z <= z) == (b.z <= z)) continue;
                xs.push_back(a.x + (z - a.z) / (b.z - a.z) * (b.x - a.x));
            }
            std::sort(xs.begin(), xs.end());
            for (size_t k = 0; k + 1 < xs.size(); k += 2) {
                const int i0 = std::max(0, int(std::ceil((xs[k] - l.gridOrigin.x) / l.gridCell - 0.5f)));
                const int i1 = std::min(l.gridW - 1, int(std::floor((xs[k + 1] - l.gridOrigin.x) / l.gridCell - 0.5f)));
                for (int i = i0; i <= i1; ++i) l.inside[size_t(j) * size_t(l.gridW) + size_t(i)] = 1;
            }
        }
        m_lakes.push_back(std::move(l));
    }

    // ---- Rivers ----
    for (TerrainOverlays::River& in : overlays.rivers) {
        if (!in.path || in.path->empty()) continue;
        RiverData r;
        r.r = std::move(in);
        const SplinePath& path = *r.r.path;
        r.depthCh = path.channelIndex("depth");
        r.bankCh = path.channelIndex("bank");
        r.noiseCh = path.channelIndex("noise");
        r.speedCh = path.channelIndex("speed");
        r.lockCh = path.channelIndex("lock");
        float maxBank = 1.0f, maxNoise = 1.0f;
        for (size_t i = 0; i < path.pointCount(); ++i) {
            maxBank = std::max(maxBank, path.pointChannel(i, r.bankCh));
            maxNoise = std::max(maxNoise, path.pointChannel(i, r.noiseCh));
        }
        const TerrainRiverShape& s = r.r.shape;
        r.maxHalf = 0.5f * std::max(s.width, 0.0f) * path.maxWidth() + std::max(s.edgeNoise, 0.0f) * maxNoise;
        r.reach = r.maxHalf + std::max(std::max(s.bankFalloff, 0.01f) * maxBank, paintReach(s)) + cellSize;
        r.box = {path.boundsMin().x - r.reach, path.boundsMin().z - r.reach, path.boundsMax().x + r.reach, path.boundsMax().z + r.reach};
        m_rivers.push_back(std::move(r));
    }
    if (m_rivers.empty()) return;

    // What each river's mouth and source meet: the body it names
    // (River::joinsInto / branchesFrom, set by snapping in the editor), else a
    // lake (inside its shore), or another river (within its wet width). Lakes win.
    auto named = [&](size_t self, uint64_t id, int& lake, int& river) {
        if (id == 0) return false;
        for (size_t k = 0; k < m_lakes.size(); ++k)
            if (m_lakes[k].l.id == id) {
                lake = int(k);
                return true;
            }
        for (size_t k = 0; k < m_rivers.size(); ++k)
            if (k != self && m_rivers[k].r.id == id) {
                river = int(k);
                return true;
            }
        return false; // (gone or inactive: by position)
    };
    auto meets = [&](size_t self, glm::vec3 p, int& lake, int& river) {
        for (size_t k = 0; k < m_lakes.size() && lake < 0; ++k)
            if (inBox(m_lakes[k].box, {p.x, p.z}) && lakeInside(m_lakes[k], {p.x, p.z})) lake = int(k);
        if (lake >= 0) return;
        float best = std::numeric_limits<float>::infinity();
        for (size_t k = 0; k < m_rivers.size(); ++k) {
            if (k == self || !inBox(m_rivers[k].box, {p.x, p.z})) continue;
            const SplinePath::Closest c = m_rivers[k].r.path->closest(p, m_rivers[k].reach, true);
            if (!std::isfinite(c.separation)) continue;
            const float half = 0.5f * m_rivers[k].r.shape.width * c.width + 0.5f * m_rivers[k].r.shape.bankFalloff;
            if (c.separation <= half && c.separation < best) {
                best = c.separation;
                river = int(k);
            }
        }
    };
    for (size_t i = 0; i < m_rivers.size(); ++i) {
        const auto& smp = m_rivers[i].r.path->samples();
        RiverData& r = m_rivers[i];
        if (!named(i, r.r.joinsInto, r.joinsLake, r.joinsRiver)) meets(i, smp.back().position, r.joinsLake, r.joinsRiver);
        if (!named(i, r.r.branchesFrom, r.leavesLake, r.leavesRiver)) meets(i, smp.front().position, r.leavesLake, r.leavesRiver);
    }

    // Solve in dependency order: a river after the rivers it meets (cycles: the
    // edge closing the cycle is ignored).
    std::vector<int> state(m_rivers.size(), 0); // 0 todo, 1 in progress, 2 done
    std::function<void(size_t)> solve = [&](size_t i) {
        if (state[i] != 0) return;
        state[i] = 1;
        RiverData& r = m_rivers[i];
        for (int* dep : {&r.joinsRiver, &r.leavesRiver}) {
            if (*dep < 0) continue;
            if (state[size_t(*dep)] == 1) {
                *dep = -1; // (a cycle)
                continue;
            }
            solve(size_t(*dep));
        }
        solveRiver(r);
        for (int dep : {r.joinsRiver, r.leavesRiver}) // (their level sets this one's, and comes from the ground along them)
            if (dep >= 0 && m_rivers[size_t(dep)].groundHash != 0)
                r.groundHash = terrain_cook::hashBytes(&m_rivers[size_t(dep)].groundHash, sizeof(uint64_t), r.groundHash);
        // The other water's surface at p, and how far p is inside it (m; < 0 outside).
        auto parentAt = [&](glm::vec3 p, int lake, int river, float& surface) -> float {
            if (lake >= 0) {
                surface = m_lakes[size_t(lake)].l.level;
                WaterHit h;
                return lakeHit(m_lakes[size_t(lake)], {p.x, p.z}, h) ? h.shore : -1e30f;
            }
            const RiverData& o = m_rivers[size_t(river)];
            const SplinePath::Closest c = o.r.path->closest(p, o.maxHalf + 50.0f, true);
            if (!std::isfinite(c.separation)) return -1e30f;
            surface = profileAt(o.surface, o.step, c.distance);
            return riverHalfWidth(size_t(river), c.distance, c.side) - c.separation;
        };
        const size_t n = r.surface.size();
        auto pointAt = [&](size_t k) { return r.r.path->at(std::min(float(k) * r.step, r.r.path->length())).position; };
        // Over how many entries a height step to other water is eased (about
        // a 3 % grade, so it shows as rapids rather than a fall), at least 2.
        auto rampLength = [&](float drop) {
            const float metres = std::clamp(drop / 0.03f, 2.0f * r.step, 200.0f);
            return std::max<size_t>(2, size_t(std::ceil(metres / r.step)));
        };
        // Ending in other water: where it enters that water its surface is
        // the other's (the two meet flat), easing down to it before (never
        // below it upstream).
        if ((r.joinsLake >= 0 || r.joinsRiver >= 0) && n >= 2) {
            float level = 0.0f;
            size_t e = n - 1; // the first entry of the run inside the other water, to the mouth
            parentAt(pointAt(n - 1), r.joinsLake, r.joinsRiver, level);
            while (e > 0) {
                float y = 0.0f;
                if (parentAt(pointAt(e - 1), r.joinsLake, r.joinsRiver, y) <= 0.0f) break;
                --e;
            }
            parentAt(pointAt(e), r.joinsLake, r.joinsRiver, level);
            for (size_t k = 0; k < e; ++k) r.surface[k] = std::max(r.surface[k], level);
            if (e > 0) {
                const size_t len = std::min(rampLength(r.surface[e] - level), e);
                const float top = r.surface[e - len];
                for (size_t k = 0; k <= len; ++k) {
                    float& y = r.surface[e - len + k];
                    y = std::min(y, top + (level - top) * float(k) / float(len));
                }
            }
            r.surface[e] = level;
            for (size_t k = e + 1; k < n; ++k) {
                float y = level;
                parentAt(pointAt(k), r.joinsLake, r.joinsRiver, y);
                r.surface[k] = std::min(y, r.surface[k - 1]);
            }
        }
        // Leaving other water: inside it, its surface; easing down from it
        // after (never above it downstream).
        if ((r.leavesLake >= 0 || r.leavesRiver >= 0) && n >= 2) {
            size_t e = 0; // the last entry of the run inside the other water, from the source
            while (e + 1 < n) {
                float y = 0.0f;
                if (parentAt(pointAt(e + 1), r.leavesLake, r.leavesRiver, y) <= 0.0f) break;
                ++e;
            }
            float level = 0.0f;
            parentAt(pointAt(e), r.leavesLake, r.leavesRiver, level);
            for (size_t k = e + 1; k < n; ++k) r.surface[k] = std::min(r.surface[k], level);
            if (e + 1 < n) {
                const size_t len = std::min(rampLength(level - r.surface[e]), n - 1 - e);
                const float bottom = r.surface[e + len];
                for (size_t k = 0; k <= len; ++k) {
                    float& y = r.surface[e + k];
                    y = std::max(y, level + (bottom - level) * float(k) / float(len));
                }
            }
            for (size_t k = e + 1; k-- > 0;) {
                float y = level;
                parentAt(pointAt(k), r.leavesLake, r.leavesRiver, y);
                r.surface[k] = k == e ? level : std::max(y, r.surface[k + 1]);
            }
        }
        // The sea: no river surface below it (a river reaching it ends at it).
        if (m_seaLevel > -1e29f)
            for (float& y : r.surface) y = std::max(y, m_seaLevel);
        // Speed along the centre line: from depth and the slope over ~20 m
        // (a Manning-like rule), unless the river sets one.
        r.speed.assign(n, 0.0f);
        const int span = std::max(1, int(10.0f / r.step));
        for (size_t k = 0; k < n; ++k) {
            const size_t a = size_t(std::max(0, int(k) - span)), b = std::min(n - 1, k + size_t(span));
            const float slope = b > a ? std::max(r.surface[a] - r.surface[b], 0.0f) / (float(b - a) * r.step) : 0.0f;
            const float d = float(k) * r.step;
            const float chSpeed = r.r.path->channel(r.speedCh, d);
            if (r.r.shape.flowSpeed > 0.0f) {
                r.speed[k] = r.r.shape.flowSpeed * chSpeed;
            } else {
                const float depth = std::max(r.r.shape.depth * r.r.path->channel(r.depthCh, d), 0.05f);
                r.speed[k] = chSpeed * std::clamp(28.6f * std::pow(depth * 0.5f, 2.0f / 3.0f) * std::sqrt(std::max(slope, 2e-4f)), 0.1f, 6.0f);
            }
        }
        state[i] = 2;
    };
    for (size_t i = 0; i < m_rivers.size(); ++i) solve(i);
}

void TerrainData::solveRiver(RiverData& r)
{
    const SplinePath& path = *r.r.path;
    const TerrainRiverShape& s = r.r.shape;
    // Samples about kProfileStep apart, the last exactly at the mouth.
    const size_t n = size_t(std::ceil(path.length() / kProfileStep)) + 1;
    r.step = n > 1 ? path.length() / float(n - 1) : kProfileStep;
    // The ground along the centre line (no water carving, no roads).
    std::vector<float> g(n);
    for (size_t i = 0; i < n; ++i) {
        const glm::vec3 q = path.at(std::min(float(i) * r.step, path.length())).position;
        g[i] = baseHeight({q.x, q.z}) + editHeight({q.x, q.z});
        r.groundHash = groundHash({q.x, q.z}, r.groundHash);
    }
    // Smoothed: two passes of a box filter (about a triangle filter `smoothing` m wide).
    const int radius = std::max(0, int(s.smoothing * 0.25f / r.step));
    for (int pass = 0; pass < 2 && radius > 0; ++pass) {
        std::vector<float> out(n);
        for (size_t i = 0; i < n; ++i) {
            float sum = 0.0f;
            int count = 0;
            for (int k = -radius; k <= radius; ++k) {
                const long j = std::clamp(long(i) + k, 0L, long(n) - 1);
                sum += g[size_t(j)];
                ++count;
            }
            out[i] = sum / float(count);
        }
        g = std::move(out);
    }
    for (float& y : g) y += s.surfaceOffset;
    auto downhill = [&] {
        for (size_t i = 1; i < n; ++i) g[i] = std::min(g[i], g[i - 1]);
    };
    downhill();
    // Locked points hold their own height: the water just upstream pools up
    // to it (a weir), downstream falls below it.
    if (r.lockCh >= 0) {
        size_t prev = 0;
        float prevLevel = std::numeric_limits<float>::infinity();
        for (size_t p = 0; p < path.pointCount(); ++p) {
            if (path.pointChannel(p, r.lockCh) < 0.5f) continue;
            const float d = path.pointDistance(p);
            const size_t k = std::min(n - 1, size_t(std::lround(d / r.step)));
            const float level = std::min(path.at(d).position.y, prevLevel); // (never above an upstream lock)
            for (size_t i = prev; i < k; ++i) g[i] = std::max(g[i], level);
            for (size_t i = k + 1; i < n; ++i) g[i] = std::min(g[i], level);
            g[k] = level;
            prev = k + 1;
            prevLevel = level;
        }
        downhill();
    }
    r.surface = std::move(g);
}

bool TerrainData::lakeInside(const LakeData& l, glm::vec2 p) const
{
    const int i = int(std::floor((p.x - l.gridOrigin.x) / l.gridCell)), j = int(std::floor((p.y - l.gridOrigin.y) / l.gridCell));
    if (i < 0 || j < 0 || i >= l.gridW || j >= l.gridH) return false;
    return l.inside[size_t(j) * size_t(l.gridW) + size_t(i)] != 0;
}

bool TerrainData::riverHit(const RiverData& r, glm::vec2 p, WaterHit& hit) const
{
    if (!inBox(r.box, p)) return false;
    const SplinePath& path = *r.r.path;
    const SplinePath::Closest c = path.closest({p.x, 0.0f, p.y}, r.reach, true);
    if (!std::isfinite(c.separation)) return false;
    const TerrainRiverShape& s = r.r.shape;
    const float d = c.distance;
    const float noiseAmp = std::max(s.edgeNoise, 0.0f) * path.channel(r.noiseCh, d);
    const float half = std::max(0.5f * std::max(s.width, 0.0f) * c.width + noiseAmp * edgeNoise(d, s.edgeNoiseScale, c.side, s.edgeSeed), 0.3f);
    const float falloff = std::max(s.bankFalloff * path.channel(r.bankCh, d), 0.01f);
    hit.shore = half - c.separation;
    if (hit.shore <= -std::max(falloff, paintReach(s))) return false;
    hit.surface = profileAt(r.surface, r.step, d);
    const float depth = std::max(s.depth * path.channel(r.depthCh, d), 0.0f);
    const float u = std::clamp(c.separation / half, 0.0f, 1.0f);
    hit.bed = hit.surface - depth * (1.0f - std::pow(u, std::max(s.bankShape, 0.1f)));
    hit.bankFalloff = falloff;
    hit.freeboard = std::max(s.freeboard, 0.0f);
    hit.bankWeight = hit.shore > 0.0f ? 1.0f : 1.0f - smoothW(0.0f, 1.0f, -hit.shore / falloff);
    const glm::vec2 dir(c.tangent.x, c.tangent.z);
    const float len = glm::length(dir);
    if (hit.shore > 0.0f && len > 1e-5f) hit.flow = dir / len * profileAt(r.speed, r.step, d) * (0.2f + 0.8f * (1.0f - u * u));
    hit.carves = true;
    return true;
}

bool TerrainData::lakeHit(const LakeData& l, glm::vec2 p, WaterHit& hit) const
{
    if (!inBox(l.box, p)) return false;
    const SplinePath& path = *l.l.path;
    const TerrainLakeShape& s = l.l.shape;
    const float look = std::max(l.reach, l.inner);
    const SplinePath::Closest c = path.closest({p.x, 0.0f, p.y}, look, true);
    float shore;
    float falloff = std::max(s.bankFalloff, 0.01f);
    if (std::isfinite(c.separation)) {
        const bool inside = c.side * l.winding > 0.0f;
        const float noiseAmp = std::max(s.edgeNoise, 0.0f) * path.channel(l.noiseCh, c.distance);
        shore = (inside ? c.separation : -c.separation) + noiseAmp * edgeNoise(c.distance, s.edgeNoiseScale, 1.0f, s.edgeSeed);
        falloff = std::max(s.bankFalloff * path.channel(l.bankCh, c.distance), 0.01f);
    } else {
        if (!lakeInside(l, p)) return false;
        shore = look; // far inside
    }
    if (shore <= -std::max(falloff, paintReach(s))) return false;
    hit.shore = shore;
    hit.surface = l.l.level;
    float bed = l.l.level - std::max(s.depth, 0.0f) * smoothW(0.0f, std::max(s.shelf, 0.1f), shore);
    if (s.bedNoise != 0.0f) {
        const float n = noise::fbm(p / std::max(s.bedNoiseScale, 0.5f), 3, uint32_t(s.bedSeed)) - 0.5f;
        bed += n * 2.0f * s.bedNoise * smoothW(0.0f, 4.0f, shore);
    }
    hit.bed = bed;
    hit.bankFalloff = falloff;
    hit.freeboard = std::max(s.freeboard, 0.0f);
    hit.bankWeight = shore > 0.0f ? 1.0f : 1.0f - smoothW(0.0f, 1.0f, -shore / falloff);
    hit.flow = glm::vec2(0.0f);
    hit.carves = s.carve;
    return true;
}

float TerrainData::carveWater(glm::vec2 p, float h) const
{
    if (m_rivers.empty() && m_lakes.empty()) return h;
    // Banks first (each blends the land towards the water line plus freeboard),
    // then every channel this point is in cuts down to the lowest bed.
    float channel = std::numeric_limits<float>::infinity();
    auto apply = [&](const WaterHit& w) {
        if (!w.carves) return;
        if (w.shore > 0.0f) {
            channel = std::min(channel, w.bed);
        } else {
            const float t = -w.shore / w.bankFalloff;
            const float top = w.surface + w.freeboard;
            const float target = w.surface + w.freeboard * smoothW(0.0f, 0.25f, t);
            // Where the land is above the water: the bank slopes up into it.
            // Where it's below: a levee, its top `freeboard` above the water
            // for the inner half of the falloff, sloping down to the land outside.
            const float land = h;
            h = glm::mix(target, land, 1.0f - w.bankWeight);
            if (land < top) h = std::max(h, glm::mix(target, land, smoothW(0.5f, 1.0f, t)));
        }
    };
    WaterHit w;
    for (const LakeData& l : m_lakes)
        if (lakeHit(l, p, w = WaterHit{})) apply(w);
    for (const RiverData& r : m_rivers)
        if (riverHit(r, p, w = WaterHit{})) apply(w);
    return std::isfinite(channel) ? std::min(h, channel) : h;
}

float TerrainData::groundBeforeRoads(glm::vec2 p) const
{
    return carveWater(p, baseHeight(p) + editHeight(p));
}

float TerrainData::fordHeight(glm::vec2 p, float ground, float road) const
{
    if (m_rivers.empty() && m_lakes.empty()) return road;
    const auto cross = [&](const WaterHit& w) {
        // 1 in the water, 0 where its bank ends; less on land well above the water (an island, a cutting's edge).
        const float near = w.bankWeight * (1.0f - smoothW(0.5f, 2.0f, ground - w.surface));
        if (near <= 0.0f) return;
        const float low = std::min(road, ground), high = std::max(low, std::min(ground, w.surface));
        road = glm::mix(road, high, near);
    };
    WaterHit w;
    for (const LakeData& l : m_lakes)
        if (lakeHit(l, p, w = WaterHit{})) cross(w);
    for (const RiverData& r : m_rivers)
        if (riverHit(r, p, w = WaterHit{})) cross(w);
    return road;
}

WaterSample TerrainData::water(float x, float z) const
{
    return waterAt({x, z}, height(x, z));
}

WaterSample TerrainData::waterAt(glm::vec2 p, float ground) const
{
    WaterSample out;
    auto consider = [&](const WaterHit& w, uint64_t body) {
        const bool wet = w.surface > ground && w.shore > -kWaterOverlap;
        const float depth = wet ? w.surface - ground : 0.0f;
        // Prefer water over dry, then the deeper water, then the nearer shore.
        const bool better = (wet && !out.wet) || (wet == out.wet && (wet ? depth > out.depth : w.shore > out.shore));
        if (!better) return;
        out.wet = wet;
        out.surface = w.surface;
        out.depth = depth;
        out.flow = w.flow;
        out.shore = w.shore;
        out.body = body;
    };
    WaterHit w;
    for (const LakeData& l : m_lakes)
        if (lakeHit(l, p, w = WaterHit{})) consider(w, l.l.id);
    for (const RiverData& r : m_rivers)
        if (riverHit(r, p, w = WaterHit{})) consider(w, r.r.id);
    if (ground < m_seaLevel && (!out.wet || m_seaLevel - ground > out.depth)) {
        out.wet = true;
        out.surface = m_seaLevel;
        out.depth = m_seaLevel - ground;
        out.flow = glm::vec2(0.0f);
        out.shore = std::max(out.shore, 0.0f);
        out.body = 0;
    }
    return out;
}

float TerrainData::waterSurfaceNear(glm::vec2 p) const
{
    float surface = m_seaLevel;
    WaterHit w;
    for (const LakeData& l : m_lakes)
        if (lakeHit(l, p, w = WaterHit{})) surface = std::max(surface, w.surface);
    for (const RiverData& r : m_rivers)
        if (riverHit(r, p, w = WaterHit{})) surface = std::max(surface, w.surface);
    return surface;
}

void TerrainData::resolveWaterPaint()
{
    auto resolve = [&](const TerrainWaterPaint& paint, int& biome, int& bed, int& sub) {
        biome = paint.biome.empty() ? -1 : biomeIndex(paint.biome);
        bed = paint.bedBiome.empty() ? -1 : biomeIndex(paint.bedBiome);
        sub = paint.bankSubBiome.empty() ? -1 : subBiomeIndex(paint.bankSubBiome);
        m_waterClears = m_waterClears || paint.clearFoliage || paint.clearGrass;
        m_waterSubBiomes = m_waterSubBiomes || sub >= 0;
    };
    for (RiverData& r : m_rivers) resolve(r.r.shape, r.biome, r.bedBiome, r.subBiome);
    for (LakeData& l : m_lakes) resolve(l.l.shape, l.biome, l.bedBiome, l.subBiome);
}

void TerrainData::paintWaterBiomes(glm::vec2 p, float* w, float scale) const
{
    auto paint = [&](const WaterHit& hit, const TerrainWaterPaint& s, int biome, int bed) {
        if (biome > 0) {
            // From the water line (and under the water, unless a bed biome
            // takes over) out to biomeFalloff, fading over its outer half.
            const float out = std::max(s.biomeFalloff, 0.01f);
            const float k = scale * std::clamp(s.biomeStrength, 0.0f, 1.0f) * (1.0f - smoothW(0.5f * out, out, -hit.shore));
            w[size_t(biome)] = std::max(w[size_t(biome)], k);
        }
        if (bed > 0 && hit.shore > 0.0f) {
            const float k = scale * std::clamp(s.bedBiomeStrength, 0.0f, 1.0f) * smoothW(0.0f, 1.0f, hit.shore);
            w[size_t(bed)] = std::max(w[size_t(bed)], k);
        }
    };
    WaterHit hit;
    for (const LakeData& l : m_lakes)
        if ((l.biome > 0 || l.bedBiome > 0) && lakeHit(l, p, hit = WaterHit{})) paint(hit, l.l.shape, l.biome, l.bedBiome);
    for (const RiverData& r : m_rivers)
        if ((r.biome > 0 || r.bedBiome > 0) && riverHit(r, p, hit = WaterHit{})) paint(hit, r.r.shape, r.biome, r.bedBiome);
}

float TerrainData::waterSubBiomeWeight(int index, glm::vec2 p) const
{
    float w = 0.0f;
    auto band = [&](const WaterHit& hit, const TerrainWaterPaint& s) {
        const float half = std::max(s.bankSubBiomeWidth, 0.0f);
        w = std::max(w, 1.0f - smoothW(half, half + 2.0f, std::abs(hit.shore)));
    };
    WaterHit hit;
    for (const LakeData& l : m_lakes)
        if (l.subBiome == index && lakeHit(l, p, hit = WaterHit{})) band(hit, l.l.shape);
    for (const RiverData& r : m_rivers)
        if (r.subBiome == index && riverHit(r, p, hit = WaterHit{})) band(hit, r.r.shape);
    return w;
}

float TerrainData::waterKeep(glm::vec2 p, bool grass) const
{
    float keep = 1.0f;
    auto clear = [&](const WaterHit& hit, const TerrainWaterPaint& s) {
        if (!(grass ? s.clearGrass : s.clearFoliage)) return;
        // Cleared inside the water line + shoreMargin, back over a metre more.
        keep = std::min(keep, smoothW(s.shoreMargin, s.shoreMargin + 1.0f, -hit.shore));
    };
    WaterHit hit;
    for (const LakeData& l : m_lakes)
        if (lakeHit(l, p, hit = WaterHit{})) clear(hit, l.l.shape);
    for (const RiverData& r : m_rivers)
        if (riverHit(r, p, hit = WaterHit{})) clear(hit, r.r.shape);
    return keep;
}

float TerrainData::riverSurface(size_t index, float distance) const
{
    if (index >= m_rivers.size()) return std::numeric_limits<float>::quiet_NaN();
    return profileAt(m_rivers[index].surface, m_rivers[index].step, distance);
}

float TerrainData::riverHalfWidth(size_t index, float distance, float side) const
{
    if (index >= m_rivers.size()) return 0.0f;
    const RiverData& r = m_rivers[index];
    const SplinePath& path = *r.r.path;
    const TerrainRiverShape& s = r.r.shape;
    const float noiseAmp = std::max(s.edgeNoise, 0.0f) * path.channel(r.noiseCh, distance);
    // (as riverHit: the noise pattern of the side the point is on)
    return std::max(0.5f * std::max(s.width, 0.0f) * path.at(distance).width +
                        noiseAmp * edgeNoise(distance, s.edgeNoiseScale, side > 0.0f ? 1.0f : -1.0f, s.edgeSeed),
                    0.3f);
}

float TerrainData::riverSpeed(size_t index, float distance) const
{
    return index < m_rivers.size() ? profileAt(m_rivers[index].speed, m_rivers[index].step, distance) : 0.0f;
}

int TerrainData::riverIndex(uint64_t id) const
{
    for (size_t i = 0; i < m_rivers.size(); ++i)
        if (m_rivers[i].r.id == id) return int(i);
    return -1;
}

TerrainData::RiverLinks TerrainData::riverLinks(size_t index) const
{
    RiverLinks l;
    if (index >= m_rivers.size()) return l;
    const RiverData& r = m_rivers[index];
    l.mouthRiver = r.joinsRiver;
    l.mouthLake = r.joinsLake;
    l.sourceRiver = r.leavesRiver;
    l.sourceLake = r.leavesLake;
    return l;
}

float TerrainData::lakeShore(size_t index, glm::vec2 p) const
{
    WaterHit hit;
    return index < m_lakes.size() && lakeHit(m_lakes[index], p, hit) ? hit.shore : -1e30f;
}

const std::vector<float>& TerrainData::riverProfile(size_t index) const
{
    static const std::vector<float> kNone;
    return index < m_rivers.size() ? m_rivers[index].surface : kNone;
}

} // namespace ve
