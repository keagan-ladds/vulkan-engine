#include "ve/world/Grass.hpp"

#include "ve/core/Log.hpp"
#include "ve/render/Material.hpp"
#include "ve/render/Mesh.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/render/Texture.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Scene.hpp"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>

namespace ve {

GrassPass::GrassPass(GrassDesc desc) : RenderPass(desc.name, RenderStage::Opaque, 10), m_desc(std::move(desc))
{
    if (!m_desc.height) throw std::runtime_error("GrassDesc::height is required");
}

GrassPass::~GrassPass()
{
    if (m_registered) renderer().removeShadowCaster(this);
    if (m_cull) renderer().destroyPipeline(m_cull);
    // A bake in flight owns its copy of the callbacks and its output: tell it
    // to stop (at its next row) and forget it, no waiting.
    m_pending.job.cancel();
    m_detailJob.cancel();
}

MeshData GrassDesc::cardMeshCrossed(uint32_t quads, float width)
{
    MeshData md;
    quads = std::max(quads, 1u);
    for (uint32_t q = 0; q < quads; ++q) {
        const float a = float(q) / float(quads) * std::numbers::pi_v<float>;
        const glm::vec3 side = glm::vec3(std::cos(a), 0.0f, std::sin(a)) * (width * 0.5f);
        const glm::vec3 n(-side.z, 0.0f, side.x);
        const auto first = static_cast<uint32_t>(md.vertices.size());
        const glm::vec3 pos[4] = {-side, side, side + glm::vec3(0, 1, 0), -side + glm::vec3(0, 1, 0)};
        const glm::vec2 uv[4] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}}; // image top = card top
        for (int k = 0; k < 4; ++k) {
            Vertex v;
            v.position = pos[k];
            v.normal = glm::normalize(n);
            v.uv = uv[k];
            v.color = glm::vec4(1.0f);
            md.vertices.push_back(v);
        }
        md.indices.insert(md.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    }
    return md;
}

GrassPass::Baked GrassPass::bake(const BakeInput& d, glm::vec2 lo, glm::vec2 size, uint32_t res, uint32_t mres,
                                 const std::atomic<bool>* cancel)
{
    auto cancelled = [&] { return cancel && cancel->load(std::memory_order_relaxed); };
    Baked k;
    k.lo = lo;
    k.size = size;
    k.res = res = std::max(res, 2u);
    k.maskRes = mres = std::max(mres, 1u);

    // The first bake (nothing to cancel it) holds up the main thread: every worker helps. One that follows the camera
    // is a pool job already, and leaves the other workers to the rest of the world.
    // In square blocks, not rows: rows would have every worker ask for the same terrain tile at once, and make it.
    auto forBlocks = [&](uint32_t side, const auto& texel) {
        constexpr uint32_t kBlock = 64;
        const uint32_t blocks = (side + kBlock - 1) / kBlock;
        auto block = [&](size_t i) {
            const uint32_t x0 = uint32_t(i % blocks) * kBlock, z0 = uint32_t(i / blocks) * kBlock;
            for (uint32_t z = z0; z < std::min(z0 + kBlock, side); ++z)
                for (uint32_t x = x0; x < std::min(x0 + kBlock, side); ++x) texel(x, z);
        };
        const size_t count = size_t(blocks) * blocks;
        if (cancel) {
            for (size_t i = 0; i < count && !cancelled(); ++i) block(i);
        } else {
            jobs::parallelFor(count, block);
        }
    };

    // Heights: exact samples (manual bilinear in the shader; R32F isn't always filterable).
    k.heights.resize(size_t(res) * res);
    forBlocks(res, [&](uint32_t x, uint32_t z) {
        k.heights[size_t(z) * res + x] = d.height(lo + size * glm::vec2(float(x), float(z)) / float(res - 1));
    });
    if (cancelled()) return k;
    // Mask: x density, y colour mix, z height scale, w cleared by fine shapes (sampled at texel centres).
    k.mask.resize(size_t(mres) * mres * 4);
    forBlocks(mres, [&](uint32_t x, uint32_t z) {
        const glm::vec2 p = lo + size * (glm::vec2(float(x), float(z)) + 0.5f) / float(mres);
        const glm::vec4 m = d.mask ? glm::clamp(d.mask(p), 0.0f, 1.0f) : glm::vec4(1.0f, 0.5f, 1.0f, 0.0f);
        for (int c = 0; c < 4; ++c) k.mask[(size_t(z) * mres + x) * 4 + c] = uint8_t(std::lround(m[c] * 255.0f));
    });
    if (cancelled()) return k;

    // Ground height range per tile, for frustum culling.
    k.tilesX = std::max(1, int(std::ceil(size.x / d.tileSize - 1e-3f)));
    k.tilesZ = std::max(1, int(std::ceil(size.y / d.tileSize - 1e-3f)));
    k.tileHeights.assign(size_t(k.tilesX) * k.tilesZ, glm::vec2(FLT_MAX, -FLT_MAX));
    // The ground is bilinear between samples, so a tile's extremes are at the
    // samples inside it or on its border: take both (coarse heightmaps may have
    // no sample inside a tile at all).
    auto heightAt = [&](glm::vec2 local) { // local = position - lo
        const glm::vec2 t = glm::clamp(local / size, 0.0f, 1.0f) * float(res - 1);
        const glm::ivec2 i = glm::min(glm::ivec2(glm::floor(t)), glm::ivec2(int(res) - 2));
        const glm::vec2 f = t - glm::vec2(i);
        auto h = [&](int x, int z) { return k.heights[size_t(z) * res + size_t(x)]; };
        return glm::mix(glm::mix(h(i.x, i.y), h(i.x + 1, i.y), f.x), glm::mix(h(i.x, i.y + 1), h(i.x + 1, i.y + 1), f.x), f.y);
    };
    const glm::vec2 cell = size / float(res - 1);
    for (int tz = 0; tz < k.tilesZ; ++tz) {
        for (int tx = 0; tx < k.tilesX; ++tx) {
            const glm::vec2 tlo = glm::vec2(float(tx), float(tz)) * d.tileSize;
            const glm::vec2 thi = glm::min(tlo + d.tileSize, size);
            glm::vec2 range(FLT_MAX, -FLT_MAX);
            auto add = [&](glm::vec2 p) {
                const float h = heightAt(p);
                range = {std::min(range.x, h), std::max(range.y, h)};
            };
            // Border: every sample-grid crossing along the four edges (+ corners).
            for (float x = std::ceil(tlo.x / cell.x) * cell.x; x <= thi.x; x += cell.x) { add({x, tlo.y}); add({x, thi.y}); }
            for (float z = std::ceil(tlo.y / cell.y) * cell.y; z <= thi.y; z += cell.y) { add({tlo.x, z}); add({thi.x, z}); }
            add(tlo); add(thi); add({tlo.x, thi.y}); add({thi.x, tlo.y});
            // Samples inside.
            const int x0 = int(std::ceil(tlo.x / cell.x)), x1 = int(std::floor(thi.x / cell.x));
            const int z0 = int(std::ceil(tlo.y / cell.y)), z1 = int(std::floor(thi.y / cell.y));
            for (int z = std::max(z0, 0); z <= std::min(z1, int(res) - 1); ++z) {
                for (int x = std::max(x0, 0); x <= std::min(x1, int(res) - 1); ++x) {
                    const float h = k.heights[size_t(z) * res + size_t(x)];
                    range = {std::min(range.x, h), std::max(range.y, h)};
                }
            }
            k.tileHeights[size_t(tz) * k.tilesX + tx] = range;
        }
    }
    return k;
}

