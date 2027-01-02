#include "ve/render/SceneGatherer.hpp"

#include "ve/render/Decals.hpp"
#include "ve/render/Mesh.hpp"
#include "ve/render/Renderer.hpp"
#include "ve/render/ShadowSetup.hpp"
#include "ve/render/Skinning.hpp"
#include "ve/render/StaticBatcher.hpp"
#include "ve/render/Texture.hpp"
#include "ve/core/Jobs.hpp"
#include "ve/core/Log.hpp"
#include "ve/scene/Components.hpp"
#include "ve/scene/Decal.hpp"
#include "ve/scene/Scene.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <bit>
#include <cfloat>
#include <cmath>

namespace ve {

namespace {

constexpr uint64_t kHashSeed = 1469598103934665603ull;

uint64_t hashValue(uint64_t h, uint64_t v)
{
    h = (h ^ v) * 0x9E3779B97F4A7C15ull;
    return h ^ (h >> 29);
}

/// Adds a vector rounded to 1 / `steps` to a hash.
uint64_t hashRounded(uint64_t h, const glm::vec3& v, float steps)
{
    for (int a = 0; a < 3; ++a) h = hashValue(h, uint64_t(int64_t(std::llround(double(v[a]) * double(steps)))));
    return h;
}

} // namespace

uint64_t SceneGatherer::probeSurroundings(Scene& scene, const ReflectionProbeBox& box)
{
    // What reaches into the box, or stands a few metres around it.
    const float reach = glm::length(box.halfExtents) + 5.0f;
    uint64_t sum = 0;
    scene.forEach<MeshRenderer>([&](MeshRenderer& mr) {
        if (!mr.isStatic || !mr.mesh || !mr.visible || !mr.isActive()) return;
        const glm::mat4& m = mr.transform().worldMatrix();
        const AABB& local = mr.mesh->bounds();
        const glm::vec3 centre = glm::vec3(m * glm::vec4(local.center(), 1.0f));
        const glm::vec3 half = glm::abs(glm::vec3(m[0])) * local.extents().x + glm::abs(glm::vec3(m[1])) * local.extents().y +
                               glm::abs(glm::vec3(m[2])) * local.extents().z;
        const glm::vec3 gap = glm::max(glm::abs(centre - box.center) - half, glm::vec3(0.0f));
        if (glm::dot(gap, gap) > reach * reach) return;
        uint64_t h = kHashSeed;
        for (int c = 0; c < 4; ++c) h = hashRounded(h, glm::vec3(m[c]), 100.0f);
        h = hashRounded(hashRounded(h, local.min, 100.0f), local.max, 100.0f);
        h = hashValue(h, mr.mesh->indexCount());
        for (const auto& material : mr.materials) {
            if (!material) continue;
            for (const char c : material->name) h = hashValue(h, uint64_t(uint8_t(c)));
            for (uint32_t slot = 0; slot < 16; ++slot) {
                const glm::vec4 v = material->vector(slot);
                for (int k = 0; k < 4; ++k) h = hashValue(h, std::bit_cast<uint32_t>(v[k]));
            }
        }
        sum += h; // (whatever order the scene lists them in)
    });
    return sum | 1; // (0: not looked at yet)
}

uint32_t SceneGatherer::gather(Scene& scene, const Inputs& in, FrameData& frame)
{
    // Reflection probes: their boxes, for ReflectionProbePass::schedule.
    frame.reflectionProbeBoxes.clear();
    scene.forEach<ReflectionProbe>([&](ReflectionProbe& p) {
        if (!p.isActive() || p.intensity <= 0.0f) return;
        const glm::mat4& m = p.transform().worldMatrix();
        ReflectionProbeBox box;
        box.id = &p;
        for (int a = 0; a < 3; ++a) {
            const float scale = glm::length(glm::vec3(m[a]));
            if (scale <= 0.0f) return;
            box.axes[a] = glm::vec3(m[a]) / scale;
            box.halfExtents[a] = std::abs(p.size[a]) * 0.5f * scale;
        }
        box.center = glm::vec3(m * glm::vec4(p.offset, 1.0f));
        box.capture = glm::vec3(m * glm::vec4(p.offset + p.captureOffset, 1.0f));
        box.fade = p.fade;
        box.intensity = p.intensity;
        box.diffuse = p.diffuse;
        box.revision = p.revision();
        if (p.gameObject().persistent) {
            box.cookId = p.gameObject().id();
        } else {
            // (Made by code or by a model's marker: its id differs from run to run, its place doesn't.)
            uint64_t h = kHashSeed;
            for (const glm::vec3& v : {box.center, box.halfExtents, box.capture, box.axes[0], box.axes[1]}) h = hashRounded(h, v, 50.0f);
            box.cookId = h;
        }
        frame.reflectionProbeBoxes.push_back(box);
    });
    m_sceneTop = -FLT_MAX; // highest drawn geometry (shadow caster reach, ShadowSetup::buildCascades)
    frame.items.clear();
    frame.opaque.clear();
    frame.transparent.clear();
    frame.moving.clear();
    frame.shadowViews.clear();
    frame.keptShadowViews = 0;
    frame.stats = {};

    setupCamera(scene, in, frame.camera);
    gatherDrawItems(scene, in, frame);
    const uint32_t points = gatherLights(scene, in, frame);
    gatherDecals(scene, in, frame);
    return points;
}

void SceneGatherer::buildItems(const Inputs& in, const CameraData& cam, size_t begin, size_t end, Chunk& out) const
{
    out.items.clear();
    out.opaque.clear();
    out.transparent.clear();
    out.moving.clear();
    out.top = -FLT_MAX;
    for (size_t s = begin; s < end; ++s) {
        const Source& src = m_sources[s];
        const MeshRenderer& mr = *src.renderer;
        for (const Submesh& sm : mr.mesh->submeshes()) {
            Material* mat = mr.material(sm.materialSlot);
            if (!mat) mat = in.fallbackMaterial;
            DrawItem item;
            item.mesh = mr.mesh.get();
            item.submesh = &sm;
            item.material = mat;
            item.world = src.world;
            item.prevWorld = src.prevWorld;
            item.bounds = sm.bounds.transformed(src.world);
            item.distance = glm::length(item.bounds.center() - cam.position);
            item.castShadows = mr.castShadows;
            item.deforming = src.deforming;
            item.owner = &mr.gameObject();
            out.top = std::max(out.top, item.bounds.max.y);
            const auto i = static_cast<uint32_t>(out.items.size());
            if (cam.frustum.intersects(item.bounds)) {
                const bool transparent = mat->shader().transparent();
                (transparent ? out.transparent : out.opaque).push_back(i);
                // Moved, or deformed with last frame's vertices known (skinning).
                const bool deformed = item.deforming && item.mesh->previousVertexBuffer();
                if (!transparent && (item.prevWorld != item.world || deformed)) out.moving.push_back(i);
            }
            out.items.push_back(item);
        }
    }
}

void SceneGatherer::setupCamera(Scene& scene, const Inputs& in, CameraData& cam) const
{
    const VkExtent2D ext = in.extent;
    const VkExtent2D shape = in.outputExtent.width > 0 && in.outputExtent.height > 0 ? in.outputExtent : ext;
    cam.aspect = static_cast<float>(shape.width) / static_cast<float>(std::max(1u, shape.height));

    glm::vec3 pos(0.0f, 2.0f, 5.0f);
    glm::quat rot(1.0f, 0.0f, 0.0f, 0.0f);
    if (Camera* c = scene.mainCamera()) {
        pos = c->transform().position();
        rot = c->transform().rotation();
        pos += rot * c->viewOffset;
        if (c->viewTurn != glm::vec3(0.0f)) rot = glm::normalize(rot * glm::quat(c->viewTurn));
        cam.fovY = glm::radians(c->fovDegrees);
        cam.nearPlane = c->nearPlane;
        cam.farPlane = c->farPlane;
    }
    cam.position = pos;
    cam.forward = rot * glm::vec3(0, 0, -1);
    cam.up = rot * glm::vec3(0, 1, 0);
    cam.right = rot * glm::vec3(1, 0, 0);
    // View = inverse of the camera's (unscaled) world transform.
    cam.view = glm::mat4_cast(glm::conjugate(rot)) * glm::translate(glm::mat4(1.0f), -pos);
    // Reversed-Z: pass far as "near" and near as "far" so depth is 1 at the
    // near plane and 0 at the far plane. Then flip Y for Vulkan's clip space.
    cam.proj = glm::perspective(cam.fovY, cam.aspect, cam.farPlane, cam.nearPlane);
    cam.proj[1][1] *= -1.0f;
    cam.viewProjNoJitter = cam.proj * cam.view;
    // Sub-pixel jitter (TAA, photo capture): shift the image by a fraction of a pixel.
    cam.proj[2][0] += in.jitter.x * 2.0f / float(std::max(1u, ext.width));
    cam.proj[2][1] += in.jitter.y * 2.0f / float(std::max(1u, ext.height));
    cam.viewProj = cam.proj * cam.view;
    cam.frustum = Frustum::fromMatrix(cam.viewProj);
}

void SceneGatherer::gatherDrawItems(Scene& scene, const Inputs& in, FrameData& frame)
{
    const CameraData& cam = frame.camera;

    // Skinned meshes: joint matrices for this frame's skinning pass (and their bounds).
    // Their vertices are rewritten on the GPU every frame, so their draw items
    // are flagged `deforming` (the point-shadow face cache must not trust them).
    m_deforming.clear();
    for (const auto& gather : in.skinning->gatherers()) gather(scene, *in.skinning, m_deforming);
    std::sort(m_deforming.begin(), m_deforming.end());
    // Static renderers: apply what changed since last frame (no scan).
    m_staticsActive = updateStatics(scene, in);
    // The renderers to draw, with this and last frame's world matrices (read
    // here: Transform updates them lazily, not safe from other threads).
    // Last frame's matrix lives on the renderer (stamped with the gather that
    // saw it): one that wasn't drawn last frame has none (prev = world).
    const uint64_t stamp = ++m_prevWorldStamp;
    m_sources.clear();
    scene.forEach<MeshRenderer>([&](MeshRenderer& mr) {
        if (mr.staticEntry() != MeshRenderer::kNoStaticEntry) return; // batched: its instance group draws it
        if (!mr.isActive() || !mr.visible || !mr.mesh) return;
        const glm::mat4& world = mr.transform().worldMatrix();
        const glm::mat4 prevWorld = mr.prevWorldStamp == stamp - 1 ? mr.prevWorld : world;
        mr.prevWorld = world;
        mr.prevWorldStamp = stamp;
        const bool deforming = !m_deforming.empty() && std::binary_search(m_deforming.begin(), m_deforming.end(), &mr);
        m_sources.push_back({&mr, world, prevWorld, deforming});
    });

    // Items, culled and sorted into lists: in chunks on the job pool when
    // there are many (same result: chunks are joined in order).
    constexpr size_t kChunk = 256;
    const size_t chunkCount = std::max<size_t>(1, (m_sources.size() + kChunk - 1) / kChunk);
    if (m_chunks.size() < chunkCount) m_chunks.resize(chunkCount);
    auto build = [&](size_t c) { buildItems(in, cam, c * kChunk, std::min(m_sources.size(), (c + 1) * kChunk), m_chunks[c]); };
    if (chunkCount >= 2 && in.parallel) jobs::parallelFor(chunkCount, build);
    else for (size_t c = 0; c < chunkCount; ++c) build(c);
    for (size_t c = 0; c < chunkCount; ++c) {
        const Chunk& ch = m_chunks[c];
        const auto base = static_cast<uint32_t>(frame.items.size());
        frame.items.insert(frame.items.end(), ch.items.begin(), ch.items.end());
        for (uint32_t i : ch.opaque) frame.opaque.push_back(base + i);
        for (uint32_t i : ch.transparent) frame.transparent.push_back(base + i);
        for (uint32_t i : ch.moving) frame.moving.push_back(base + i);
        m_sceneTop = std::max(m_sceneTop, ch.top);
    }
    frame.stats.totalObjects = static_cast<uint32_t>(frame.items.size());
    if (m_staticsActive) {
        frame.stats.staticObjects = in.statics->submeshCount();
        frame.stats.totalObjects += frame.stats.staticObjects;
        m_sceneTop = std::max(m_sceneTop, in.statics->top());
    }
    frame.stats.visibleObjects = static_cast<uint32_t>(frame.opaque.size() + frame.transparent.size());

    // Opaque: group by pipeline (fewer state changes) then front-to-back
    // (early depth rejection). Transparent: back-to-front for correct blending.
    auto& items = frame.items;
    std::sort(frame.opaque.begin(), frame.opaque.end(), [&](uint32_t a, uint32_t b) {
        const Shader* sa = &items[a].material->shader();
        const Shader* sb = &items[b].material->shader();
        const int qa = int(sa->desc().queue), qb = int(sb->desc().queue);
        if (qa != qb) return qa < qb;
        if (sa != sb) return sa < sb;
        return items[a].distance < items[b].distance;
    });
    std::sort(frame.transparent.begin(), frame.transparent.end(),
              [&](uint32_t a, uint32_t b) { return items[a].distance > items[b].distance; });
}

// -----------------------------------------------------------------------------
// Static batching (StaticBatcher)
// -----------------------------------------------------------------------------

bool SceneGatherer::updateStatics(Scene& scene, const Inputs& in)
{
    StaticBatcher& batcher = *in.statics;
    ++m_staticStamp;
    // The batched scene was destroyed: its entries went with its renderers.
    if (m_staticScene && m_staticSceneAlive.expired()) {
        batcher.clear();
        m_staticScene = nullptr;
    }
    Scene::StaticChanges& changes = scene.staticChanges();
    if (!in.settings->staticBatching) {
        // Turned off: every renderer back on the per-item path, exactly as before.
        if (m_staticScene) {
            m_staticScene->resetStaticEntries();
            batcher.clear();
            m_staticScene = nullptr;
        }
        return false;
    }
    if (!m_staticScene) {
        if (changes.known == 0 && changes.dirty.empty()) return false; // nothing static here (yet)
        // Start batching this scene: one scan queues every static renderer
        // (after this, only changes are reported).
        m_staticScene = &scene;
        m_staticSceneAlive = changes.alive;
        changes.released.clear();
        scene.queueAllStatic();
    }
    // Another scene is being rendered (e.g. a loading screen's): its
    // renderers have no entries, so they all take the per-item path.
    batcher.setHidden(&scene != m_staticScene);
    if (&scene != m_staticScene) return false;

    for (uint32_t entry : changes.released) batcher.remove(entry);
    changes.released.clear();
    // Skinned meshes are rewritten on the GPU every frame: never batched.
    for (const MeshRenderer* d : m_deforming) {
        auto* mr = const_cast<MeshRenderer*>(d); // (the skinning gatherers hand out const pointers)
        if (mr->staticEntry() == MeshRenderer::kNoStaticEntry) continue;
        batcher.remove(mr->staticEntry());
        scene.setStaticEntry(*mr, MeshRenderer::kNoStaticEntry);
    }
    scene.takeStaticDirty(m_staticDirty);
    for (MeshRenderer* mr : m_staticDirty) {
        if (mr) updateStatic(scene, *mr, in);
    }
    m_staticDirty.clear();
    return true;
}

void SceneGatherer::updateStatic(Scene& scene, MeshRenderer& mr, const Inputs& in)
{
    StaticBatcher& batcher = *in.statics;
    const uint32_t entry = mr.staticEntry();
    bool eligible = mr.isStatic && mr.isActive() && mr.visible && mr.mesh &&
                    !std::binary_search(m_deforming.begin(), m_deforming.end(), &mr);
    // The materials per submesh slot, resolved like MeshRenderer::material().
    std::vector<std::shared_ptr<Material>> materials;
    if (eligible) {
        uint32_t slots = 0;
        for (const Submesh& sm : mr.mesh->submeshes()) slots = std::max(slots, sm.materialSlot + 1);
        materials.resize(slots);
        if (!mr.materials.empty()) {
            for (uint32_t i = 0; i < slots; ++i) materials[i] = mr.materials[i < mr.materials.size() ? i : 0];
        }
        // Instance groups can't sort transparent draws back to front.
        for (const Submesh& sm : mr.mesh->submeshes()) {
            const Material* m = materials[sm.materialSlot].get();
            if ((m ? m : in.fallbackMaterial)->shader().transparent()) eligible = false;
        }
    }
    if (!eligible) {
        if (entry != MeshRenderer::kNoStaticEntry) {
            batcher.remove(entry);
            scene.setStaticEntry(mr, MeshRenderer::kNoStaticEntry);
        }
        return;
    }
    const glm::mat4& world = mr.transform().worldMatrix(); // (cleans it: the next move reports again)
    if (entry != MeshRenderer::kNoStaticEntry) {
        if (batcher.matches(entry, &mr, mr.mesh.get(), materials, mr.castShadows, mr.lods.get(), world)) {
            batcher.setTransform(entry, world);
            return;
        }
        batcher.remove(entry); // another batch now
        scene.setStaticEntry(mr, MeshRenderer::kNoStaticEntry);
    }
    StaticBatcher::Desc desc;
    desc.mesh = mr.mesh;
    desc.materials = std::move(materials);
    desc.castShadows = mr.castShadows;
    desc.lods = mr.lods;
    desc.world = world;
    desc.owner = &mr.gameObject();
    desc.source = &mr;
    try {
        scene.setStaticEntry(mr, batcher.add(desc));
    } catch (const std::exception& e) {
        // (Drawn the normal way instead.)
        if (!m_staticFullWarned) log::warn("Static batching: {}", e.what());
        m_staticFullWarned = true;
    }
}

uint32_t SceneGatherer::gatherLights(Scene& scene, const Inputs& in, FrameData& frame)
{
    const RendererSettings& settings = *in.settings;
    ShadowSetup& shadows = *in.shadows;
    LightBuffer& lights = *frame.lights;
    const CameraData& cam = frame.camera;

    // --- Directional lights ---------------------------------------------------
    std::vector<DirectionalLight*>& dirs = m_dirScratch;
    dirs.clear();
    scene.forEach<DirectionalLight>([&](DirectionalLight& l) {
        if (l.isActive() && l.intensity > 0.0f && dirs.size() < kMaxDirectionalLights) dirs.push_back(&l);
    });
    // Brightest lights get shadow maps first.
    std::sort(dirs.begin(), dirs.end(), [](auto* a, auto* b) { return a->intensity > b->intensity; });
    uint32_t dirShadowSlots = 0;
    for (uint32_t i = 0; i < dirs.size(); ++i) {
        const DirectionalLight& l = *dirs[i];
        GpuDirectionalLight& g = lights.directional[i];
        const glm::vec3 dir = glm::normalize(l.transform().forward());
        g.direction = glm::vec4(dir, 0.0f);
        g.color = glm::vec4(l.color * l.intensity, 0.0f);
        g.shadow = glm::ivec4(-1, 0, 0, 0);
        g.cascadeSplits = glm::vec4(0.0f);
        g.cascadeTexel = glm::vec4(0.0f);
        if (l.castShadows && dirShadowSlots < settings.maxShadowedDirectionalLights) {
            shadows.buildCascades(frame, m_sceneTop, shadows.shadowDirection(dir), i, dirShadowSlots++, g);
        }
    }

    shadows.buildSkyView(frame, m_sceneTop);

    // --- Point lights ---------------------------------------------------------
    // Those that reach something in view, nearest first. After them, uncounted,
    // those that only reach what a reflection probe shows: the lamp behind the
    // camera still lights the room in the mirror.
    std::vector<PointCandidate>& points = m_pointScratch;
    points.clear();
    const ReflectionProbeSettings& mirrors = settings.reflectionProbes;
    auto lightsProbe = [&](const glm::vec3& p, float range, float distance) {
        if (!mirrors.enabled) return false;
        if (mirrors.cameraProbe && distance < range + std::max(mirrors.cameraProbeRange, 0.0f)) return true;
        return std::any_of(frame.reflectionProbeBoxes.begin(), frame.reflectionProbeBoxes.end(), [&](const ReflectionProbeBox& box) {
            return glm::length(p - box.center) < range + glm::length(box.halfExtents);
        });
    };
    scene.forEach<PointLight>([&](PointLight& l) {
        if (!l.isActive() || l.intensity <= 0.0f) return;
        const glm::vec3 p = l.transform().position();
        const float distance = glm::length(p - cam.position);
        const bool inView = cam.frustum.intersectsSphere(p, l.range);
        if (inView || lightsProbe(p, l.range, distance)) points.push_back({&l, distance, inView});
    });
    std::sort(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.inView != b.inView ? a.inView : a.distance < b.distance; });
    if (points.size() > kMaxPointLights) points.resize(kMaxPointLights);
    const auto counted = static_cast<uint32_t>(std::count_if(points.begin(), points.end(), [](const PointCandidate& c) { return c.inView; }));

