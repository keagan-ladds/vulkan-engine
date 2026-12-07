#include "ve/world/WaterSurface.hpp"

#include "ve/core/Log.hpp"
#include "ve/render/Material.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/Spline.hpp"
#include "ve/scene/Transform.hpp"
#include "ve/world/Terrain.hpp"
#include "ve/world/WaterBody.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>

namespace ve {

namespace {

constexpr float kSector = 256.0f; ///< chunk size (m): the terrain's sectors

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

void buildRiver(Chunks& chunks, const TerrainData& td, size_t i, float step, float across, float overlap)
{
    const SplinePath* path = td.riverPath(i);
    const TerrainRiverShape* shape = td.riverShape(i);
    if (!path || path->empty() || !shape) return;
    const uint64_t id = td.riverId(i);
    const float len = path->length();
    const int n = std::max(2, int(std::ceil(len / step)) + 1);
    const float widest = std::max(shape->width, 0.0f) * path->maxWidth() + 2.0f * (overlap + std::max(shape->edgeNoise, 0.0f));
    const int m = std::clamp(int(std::ceil(widest / across)) + 1, 4, 17);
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

    // The cross-sections (world space).
    std::vector<Vertex> sections(size_t(n) * size_t(m));
    for (int k = 0; k < n; ++k) {
        const float d = len * float(k) / float(n - 1);
        const SplinePath::Sample s = path->at(d);
        glm::vec2 dir(s.tangent.x, s.tangent.z);
        dir = glm::length(dir) > 1e-5f ? glm::normalize(dir) : glm::vec2(0.0f, 1.0f);
        const glm::vec2 right(-dir.y, dir.x);
        const float halfL = td.riverHalfWidth(i, d, -1.0f), halfR = td.riverHalfWidth(i, d, 1.0f);
        float offL = halfL + overlap, offR = halfR + overlap;
        // On a bend the inner side's vertices would fold over: keep them
        // inside the bend's radius.
        {
            const float h = std::max(step, 1.0f);
            const glm::vec3 t0 = path->at(std::max(d - h, 0.0f)).tangent, t1 = path->at(std::min(d + h, len)).tangent;
            const glm::vec2 a = glm::normalize(glm::vec2(t0.x, t0.z) + 1e-6f), b = glm::normalize(glm::vec2(t1.x, t1.z) + 1e-6f);
            const float turn = std::acos(std::clamp(glm::dot(a, b), -1.0f, 1.0f));
            const float span = std::min(d + h, len) - std::max(d - h, 0.0f);
            if (turn > 1e-4f && span > 1e-3f) {
                const float radius = 0.9f * span / turn;
                if (glm::dot(b - a, right) > 0.0f) offR = std::min(offR, radius); // turning right: the right is inside
                else offL = std::min(offL, radius);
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
        for (int j = 0; j < m; ++j) {
            const float a = float(j) / float(m - 1);
            const float off = -offL + (offL + offR) * a;
            const float half = off < 0.0f ? halfL : halfR;
            const float u = std::clamp(std::abs(off) / half, 0.0f, 1.0f);
            const glm::vec2 p = glm::vec2(s.position.x, s.position.z) + right * off;
            const glm::vec2 flow = dir * speed * (0.2f + 0.8f * (1.0f - u * u));
            float turb = rapids;
            for (const FoamSpot& f : foam) turb = std::max(turb, 1.0f - glm::length(p - f.p) / f.radius);
            Vertex& v = sections[size_t(k) * size_t(m) + size_t(j)];
            v.position = {p.x, surface, p.y};
            v.normal = {0.0f, 1.0f, 0.0f};
            v.uv = {a, d};
            v.tangent = {flow.x, 0.0f, flow.y, phase};
            v.color = {std::clamp(turb, 0.0f, 1.0f), std::clamp((half - std::abs(off)) / half, 0.0f, 1.0f), 1.0f, fade};
        }
    }

    // Cut into chunks by sector, a strip per sector the river crosses (the
    // section on a border is in both chunks, so they meet exactly).
    std::map<size_t, std::pair<int, uint32_t>> last; // chunk -> (section, its first vertex)
    auto emit = [&](size_t ci, int k) -> uint32_t {
        auto it = last.find(ci);
        if (it != last.end() && it->second.first == k) return it->second.second;
        WaterSurface::ChunkMesh& c = chunks.out[ci];
        const uint32_t base = uint32_t(c.data.vertices.size());
        for (int j = 0; j < m; ++j) {
            Vertex v = sections[size_t(k) * size_t(m) + size_t(j)];
            v.position -= c.origin;
            c.data.vertices.push_back(v);
        }
        last[ci] = {k, base};
        return base;
    };
    for (int k = 0; k + 1 < n; ++k) {
        const glm::vec3 a = sections[size_t(k) * size_t(m) + size_t(m / 2)].position;
        const glm::vec3 b = sections[size_t(k + 1) * size_t(m) + size_t(m / 2)].position;
        const size_t ci = chunks.get(id, chunks.sectorOf(0.5f * glm::vec2(a.x + b.x, a.z + b.z)));
        const uint32_t b0 = emit(ci, k), b1 = emit(ci, k + 1);
        auto& idx = chunks.out[ci].data.indices;
        for (int j = 0; j + 1 < m; ++j) {
            const uint32_t p00 = b0 + uint32_t(j), p01 = p00 + 1, p10 = b1 + uint32_t(j), p11 = p10 + 1;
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
    // overlap); cells with a corner within `overlap` of the water are drawn.
    const float margin = overlap + 24.0f;
    const glm::vec2 lo = glm::vec2(path->boundsMin().x, path->boundsMin().z) - margin;
    const glm::vec2 hi = glm::vec2(path->boundsMax().x, path->boundsMax().z) + margin;
    cell = std::max(cell, std::max(hi.x - lo.x, hi.y - lo.y) / 512.0f); // (huge lakes: coarser until LODs, phase 4)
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
    for (int z = 0; z < h; ++z)
        for (int x = 0; x < w; ++x) {
            const size_t g = size_t(z) * size_t(w + 1) + size_t(x);
            const float s = std::max({shore[g], shore[g + 1], shore[g + size_t(w) + 1], shore[g + size_t(w) + 2]});
            if (s <= -overlap) continue;
            const size_t ci = chunks.get(id, chunks.sectorOf(lo + (glm::vec2(float(x), float(z)) + 0.5f) * cell));
            const uint32_t p00 = vertex(ci, x, z), p10 = vertex(ci, x + 1, z), p01 = vertex(ci, x, z + 1), p11 = vertex(ci, x + 1, z + 1);
            auto& idx = chunks.out[ci].data.indices;
            idx.insert(idx.end(), {p00, p01, p10, p10, p01, p11});
        }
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

std::vector<WaterSurface::ChunkMesh> WaterSurface::buildChunks(const TerrainData& td, float step, float across, float lakeCell, float overlap)
{
    step = std::clamp(step, 0.5f, 32.0f);
    across = std::clamp(across, 0.25f, 64.0f);
    lakeCell = std::clamp(lakeCell, 0.5f, 32.0f);
    overlap = std::max(overlap, 0.0f);
    Chunks chunks{td, {}, {}};
    for (size_t i = 0; i < td.riverCount(); ++i) buildRiver(chunks, td, i, step, across, overlap);
    for (size_t i = 0; i < td.lakeCount(); ++i) buildLake(chunks, td, i, lakeCell, overlap);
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
    if (td && (td != m_data || m_dirty)) rebuild(td);
}

void WaterSurface::updateMaterials()
{
    auto apply = [&](uint64_t id, const WaterLook& look) {
        auto& mat = m_materials[id];
        auto it = m_looks.find(id);
        if (mat && it != m_looks.end() && it->second == look) return;
        factory()(renderer(), look, mat);
        m_looks[id] = look;
    };
    scene().forEachActive<River>([&](River& r) { apply(r.id(), r); });
    scene().forEachActive<Lake>([&](Lake& l) { apply(l.id(), l); });
}

void WaterSurface::clearChunks()
{
    for (uint64_t id : m_chunkObjects)
        if (GameObject* o = scene().findById(id)) o->destroy();
    m_chunkObjects.clear();
    m_info.clear();
}

void WaterSurface::rebuild(const std::shared_ptr<const TerrainData>& td)
{
    m_data = td;
    m_dirty = false;
    ++m_builds;
    clearChunks();
    for (ChunkMesh& c : buildChunks(*td, step, across, lakeCell, overlap)) {
        auto& mat = m_materials[c.body];
        if (!mat) factory()(renderer(), WaterLook{}, mat); // (a body with no object: the default look)
        if (!mat) continue;
        GameObject& o = scene().spawn("Water chunk");
        o.hideInHierarchy = true;
        o.transform().setPosition(c.origin);
        auto mesh = Mesh::create(renderer(), c.data, {}, "water chunk");
        auto& mr = o.addComponent<MeshRenderer>(mesh, mat);
        mr.castShadows = false;
        m_chunkObjects.push_back(o.id());
        m_info.push_back({c.body, c.sector, uint32_t(c.data.vertices.size())});
    }
}

void WaterSurface::onDestroy()
{
    clearChunks();
}

void registerWaterSurfaceTypes(TypeRegistry& r)
{
    r.add<WaterSurface>("WaterSurface", [](TypeBuilder<WaterSurface>& t) {
        t.category("World");
        t.field("step", &WaterSurface::step).range(0.5f, 32.0f).speed(0.05f).tooltip("metres between a river's cross-sections");
        t.field("across", &WaterSurface::across).range(0.25f, 64.0f).speed(0.05f).tooltip("metres between a river's vertices across it");
        t.field("lakeCell", &WaterSurface::lakeCell).range(0.5f, 32.0f).speed(0.05f).tooltip("a lake's grid cell (m)");
        t.field("overlap", &WaterSurface::overlap).range(0.0f, 20.0f).speed(0.05f).tooltip("the surface reaches this far under the banks (m)");
        t.onChanged([](WaterSurface& w) { w.markDirty(); });
    });
}

} // namespace ve
