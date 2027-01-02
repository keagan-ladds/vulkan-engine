#include "ve/world/TerrainSpline.hpp"

#include "ve/assets/AssetManager.hpp"
#include "ve/assets/DataAsset.hpp"
#include "ve/assets/MaterialAsset.hpp"
#include "ve/core/Log.hpp"
#include "ve/render/Material.hpp"
#include "ve/render/Mesh.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Reflection.hpp"
#include "ve/scene/Scene.hpp"
#include "ve/scene/SceneSerializer.hpp"
#include "ve/scene/Spline.hpp"
#include "ve/world/Foliage.hpp"

#include <algorithm>
#include <cmath>

namespace ve {

TerrainSpline::TerrainSpline() : GameObject("Road")
{
    runInEditor = true; // the surface follows live edits
}

TerrainSpline::~TerrainSpline() = default;

void TerrainSpline::start()
{
    if (!getComponent<Spline>()) {
        auto& s = addComponent<Spline>();
        s.persistent = persistent;
    }
}

void TerrainSpline::onDestroy()
{
    m_surface = nullptr; // (the component goes with the object)
}

void eraseRoadSurfaceFields(Json& fields)
{
    if (!fields.is_object()) return;
    for (const char* k : {"material", "surfaceWidth", "uvLength", "surfaceLift", "castShadows", "edgeFade", "landTint", "tracks", "trackSpacing", "trackWidth",
                          "trackDepth", "trackEdgeNoise", "trackSeed"})
        fields.erase(k);
}

std::string TerrainSpline::terrainState()
{
    Spline* s = getComponent<Spline>();
    std::string state = std::to_string(s ? s->version() : 0) + (activeInHierarchy() ? "+" : "-");
    if (const TypeInfo* t = TypeRegistry::get().find("TerrainSpline")) {
        Json fields = SceneSerializer::serializeFields(*t, this);
        eraseRoadSurfaceFields(fields); // (they don't re-shape the land)
        state += fields.dump();
    }
    return state;
}

glm::vec4 TerrainSpline::bounds()
{
    Spline* s = getComponent<Spline>();
    if (!s) return glm::vec4(1e30f, 1e30f, -1e30f, -1e30f);
    const auto path = s->path();
    if (path->empty()) return glm::vec4(1e30f, 1e30f, -1e30f, -1e30f);
    const float r = 0.5f * std::max(width, 0.0f) * path->maxWidth() + std::max(falloff, biomeFalloff) + 4.0f;
    return {path->boundsMin().x - r, path->boundsMin().z - r, path->boundsMax().x + r, path->boundsMax().z + r};
}

void TerrainSpline::update(float)
{
    Spline* spline = getComponent<Spline>();
    if (!spline) return;
    const Terrain* terrain = Terrain::find(scene());
    const uint64_t sv = spline->version(), tv = terrain ? terrain->version() : 0;
    // The surface lies on the reshaped ground: rebuilt after the terrain is.
    if (sv != m_splineVersion || tv != m_terrainVersion) m_dirty = true;
    if (!m_dirty) return;
    m_splineVersion = sv;
    m_terrainVersion = tv;
    m_dirty = false;
    buildSurface();
}

std::vector<glm::vec3> TerrainSpline::landTints()
{
    std::vector<glm::vec3> out;
    const float k = std::clamp(landTint, 0.0f, 1.0f);
    const Terrain* terrain = Terrain::find(scene());
    const auto land = terrain ? terrain->data() : nullptr;
    Spline* spline = getComponent<Spline>();
    if (k <= 0.0f || material.empty() || !land || !spline) return out;
    const auto path = spline->path();
    const auto json = DataAssets::get(material);
    if (path->empty() || !json) return out;
    const MaterialAsset m = MaterialAsset::fromJson(*json);
    if (m.vertexColorWeight <= 0.0f) log::warnOnce(name() + ": landTint needs \"vertexColorWeight\": 1 in " + material);
    glm::vec3 own = m.albedo.empty() ? glm::vec3(1.0f) : assets().averageColor(m.albedo);
    if (own.x < 0.0f) own = glm::vec3(1.0f);
    own = glm::max(own * glm::vec3(m.baseColor), glm::vec3(0.01f));
    // The land on the road and on both sides of it, averaged along the road: its patches are not the road's.
    const float beside = 0.5f * (surfaceWidth > 0.0f ? surfaceWidth : width) + 3.0f;
    const int n = int(std::ceil(path->length() / kTintStep)) + 1;
    std::vector<glm::vec3> colors;
    for (int i = 0; i < n; ++i) {
        const SplinePath::Sample s = path->at(std::min(float(i) * kTintStep, path->length()));
        glm::vec2 right(-s.tangent.z, s.tangent.x);
        right = glm::length(right) > 1e-4f ? glm::normalize(right) : glm::vec2(0, 1);
        const glm::vec2 p(s.position.x, s.position.z);
        colors.push_back((land->landColor(p) + land->landColor(p - right * beside) + land->landColor(p + right * beside)) / 3.0f);
    }
    constexpr int kSmooth = 3;
    for (int i = 0; i < n; ++i) {
        glm::vec3 sum(0.0f);
        float total = 0.0f;
        for (int o = -kSmooth; o <= kSmooth; ++o) {
            const float w = float(kSmooth + 1 - std::abs(o));
            sum += colors[size_t(std::clamp(i + o, 0, n - 1))] * w;
            total += w;
        }
        out.push_back(glm::mix(glm::vec3(1.0f), glm::clamp(sum / total / own, glm::vec3(0.2f), glm::vec3(5.0f)), k));
    }
    return out;
}

namespace {
/// landTints() at `d` metres along.
glm::vec3 tintAt(const std::vector<glm::vec3>& tints, float d)
{
    if (tints.empty()) return glm::vec3(1.0f);
    const float at = std::clamp(d / TerrainSpline::kTintStep, 0.0f, float(tints.size() - 1));
    const size_t i = size_t(at);
    return glm::mix(tints[i], tints[std::min(i + 1, tints.size() - 1)], at - float(i));
}
} // namespace

void TerrainSpline::buildSurface()
{
    if (m_surface) m_surface->visible = false; // (until it's rebuilt below)
    Spline* spline = getComponent<Spline>();
    if (material.empty() || !spline) return;
    const auto path = spline->path();
    if (path->empty()) return;
    std::shared_ptr<Material> mat;
    try {
        mat = assets().loadMaterial(material);
    } catch (const std::exception& e) {
        log::warnOnce(name() + ": can't load material '" + material + "': " + e.what());
        return;
    }
    const Terrain* terrain = Terrain::find(scene());
    if (tracks > 0) {
        buildTracks(*path, terrain, std::move(mat));
        return;
    }
    const float w = surfaceWidth > 0.0f ? surfaceWidth : width;
    // Columns across: the surface (u 0..1), plus a band either side where it
    // fades out (vertex alpha 1 -> 0) over the painted ground (Transparent materials).
    const float fade = std::max(edgeFade, 0.0f);
    std::vector<std::pair<float, float>> columns; // (fraction of the half width, alpha); beyond +-1: fade band
    if (fade > 0.0f) columns.push_back({-1.0f, 0.0f});
    for (int c = 0; c <= 4; ++c) columns.push_back({float(c) / 2.0f - 1.0f, 1.0f});
    if (fade > 0.0f) columns.push_back({1.0f, 0.0f});
    const auto cols = uint32_t(columns.size());
    const std::vector<glm::vec3> tints = landTints();
    constexpr float kStep = 1.0f; // rows every metre: follows the terrain's 2 m samples
    MeshData mesh;
    const float len = path->length();
    const int rows = std::max(2, int(std::ceil(len / kStep)) + 1);
    for (int r = 0; r < rows; ++r) {
        const float d = std::min(float(r) * kStep, len);
        const SplinePath::Sample s = path->at(d);
        glm::vec3 dir(s.tangent.x, 0.0f, s.tangent.z);
        dir = glm::length(dir) > 1e-4f ? glm::normalize(dir) : glm::vec3(1, 0, 0);
        const glm::vec3 right(-dir.z, 0.0f, dir.x);
        const float half = 0.5f * w * s.width;
        const glm::vec3 tint = tintAt(tints, d);
        for (uint32_t c = 0; c < cols; ++c) {
            const auto [t, alpha] = columns[c];
            const float a = t * half + (alpha == 0.0f ? (t < 0.0f ? -fade : fade) : 0.0f); // (fade columns: beyond the edge)
            glm::vec3 p = s.position + right * a;
            glm::vec3 n(0, 1, 0);
            if (terrain && terrain->inBounds(p.x, p.z)) {
                p.y = terrain->height(p.x, p.z);
                n = terrain->normal(p.x, p.z);
            } else {
                p.y += heightOffset;
            }
            Vertex v;
            v.position = p + n * surfaceLift;
            v.normal = n;
            v.uv = {(a / std::max(half, 0.01f) + 1.0f) * 0.5f, d / std::max(uvLength, 0.01f)};
            v.tangent = glm::vec4(right, 1.0f);
            v.color = glm::vec4(tint, alpha);
            mesh.vertices.push_back(v);
        }
    }
    for (uint32_t r = 0; r + 1 < uint32_t(rows); ++r)
        for (uint32_t c = 0; c + 1 < cols; ++c) {
            const uint32_t a = r * cols + c, b = a + 1, e = a + cols, f = e + 1;
            mesh.indices.insert(mesh.indices.end(), {a, b, e, b, f, e}); // counter-clockwise seen from above (front faces up)
        }
    setSurface(std::move(mesh), std::move(mat), " surface");
}

void TerrainSpline::setSurface(MeshData mesh, std::shared_ptr<Material> mat, const char* suffix)
{
    // A MeshRenderer of our own (not saved: we rebuild it), so blending
    // materials work (instance groups are opaque only); the mesh is in world
    // space, so into this object's.
    const glm::mat4 toLocal = glm::inverse(transform().worldMatrix());
    const glm::mat3 normalToLocal = glm::transpose(glm::inverse(glm::mat3(toLocal)));
    for (Vertex& v : mesh.vertices) {
        v.position = glm::vec3(toLocal * glm::vec4(v.position, 1.0f));
        v.normal = glm::normalize(normalToLocal * v.normal);
        v.tangent = glm::vec4(glm::normalize(glm::mat3(toLocal) * glm::vec3(v.tangent)), v.tangent.w);
    }
    if (!m_surface) m_surface = &addComponent<MeshRenderer>();
    m_surface->mesh = Mesh::create(renderer(), mesh, {}, name() + suffix);
    m_surface->materials = {std::move(mat)};
    m_surface->castShadows = castShadows;
    m_surface->visible = true;
}

void TerrainSpline::buildTracks(const SplinePath& path, const Terrain* terrain, std::shared_ptr<Material> mat)
{
    // One strip per rut. Across it (a = metres from the rut's centre line):
    // the ground beside it, a raised edge (soil pushed up), the floor. Edges
    // wander in and out with FoliageExclusionShape::laneEdge, as the grass
    // exclusion's do, so grass stops where the mesh does.
    const int lanes = std::min(tracks, 8);
    const float half = std::max(trackWidth, 0.02f) * 0.5f;
    const float lip = std::max(0.06f, 0.3f * trackWidth); // edge to the ground beside
    const float depth = std::max(trackDepth, 0.0f);
    const float noise = std::max(trackEdgeNoise, 0.0f);
    // Columns: fraction of the way from the rut centre to its edge (negative: left),
    // height above the floor (in units of depth), vertex colour (the floor darker: packed, damp).
    struct Column {
        float t;
        bool outer; // beyond the edge by `lip`
        float lift;
        float shade;
    };
    static constexpr Column kColumns[] = {{-1.0f, true, 0.0f, 1.0f}, {-1.0f, false, 1.0f, 1.0f}, {-0.55f, false, 0.15f, 0.82f},
                                          {0.0f, false, 0.0f, 0.78f}, {0.55f, false, 0.15f, 0.82f},  {1.0f, false, 1.0f, 1.0f},
                                          {1.0f, true, 0.0f, 1.0f}};
    constexpr int kCols = int(std::size(kColumns));
    constexpr float kStep = 0.5f; // rows every half metre: the ragged edges need it
    const float len = path.length();
    const int rows = std::max(2, int(std::ceil(len / kStep)) + 1);
    const std::vector<glm::vec3> tints = landTints();
    MeshData mesh;
    for (int lane = 0; lane < lanes; ++lane) {
        const auto first = uint32_t(mesh.vertices.size());
        const float centre = FoliageExclusionShape::laneOffset(lane, lanes, trackSpacing);
        for (int r = 0; r < rows; ++r) {
            const float d = std::min(float(r) * kStep, len);
            const SplinePath::Sample s = path.at(d);
            glm::vec3 dir(s.tangent.x, 0.0f, s.tangent.z);
            dir = glm::length(dir) > 1e-4f ? glm::normalize(dir) : glm::vec3(1, 0, 0);
            const glm::vec3 right(-dir.z, 0.0f, dir.x);
            const glm::vec3 tint = tintAt(tints, d);
            const float left = std::max(half + noise * FoliageExclusionShape::laneEdge(d, 2 * lane, uint32_t(trackSeed)), 0.02f);
            const float rightHalf = std::max(half + noise * FoliageExclusionShape::laneEdge(d, 2 * lane + 1, uint32_t(trackSeed)), 0.02f);
            for (int c = 0; c < kCols; ++c) {
                const Column& col = kColumns[c];
                const float h = col.t < 0.0f ? left : rightHalf;
                const float a = centre + col.t * h + (col.outer ? (col.t < 0.0f ? -lip : lip) : 0.0f);
                glm::vec3 p = s.position + right * a;
                glm::vec3 n(0, 1, 0);
                if (terrain && terrain->inBounds(p.x, p.z)) {
                    p.y = terrain->height(p.x, p.z);
                    n = terrain->normal(p.x, p.z);
                } else {
                    p.y += heightOffset;
                }
                Vertex v;
                v.position = p + n * (surfaceLift + col.lift * depth);
                v.normal = n;
                v.uv = {float(c) / float(kCols - 1), d / std::max(uvLength, 0.01f)};
                v.tangent = glm::vec4(right, 1.0f);
                v.color = glm::vec4(tint * col.shade, col.outer ? 0.0f : 1.0f); // (fades into the ground: Transparent materials)
                mesh.vertices.push_back(v);
            }
        }
        // Normals from the shape (the edges' slopes catch the light), then the triangles.
        auto at = [&](int r, int c) -> Vertex& { return mesh.vertices[first + uint32_t(r * kCols + c)]; };
        for (int r = 0; r < rows; ++r)
            for (int c = 0; c < kCols; ++c) {
                const glm::vec3 along = at(std::min(r + 1, rows - 1), c).position - at(std::max(r - 1, 0), c).position;
                const glm::vec3 across = at(r, std::min(c + 1, kCols - 1)).position - at(r, std::max(c - 1, 0)).position;
                const glm::vec3 n = glm::cross(along, across);
                if (glm::length(n) > 1e-6f) at(r, c).normal = glm::normalize(n.y < 0.0f ? -n : n);
            }
        for (uint32_t r = 0; r + 1 < uint32_t(rows); ++r)
            for (uint32_t c = 0; c + 1 < uint32_t(kCols); ++c) {
                const uint32_t a = first + r * kCols + c, b = a + 1, e = a + kCols, f = e + 1;
                mesh.indices.insert(mesh.indices.end(), {a, b, e, b, f, e});
            }
    }
    setSurface(std::move(mesh), std::move(mat), " tracks");
}

void registerTerrainSplineTypes(TypeRegistry& r)
{
    r.add<TerrainSpline>("TerrainSpline", [](TypeBuilder<TerrainSpline>& t) {
        t.category("World");
        t.about("A road, path or track along a spline. It shapes the terrain, paints a biome and can lay a surface with its own material.");
        t.field("width", &TerrainSpline::width).range(0.0f, 1000.0f).speed(0.05f).unit("m")
            .tooltip("Full width of the road, multiplied by the width of each spline point.");
        t.field("falloff", &TerrainSpline::falloff).range(0.0f, 1000.0f).speed(0.05f).unit("m")
            .tooltip("Distance on each side over which the road blends back into the land.");
        t.field("flatten", &TerrainSpline::flatten).header("Height").label("Flatten ground")
            .tooltip("Shapes the ground to the road's height across its width.");
        t.field("followGround", &TerrainSpline::followGround)
            .tooltip("The road follows the ground under it, smoothed. Off: it follows the height of the spline, for ramps and embankments.");
        t.field("smoothing", &TerrainSpline::smoothing).range(0.0f, 1000.0f).speed(0.5f).label("Smoothing length").unit("m")
            .tooltip("Length over which bumps along the road are evened out. Only with Follow ground.");
        t.field("heightOffset", &TerrainSpline::heightOffset).range(-100.0f, 100.0f).speed(0.01f).unit("m")
            .tooltip("Raises the road above its path. Below 0 sinks it into the ground.");
        t.field("biome", &TerrainSpline::biome).choices(biomeChoices).header("Painted ground")
            .tooltip("Terrain biome painted under the road. Empty paints none.");
        t.field("biomeStrength", &TerrainSpline::biomeStrength).range(0.0f, 1.0f).speed(0.01f).tooltip("How much of the biome is painted, from 0 to 1.");
        t.field("biomeFalloff", &TerrainSpline::biomeFalloff).range(0.0f, 100.0f).speed(0.05f).unit("m")
            .tooltip("Distance beyond the road's width over which the painted biome fades out.");
        t.field("material", &TerrainSpline::material).assets(".material").header("Surface")
            .tooltip("Material of the road's surface. Empty shows only the painted biome.");
        t.field("surfaceWidth", &TerrainSpline::surfaceWidth).range(0.0f, 1000.0f).speed(0.05f).unit("m")
            .tooltip("Width of the surface, multiplied by the width of each spline point. 0 uses the road's width.");
        t.field("uvLength", &TerrainSpline::uvLength).range(0.01f, 1000.0f).speed(0.05f).label("Texture length").unit("m")
            .tooltip("Length of road that one repeat of the texture covers.");
        t.field("landTint", &TerrainSpline::landTint).range(0.0f, 1.0f).speed(0.01f)
            .tooltip("How much the surface takes on the color of the land around it. 0 leaves the material as it is. Needs a material with Vertex color weight 1.");
        t.field("edgeFade", &TerrainSpline::edgeFade).range(0.0f, 20.0f).speed(0.05f).unit("m")
            .tooltip("Distance beyond the width over which the surface fades into the ground. Needs a blending material with Vertex color weight 1.");
        t.field("surfaceLift", &TerrainSpline::surfaceLift).range(0.0f, 1.0f).speed(0.005f).unit("m")
            .tooltip("Height of the surface above the ground. Raise it if the terrain shows through.");
        t.field("castShadows", &TerrainSpline::castShadows).tooltip("The surface casts shadows. Roads rarely need it.");
        t.field("tracks", &TerrainSpline::tracks).range(0.0f, 8.0f).header("Wheel tracks").label("Track count")
            .tooltip("Draws the surface as this many ruts with ground between them: 2 for a dirt road. 0 lays one full surface.");
        t.field("trackSpacing", &TerrainSpline::trackSpacing).range(0.0f, 10.0f).speed(0.01f).unit("m")
            .tooltip("Distance between the middles of neighboring ruts.");
        t.field("trackWidth", &TerrainSpline::trackWidth).range(0.02f, 5.0f).speed(0.01f).unit("m").tooltip("Width of each rut.");
        t.field("trackDepth", &TerrainSpline::trackDepth).range(0.0f, 1.0f).speed(0.005f).unit("m").tooltip("How far the floor of a rut lies below its edges.");
        t.field("trackEdgeNoise", &TerrainSpline::trackEdgeNoise).range(0.0f, 2.0f).speed(0.005f).label("Edge roughness").unit("m")
            .tooltip("How far the edges of the ruts wander in and out. 0 makes them straight.");
        t.field("trackSeed", &TerrainSpline::trackSeed).label("Random seed").tooltip("Change this for a different pattern of the ruts.");
        t.onChanged([](TerrainSpline& s) { s.markDirty(); });
    });
}

} // namespace ve