    uint32_t cubeSlots = 0;
    // The first four that cast shadows: LightVisibilityPass stores a channel of each.
    glm::uvec4& stored = frame.globals.lampVisibility;
    stored = glm::uvec4(~0u, 0u, 0u, 0u);
    auto firstShadowed = [&](uint32_t i) {
        if (stored.z == 4) return;
        stored.y |= i << (8 * stored.z);
        lights.point[i].color.w = float(++stored.z);
    };
    for (uint32_t i = 0; i < points.size(); ++i) {
        const PointLight& l = *points[i].light;
        GpuPointLight& g = lights.point[i];
        const glm::vec3 pos = l.transform().position();
        g.positionRange = glm::vec4(pos, l.range);
        g.color = glm::vec4(l.color * l.intensity, 0.0f);
        g.shadow = glm::ivec4(-1, l.castShadows ? 1 : 0, 0, 0);
        g.params = glm::vec4(l.shadowBias, 0, -1, 0);
        g.spot = glm::vec4(0.0f, 0.0f, 0.0f, -2.0f); // (not a spot)
        g.spotBasis = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
        if (const auto* spot = dynamic_cast<const SpotLight*>(&l)) {
            const float outer = glm::radians(std::clamp(spot->outerAngle, 1.0f, 89.0f));
            const float inner = glm::radians(std::clamp(spot->innerAngle, 0.0f, glm::degrees(outer)));
            const float cosOuter = std::cos(outer), cosInner = std::cos(inner);
            g.spot = glm::vec4(glm::normalize(l.transform().forward()), cosOuter);
            g.params.y = 1.0f / std::max(cosInner - cosOuter, 1e-4f);
            if (spot->cookieTexture) g.params.z = static_cast<float>(spot->cookieTexture->index());
            g.params.w = std::clamp(spot->chromaticAberration, 0.0f, 0.3f);
            g.spotBasis = glm::vec4(glm::normalize(l.transform().right()), 1.0f / std::tan(outer));
        }

        // Ray traced: every shadowed light, from its whole source (soft), no cube map.
        if (in.rayTracedShadows) {
            if (l.castShadows && points[i].distance - l.range < settings.maxShadowDistance) {
                g.shadow = glm::ivec4(-1, 0, 1, std::bit_cast<int32_t>(std::max(l.sourceRadius, 0.0f)));
                if (i < counted) ++frame.stats.rayTracedPointLights;
                if (i < counted) firstShadowed(i);
            }
            continue;
        }
        const bool wantsShadow = i < counted && l.castShadows && cubeSlots < settings.maxShadowedPointLights &&
                                 points[i].distance - l.range < settings.maxShadowDistance;
        if (wantsShadow) {
            shadows.buildPointFaces(frame, i, cubeSlots++, g);
            firstShadowed(i);
            // Instance groups don't draw into cube faces: the batched statics
            // in range join this frame's items for them (each once).
            if (m_staticsActive) in.statics->appendPointShadowCasters(pos, l.range, m_staticStamp, in.fallbackMaterial, frame.items);
        }
    }