void GrassPass::apply(Baked&& k)
{
    Renderer& r = renderer();
    m_height = Texture::create2D(r, k.res, k.res, VK_FORMAT_R32_SFLOAT, k.heights.data(), k.heights.size() * sizeof(float),
                                 false, SamplerType::NearestClamp, m_desc.name + " height");
    m_mask = Texture::create2D(r, k.maskRes, k.maskRes, VK_FORMAT_R8G8B8A8_UNORM, k.mask.data(), k.mask.size(), false,
                               SamplerType::LinearClamp, m_desc.name + " mask");
    m_area = std::move(k);
    m_area.heights = {}; // on the GPU now
    m_area.mask = {};
    for (Lod& lod : m_lods) {
        lod.material->setTexture(0, m_height);
        lod.material->setTexture(1, m_mask);
    }
}

glm::vec2 GrassPass::windowFor(glm::vec2 eye) const
{
    // Snapped to the tile grid (tiles seed their clumps from their world
    // position, so re-centring doesn't move a single blade) and kept inside
    // the bounds.
    const GrassDesc& d = m_desc;
    glm::vec2 lo = d.boundsMin + glm::floor((eye - glm::vec2(m_windowSize * 0.5f) - d.boundsMin) / d.tileSize) * d.tileSize;
    const glm::vec2 maxLo = d.boundsMin + glm::floor((d.boundsMax - d.boundsMin - m_windowSize) / d.tileSize) * d.tileSize;
    return glm::clamp(lo, d.boundsMin, glm::max(maxLo, d.boundsMin));
}

