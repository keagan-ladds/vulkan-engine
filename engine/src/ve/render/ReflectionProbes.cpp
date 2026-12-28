#include "ve/render/ReflectionProbes.hpp"

#include "ve/render/FrameData.hpp"
#include "ve/render/Renderer.hpp"

#include <imgui.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <utility>
#include <vector>

namespace ve {

namespace {

constexpr float kSkyDistance = 10000.0f; ///< the distance of a texel that saw no surface
constexpr float kNear = 0.05f, kFar = 2000.0f;

/// The cube faces' view directions and ups (as the point-light shadow cubes: +X, -X, +Y, -Y, +Z, -Z).
const glm::vec3 kDirs[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
const glm::vec3 kUps[6] = {{0, -1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {0, -1, 0}};

struct RelightPush {
    uint32_t albedo, normal, emissive, bounce; ///< cube arrays (bindless)
    uint32_t slot, face, flags, lampCount;     ///< flags: 1 = `bounce` holds this cube's light so far; lampCount: 0..16
    glm::vec4 capture;                         ///< xyz = capture point
    glm::uvec4 lamps;                          ///< indices into LightBuffer::point, 8 bits each
};

/// The lamps that do most for the surroundings of `at`: up to 16 of the
/// frame's point and spot lights, packed for the shader. A lamp counts by its
/// light and by how large the ball it lights looks from there.
uint32_t pickLamps(const FrameData& frame, const glm::vec3& at, glm::uvec4& packed)
{
    std::vector<std::pair<float, uint32_t>> found;
    packed = glm::uvec4(0);
    if (!frame.lights) return 0;
    for (uint32_t i = 0; i < frame.probeLights && i < kMaxPointLights; ++i) {
        const GpuPointLight& l = frame.lights->point[i];
        const float range = l.positionRange.w;
        const float size = range / std::max(glm::length(glm::vec3(l.positionRange) - at), 0.5f * range + 1e-3f);
        if (size < 0.02f) continue;
        found.emplace_back(glm::dot(glm::vec3(l.color), glm::vec3(0.2126f, 0.7152f, 0.0722f)) * size * size, i);
    }
    const size_t count = std::min<size_t>(found.size(), 16);
    std::partial_sort(found.begin(), found.begin() + std::ptrdiff_t(count), found.end(), std::greater<>());
    for (size_t k = 0; k < count; ++k) packed[glm::length_t(k / 4)] |= found[k].second << (8 * (k % 4));
    return uint32_t(count);
}

struct ResolvePush {
    uint32_t emissive, normal, albedo; ///< the face as drawn (bindless 2D)
    uint32_t scale;                    ///< drawn texels per cube texel, each way
};

struct BlurPush {
    uint32_t source, slot, face, taps;
    float radius; ///< tangent of the blur cone's half angle
    float pad[3];
};

uint64_t hashBytes(uint64_t h, const void* data, size_t size)
{
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

/// Bytes of a cube's three pictures in a copy buffer: emitted light, normals, base colour, each six faces.
struct CubeLayout {
    VkDeviceSize emissive, normal, albedo, size;
};
CubeLayout cubeLayout(uint32_t faceSize)
{
    const VkDeviceSize texels = VkDeviceSize(6) * faceSize * faceSize;
    return {0, texels * 8, texels * 16, texels * 20};
}

VkBufferImageCopy cubeRegion(VkDeviceSize offset, uint32_t slot, uint32_t faceSize)
{
    VkBufferImageCopy region{};
    region.bufferOffset = offset;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, slot * 6, 6};
    region.imageExtent = {faceSize, faceSize, 1};
    return region;
}

/// Looks in a row that must find the same surroundings before a cube is loaded
/// or captured to be kept: a scene arrives over several frames.
constexpr uint32_t kSettledLooks = 20;

struct Candidate {
    const ReflectionProbeBox* box;
    float distance;
    uint64_t key;
    int slot = -1;
};

} // namespace

bool ReflectionProbeCube::valid() const
{
    const size_t values = size_t(6) * faceSize * faceSize * 4;
    return values > 0 && emissive.size() == values && normal.size() == values && albedo.size() == values;
}

ReflectionProbeCube ReflectionProbeCube::resized(uint32_t size) const
{
    if (size == faceSize || size == 0 || !valid()) return *this;
    ReflectionProbeCube out;
    out.box = box;
    out.surroundings = surroundings;
    out.faceSize = size;
    const size_t texels = size_t(6) * size * size;
    out.emissive.resize(texels * 4);
    out.normal.resize(texels * 4);
    out.albedo.resize(texels * 4);
    const uint32_t step = std::max(faceSize / size, 1u);
    for (uint32_t face = 0; face < 6; ++face)
        for (uint32_t y = 0; y < size; ++y)
            for (uint32_t x = 0; x < size; ++x) {
                const size_t to = ((size_t(face) * size + y) * size + x) * 4;
                // The texels this one covers: averaged by how much of each is a
                // surface (as probe_resolve.frag does). Roughness and metallic
                // share a number, so they come from the one that has most.
                glm::vec4 light(0.0f), colour(0.0f);
                glm::vec3 n(0.0f);
                float cover = 0.0f;
                int most = -1;
                uint16_t material = 0;
                for (uint32_t v = 0; v < step; ++v)
                    for (uint32_t u = 0; u < step; ++u) {
                        const uint32_t sx = x * faceSize / size + u, sy = y * faceSize / size + v;
                        const size_t from = ((size_t(face) * faceSize + sy) * faceSize + sx) * 4;
                        const int c = albedo[from + 3];
                        if (c == 0) continue;
                        const float w = float(c);
                        cover += w;
                        for (int k = 0; k < 4; ++k) light[k] += w * glm::unpackHalf1x16(emissive[from + size_t(k)]);
                        for (int k = 0; k < 3; ++k) {
                            n[k] += w * glm::unpackHalf1x16(normal[from + size_t(k)]);
                            colour[k] += w * float(albedo[from + size_t(k)]) * float(albedo[from + size_t(k)]);
                        }
                        if (c > most) {
                            most = c;
                            material = normal[from + 3];
                        }
                    }
                if (cover <= 0.0f) {
                    out.emissive[to + 3] = glm::packHalf1x16(kSkyDistance);
                    continue;
                }
                n = glm::dot(n, n) > 1e-4f * cover * cover ? glm::normalize(n) : glm::vec3(0.0f, 1.0f, 0.0f);
                for (int k = 0; k < 4; ++k) out.emissive[to + size_t(k)] = glm::packHalf1x16(light[k] / cover);
                for (int k = 0; k < 3; ++k) {
                    out.normal[to + size_t(k)] = glm::packHalf1x16(n[k]);
                    out.albedo[to + size_t(k)] = uint8_t(std::lround(std::sqrt(colour[k] / cover)));
                }
                out.normal[to + 3] = material;
                out.albedo[to + 3] = uint8_t(std::clamp(std::lround(cover / float(step * step)), 1l, 255l));
            }
    return out;
}

bool ReflectionProbeCube::isOf(const ReflectionProbeBox& o) const
{
    auto same = [](const glm::vec3& a, const glm::vec3& b) { return glm::all(glm::lessThan(glm::abs(a - b), glm::vec3(0.005f))); };
    return same(box.center, o.center) && same(box.halfExtents, o.halfExtents) && same(box.capture, o.capture) && same(box.axes[0], o.axes[0]) &&
           same(box.axes[1], o.axes[1]) && same(box.axes[2], o.axes[2]);
}

ReflectionProbePass::ReflectionProbePass() : RenderPass("Reflection probes", RenderStage::Shadow, 20) {}

ReflectionProbePass::~ReflectionProbePass()
{
    for (Slot& slot : m_slots) slot.loading.cancel();
    for (Slot& slot : m_slots) slot.loading.wait();
    for (jobs::Handle& h : m_saving) h.wait(); // (a kept cube is written whole)
    renderer().device().destroyBuffer(m_readback.buffer);
    renderer().destroyPipeline(m_relightPipeline);
    renderer().destroyPipeline(m_blurPipeline);
    renderer().destroyPipeline(m_resolvePipeline);
}

void ReflectionProbePass::createTextures()
{
    const int wanted = renderer().settings().reflectionProbes.resolution;
    const uint32_t size = wanted <= 32 ? 32 : wanted <= 64 ? 64 : 128;
    if (size == m_faceSize) return;
    m_faceSize = size;
    RenderGraph& g = renderer().graph();
    auto make = [&g](TextureId& id, const char* name, const GraphTextureDesc& desc) {
        if (id == kNoTexture) id = g.createTexture(name, desc);
        else g.recreateTexture(id, desc);
    };
    GraphTextureDesc cube;
    cube.width = cube.height = m_faceSize;
    cube.layers = 6 * kProbeCubeSlots;
    cube.viewType = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    cube.perLayerViews = true;
    cube.sampler = SamplerType::LinearClamp;
    cube.format = Renderer::kSceneAlbedoFormat;
    make(m_albedo, "ProbeAlbedo", cube);
    cube.format = Renderer::kSceneNormalFormat;
    make(m_normal, "ProbeNormal", cube);
    cube.format = Renderer::kSceneColorFormat;
    make(m_emissive, "ProbeEmissive", cube); // (a = distance from the capture point)
    make(m_lit, "ProbeLit", cube);
    GraphTextureDesc depth;
    depth.format = Renderer::kShadowFormat;
    depth.width = depth.height = m_faceSize * kCaptureScale;
    make(m_depth, "ProbeCaptureDepth", depth);
    GraphTextureDesc draw;
    draw.width = draw.height = m_faceSize * kCaptureScale;
    draw.sampler = SamplerType::LinearClamp;
    draw.format = Renderer::kSceneColorFormat;
    make(m_drawEmissive, "ProbeDrawEmissive", draw);
    draw.format = Renderer::kSceneNormalFormat;
    make(m_drawNormal, "ProbeDrawNormal", draw);
    draw.format = Renderer::kSceneAlbedoFormat;
    make(m_drawAlbedo, "ProbeDrawAlbedo", draw);
    // Every cube starts over (kept ones load again).
    m_cleared = false;
    for (Slot& s : m_slots) s = Slot{};
    m_camera = CameraProbe{};
}

void ReflectionProbePass::setup(RenderGraph& g)
{
    createTextures();
    GraphTextureDesc cube;
    cube.width = cube.height = kBlurSize;
    cube.layers = 6 * kProbeCubeSlots;
    cube.viewType = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    cube.perLayerViews = true;
    cube.sampler = SamplerType::LinearClamp;
    cube.format = Renderer::kSceneColorFormat;
    for (uint32_t l = 0; l < kReflectionProbeBlurLevels; ++l) m_blur[l] = g.createTexture("ProbeBlur" + std::to_string(l + 1), cube);

    m_relightPipeline = renderer().createFullscreenPipeline({.fragment = "probe_relight.frag", .colorFormats = {Renderer::kSceneColorFormat}});
    m_blurPipeline = renderer().createFullscreenPipeline({.fragment = "probe_blur.frag", .colorFormats = {Renderer::kSceneColorFormat}});
    m_resolvePipeline = renderer().createFullscreenPipeline(
        {.fragment = "probe_resolve.frag",
         .colorFormats = {Renderer::kSceneColorFormat, Renderer::kSceneNormalFormat, Renderer::kSceneAlbedoFormat}});
}

void ReflectionProbePass::setStore(ReflectionProbeStore store)
{
    m_store = std::move(store);
    invalidate();
    m_trustStore = true;
}

void ReflectionProbePass::invalidate()
{
    for (Slot& s : m_slots) s = Slot{};
    m_camera = CameraProbe{};
    m_trustStore = false;
    m_kept.clear();
}

bool ReflectionProbePass::ready(const void* probe) const
{
    for (const Slot& s : m_slots)
        if (s.probe == probe) return s.lit && !s.stale && s.shown >= 1.0f;
    return false;
}

bool ReflectionProbePass::busy() const
{
    if (m_readback.active) return true;
    if (std::any_of(m_saving.begin(), m_saving.end(), [](const jobs::Handle& h) { return !h.done(); })) return true;
    return std::any_of(m_slots.begin(), m_slots.end(), [](const Slot& s) { return s.probe && (s.stale || s.save || !s.lit); });
}

void ReflectionProbePass::advance(Slot& s, const std::function<uint64_t(const ReflectionProbeBox&)>& surroundings, int& looks)
{
    if (s.source == Source::New) {
        if (m_store.save) {
            // Kept cubes are of a place that is all there: wait until what
            // stands around the probe stops changing.
            if (renderer().loadingFrames()) return;
            if (looks <= 0) return;
            --looks;
            const uint64_t now = surroundings(s.box);
            s.settled = now == s.surroundings ? s.settled + 1 : 0;
            s.surroundings = now;
            if (s.settled < kSettledLooks) return;
        }
        const auto kept = m_kept.find(s.cookId);
        const bool current = kept != m_kept.end() ? kept->second == s.box.revision : (m_trustStore && s.box.revision == 0);
        if (!m_store.load || !current) {
            s.source = Source::Capture;
            return;
        }
        s.source = Source::Loading;
        s.loaded = std::make_shared<std::optional<ReflectionProbeCube>>();
        s.loading = jobs::submit([out = s.loaded, load = m_store.load, id = s.cookId](const std::atomic<bool>& cancelled) {
            if (!cancelled) *out = load(id);
        });
        return;
    }
    if (s.source != Source::Loading || !s.loading.done()) return;
    const std::optional<ReflectionProbeCube>& cube = *s.loaded;
    bool use = cube && cube->valid() && cube->isOf(s.box);
    // (Where cubes are kept, one of other surroundings or of fewer texels is replaced.)
    if (use && m_store.save) use = cube->surroundings == s.surroundings && cube->faceSize >= m_faceSize;
    s.source = use ? Source::Upload : Source::Capture;
    if (!use) s.loaded.reset();
}

void ReflectionProbePass::finishReadback()
{
    std::erase_if(m_saving, [](const jobs::Handle& h) { return h.done(); });
    if (!m_readback.active || renderer().frameNumber() <= m_readback.frame + Device::kFramesInFlight) return;
    m_readback.active = false;
    if (!m_store.save) return;
    auto cube = std::make_shared<ReflectionProbeCube>(std::move(m_readback.cube));
    const CubeLayout layout = cubeLayout(cube->faceSize);
    const auto* bytes = static_cast<const uint8_t*>(m_readback.buffer.mapped);
    const size_t values = size_t(layout.size - layout.albedo);
    cube->emissive.resize(values);
    cube->normal.resize(values);
    cube->albedo.resize(values);
    std::memcpy(cube->emissive.data(), bytes + layout.emissive, values * 2);
    std::memcpy(cube->normal.data(), bytes + layout.normal, values * 2);
    std::memcpy(cube->albedo.data(), bytes + layout.albedo, values);
    m_saving.push_back(jobs::submit([cube, save = m_store.save, id = m_readback.cookId](const std::atomic<bool>&) { save(id, *cube); }));
    m_kept[m_readback.cookId] = m_readback.revision;
    ++m_saves;
}

void ReflectionProbePass::schedule(FrameData& frame, const std::function<uint64_t(const ReflectionProbeBox&)>& surroundings)
{
    finishReadback();
    frame.probeCapture = ProbeCaptureView{};
    frame.globals.reflectionProbeInfo = glm::uvec4(0);
    frame.globals.reflectionProbeBlur = glm::uvec4(0);
    frame.globals.probeCapture = glm::vec4(0.0f);
    frame.globals.cameraProbe = glm::vec4(0.0f);
    frame.stats.reflectionProbes = 0;
    m_job = Job{};
    const ReflectionProbeSettings& settings = renderer().settings().reflectionProbes;
    if (!enabled || !settings.enabled || m_lit == kNoTexture) return;
    createTextures(); // (the resolution setting may have changed)

    // --- The probes nearest the camera -----------------------------------------
    std::vector<Candidate> near;
    for (const ReflectionProbeBox& box : frame.reflectionProbeBoxes) {
        Candidate c{};
        c.box = &box;
        c.distance = std::max(0.0f, glm::length(box.center - frame.camera.position) - glm::length(box.halfExtents));
        uint64_t key = 1469598103934665603ull;
        key = hashBytes(key, &box.center, sizeof(box.center));
        key = hashBytes(key, &box.halfExtents, sizeof(box.halfExtents));
        key = hashBytes(key, &box.capture, sizeof(box.capture));
        key = hashBytes(key, box.axes, sizeof(box.axes));
        c.key = hashBytes(key, &box.revision, sizeof(box.revision));
        if (box.halfExtents.x > 0.0f && box.halfExtents.y > 0.0f && box.halfExtents.z > 0.0f) near.push_back(c);
    }
    std::sort(near.begin(), near.end(), [](const Candidate& a, const Candidate& b) { return a.distance < b.distance; });
    const size_t most = size_t(std::clamp(settings.maxActive, 1, int(kMaxReflectionProbes)));
    if (near.size() > most) near.resize(most);

    // --- Their cubes: a probe keeps its slot while it is among the nearest -------
    for (Slot& s : m_slots) s.seen = false;
    for (Candidate& c : near)
        for (size_t i = 0; i < m_slots.size(); ++i) {
            Slot& s = m_slots[i];
            if (s.probe != c.box->id || s.cookId != c.box->cookId) continue;
            if (s.key != c.key) {
                // Moved, resized or refreshed: from the start, but what it shows stays until the new cube is lit.
                s.key = c.key;
                s.source = Source::New;
                s.captured = s.settled = 0;
                s.stale = true;
                s.save = false;
                s.loaded.reset();
            }
            c.slot = int(i);
            s.seen = true;
            break;
        }
    auto fresh = [](const Candidate& c) {
        Slot s;
        s.probe = c.box->id;
        s.cookId = c.box->cookId;
        s.key = c.key;
        s.seen = true;
        return s;
    };
    for (Candidate& c : near) {
        if (c.slot >= 0) continue;
        for (size_t i = 0; i < m_slots.size(); ++i)
            if (!m_slots[i].seen) {
                m_slots[i] = fresh(c);
                c.slot = int(i);
                break;
            }
    }
    for (Slot& s : m_slots)
        if (!s.seen) s = Slot{};
    int looks = 4; // (each goes through the scene's renderers)
    for (const Candidate& c : near) {
        Slot& s = m_slots[size_t(c.slot)];
        s.position = c.box->capture;
        s.box = *c.box;
        advance(s, surroundings, looks);
    }
    if (watchSurroundings && m_store.save) {
        // One probe a frame: did what stands around it change, and stop changing?
        for (uint32_t step = 0; step < kMaxReflectionProbes; ++step) {
            const uint32_t i = (m_watchCursor + step) % kMaxReflectionProbes;
            Slot& s = m_slots[i];
            if (s.source != Source::Held || s.stale) continue;
            m_watchCursor = i + 1;
            const uint64_t now = surroundings(s.box);
            if (now == s.surroundings) {
                s.changedTo = 0;
            } else if (now != s.changedTo) {
                s.changedTo = now;
            } else {
                s.surroundings = now;
                s.changedTo = 0;
                s.source = Source::Capture;
                s.captured = 0;
                s.stale = true;
            }
            break;
        }
    }

    // --- What shaders read: the probes with a lit cube ------------------------------
    uint32_t count = 0;
    for (const Candidate& c : near) {
        Slot& slot = m_slots[size_t(c.slot)];
        if (!slot.lit) continue;
        slot.shown = std::min(1.0f, slot.shown + frame.deltaTime / 0.25f);
        GpuReflectionProbe& g = frame.globals.reflectionProbes[count++];
        const ReflectionProbeBox& box = *c.box;
        for (int a = 0; a < 3; ++a) g.rows[a] = glm::vec4(box.axes[a], -glm::dot(box.axes[a], box.center));
        const glm::vec3& half = box.halfExtents;
        g.halfExtents = glm::vec4(half, std::clamp(box.fade, 0.01f, std::min({half.x, half.y, half.z})));
        g.capture = glm::vec4(box.capture, float(c.slot));
        g.params = glm::vec4(box.intensity, settings.diffuse ? std::clamp(box.diffuse, 0.0f, 1.0f) : 0.0f, slot.shown, 0.0f);
    }
    RenderGraph& graph = renderer().graph();
    frame.globals.reflectionProbeInfo = glm::uvec4(count, graph.sampled(m_lit), 0, 0);
    for (uint32_t l = 0; l < kReflectionProbeBlurLevels; ++l) frame.globals.reflectionProbeBlur[int(l)] = graph.sampled(m_blur[l]);
    frame.stats.reflectionProbes = count;
    if (!m_cleared) return; // (the cubes are cleared first: execute)

    // --- The camera probe: what shaders read, and its fade ---------------------------
    CameraProbe& cam = m_camera;
    if (!settings.cameraProbe) cam = CameraProbe{};
    if (cam.shown >= 0) {
        cam.age += frame.deltaTime;
        cam.blend = cam.hasOlder ? std::min(1.0f, cam.blend + frame.deltaTime / 0.25f) : 1.0f;
        const float newer = float(kMaxReflectionProbes + uint32_t(cam.shown)), older = float(kMaxReflectionProbes + uint32_t(1 - cam.shown));
        frame.globals.cameraProbe = glm::vec4(cam.hasOlder ? older : newer, newer, cam.blend, std::max(settings.cameraProbeRange, 0.0f));
    }

    // --- This frame's work: a face to capture, else faces to light ----------------
    auto capture = [&](uint32_t slot, uint32_t face, const glm::vec3& at, bool camera) {
        m_job = {Job::Kind::Capture, slot, face, 1, false, false, camera, false, at};
        ProbeCaptureView& view = frame.probeCapture;
        view.active = true;
        view.position = at;
        view.minSize = 0.384f / float(m_faceSize); // (under about half a texel)
        const float nearPlane = camera ? std::clamp(settings.cameraProbeNear, kNear, 50.0f) : kNear;
        view.viewProj = glm::perspective(glm::radians(90.0f), 1.0f, nearPlane, kFar) * glm::lookAt(at, at + kDirs[face], kUps[face]);
        view.frustum = Frustum::fromMatrix(view.viewProj);
        if (frame.lights) frame.lights->shadowViews[kProbeCaptureView] = view.viewProj;
        frame.globals.probeCapture = glm::vec4(at, 0.0f);
    };
    // The boxes first: they are read or captured once.
    for (const Candidate& c : near)
        if (m_slots[size_t(c.slot)].source == Source::Upload) {
            m_job = {Job::Kind::Upload, uint32_t(c.slot), 0, 6, false, false, false, false, c.box->capture};
            return;
        }
    for (const Candidate& c : near) {
        const Slot& s = m_slots[size_t(c.slot)];
        if (s.source == Source::Capture) return capture(uint32_t(c.slot), s.captured, c.box->capture, false);
    }
    // A cube with new surfaces: all of it now, twice (the second time with the first's bounce).
    for (const Candidate& c : near)
        if (const Slot& s = m_slots[size_t(c.slot)]; s.source == Source::Held && s.stale) {
            m_job = {Job::Kind::Relight, uint32_t(c.slot), 0, 6, true, true, false, false, c.box->capture};
            return;
        }
    // A captured cube to be kept: copied to the CPU, one at a time.
    if (m_store.save && !m_readback.active)
        for (const Candidate& c : near)
            if (m_slots[size_t(c.slot)].save) {
                m_job = {Job::Kind::Save, uint32_t(c.slot), 0, 6, false, false, false, false, c.box->capture};
                return;
            }
    // The next faces of the round over the boxes.
    Job round;
    if (settings.relightFaces > 0)
        for (uint32_t step = 0; step < kMaxReflectionProbes; ++step) {
            const uint32_t i = (m_cursor + step) % kMaxReflectionProbes;
            if (!m_slots[i].seen || !m_slots[i].lit || m_slots[i].stale) continue;
            const uint32_t faces = std::min(uint32_t(settings.relightFaces), 6u - m_slots[i].relightFace);
            round = {Job::Kind::Relight, i, m_slots[i].relightFace, faces, m_slots[i].relightFace + faces >= 6, false, false, true, m_slots[i].position};
            break;
        }
    // The camera probe: six faces into its spare cube, then light it and fade it in.
    if (settings.cameraProbe) {
        const uint32_t spare = kMaxReflectionProbes + uint32_t(cam.shown < 0 ? 0 : 1 - cam.shown);
        if (cam.capturing) {
            if (cam.captured < 6) return capture(spare, cam.captured, cam.pending, true);
            m_job = {Job::Kind::Relight, spare, 0, 6, true, true, true, false, cam.pending};
            return;
        }
        const bool due = cam.shown < 0 || glm::distance(frame.camera.position, cam.position) > settings.cameraProbeStep ||
                         cam.age > settings.cameraProbeInterval;
        const bool boxesFirst = cam.owesRound && round.kind != Job::Kind::None;
        if (due && cam.blend >= 1.0f && !boxesFirst) {
            cam.capturing = true;
            cam.captured = 0;
            cam.pending = frame.camera.position;
            return capture(spare, 0, cam.pending, true);
        }
    }
    cam.owesRound = false;
    m_job = round;
}

void ReflectionProbePass::declare(PassBuilder& b)
{
    if (!m_cleared) {
        b.use(m_lit, Access::ColorAttachment);
        for (TextureId t : m_blur) b.use(t, Access::ColorAttachment);
        return;
    }
    if (m_job.kind == Job::Kind::Capture) {
        b.use(m_drawEmissive, Access::ColorAttachment);
        b.use(m_drawNormal, Access::ColorAttachment);
        b.use(m_drawAlbedo, Access::ColorAttachment);
        b.use(m_emissive, Access::ColorAttachment);
        b.use(m_normal, Access::ColorAttachment);
        b.use(m_albedo, Access::ColorAttachment);
        b.use(m_depth, Access::DepthAttachment);
        // (the materials' forward programs are bound with the shadow maps, lit or not)
        b.use(renderer().dirShadowMap(), Access::Sampled);
        b.use(renderer().pointShadowMap(), Access::Sampled);
    } else if (m_job.kind == Job::Kind::Upload || m_job.kind == Job::Kind::Save) {
        const Access access = m_job.kind == Job::Kind::Upload ? Access::TransferDst : Access::TransferSrc;
        b.use(m_emissive, access);
        b.use(m_normal, access);
        b.use(m_albedo, access);
    } else if (m_job.kind == Job::Kind::Relight) {
        b.use(m_emissive, Access::Sampled);
        b.use(m_normal, Access::Sampled);
        b.use(m_albedo, Access::Sampled);
        b.use(renderer().dirShadowMap(), Access::Sampled);
        b.use(renderer().pointShadowMap(), Access::Sampled);
        b.use(m_lit, Access::ColorAttachment);
        for (TextureId t : m_blur) b.use(t, Access::Sampled);
    }
}

void ReflectionProbePass::execute(RenderContext& ctx)
{
    Renderer& r = renderer();
    RenderGraph& g = *ctx.graph;
    if (!m_cleared) {
        // Black until lit (and a layout shaders can sample from then on).
        for (int layer = 0; layer < int(6 * kProbeCubeSlots); ++layer) {
            ctx.beginRendering({{m_lit, true, glm::vec4(0.0f), layer}});
            ctx.endRendering();
            for (TextureId t : m_blur) {
                ctx.beginRendering({{t, true, glm::vec4(0.0f), layer}});
                ctx.endRendering();
            }
        }
        g.transition(ctx.cmd, m_lit, Access::Sampled);
        for (TextureId t : m_blur) g.transition(ctx.cmd, t, Access::Sampled);
        m_cleared = true;
        return;
    }
    if (m_job.kind == Job::Kind::None) return;

    if (m_job.kind == Job::Kind::Upload) return executeUpload(ctx);
    if (m_job.kind == Job::Kind::Save) return executeSave(ctx);
    if (m_job.kind == Job::Kind::Capture) {
        const ProbeCaptureView& view = ctx.frame->probeCapture;
        if (!view.active) return;
        // Everything the face sees, or nothing: a pipeline still compiling
        // would leave a hole in the cube for good, so the face waits for it.
        std::vector<uint32_t> items;
        bool ready = r.instances().pipelinesReady(PassKind::Capture);
        for (uint32_t i = 0; i < ctx.frame->items.size(); ++i) {
            const DrawItem& item = ctx.frame->items[i];
            // (not what bends or walks: a probe is of the place, not of who is in it; nor what is under half a texel from there)
            if (item.instanced || item.deforming || !capturable(item.material->shader().desc()) || !view.frustum.intersects(item.bounds)) continue;
            const glm::vec3 centre = (item.bounds.min + item.bounds.max) * 0.5f;
            if (glm::length(item.bounds.max - centre) < view.minSize * glm::length(centre - view.position)) continue;
            if (!item.material->shader().pipeline(PassKind::Capture)) ready = false;
            items.push_back(i);
        }
        if (!ready) return;
        ctx.beginRendering({{m_drawEmissive, true, glm::vec4(0.0f, 0.0f, 0.0f, kSkyDistance)},
                            {m_drawNormal, true, glm::vec4(0.0f)},
                            {m_drawAlbedo, true, glm::vec4(0.0f)}},
                           {m_depth, true, 1.0f});
        DrawState state;
        for (uint32_t i : items) r.drawItem(ctx, ctx.frame->items[i], PassKind::Capture, kProbeCaptureView, 0, kDrawFlagCapture, state);
        if (view.cullView != 0xFFFFFFFFu) r.instances().draw(ctx, view.cullView, PassKind::Capture, kProbeCaptureView, state);
        ctx.endRendering();
        // Averaged down into the cube's face, with each texel's cover (probe_resolve.frag).
        g.transition(ctx.cmd, m_drawEmissive, Access::Sampled);
        g.transition(ctx.cmd, m_drawNormal, Access::Sampled);
        g.transition(ctx.cmd, m_drawAlbedo, Access::Sampled);
        const int layer = int(m_job.slot * 6 + m_job.face);
        ctx.fullscreen({{m_emissive, false, glm::vec4(0.0f), layer}, {m_normal, false, glm::vec4(0.0f), layer}, {m_albedo, false, glm::vec4(0.0f), layer}},
                       m_resolvePipeline, ResolvePush{g.sampled(m_drawEmissive), g.sampled(m_drawNormal), g.sampled(m_drawAlbedo), kCaptureScale});
        ++m_captures;
        if (m_job.camera) {
            ++m_camera.captured;
        } else if (Slot& s = m_slots[m_job.slot]; ++s.captured == 6) {
            s.source = Source::Held;
            s.save = m_store.save != nullptr;
        }
        return;
    }

    // --- Light the captured texels (probe_relight.frag), then the blurred copies,
    // each from the one before (probe_blur.frag). A new cube goes round twice:
    // the second time its own blurred light is its bounce.
    // (cone half angles for roughness 0.25, 0.5, 0.75, 1: what each adds to the level before)
    const float radius[kReflectionProbeBlurLevels] = {0.12f, 0.42f, 0.9f, 1.8f};
    for (int pass = 0; pass < (m_job.twice ? 2 : 1); ++pass) {
        RelightPush push{};
        push.albedo = g.sampled(m_albedo);
        push.normal = g.sampled(m_normal);
        push.emissive = g.sampled(m_emissive);
        push.bounce = g.sampled(m_blur[kReflectionProbeBlurLevels - 1]);
        push.slot = m_job.slot;
        push.flags = (m_job.hadLight || pass > 0) ? 1u : 0u;
        push.capture = glm::vec4(m_job.position, 0.0f);
        push.lampCount = pickLamps(*ctx.frame, m_job.position, push.lamps);
        if (pass > 0) g.transition(ctx.cmd, m_lit, Access::ColorAttachment);
        for (uint32_t f = m_job.face; f < m_job.face + m_job.faces && f < 6; ++f) {
            push.face = f;
            ctx.fullscreen({{m_lit, false, glm::vec4(0.0f), int(m_job.slot * 6 + f)}}, m_relightPipeline, push);
            ++m_relights;
        }
        g.transition(ctx.cmd, m_lit, Access::Sampled);
        if (!m_job.blur) continue;
        for (uint32_t l = 0; l < kReflectionProbeBlurLevels; ++l) {
            BlurPush blur{};
            blur.source = g.sampled(l == 0 ? m_lit : m_blur[l - 1]);
            blur.slot = m_job.slot;
            blur.taps = 32;
            blur.radius = radius[l];
            g.transition(ctx.cmd, m_blur[l], Access::ColorAttachment);
            for (uint32_t f = 0; f < 6; ++f) {
                blur.face = f;
                ctx.fullscreen({{m_blur[l], false, glm::vec4(0.0f), int(m_job.slot * 6 + f)}}, m_blurPipeline, blur);
            }
            g.transition(ctx.cmd, m_blur[l], Access::Sampled);
        }
    }
    if (m_job.camera) {
        // The spare cube is ready: show it, fading in over the one before.
        CameraProbe& cam = m_camera;
        cam.hasOlder = cam.shown >= 0;
        cam.shown = int(m_job.slot - kMaxReflectionProbes);
        cam.blend = cam.hasOlder ? 0.0f : 1.0f;
        cam.position = m_job.position;
        cam.age = 0.0f;
        cam.capturing = false;
        cam.owesRound = true;
        return;
    }
    Slot& slot = m_slots[m_job.slot];
    slot.relightFace = (m_job.face + m_job.faces) % 6;
    if (!m_job.blur) return;
    slot.lit = true;
    slot.stale = false;
    m_cursor = (m_job.slot + 1) % kMaxReflectionProbes;
}

void ReflectionProbePass::executeUpload(RenderContext& ctx)
{
    Slot& s = m_slots[m_job.slot];
    if (!s.loaded || !*s.loaded) return;
    const ReflectionProbeCube cube = (*s.loaded)->resized(m_faceSize);
    s.loaded.reset();
    Device& device = renderer().device();
    const CubeLayout layout = cubeLayout(m_faceSize);
    Buffer staging = device.createBuffer(layout.size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryUsage::CpuToGpu, "reflection probe upload");
    auto* bytes = static_cast<uint8_t*>(staging.mapped);
    std::memcpy(bytes + layout.emissive, cube.emissive.data(), cube.emissive.size() * 2);
    std::memcpy(bytes + layout.normal, cube.normal.data(), cube.normal.size() * 2);
    std::memcpy(bytes + layout.albedo, cube.albedo.data(), cube.albedo.size());
    for (const auto& [texture, offset] : {std::pair(m_emissive, layout.emissive), std::pair(m_normal, layout.normal), std::pair(m_albedo, layout.albedo)}) {
        const VkBufferImageCopy region = cubeRegion(offset, m_job.slot, m_faceSize);
        vkCmdCopyBufferToImage(ctx.cmd, staging.handle, ctx.graph->get(texture).image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    }
    device.deferDestroy([&device, staging]() mutable { device.destroyBuffer(staging); });
    s.source = Source::Held;
    ++m_loads;
}

void ReflectionProbePass::executeSave(RenderContext& ctx)
{
    Slot& s = m_slots[m_job.slot];
    Device& device = renderer().device();
    const CubeLayout layout = cubeLayout(m_faceSize);
    if (m_readback.buffer.size < layout.size) {
        device.destroyBuffer(m_readback.buffer); // (no copy into it is under way: one at a time)
        m_readback.buffer = device.createBuffer(layout.size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUsage::GpuToCpu, "reflection probe readback");
    }
    for (const auto& [texture, offset] : {std::pair(m_emissive, layout.emissive), std::pair(m_normal, layout.normal), std::pair(m_albedo, layout.albedo)}) {
        const VkBufferImageCopy region = cubeRegion(offset, m_job.slot, m_faceSize);
        vkCmdCopyImageToBuffer(ctx.cmd, ctx.graph->get(texture).image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_readback.buffer.handle, 1, &region);
    }
    m_readback.active = true;
    m_readback.frame = ctx.frame->frameNumber;
    m_readback.cookId = s.cookId;
    m_readback.revision = s.box.revision;
    m_readback.cube = ReflectionProbeCube{};
    m_readback.cube.box = s.box;
    m_readback.cube.surroundings = s.surroundings;
    m_readback.cube.faceSize = m_faceSize;
    s.save = false;
}

void ReflectionProbePass::onGui()
{
    uint32_t used = 0, lit = 0;
    for (const Slot& s : m_slots) {
        used += s.probe ? 1 : 0;
        lit += s.lit ? 1 : 0;
    }
    ImGui::Text("%u probes (%u lit), %u faces captured, %u lit", used, lit, m_captures, m_relights);
    ImGui::Text("%u cubes loaded, %u kept; faces of %u texels", m_loads, m_saves, m_faceSize);
    ReflectionProbeSettings& settings = renderer().settings().reflectionProbes;
    ImGui::Checkbox("Enabled##probes", &settings.enabled);
    for (const int size : {32, 64, 128}) {
        if (ImGui::RadioButton((std::to_string(size) + "##probeface").c_str(), int(m_faceSize) == size)) settings.resolution = size;
        ImGui::SameLine();
    }
    ImGui::TextUnformatted("Texels across a face");
    ImGui::SliderInt("Nearest probes kept", &settings.maxActive, 1, int(kMaxReflectionProbes));
    ImGui::SliderInt("Faces lit again per frame", &settings.relightFaces, 0, 6);
    ImGui::Checkbox("Camera probe", &settings.cameraProbe);
    ImGui::SliderFloat("Camera probe range (m)", &settings.cameraProbeRange, 0.0f, 200.0f);
    ImGui::SliderFloat("Camera probe step (m)", &settings.cameraProbeStep, 0.25f, 20.0f);
    ImGui::SliderFloat("Camera probe near (m)", &settings.cameraProbeNear, 0.05f, 10.0f);
    ImGui::SliderFloat("Camera probe interval (s)", &settings.cameraProbeInterval, 0.1f, 10.0f);
    if (ImGui::Button("Capture all again")) invalidate();
}

} // namespace ve