    frame.stats.directionalLights = static_cast<uint32_t>(dirs.size());
    frame.stats.pointLights = counted;
    frame.probeLights = static_cast<uint32_t>(points.size());
    frame.stats.shadowViews = static_cast<uint32_t>(frame.shadowViews.size()) + frame.keptShadowViews;
    frame.stats.shadowViewsKept = frame.keptShadowViews;
    frame.globals.lightCounts = glm::uvec4(dirs.size(), counted, settings.cascadeCount, 0);

    // --- Ambient probes: the boxes nearest the camera ---------------------------
    struct ProbeCandidate {
        const AmbientProbe* probe;
        glm::vec3 center, half;
        float distance;
    };
    std::vector<ProbeCandidate> probes;
    scene.forEach<AmbientProbe>([&](AmbientProbe& p) {
        if (!p.isActive() || p.intensity < 0.0f) return;
        const glm::mat4& m = p.transform().worldMatrix();
        const glm::vec3 scale(glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2])));
        const glm::vec3 half = glm::abs(p.size) * 0.5f * scale;
        if (half.x <= 0.0f || half.y <= 0.0f || half.z <= 0.0f) return;
        const glm::vec3 center = glm::vec3(m * glm::vec4(p.offset, 1.0f));
        probes.push_back({&p, center, half, std::max(0.0f, glm::length(center - cam.position) - glm::length(half))});
    });
    std::sort(probes.begin(), probes.end(), [](const auto& a, const auto& b) { return a.distance < b.distance; });
    if (probes.size() > kMaxAmbientProbes) probes.resize(kMaxAmbientProbes);
    for (size_t i = 0; i < probes.size(); ++i) {
        const ProbeCandidate& c = probes[i];
        const glm::mat4& m = c.probe->transform().worldMatrix();
        GpuAmbientProbe& g = frame.globals.ambientProbes[i];
        for (int a = 0; a < 3; ++a) {
            const glm::vec3 axis = glm::normalize(glm::vec3(m[a]));
            g.rows[a] = glm::vec4(axis, -glm::dot(axis, c.center));
        }
        const float fade = std::clamp(c.probe->fade, 0.01f, std::min({c.half.x, c.half.y, c.half.z}));
        g.halfExtents = glm::vec4(c.half, fade);
        // The pitched top: a plane from the ridge down to each of the two faces.
        const int across = c.probe->roofAcrossX ? 0 : 2;
        const float halfAcross = c.half[across];
        const float ridge = std::clamp(c.probe->roofRidge, -1.0f, 1.0f) * halfAcross;
        const float scaleY = glm::length(glm::vec3(m[1]));
        for (int side = 0; side < 2; ++side) {
            const float run = side == 0 ? halfAcross + ridge : halfAcross - ridge; // ridge to that face
            const float drop = std::max(c.probe->roofDrop[side], 0.0f) * scaleY;
            g.planes[side] = glm::vec4(0.0f, 0.0f, 0.0f, -1.0f); // none: everywhere inside
            if (drop <= 0.0f || run <= 1e-4f) continue;
            glm::vec3 n(0.0f, run, 0.0f);
            n[across] = side == 0 ? -drop : drop;
            n = glm::normalize(n);
            glm::vec3 onRidge(0.0f, c.half.y, 0.0f);
            onRidge[across] = ridge;
            g.planes[side] = glm::vec4(n, -glm::dot(n, onRidge));
        }
        g.color = glm::vec4(glm::max(c.probe->tint, glm::vec3(0.0f)) * c.probe->intensity, 0.0f);
    }
    frame.globals.ambientProbeInfo = glm::uvec4(uint32_t(probes.size()), 0, 0, 0);
    frame.stats.ambientProbes = uint32_t(probes.size());
    return counted;
}