void GrassPass::setup(RenderGraph&)
{
    Renderer& r = renderer();
    const GrassDesc& d = m_desc;
    const glm::vec2 size = d.boundsMax - d.boundsMin;
    const uint32_t res = std::max(d.resolution, 2u);

    // Windowed when the window is clearly smaller than the bounds; otherwise one bake of everything.
    m_windowSize = 0.0f;
    if (d.window > 0.0f) {
        const float w = std::ceil(d.window / d.tileSize) * d.tileSize;
        if (w < std::min(size.x, size.y) * 0.75f) m_windowSize = w;
    }
    if (m_windowSize > 0.0f) {
        // Same sample spacing and mask texel size as the whole-bounds textures would have.
        const glm::vec2 spacing = size / float(res - 1);
        const glm::vec2 texel = size / float(std::max(d.maskResolution, 1u));
        glm::vec2 eye = (d.boundsMin + d.boundsMax) * 0.5f;
        if (const Camera* cam = r.frameData().scene ? r.frameData().scene->mainCamera() : nullptr) {
            const glm::vec3 p = cam->transform().position();
            eye = {p.x, p.z};
        }
        apply(bake(bakeInput(), windowFor(eye), glm::vec2(m_windowSize), uint32_t(std::lround(m_windowSize / spacing.x)) + 1,
                   uint32_t(std::lround(m_windowSize / texel.x))));
    } else {
        apply(bake(bakeInput(), d.boundsMin, size, res, d.maskResolution));
        m_desc.height = nullptr; // baked for good: release the callbacks and what they captured
        m_desc.mask = nullptr;
    }

    // LOD chain (or the single legacy LOD). The meshes move out of the desc:
    // once uploaded, the CPU copies are freed.
    std::vector<GrassLod> lods = std::move(m_desc.lods);
    m_desc.lods.clear();
    if (lods.empty()) lods.push_back({std::move(m_desc.cardMesh), d.cardTexture, FLT_MAX, d.fragmentShader});
    m_desc.cardMesh = {};
    m_lods.clear();
    m_variants.clear();
    float prev = 0.0f;
    for (size_t i = 0; i < lods.size(); ++i) {
        const GrassLod& src = lods[i];
        if (i == 0 || src.variant != lods[i - 1].variant) { // the next variant's nearest level
            m_variants.push_back({i, 0});
            prev = 0.0f;
        }
        ++m_variants.back().count;
        Lod lod;
        lod.cards = !src.mesh.vertices.empty();
        lod.minDistance = prev;
        lod.maxDistance = i + 1 == lods.size() || lods[i + 1].variant != src.variant ? FLT_MAX : std::max(src.maxDistance, prev);
        prev = lod.maxDistance;
        // Culling bounds: generous, for the wind, the slope a mesh follows and grown-out far blades.
        if (lod.cards) {
            float far2 = 0.0f;
            for (const Vertex& v : src.mesh.vertices) far2 = std::max(far2, glm::dot(v.position, v.position));
            lod.reach = std::sqrt(far2) * 1.3f;
            lod.reachExtra = 0.15f;
        } else {
            lod.reach = 1.3f + std::abs(d.bladeCurve);
            lod.reachExtra = 0.15f + d.clumpRadius + d.bladeWidth * 6.5f;
        }
        lod.mesh = Mesh::create(r, lod.cards ? src.mesh : bladeClump(), {}, d.name + " clump LOD" + std::to_string(i));
        ShaderDesc sd;
        sd.name = d.name;
        sd.vertex = d.vertexShader;
        sd.fragment = !src.fragmentShader.empty() ? src.fragmentShader : lod.cards ? "grass_card.frag" : "grass_field.frag";
        sd.cull = CullMode::None;
        sd.castShadows = d.castShadows;
        sd.rayTracing = RayTracedSurface::None; // generated in the vertex shader: cascades only
        sd.shadowVertex = "grass_shadow.vert";
        sd.shadowFragment = lod.cards ? "grass_card_shadow.frag" : ""; // blades: depth only
        // Programs with a light-visibility variant (the built-in ones, a game's own with the marker) go through the
        // depth pre-pass: the others are lit in full for every blade that touches a pixel.
        if (sd.vertex == "grass_field.vert") {
            if (r.hasShader(sd.fragment + ".lv")) sd.depthFragment = "grass_prepass.frag";
            else log::warn("{}: {} has no \"// @ve-light-visibility\" marker, so the field is lit without the depth pre-pass (slow)", d.name, sd.fragment);
        }
        // Share shaders between LODs that use the same programs.
        for (const Lod& other : m_lods)
            if (other.cards == lod.cards && other.shader->desc().fragment == sd.fragment) lod.shader = other.shader;
        if (!lod.shader) lod.shader = r.createShader(sd);
        lod.material = r.createMaterial(lod.shader);
        lod.material->setTexture(0, m_height);
        lod.material->setTexture(1, m_mask);
        if (src.texture) lod.material->setTexture(2, src.texture);
        lod.texture = src.texture;
        m_lods.push_back(std::move(lod));
    }
    updateMaterial();
    m_cull = r.createComputePipeline("grass_cull.comp");
    r.addShadowCaster(this);
    m_registered = true;
    log::info("{}: {}x{} tiles{}, {} height samples, {} clumps per full tile, {} variant(s), {} LOD{}", d.name, m_area.tilesX, m_area.tilesZ,
              m_windowSize > 0.0f ? " (window around the camera)" : "", m_area.res,
              uint32_t(std::pow(d.tileSize / d.spacing, 2.0f)), m_variants.size(), m_lods.size(), m_lods.size() == 1 ? "" : "s");
}

