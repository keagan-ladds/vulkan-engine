#include "ve/world/WaterSurface.hpp"

#include "ve/core/Log.hpp"
#include "ve/render/Material.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/Spline.hpp"
#include "ve/scene/Transform.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/WaterBody.hpp"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <set>

namespace ve {

namespace {

constexpr float kSector = 256.0f; ///< chunk size (m): the terrain's sectors
constexpr float kBendLook = 4.0f; ///< metres either side a bend's radius is measured over (the same at every level)

WaterMaterialFactory& factory()
{
    static WaterMaterialFactory f;
    return f;
}

/// 0..1 from a body id: its flow phase offset (neighbouring rivers don't pulse together).
float phaseOf(uint64_t id)
{
    uint64_t z = id + 0x9e3779b97f4a7c15ull;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    z ^= z >> 31;
    return float(z >> 40) / float(1ull << 24);
}

float smooth01(float a, float b, float x)
{
    const float t = std::clamp((x - a) / std::max(b - a, 1e-6f), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/// Collects chunks by (body, sector).
struct Chunks {
    const TerrainData& td;
    std::vector<WaterSurface::ChunkMesh> out;
    std::map<std::tuple<uint64_t, int, int>, size_t> index;

    glm::ivec2 sectorOf(glm::vec2 p) const { return glm::ivec2(glm::floor((p - td.origin) / kSector)); }
    size_t get(uint64_t body, glm::ivec2 s)
    {
        const auto key = std::make_tuple(body, s.x, s.y);
        if (auto it = index.find(key); it != index.end()) return it->second;
        WaterSurface::ChunkMesh c;
        c.body = body;
        c.sector = s;
        const glm::vec2 o = td.origin + glm::vec2(s) * kSector;
        c.origin = {o.x, 0.0f, o.y};
        out.push_back(std::move(c));
        index.emplace(key, out.size() - 1);
        return out.size() - 1;
    }
};

/// Where foam gathers on a river: where another one joins or leaves it.
struct FoamSpot {
    glm::vec2 p{0.0f};
    float radius = 1.0f;
};

void buildRiver(Chunks& chunks, const TerrainData& td, size_t i, const WaterDetail& det)
{
    const SplinePath* path = td.riverPath(i);
    const TerrainRiverShape* shape = td.riverShape(i);
    if (!path || path->empty() || !shape) return;
    const uint64_t id = td.riverId(i);
    const float len = path->length();
    const float overlap = det.overlap;
    const float widest = std::max(shape->width, 0.0f) * path->maxWidth() + 2.0f * (overlap + std::max(shape->edgeNoise, 0.0f));
    const int m = std::clamp(int(std::ceil(widest / det.across)) + 1, std::clamp(det.minAcross, 2, 17), 17);
    const float phase = phaseOf(id);

    // Fades at the ends: where it flows into other water (or leaves it), the
    // other surface takes over, so this one fades out across it.
    const TerrainData::RiverLinks links = td.riverLinks(i);
    const float ownHalf = 0.5f * std::max(shape->width, 0.0f);
    auto fadeInto = [&](int river, int lake, glm::vec3 at, bool sea) -> float {
        if (river >= 0) {
            if (const SplinePath* pp = td.riverPath(size_t(river)); pp && !pp->empty()) {
                const SplinePath::Closest c = pp->closest(at, 1e4f, true);
                return std::max(td.riverHalfWidth(size_t(river), c.distance, c.side), 1.0f);
            }
        }
        if (lake >= 0 || sea) return std::max(2.0f * ownHalf + overlap, 3.0f);
        return 0.0f;
    };
    const auto& prof = td.riverProfile(i);
    const bool seaMouth = links.mouthRiver < 0 && links.mouthLake < 0 && !prof.empty() && prof.back() <= td.seaLevel() + 0.01f;
    const float mouthFade = fadeInto(links.mouthRiver, links.mouthLake, path->samples().back().position, seaMouth);
    const float sourceFade = fadeInto(links.sourceRiver, links.sourceLake, path->samples().front().position, false);

    // How far p is inside the water at the other end of a link (m; < 0 outside).
    auto insideOf = [&](int river, int lake, glm::vec2 p) -> float {
        if (lake >= 0) {
            const float shore = td.lakeShore(size_t(lake), p);
            return shore < -1e29f ? -100.0f : shore;
        }
        if (river >= 0)
            if (const SplinePath* pp = td.riverPath(size_t(river)); pp && !pp->empty()) {
                const SplinePath::Closest c = pp->closest({p.x, 0.0f, p.y}, 1e4f, true);
                return td.riverHalfWidth(size_t(river), c.distance, c.side) - c.separation;
            }
        return -100.0f; // (the sea: only the fade along the length)
    };
    // Where that applies (from the end, m) and over how far it fades (m).
    const float mouthReach = mouthFade + 2.0f * ownHalf + 2.0f * overlap + 8.0f, sourceReach = sourceFade + 2.0f * ownHalf + 2.0f * overlap + 8.0f;
    const float mouthBlend = std::clamp(2.0f * ownHalf, 2.0f, std::max(mouthFade, 2.0f));
    const float sourceBlend = std::clamp(2.0f * ownHalf, 2.0f, std::max(sourceFade, 2.0f));

    // Foam where other rivers meet this one.
    std::vector<FoamSpot> foam;
    for (size_t j = 0; j < td.riverCount(); ++j) {
        if (j == i) continue;
        const TerrainData::RiverLinks lj = td.riverLinks(j);
        const SplinePath* pj = td.riverPath(j);
        const TerrainRiverShape* sj = td.riverShape(j);
        if (!pj || pj->empty() || !sj) continue;
        const float r = std::max(sj->width, 1.0f) + 4.0f;
        if (lj.mouthRiver == int(i)) foam.push_back({{pj->samples().back().position.x, pj->samples().back().position.z}, r});
        if (lj.sourceRiver == int(i)) foam.push_back({{pj->samples().front().position.x, pj->samples().front().position.z}, 0.6f * r});
    }

    // Runs: the stretches between the centre line's sector crossings (found
    // the same way at every level, so every level's chunks are the same).
    auto sectorAt = [&](float d) {
        const glm::vec3 p = path->at(d).position;
        return chunks.sectorOf({p.x, p.z});
    };
    std::vector<float> cuts{0.0f};
    {
        glm::ivec2 prev = sectorAt(0.0f);
        for (float d = 1.0f;; d += 1.0f) {
            const float dd = std::min(d, len);
            const glm::ivec2 s = sectorAt(dd);
            if (s != prev) {
                float lo = dd - 1.0f, hi = dd; // (bisect to the crossing)
                for (int k = 0; k < 20; ++k) {
                    const float mid = 0.5f * (lo + hi);
                    (sectorAt(mid) == prev ? lo : hi) = mid;
                }
                if (hi - cuts.back() > 1e-3f) cuts.push_back(hi);
                prev = s;
            }
            if (dd >= len) break;
        }
        if (len - cuts.back() > 1e-3f) cuts.push_back(len);
        else cuts.back() = len;
    }
    // Section distances (shared between runs) and each run's first section.
    std::vector<float> ds;
    std::vector<size_t> runStart;
    for (size_t r = 0; r + 1 < cuts.size(); ++r) {
        const float a = cuts[r], b = cuts[r + 1];
        const int count = std::max(1, int(std::ceil((b - a) / det.step)));
        runStart.push_back(ds.empty() ? 0 : ds.size() - 1); // (the previous run's last section)
        if (ds.empty()) ds.push_back(a);
        for (int k = 1; k <= count; ++k) ds.push_back(k == count ? b : a + (b - a) * float(k) / float(count));
    }
    runStart.push_back(ds.size() - 1); // (the last run's last section)
    const size_t n = ds.size();

    // The cross-sections (world space).
    std::vector<Vertex> sections(n * size_t(m));
    for (size_t k = 0; k < n; ++k) {
        const float d = ds[k];
        const SplinePath::Sample s = path->at(d);
        glm::vec2 dir(s.tangent.x, s.tangent.z);
        dir = glm::length(dir) > 1e-5f ? glm::normalize(dir) : glm::vec2(0.0f, 1.0f);
        const glm::vec2 right(-dir.y, dir.x);
        const float halfL = td.riverHalfWidth(i, d, -1.0f), halfR = td.riverHalfWidth(i, d, 1.0f);
        float offL = halfL + overlap, offR = halfR + overlap;
        // On a bend the inner side's vertices would fold over: keep them
        // inside the bend's radius.
        {
            const float d0 = std::max(d - kBendLook, 0.0f), d1 = std::min(d + kBendLook, len);
            const glm::vec3 t0 = path->at(d0).tangent, t1 = path->at(d1).tangent;
            const glm::vec2 a(t0.x, t0.z), b(t1.x, t1.z);
            if (glm::length(a) > 1e-5f && glm::length(b) > 1e-5f && d1 > d0) {
                const glm::vec2 na = glm::normalize(a), nb = glm::normalize(b);
                const float turn = std::acos(std::clamp(glm::dot(na, nb), -1.0f, 1.0f));
                if (turn > 1e-4f) {
                    const float radius = 0.9f * (d1 - d0) / turn;
                    if (glm::dot(nb - na, right) > 0.0f) offR = std::min(offR, radius); // turning right: the right is inside
                    else offL = std::min(offL, radius);
                }
            }
        }
        const float surface = td.riverSurface(i, d);
        const float speed = td.riverSpeed(i, d);
        // Turbulence from the drop over 10 m (a 2 % grade is rapids).
        const float d0 = std::max(d - 5.0f, 0.0f), d1 = std::min(d + 5.0f, len);
        const float grade = d1 > d0 ? (td.riverSurface(i, d0) - td.riverSurface(i, d1)) / (d1 - d0) : 0.0f;
        const float rapids = smooth01(0.012f, 0.045f, grade);
        float fade = 1.0f;
        if (mouthFade > 0.0f) fade = std::min(fade, smooth01(0.0f, mouthFade, len - d));
        if (sourceFade > 0.0f) fade = std::min(fade, smooth01(0.0f, sourceFade, d));
        const bool nearMouth = mouthFade > 0.0f && len - d < mouthReach, nearSource = sourceFade > 0.0f && d < sourceReach;
        for (int j = 0; j < m; ++j) {
            const float a = float(j) / float(m - 1);
            const float off = -offL + (offL + offR) * a;
            const float half = off < 0.0f ? halfL : halfR;
            const float u = std::clamp(std::abs(off) / half, 0.0f, 1.0f);
            const glm::vec2 p = glm::vec2(s.position.x, s.position.z) + right * off;
            const glm::vec2 flow = dir * speed * (0.2f + 0.8f * (1.0f - u * u));
            float turb = rapids;
            for (const FoamSpot& f : foam) turb = std::max(turb, 1.0f - glm::length(p - f.p) / f.radius);
            // Over the other water it ends in (or leaves), fade by how far
            // inside it the vertex is, the ribbon's edges (past its own water
            // line) sooner: the two surfaces meet flat, without a seam.
            float alpha = fade;
            const float pastEdge = std::max(0.0f, std::abs(off) - half);
            if (nearMouth) alpha = std::min(alpha, 1.0f - smooth01(-0.5f, mouthBlend, insideOf(links.mouthRiver, links.mouthLake, p) + 3.0f * pastEdge));
            if (nearSource) alpha = std::min(alpha, 1.0f - smooth01(-0.5f, sourceBlend, insideOf(links.sourceRiver, links.sourceLake, p) + 3.0f * pastEdge));
            Vertex& v = sections[k * size_t(m) + size_t(j)];
            v.position = {p.x, surface, p.y};
            v.normal = {0.0f, 1.0f, 0.0f};
            v.uv = {a, d};
            v.tangent = {flow.x, 0.0f, flow.y, phase};
            v.color = {std::clamp(turb, 0.0f, 1.0f), std::clamp((half - std::abs(off)) / half, 0.0f, 1.0f), 1.0f, alpha};
        }
    }

    // A strip per run, in its sector's chunk (a run's first section is the
    // previous run's last: in both chunks, so they meet exactly).
    for (size_t r = 0; r + 1 < runStart.size(); ++r) {
        const size_t k0 = runStart[r];
        const size_t k1 = runStart[r + 1];
        if (k1 <= k0) continue;
        const size_t ci = chunks.get(id, sectorAt(0.5f * (cuts[r] + cuts[r + 1])));
        WaterSurface::ChunkMesh& c = chunks.out[ci];
        const uint32_t base = uint32_t(c.data.vertices.size());
        for (size_t k = k0; k <= k1; ++k)
            for (int j = 0; j < m; ++j) {
                Vertex v = sections[k * size_t(m) + size_t(j)];
                v.position -= c.origin;
                c.data.vertices.push_back(v);
            }
        auto& idx = c.data.indices;
        for (size_t k = 0; k < k1 - k0; ++k)
            for (int j = 0; j + 1 < m; ++j) {
                const uint32_t p00 = base + uint32_t(k * size_t(m) + size_t(j)), p01 = p00 + 1;
                const uint32_t p10 = p00 + uint32_t(m), p11 = p10 + 1;
                idx.insert(idx.end(), {p00, p10, p01, p01, p10, p11});
            }
    }
}

void buildLake(Chunks& chunks, const TerrainData& td, size_t i, float cell, float overlap)
{
    const SplinePath* path = td.lakePath(i);
    if (!path || path->empty()) return;
    const uint64_t id = td.lakeId(i);
    const float level = td.lakeLevel(i);
    const float phase = phaseOf(id);
    // A grid over the shoreline's bounds (plus room for edge noise and the
    // overlap), aligned to the sectors (256 m is a whole number of cells);
    // cells with a corner within `overlap` of the water are drawn.
    const float margin = overlap + 24.0f;
    glm::vec2 lo = glm::vec2(path->boundsMin().x, path->boundsMin().z) - margin;
    const glm::vec2 hi = glm::vec2(path->boundsMax().x, path->boundsMax().z) + margin;
    cell = std::max(cell, std::max(hi.x - lo.x, hi.y - lo.y) / 512.0f); // (huge lakes: coarser)
    cell = kSector / std::max(1.0f, std::floor(kSector / cell));
    lo = td.origin + glm::floor((lo - td.origin) / cell) * cell;
    const int w = std::max(1, int(std::ceil((hi.x - lo.x) / cell))), h = std::max(1, int(std::ceil((hi.y - lo.y) / cell)));
    std::vector<float> shore(size_t(w + 1) * size_t(h + 1));
    for (int z = 0; z <= h; ++z)
        for (int x = 0; x <= w; ++x) shore[size_t(z) * size_t(w + 1) + size_t(x)] = td.lakeShore(i, lo + glm::vec2(float(x), float(z)) * cell);
    std::map<std::pair<size_t, size_t>, uint32_t> verts; // (chunk, grid point) -> vertex
    auto vertex = [&](size_t ci, int x, int z) -> uint32_t {
        const size_t g = size_t(z) * size_t(w + 1) + size_t(x);
        if (auto it = verts.find({ci, g}); it != verts.end()) return it->second;
        WaterSurface::ChunkMesh& c = chunks.out[ci];
        const glm::vec2 p = lo + glm::vec2(float(x), float(z)) * cell;
        Vertex v;
        v.position = glm::vec3(p.x, level, p.y) - c.origin;
        v.normal = {0.0f, 1.0f, 0.0f};
        v.uv = p;
        v.tangent = {0.0f, 0.0f, 0.0f, phase};
        v.color = {0.0f, std::clamp(shore[g] / 10.0f, 0.0f, 1.0f), 0.0f, 1.0f};
        const uint32_t index = uint32_t(c.data.vertices.size());
        c.data.vertices.push_back(v);
        verts.emplace(std::make_pair(ci, g), index);
        return index;
    };
    // Also every cell the shoreline passes within `reach` of: then a sector
    // has the lake at every level or at none (the cells of a sector cover it
    // whatever their size), even where a coarse cell's corners miss a bulge.
    std::vector<uint8_t> nearShore(size_t(w) * size_t(h), 0);
    const float reach = overlap + 2.0f;
    for (const auto& smp : path->samples()) {
        const glm::vec2 q(smp.position.x, smp.position.z);
        const int x0 = std::max(0, int(std::floor((q.x - reach - lo.x) / cell))), x1 = std::min(w - 1, int(std::floor((q.x + reach - lo.x) / cell)));
        const int z0 = std::max(0, int(std::floor((q.y - reach - lo.y) / cell))), z1 = std::min(h - 1, int(std::floor((q.y + reach - lo.y) / cell)));
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) nearShore[size_t(z) * size_t(w) + size_t(x)] = 1;
    }
    for (int z = 0; z < h; ++z)
        for (int x = 0; x < w; ++x) {
            const size_t g = size_t(z) * size_t(w + 1) + size_t(x);
            const float s = std::max({shore[g], shore[g + 1], shore[g + size_t(w) + 1], shore[g + size_t(w) + 2]});
            if (s <= -overlap && !nearShore[size_t(z) * size_t(w) + size_t(x)]) continue;
            const size_t ci = chunks.get(id, chunks.sectorOf(lo + (glm::vec2(float(x), float(z)) + 0.5f) * cell));
            const uint32_t p00 = vertex(ci, x, z), p10 = vertex(ci, x + 1, z), p01 = vertex(ci, x, z + 1), p11 = vertex(ci, x + 1, z + 1);
            auto& idx = chunks.out[ci].data.indices;
            idx.insert(idx.end(), {p00, p01, p10, p10, p01, p11});
        }
}

/// Horizontal distance from p to a rectangle (x0, z0, x1, z1); 0 inside.
float distanceTo(glm::vec4 r, glm::vec2 p)
{
    const glm::vec2 d = glm::max(glm::max(glm::vec2(r.x, r.y) - p, p - glm::vec2(r.z, r.w)), glm::vec2(0.0f));
    return glm::length(d);
}

} // namespace

WaterSurface::WaterSurface() : GameObject("WaterSurface")
{
    runInEditor = true;
    hideInHierarchy = true;
}

WaterSurface& WaterSurface::ensure(Scene& scene)
{
    if (WaterSurface* w = scene.findFirst<WaterSurface>()) return *w;
    return scene.spawn<WaterSurface>();
}

void WaterSurface::setMaterialFactory(WaterMaterialFactory f)
{
    factory() = std::move(f);
}

WaterDetail WaterSurface::detail(Level level) const
{
    WaterDetail d;
    d.overlap = std::max(overlap, 0.0f);
    switch (level) {
    case Near: d.step = step; d.across = across; d.minAcross = 4; d.lakeCell = lakeCell; break;
    case Mid: d.step = midStep; d.across = 4.0f; d.minAcross = 3; d.lakeCell = midStep; break;
    default: d.step = farStep; d.across = 1e6f; d.minAcross = 2; d.lakeCell = farStep; break;
    }
    return d;
}

std::vector<WaterSurface::ChunkMesh> WaterSurface::buildChunks(const TerrainData& td, const WaterDetail& in)
{
    WaterDetail det = in;
    det.step = std::clamp(det.step, 0.5f, 64.0f);
    det.across = std::max(det.across, 0.25f);
    det.lakeCell = std::clamp(det.lakeCell, 0.5f, 64.0f);
    det.overlap = std::max(det.overlap, 0.0f);
    Chunks chunks{td, {}, {}};
    for (size_t i = 0; i < td.riverCount(); ++i) buildRiver(chunks, td, i, det);
    for (size_t i = 0; i < td.lakeCount(); ++i) buildLake(chunks, td, i, det.lakeCell, det.overlap);
    std::erase_if(chunks.out, [](const ChunkMesh& c) { return c.data.indices.empty(); });
    return std::move(chunks.out);
}

void WaterSurface::update(float)
{
    const Terrain* terrain = Terrain::find(scene());
    if (!terrain) return;
    if (!factory()) {
        if (!m_warned) log::warn("WaterSurface: no water material factory (vfx::registerTypes sets one): rivers and lakes aren't drawn");
        m_warned = true;
        return;
    }
    updateMaterials();
    std::shared_ptr<const TerrainData> td = terrain->data();
    if (td && (td != m_data || m_dirty)) startBuild(td);
    if (m_result && m_job.done() && !m_job.cancelled()) applyBuild();
    updateLevels();
}

void WaterSurface::startBuild(std::shared_ptr<const TerrainData> td)
{
    m_dirty = false;
    m_data = td;
    m_job.cancel();
    auto out = std::make_shared<Built>();
    m_result = out;
    const std::array<WaterDetail, LevelCount> details{detail(Near), detail(Mid), detail(Far)};
    m_job = jobs::submit([td = std::move(td), out, details](const std::atomic<bool>& cancelled) {
        const auto t0 = std::chrono::steady_clock::now();
        for (int l = 0; l < LevelCount; ++l) {
            if (cancelled) return;
            out->levels[size_t(l)] = buildChunks(*td, details[size_t(l)]);
        }
        out->ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
    });
}

void WaterSurface::applyBuild()
{
    m_built = std::move(m_result);
    m_result.reset();
    m_buildMs = m_built->ms;
    m_job = {};
    ++m_builds;
    // Reuse the objects of the chunks that are still there (no frame without water).
    std::map<std::tuple<uint64_t, int, int>, Chunk> next;
    for (int l = 0; l < LevelCount; ++l)
        for (const ChunkMesh& c : m_built->levels[size_t(l)]) {
            Chunk& ch = next[std::make_tuple(c.body, c.sector.x, c.sector.y)];
            ch.body = c.body;
            ch.sector = c.sector;
            ch.rect = {c.origin.x, c.origin.z, c.origin.x + kSector, c.origin.z + kSector};
            ch.data[size_t(l)] = &c;
        }
    for (auto& [key, old] : m_chunks) {
        auto it = next.find(key);
        if (it != next.end()) it->second.object = old.object;
        else if (GameObject* o = scene().findById(old.object)) o->destroy();
    }
    m_chunks = std::move(next);
    for (auto& [key, ch] : m_chunks) {
        if (ch.object && scene().findById(ch.object)) continue;
        GameObject& o = scene().spawn("Water chunk");
        o.hideInHierarchy = true;
        o.setParent(this, false);
        o.transform().setPosition(glm::vec3(ch.rect.x, 0.0f, ch.rect.y));
        auto& mr = o.addComponent<MeshRenderer>();
        mr.castShadows = false;
        mr.visible = false;
        ch.object = o.id();
    }
}

std::shared_ptr<Material> WaterSurface::material(uint64_t body, bool far)
{
    auto& mat = (far ? m_farMaterials : m_materials)[body];
    if (!mat) {
        auto it = m_looks.find(body);
        factory()(renderer(), it != m_looks.end() ? it->second : WaterLook{},
                  WaterMaterialKind{far, farDistance, renderer().settings().waterTessellation}, mat);
    }
    return mat;
}

const WaterLook* WaterSurface::look(uint64_t body) const
{
    const auto it = m_looks.find(body);
    return it != m_looks.end() ? &it->second : nullptr;
}

void WaterSurface::updateMaterials()
{
    const WaterTessellationSettings& tessellation = renderer().settings().waterTessellation;
    const bool farChanged = m_appliedFar != farDistance || !(m_appliedTessellation == tessellation);
    m_appliedFar = farDistance;
    m_appliedTessellation = tessellation;
    auto apply = [&](uint64_t id, const WaterLook& look) {
        auto it = m_looks.find(id);
        if (!farChanged && it != m_looks.end() && it->second == look) return;
        m_looks[id] = look;
        for (bool far : {false, true})
            if (auto& mat = (far ? m_farMaterials : m_materials)[id]; mat)
                factory()(renderer(), look, WaterMaterialKind{far, farDistance, tessellation}, mat);
    };
    scene().forEachActive<River>([&](River& r) { apply(r.id(), r); });
    scene().forEachActive<Lake>([&](Lake& l) { apply(l.id(), l); });
}

void WaterSurface::updateLevels()
{
    if (m_chunks.empty()) return;
    glm::vec2 eye(0.0f);
    if (Camera* cam = scene().mainCamera()) eye = {cam->transform().position().x, cam->transform().position().z};
    const float nearD = std::max(nearDistance, 0.0f), farD = std::max(farDistance, nearD), h = std::max(hysteresis, 0.0f);
    auto levelAt = [&](float d) { return d < nearD ? Near : d < farD ? Mid : Far; };
    for (auto& [key, ch] : m_chunks) {
        const float dist = distanceTo(ch.rect, eye);
        int level = ch.level;
        if (level < 0 || level < levelAt(dist - h) || level > levelAt(dist + h)) level = levelAt(dist);
        // Near meshes only stay uploaded while near.
        if (level != Near && dist > nearD + 2.0f * h) ch.mesh[Near].reset();
        if (level == ch.level) continue;
        ch.level = level;
        GameObject* o = scene().findById(ch.object);
        MeshRenderer* mr = o ? o->getComponent<MeshRenderer>() : nullptr;
        if (!mr) continue;
        const ChunkMesh* data = ch.data[size_t(level)];
        if (!data) {
            mr->visible = false;
            continue;
        }
        auto& mesh = ch.mesh[size_t(level)];
        if (!mesh) mesh = Mesh::create(renderer(), data->data, {}, "water chunk");
        mr->mesh = mesh;
        mr->materials = {material(ch.body, level == Far)};
        mr->visible = mr->materials.front() != nullptr;
    }
}

bool WaterSurface::drawsFullShader() const
{
    for (const auto& [key, ch] : m_chunks)
        if ((ch.level == Near || ch.level == Mid) && ch.data[size_t(ch.level)]) return true;
    return false;
}

std::vector<WaterSurface::ChunkInfo> WaterSurface::chunks() const
{
    std::vector<ChunkInfo> out;
    for (const auto& [key, ch] : m_chunks) {
        ChunkInfo i{ch.body, ch.sector, ch.level, 0};
        if (ch.level >= 0 && ch.data[size_t(ch.level)]) i.vertices = uint32_t(ch.data[size_t(ch.level)]->data.vertices.size());
        else i.level = -1;
        out.push_back(i);
    }
    return out;
}

WaterSurface::Stats WaterSurface::stats() const
{
    Stats s;
    std::set<std::pair<int, int>> sectors;
    std::set<uint64_t> bodies;
    for (const auto& [key, ch] : m_chunks) {
        sectors.insert({ch.sector.x, ch.sector.y});
        bodies.insert(ch.body);
        if (ch.level < 0 || !ch.data[size_t(ch.level)]) continue;
        ++s.chunks[size_t(ch.level)];
        s.triangles[size_t(ch.level)] += uint32_t(ch.data[size_t(ch.level)]->data.indices.size() / 3);
    }
    s.sectors = uint32_t(sectors.size());
    s.bodies = uint32_t(bodies.size());
    s.buildMs = m_buildMs;
    s.solveMs = m_data ? m_data->waterSolveMs() : 0.0f;
    return s;
}

void WaterSurface::drawStats() const
{
    const Stats s = stats();
    ImGui::Text("%u bodies in %u sectors; %s", s.bodies, s.sectors, building() ? "rebuilding..." : "built");
    static const char* kNames[] = {"Near", "Mid", "Far"};
    if (ImGui::BeginTable("##waterlevels", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Level");
        ImGui::TableSetupColumn("Chunks");
        ImGui::TableSetupColumn("Triangles");
        ImGui::TableHeadersRow();
        for (int l = 0; l < LevelCount; ++l) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(kNames[l]);
            ImGui::TableNextColumn();
            ImGui::Text("%u", s.chunks[size_t(l)]);
            ImGui::TableNextColumn();
            ImGui::Text("%u", s.triangles[size_t(l)]);
        }
        ImGui::EndTable();
    }
    ImGui::Text("Profile solve %.2f ms (per terrain snapshot), mesh build %.1f ms (worker), %u builds", s.solveMs, s.buildMs, m_builds);
    ImGui::TextDisabled("Levels: near < %.0f m < mid < %.0f m < far", nearDistance, farDistance);

    // Interaction: the disturbers, then the ripple simulation's settings and
    // (from the effects module) its cascades and cost.
    ImGui::SeparatorText("Ripples and foam");
    ImGui::Text("Disturbers %u, %u in the water, %u splashes, %zu impulses", m_disturberStats.tracked,
                m_disturberStats.inWater, m_disturberStats.splashes, m_impulses.size());
    WaterSimSettings& sim = renderer().settings().waterSim;
    ImGui::Checkbox("Simulate", &sim.enabled);
    ImGui::SameLine();
    ImGui::Checkbox("Foam", &sim.foam);
    ImGui::SliderInt("Cascades", &sim.cascades, 1, 4);
    ImGui::SliderInt("Resolution", &sim.resolution, 64, 1024);
    ImGui::SliderFloat("Inner size (m)", &sim.innerSize, 4.0f, 512.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
    ImGui::SliderFloat("Look ahead", &sim.lookAhead, 0.0f, 0.45f);
    ImGui::SliderInt("Max disturbers", &sim.maxDisturbers, 0, 256);
    if (simulationPanel()) simulationPanel()();
    else ImGui::TextDisabled("No simulation (the effects module's WaterSimPass runs it)");

    ImGui::SeparatorText("Tessellation near the camera");
    WaterTessellationSettings& tess = renderer().settings().waterTessellation;
    if (!renderer().device().features().tessellation) ImGui::TextDisabled("This device has no tessellation shaders: the plain mesh is drawn");
    ImGui::Checkbox("Tessellate", &tess.enabled);
    ImGui::SliderFloat("Edge (pixels)", &tess.edgePixels, 2.0f, 64.0f, "%.0f");
    ImGui::SliderFloat("Finest edge (m)", &tess.minEdge, 0.02f, 1.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
    ImGui::SliderFloat("Distance (m)", &tess.distance, 5.0f, 300.0f, "%.0f");
    ImGui::SliderInt("Max level", &tess.maxLevel, 1, 64);
}

void WaterSurface::clearChunks()
{
    for (auto& [key, ch] : m_chunks)
        if (GameObject* o = scene().findById(ch.object)) o->destroy();
    m_chunks.clear();
}

void WaterSurface::onDestroy()
{
    m_job.cancel();
    clearChunks();
}

void registerWaterSurfaceTypes(TypeRegistry& r)
{
    r.add<WaterSurface>("WaterSurface", [](TypeBuilder<WaterSurface>& t) {
        t.category("World");
        t.about("Draws the surface of every river and lake in the scene. These settings trade detail for speed.");
        t.field("nearDistance", &WaterSurface::nearDistance).range(0.0f, 100000.0f).speed(1.0f).label("Near detail distance").unit("m")
            .tooltip("Water closer than this to the camera is drawn in full detail.");
        t.field("farDistance", &WaterSurface::farDistance).range(0.0f, 100000.0f).speed(1.0f).label("Far detail distance").unit("m")
            .tooltip("Water beyond this distance is drawn with the simplest mesh and shading.");
        t.field("step", &WaterSurface::step).range(0.5f, 64.0f).speed(0.05f).header("Near detail").label("River length step").unit("m")
            .tooltip("Distance between mesh points along a river. Lower follows bends more closely and costs more.");
        t.field("across", &WaterSurface::across).range(0.25f, 64.0f).speed(0.05f).label("River width step").unit("m")
            .tooltip("Distance between mesh points across a river.");
        t.field("lakeCell", &WaterSurface::lakeCell).range(0.5f, 64.0f).speed(0.05f).label("Lake cell size").unit("m")
            .tooltip("Size of the grid cells of a lake.");
        t.field("midStep", &WaterSurface::midStep).range(0.5f, 64.0f).speed(0.05f).header("Mid and far detail").label("Mid step").unit("m")
            .tooltip("Distance between mesh points of rivers and lakes between the near and far distances.");
        t.field("farStep", &WaterSurface::farStep).range(0.5f, 64.0f).speed(0.05f).label("Far step").unit("m")
            .tooltip("Distance between mesh points of rivers and lakes beyond the far distance.");
        t.field("overlap", &WaterSurface::overlap).range(0.0f, 20.0f).speed(0.05f).header("Advanced", true).label("Bank overlap").unit("m")
            .tooltip("How far the surface reaches under the banks. Raise it if gaps show along the shore.");
        t.field("hysteresis", &WaterSurface::hysteresis).range(0.0f, 1000.0f).speed(0.5f).label("Switch margin").unit("m")
            .tooltip("Extra distance before the detail changes, so that it does not flicker back and forth.");
        t.onChanged([](WaterSurface& w) { w.markDirty(); });
    });
}

} // namespace ve