void SceneGatherer::gatherDecals(Scene& scene, const Inputs& in, FrameData& frame)
{
    std::vector<DecalCandidate>& list = m_decalScratch;
    list.clear();
    frame.decalBoxes.clear();
    const CameraData& cam = frame.camera;
    if (in.decals) { // (expires spawned decals even while they're off)
        in.decals->update(frame.time, [&](uint64_t id) -> const glm::mat4* {
            const GameObject* o = scene.findById(id);
            return o ? &o->transform().worldMatrix() : nullptr;
        });
    }

    // In view and within its draw distance; fades out over the last 15% of it.
    auto consider = [&](const Decal& d, const glm::mat4& world, float opacity, uint64_t order) {
        if (opacity <= 0.0f || d.color.a <= 0.0f || d.layers == 0) return;
        const AABB box = AABB{glm::vec3(-0.5f), glm::vec3(0.5f)}.transformed(world);
        const float dist = glm::length(glm::max(glm::abs(cam.position - box.center()) - box.extents(), glm::vec3(0.0f)));
        if (dist >= d.drawDistance || !cam.frustum.intersects(box)) return;
        const float fade = std::clamp((d.drawDistance - dist) / (0.15f * d.drawDistance), 0.0f, 1.0f);
        list.push_back({&d, world, opacity * fade, dist, order});
    };
    if (in.settings->decals) {
        scene.forEach<DecalProjector>([&](DecalProjector& p) {
            if (p.isActive()) consider(p, p.transform().worldMatrix(), 1.0f, p.gameObject().id() >> 1);
        });
        if (in.decals) {
            for (const DecalSystem::Entry& e : in.decals->entries()) {
                if (e.serial != 0) consider(e.decal, e.world, DecalSystem::lifeFade(e, frame.time), (1ull << 63) | e.serial);
            }
        }
    }
    // Too many: keep the nearest. Then the drawing order (later on top).
    if (list.size() > kMaxDecals) {
        std::nth_element(list.begin(), list.begin() + kMaxDecals, list.end(),
                         [](const auto& a, const auto& b) { return a.distance < b.distance; });
        list.resize(kMaxDecals);
    }
    std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) {
        return a.decal->sortOrder != b.decal->sortOrder ? a.decal->sortOrder < b.decal->sortOrder : a.order < b.order;
    });
    DecalBuffer& out = *frame.decals;
    for (size_t i = 0; i < list.size(); ++i) {
        list[i].decal->toGpu(list[i].world, list[i].opacity, out.decals[i]);
        frame.decalBoxes.push_back(list[i].world);
    }
    frame.stats.decals = static_cast<uint32_t>(list.size());
}

} // namespace ve