MeshData GrassPass::bladeClump() const
{
    // One clump: blades around the origin, unit height. Each blade is a strip
    // of `bladeSegments` pieces that narrows to a point and arcs over
    // (bladeCurve). Its vertices lie on the blade's centre line; the offset to
    // its edge is in tangent.y / .w (x / z; the shader scales it by the blade
    // width), the blade's root in tangent.x / .z. uv.x = per-blade random,
    // uv.y = 0 root .. 1 tip; colour.r = blade height factor, colour.g =
    // per-blade shade (0..1).
    const GrassDesc& d = m_desc;
    MeshData md;
    uint32_t seed = 12345u;
    auto rnd = [&] {
        seed = seed * 1664525u + 1013904223u;
        return float(seed >> 8) / 16777216.0f;
    };
    const uint32_t segments = std::clamp(d.bladeSegments, 1u, 6u);
    for (uint32_t i = 0; i < std::max(d.bladesPerClump, 1u); ++i) {
        const float a = (float(i) + rnd() * 0.6f) / float(d.bladesPerClump) * std::numbers::pi_v<float>;
        const float r = std::sqrt(rnd()) * d.clumpRadius;
        const float pa = rnd() * 2.0f * std::numbers::pi_v<float>;
        const glm::vec3 base(std::cos(pa) * r, 0.0f, std::sin(pa) * r);
        const glm::vec3 side(std::cos(a), 0.0f, std::sin(a));
        // Leaning away from the clump's middle as much as to either side, and arcing that way.
        const glm::vec3 across(-side.z, 0.0f, side.x);
        const glm::vec3 lean = across * (rnd() - 0.5f) * 0.5f + base * (r > 1e-4f ? 0.6f * rnd() / std::max(d.clumpRadius, 1e-4f) : 0.0f) * 0.4f;
        const float curve = d.bladeCurve * (0.4f + 1.2f * rnd());
        const glm::vec3 arc = glm::length(lean) > 1e-4f ? glm::normalize(lean) : across;
        const float hf = 0.7f + 0.3f * rnd();
        const float br = rnd();
        const float shade = rnd();
        const auto first = static_cast<uint32_t>(md.vertices.size());
        auto vertex = [&](float t, float edge) {
            Vertex v;
            // Straight lean, plus an arc that grows with the square of the height (and costs a little of it).
            v.position = base + glm::vec3(0.0f, t - curve * 0.35f * t * t, 0.0f) + lean * t + arc * (curve * t * t);
            const glm::vec3 offset = side * (edge * 0.5f * (1.0f - 0.85f * t * t));
            v.normal = glm::vec3(0, 1, 0);
            v.uv = {br, t};
            v.color = glm::vec4(hf, shade, 0, 1);
            v.tangent = glm::vec4(base.x, offset.x, base.z, offset.z);
            md.vertices.push_back(v);
        };
        for (uint32_t s = 0; s < segments; ++s) {
            const float t = float(s) / float(segments);
            vertex(t, -1.0f);
            vertex(t, 1.0f);
        }
        vertex(1.0f, 0.0f);
        for (uint32_t s = 0; s + 1 < segments; ++s) {
            const uint32_t q = first + s * 2;
            md.indices.insert(md.indices.end(), {q, q + 1, q + 3, q, q + 3, q + 2});
        }
        const uint32_t q = first + (segments - 1) * 2;
        md.indices.insert(md.indices.end(), {q, q + 1, q + 2});
    }
    return md;
}

namespace {
// The benders nearest the camera, once per frame (shared by every grass pass).
void gatherBenders(FrameData& frame)
{
    static uint64_t lastFrame = ~0ull;
    if (frame.frameNumber == lastFrame || !frame.scene) return;
    lastFrame = frame.frameNumber;
    struct Near {
        float distance;
        glm::vec4 bender;
    };
    std::vector<Near> near;
    frame.scene->forEach<GrassBender>([&](GrassBender& b) {
        if (!b.isActive() || b.radius <= 0.0f || b.strength <= 0.0f) return;
        const glm::vec3 p = b.transform().position();
        // Strength scales the radius the shader sees (w); 0..1 strength maps to how far blades lean.
        near.push_back({glm::length(p - frame.camera.position), glm::vec4(p, b.radius * std::min(b.strength, 1.0f))});
    });
    std::sort(near.begin(), near.end(), [](const Near& a, const Near& b) { return a.distance < b.distance; });
    for (uint32_t i = 0; i < kMaxGrassBenders; ++i) frame.globals.grassBenders[i] = i < near.size() ? near[i].bender : glm::vec4(0.0f);
}
} // namespace

void GrassPass::refresh(std::function<float(glm::vec2)> height, std::function<glm::vec4(glm::vec2)> mask,
                        std::function<void(glm::vec2, float, uint32_t, uint8_t*)> detail)
{
    m_desc.height = std::move(height);
    m_desc.mask = std::move(mask);
    m_desc.detail = std::move(detail);
    m_detailStale = true;
    m_refresh = true;
}

void GrassPass::updateDetail(glm::vec2 eye)
{
    const GrassDesc& d = m_desc;
    if (m_detailJob.valid() && m_detailJob.done()) {
        if (!m_detailJob.cancelled() && m_detailResult && m_detailResult->res > 0) {
            const DetailBake& b = *m_detailResult;
            m_detailTexture = Texture::create2D(renderer(), b.res, b.res, VK_FORMAT_R8_UNORM, b.cleared.data(), b.cleared.size(), false,
                                                SamplerType::LinearClamp, d.name + " detail");
            m_detailLo = b.lo;
            m_detailSize = glm::vec2(float(b.res) * b.texel);
            for (Lod& lod : m_lods) lod.material->setTexture(3, m_detailTexture);
        }
        m_detailJob = {};
        m_detailResult.reset();
    }
    if (!d.detail) {
        if (m_detailTexture) {
            m_detailTexture.reset();
            m_detailSize = glm::vec2(0.0f);
            for (Lod& lod : m_lods) lod.material->setTexture(3, nullptr);
        }
        m_detailStale = false;
        return;
    }
    if (m_detailJob.valid()) return;
    // Bake around the camera when it has crossed a quarter of the window (or the shapes changed).
    const float window = std::max(d.detailWindow, 8.0f);
    const float texel = 1.0f / std::clamp(d.detailResolution, 0.5f, 64.0f);
    const glm::vec2 off = glm::abs(eye - (m_detailLo + m_detailSize * 0.5f));
    if (m_detailTexture && !m_detailStale && std::max(off.x, off.y) < window * 0.25f) return;
    m_detailStale = false;
    auto result = std::make_shared<DetailBake>();
    result->res = uint32_t(std::ceil(window / texel));
    result->texel = texel;
    result->lo = glm::floor((eye - glm::vec2(window * 0.5f)) / texel) * texel; // (on the texel grid: no shimmer as it moves)
    m_detailResult = result;
    m_detailJob = jobs::submit([fill = d.detail, result](const std::atomic<bool>& cancelled) {
        result->cleared.assign(size_t(result->res) * result->res, 0);
        if (!cancelled) fill(result->lo, result->texel, result->res, result->cleared.data());
    });
}

void GrassPass::startBake(glm::vec2 lo)
{
    auto result = std::make_shared<Baked>();
    m_pending.result = result;
    m_pending.job = jobs::submit([in = bakeInput(), lo, size = m_area.size, res = m_area.res, maskRes = m_area.maskRes,
                                  result](const std::atomic<bool>& cancelled) {
        *result = bake(in, lo, size, res, maskRes, &cancelled);
    });
}

void GrassPass::bakeFinished()
{
    if (!m_pending.job.valid() || !m_pending.job.done()) return;
    PendingBake done = std::move(m_pending);
    m_pending = {};
    if (!done.job.cancelled()) apply(std::move(*done.result)); // (cancelled: the pool shut down)
}

void GrassPass::prepare(FrameData& frame)
{
    gatherBenders(frame);
    bakeFinished();
    if (m_refresh && !m_pending.job.valid()) {
        // Same area, new ground: bake it again in the background.
        m_refresh = false;
        startBake(m_area.lo);
    }
    if (m_windowSize > 0.0f) {
        // A finished re-bake replaces the window; otherwise start one once the
        // camera has crossed a quarter of it (the grass radius stays inside).
        bakeFinished();
        const glm::vec2 eye(frame.camera.position.x, frame.camera.position.z);
        const glm::vec2 centre = m_area.lo + m_area.size * 0.5f;
        const glm::vec2 off = glm::abs(eye - centre);
        if (!m_pending.job.valid() && std::max(off.x, off.y) > m_windowSize * 0.25f) {
            const glm::vec2 lo = windowFor(eye);
            if (lo != m_area.lo) {
                startBake(lo);
            }
        }
    }
    updateDetail({frame.camera.position.x, frame.camera.position.z});
    updateMaterial();
    cull(frame);
}

void GrassPass::updateMaterial()
{
    const GrassDesc& d = m_desc;
    const glm::vec2 size = m_area.size;
    // Layout read by ve_grass.glsl.
    const float blend = m_lods.size() > 1 ? std::max(d.lodBlend, 0.0f) : 0.0f;
    for (Lod& lod : m_lods) {
        Material& m = *lod.material;
        m.setVector(0, {m_area.lo, 1.0f / size});
        m.setVector(1, {d.colorA, d.spacing});
        m.setVector(2, {d.colorB, d.radius});
        m.setVector(3, {d.minHeight, d.maxHeight, d.bladeWidth, d.fadeStart});
        m.setVector(4, {d.farDensity, float(d.windSlot), d.sway, d.maxTilt});
        // (z, w and 6.w: where the field's shadows are in the cascades, for its own shade beyond them: ve_grass_light.glsl)
        m.setVector(5, {lod.cards ? 1.0f : 0.0f, d.alphaCutoff, std::clamp(d.selfShade, 0.0f, 2.0f), d.castShadows ? std::max(d.shadowDistance, 0.0f) : 0.0f});
        m.setVector(6, {lod.minDistance, std::min(lod.maxDistance, 1e30f), blend, d.shadowMaxTexel});
        // Detail (wheel tracks) around the camera: its corner, 1 / size (0: none), and the width of its fade (uv).
        const bool detail = m_detailTexture && m_detailSize.x > 0.0f;
        m.setVector(7, detail ? glm::vec4(m_detailLo, 1.0f / m_detailSize) : glm::vec4(0.0f));
        m.setVector(8, {d.tintColor, d.tinted ? 1.0f : 0.0f}); // (grassTint() in Grass.hpp is the same mix)
        m.setVector(9, {std::max(d.backlight, 0.0f), std::max(d.bladeLight, 0.0f), 0.0f, 0.0f});
    }
}

void GrassPass::declare(PassBuilder& b)
{
    Renderer& r = renderer();
    b.use(r.sceneColor(), Access::ColorAttachment);
    b.use(r.sceneNormal(), Access::ColorAttachment);
    b.use(r.sceneAlbedo(), Access::ColorAttachment);
    b.use(r.sceneDepth(), Access::DepthAttachment);
}

namespace {
/// grass_cull.comp's push constants (std430).
struct CullPush {
    glm::uvec2 tile;
    uint32_t count, command;
    float tileSize, perTile, reach, reachExtra;
    uint32_t material, view, lodCount;
    float lodMin;
    glm::vec4 lodMax;
    glm::vec4 sweep;
    glm::vec2 slice;
    uint32_t variant, variants;
};
static_assert(sizeof(CullPush) == 96 && sizeof(CullPush) <= kPushConstantBytes);
constexpr uint32_t kCullLods = 4;       ///< LODs (of one variant) one dispatch sorts clumps into
constexpr uint32_t kCullGroup = 64;     ///< grass_cull.comp's local size
constexpr uint32_t kEntryWords = 2;     ///< tile, clump
constexpr float kReceiverMargin = 1.5f; ///< as in grass_cull.comp

/// Whether the shadow of anything in `box` can fall where the cascade `view` is
/// looked up (grass_cull.comp's test, for a box): the box swept along the light
/// down to `lowest` against the camera's view at the cascade's depths.
bool shadowReaches(const AABB& box, const ShadowView& view, const CameraData& camera, float lowest)
{
    const glm::vec3 c = box.center(), e = box.extents();
    const float drop = std::max(box.max.y - lowest, 0.0f) + 1.0f;
    const glm::vec3 end = c + view.lightDirection * std::min(drop / std::max(-view.lightDirection.y, 0.02f), 300.0f);
    auto outside = [&](const glm::vec3& n, float d) {
        const float r = glm::dot(e, glm::abs(n)) + kReceiverMargin;
        return std::max(glm::dot(n, c), glm::dot(n, end)) + d < -r;
    };
    for (int p = 0; p < 4; ++p)
        if (outside(glm::vec3(camera.frustum.planes[p]), camera.frustum.planes[p].w)) return false;
    const float eye = glm::dot(camera.position, camera.forward);
    return !outside(camera.forward, -eye - view.slice.x) && !outside(-camera.forward, eye + view.slice.y);
}
} // namespace

const GrassPass::Chain& GrassPass::chainOf(size_t lod) const
{
    for (const Chain& c : m_variants)
        if (lod < c.first + c.count) return c;
    return m_variants.back();
}

size_t GrassPass::shapeLod(size_t lod) const
{
    const Chain& chain = chainOf(lod);
    size_t from = lod;
    for (int k = 0; k < m_desc.shadowLod && from + 1 < chain.first + chain.count; ++k)
        if (m_lods[from + 1].cards == m_lods[lod].cards && m_lods[from + 1].texture == m_lods[lod].texture) ++from;
    return from;
}

glm::uvec2 GrassPass::cullTiles(const FrameData& frame, const ShadowView* view, ViewDraws& out)
{
    InstanceSystem& gpu = renderer().instances();
    const GrassDesc& d = m_desc;
    const Frustum& frustum = view ? view->frustum : frame.camera.frustum;
    out.viewIndex = view ? view->viewIndex : 0;
    out.commands.assign(m_lods.size(), kInvalidIndex);
    const glm::vec2 eye(frame.camera.position.x, frame.camera.position.z);
    const glm::vec2 rel = eye - m_area.lo;
    const float radius = std::min(d.radius, view ? d.shadowDistance : FLT_MAX);
    const int reach = int(std::ceil(radius / d.tileSize)) + 1;
    const int cx = int(std::floor(rel.x / d.tileSize)), cz = int(std::floor(rel.y / d.tileSize));
    const int x0 = std::max(0, cx - reach), x1 = std::min(m_area.tilesX - 1, cx + reach);
    const int z0 = std::max(0, cz - reach), z1 = std::min(m_area.tilesZ - 1, cz + reach);
    const float perTile = std::floor(d.tileSize / d.spacing) * std::floor(d.tileSize / d.spacing);
    // (The LODs' ranges are widened by the dither.)
    const float halfBlend = m_lods.size() > 1 ? std::max(d.lodBlend, 0.0f) * 0.5f : 0.0f;

    // The lowest ground a shadow can fall on: around as far as the grass is drawn.
    float lowest = FLT_MAX;
    if (view) {
        const int far = int(std::ceil(d.radius / d.tileSize)) + 1;
        for (int tz = std::max(0, cz - far); tz <= std::min(m_area.tilesZ - 1, cz + far); ++tz)
            for (int tx = std::max(0, cx - far); tx <= std::min(m_area.tilesX - 1, cx + far); ++tx)
                lowest = std::min(lowest, m_area.tileHeights[size_t(tz) * m_area.tilesX + tx].x);
    }

    struct Tile {
        glm::uvec2 at;
        uint32_t count;
        float nearest, farthest; ///< from the camera, on the ground (m)
    };
    std::vector<Tile> tiles;
    uint32_t clumps = 0;
    for (int tz = z0; tz <= z1; ++tz) {
        for (int tx = x0; tx <= x1; ++tx) {
            const glm::vec2 lo = m_area.lo + glm::vec2(float(tx), float(tz)) * d.tileSize;
            const float dist = glm::length(glm::clamp(eye, lo, lo + d.tileSize) - eye);
            if (dist > radius) continue;
            const glm::vec2 hr = m_area.tileHeights[size_t(tz) * m_area.tilesX + tx];
            const AABB box{glm::vec3(lo.x - 1.0f, hr.x - 0.5f, lo.y - 1.0f),
                           glm::vec3(lo.x + d.tileSize + 1.0f, hr.y + d.maxHeight + 0.5f, lo.y + d.tileSize + 1.0f)};
            if (!frustum.intersects(box)) continue;
            if (view && !shadowReaches(box, *view, frame.camera, lowest)) continue;
            // Clumps beyond the densest point of this tile are never visible: don't test them.
            float keep = 1.0f;
            if (dist > d.fadeStart) {
                const float t = std::clamp((dist - d.fadeStart) / std::max(d.radius - d.fadeStart, 1.0f), 0.0f, 1.0f);
                keep = 1.0f + (d.farDensity - 1.0f) * t * t * (3.0f - 2.0f * t);
            }
            const auto count = static_cast<uint32_t>(std::ceil(perTile * keep));
            if (count == 0) continue;
            tiles.push_back({{uint32_t(tx), uint32_t(tz)}, count, dist,
                             glm::length(glm::max(glm::abs(lo - eye), glm::abs(lo + d.tileSize - eye)))});
            clumps += count;
        }
    }

    // A variant has at most one in every `variants` clumps (grass_cull.comp).
    const auto variants = uint32_t(m_variants.size());
    const auto share = [&](uint32_t count) { return (count + variants - 1) / variants; };
    for (uint32_t variant = 0; variant < variants; ++variant) {
        const Chain& chain = m_variants[variant];
        const size_t chainEnd = chain.first + chain.count;
        for (size_t first = chain.first; first < chainEnd; first += kCullLods) {
            const auto lodCount = uint32_t(std::min<size_t>(kCullLods, chainEnd - first));
            CullPush push{};
            push.lodMax = glm::vec4(0.0f);
            for (uint32_t l = 0; l < lodCount; ++l) {
                const Lod& lod = m_lods[first + l];
                uint32_t most = 0;
                for (const Tile& t : tiles)
                    if (t.nearest <= lod.maxDistance + halfBlend && t.farthest >= lod.minDistance - halfBlend) most += share(t.count);
                const Mesh& shape = *m_lods[view ? shapeLod(first + l) : first + l].mesh;
                // (An empty level gets its command all the same: a dispatch's are consecutive.)
                const uint32_t command = gpu.addDraw(shape.submeshes()[0].indexCount, most, kEntryWords);
                if (command == kInvalidIndex) return {0, 0};
                if (l == 0) push.command = command;
                if (most > 0) out.commands[first + l] = command;
                push.lodMax[int(l)] = std::min(lod.maxDistance, 1e30f);
                push.reach = std::max(push.reach, lod.reach);
                push.reachExtra = std::max(push.reachExtra, lod.reachExtra);
            }
            push.tileSize = d.tileSize;
            push.perTile = perTile;
            push.material = m_lods[first].material->gpuIndex();
            push.view = view ? view->cullView : 0;
            push.lodCount = lodCount;
            push.variant = variant;
            push.variants = variants;
            push.lodMin = first == chain.first ? -1e30f : m_lods[first].minDistance;
            if (view) {
                push.sweep = glm::vec4(view->lightDirection, lowest);
                push.slice = view->slice;
            }
            const float from = first == chain.first ? 0.0f : m_lods[first].minDistance - halfBlend;
            const float to = m_lods[first + lodCount - 1].maxDistance + halfBlend;
            for (const Tile& t : tiles) {
                if (t.nearest > to || t.farthest < from) continue;
                push.tile = t.at;
                push.count = t.count;
                gpu.addCull(m_cull, &push, sizeof(push), (share(t.count) + kCullGroup - 1) / kCullGroup);
            }
        }
    }
    return {uint32_t(tiles.size()), clumps};
}

void GrassPass::cull(const FrameData& frame)
{
    m_viewCount = 0;
    m_lastTiles = m_lastClumps = m_shadowClumps = 0;
    if (!m_cull || !VkPipeline(m_cull)) return; // (still compiling)
    m_culledFrame = frame.frameNumber;
    // (All of it or none: the two passes must draw the same.)
    m_prepass = renderer().depthPrepassActive();
    for (const Lod& lod : m_lods) {
        if (!m_prepass) break;
        m_prepass = prepassable(lod.shader->desc()) && lod.shader->pipeline(PassKind::DepthPrepass) && lod.shader->pipeline(PassKind::ForwardAfterPrepass);
    }
    auto next = [&]() -> ViewDraws& {
        if (m_views.size() <= m_viewCount) m_views.emplace_back();
        return m_views[m_viewCount++];
    };
    const glm::uvec2 n = cullTiles(frame, nullptr, next());
    m_lastTiles = n.x;
    m_lastClumps = n.y;
    uint32_t cascades = 0;
    if (m_desc.castShadows) {
        for (const ShadowView& sv : frame.shadowViews) {
            if (sv.point || sv.sky || sv.cullView == kInvalidIndex || sv.texelSize > m_desc.shadowMaxTexel) continue;
            m_shadowClumps += cullTiles(frame, &sv, next()).y;
            ++cascades;
        }
    }
    // Room for a camera that looks at all of it at once (a tile on an LOD's border counts for both).
    auto most = [&](float radius) {
        const float side = 2.0f * (std::min(radius, m_desc.radius) + m_desc.tileSize);
        return 1.5f * 0.785f * side * side / (m_desc.spacing * m_desc.spacing);
    };
    // (Half: a view is never a full circle. Looking straight down from high up may still grow the list.)
    renderer().instances().expectWords(uint32_t(std::min(0.5f * (most(m_desc.radius) + float(cascades) * most(m_desc.shadowDistance)), 1e8f)) * kEntryWords);
}

void GrassPass::drawView(RenderContext& ctx, const ViewDraws& draws, PassKind kind)
{
    Renderer& r = renderer();
    for (size_t i = 0; i < m_lods.size(); ++i) {
        const Lod& lod = m_lods[i];
        const VkPipeline p = lod.shader->pipeline(kind);
        if (!p || draws.commands[i] == kInvalidIndex) continue; // (still compiling, or none of its clumps in view)
        ctx.bindPipeline(p);
        // (The level's own material: it says how its clumps look. Only a shadow's shape comes from further down.)
        m_lods[isShadowPass(kind) ? shapeLod(i) : i].mesh->bind(ctx.cmd);
        DrawPush push{};
        push.model = glm::mat4(1.0f);
        push.materialIndex = lod.material->gpuIndex();
        push.viewIndex = draws.viewIndex;
        const float side = std::floor(m_desc.tileSize / m_desc.spacing);
        push.custom = glm::vec4(m_desc.tileSize, side * side, 0.0f, 0.0f);
        vkCmdPushConstants(ctx.cmd, r.pipelineLayout(), VK_SHADER_STAGE_ALL, 0, sizeof(DrawPush), &push);
        r.instances().drawAdded(ctx.cmd, draws.commands[i]);
    }
}

void GrassPass::execute(RenderContext& ctx)
{
    if (m_culledFrame != ctx.frame->frameNumber || m_viewCount == 0) return;
    Renderer& r = renderer();
    ctx.beginRendering({{r.sceneColor()}, {r.sceneNormal()}, {r.sceneAlbedo()}}, {r.sceneDepth()});
    drawView(ctx, m_views[0], m_prepass && r.depthPrepassDrawn() ? PassKind::ForwardAfterPrepass : PassKind::Forward);
    ctx.endRendering();
}

void GrassPass::drawDepthPrepass(RenderContext& ctx)
{
    if (!enabled || !m_prepass || m_culledFrame != ctx.frame->frameNumber || m_viewCount == 0) return;
    drawView(ctx, m_views[0], PassKind::DepthPrepass);
}

void GrassPass::drawShadow(RenderContext& ctx, const ShadowView& view)
{
    if (!enabled || m_culledFrame != ctx.frame->frameNumber) return;
    for (size_t v = 1; v < m_viewCount; ++v)
        if (m_views[v].viewIndex == view.viewIndex) drawView(ctx, m_views[v], PassKind::ShadowDirectional);
}

void GrassPass::onGui()
{
    ImGui::Text("%u tiles, %u clumps tested, %u for shadows", m_lastTiles, m_lastClumps, m_shadowClumps);
    if (m_lods.size() > 1) {
        for (size_t v = 0; v < m_variants.size(); ++v)
            for (size_t i = 0; i < m_variants[v].count; ++i)
                ImGui::Text("Variant %zu LOD%zu: to %.0f m", v, i, std::min(m_lods[m_variants[v].first + i].maxDistance, m_desc.radius));
        ImGui::SliderFloat("LOD blend", &m_desc.lodBlend, 0.0f, 20.0f);
    }
    ImGui::Checkbox("Cast shadows", &m_desc.castShadows);
    ImGui::SliderFloat("Shadow distance", &m_desc.shadowDistance, 0.0f, 100.0f);
    ImGui::SliderFloat("Shadow max texel", &m_desc.shadowMaxTexel, 0.01f, 0.5f);
    ImGui::SliderInt("Shadow LOD", &m_desc.shadowLod, 0, 3);
    ImGui::SliderFloat("Self shade", &m_desc.selfShade, 0.0f, 2.0f);
    ImGui::SliderFloat("Backlight", &m_desc.backlight, 0.0f, 20.0f);
    ImGui::SliderFloat("Blade light", &m_desc.bladeLight, 0.0f, 1.0f);
    ImGui::SliderFloat("Radius", &m_desc.radius, 10.0f, 400.0f);
    ImGui::SliderFloat("Fade start", &m_desc.fadeStart, 0.0f, 200.0f);
    ImGui::SliderFloat("Far density", &m_desc.farDensity, 0.0f, 1.0f);
    ImGui::SliderFloat("Min height", &m_desc.minHeight, 0.05f, 3.0f);
    ImGui::SliderFloat("Max height", &m_desc.maxHeight, 0.05f, 3.0f);
    ImGui::SliderFloat("Blade width", &m_desc.bladeWidth, 0.005f, 0.2f);
    ImGui::SliderFloat("Sway", &m_desc.sway, 0.0f, 3.0f);
    ImGui::SliderFloat("Max tilt", &m_desc.maxTilt, 0.0f, 0.8f);
    if (std::any_of(m_lods.begin(), m_lods.end(), [](const Lod& l) { return l.cards; })) ImGui::SliderFloat("Alpha cutoff", &m_desc.alphaCutoff, 0.05f, 0.95f);
    ImGui::ColorEdit3("Colour A", &m_desc.colorA.x);
    ImGui::ColorEdit3("Colour B", &m_desc.colorB.x);
    if (m_desc.tinted) ImGui::ColorEdit3("Tint colour", &m_desc.tintColor.x);
}

} // namespace ve
