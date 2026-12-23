#include "ve/render/ReflectionProbes.hpp"

#include "ve/render/FrameData.hpp"
#include "ve/render/Renderer.hpp"

#include <imgui.h>

#include <glm/gtc/matrix_transform.hpp>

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

struct Candidate {
    const ReflectionProbeBox* box;
    float distance;
    uint64_t key;
    int slot = -1;
};

} // namespace

ReflectionProbePass::ReflectionProbePass() : RenderPass("Reflection probes", RenderStage::Shadow, 20) {}

ReflectionProbePass::~ReflectionProbePass()
{
    renderer().destroyPipeline(m_relightPipeline);
    renderer().destroyPipeline(m_blurPipeline);
    renderer().destroyPipeline(m_resolvePipeline);
}

void ReflectionProbePass::setup(RenderGraph& g)
{
    GraphTextureDesc cube;
    cube.width = cube.height = kFaceSize;
    cube.layers = 6 * kProbeCubeSlots;
    cube.viewType = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    cube.perLayerViews = true;
    cube.sampler = SamplerType::LinearClamp;
    cube.format = Renderer::kSceneAlbedoFormat;
    m_albedo = g.createTexture("ProbeAlbedo", cube);
    cube.format = Renderer::kSceneNormalFormat;
    m_normal = g.createTexture("ProbeNormal", cube);
    cube.format = Renderer::kSceneColorFormat;
    m_emissive = g.createTexture("ProbeEmissive", cube); // (a = distance from the capture point)
    m_lit = g.createTexture("ProbeLit", cube);
    cube.width = cube.height = kBlurSize;
    for (uint32_t l = 0; l < kReflectionProbeBlurLevels; ++l) m_blur[l] = g.createTexture("ProbeBlur" + std::to_string(l + 1), cube);
    GraphTextureDesc depth;
    depth.format = Renderer::kShadowFormat;
    depth.width = depth.height = kFaceSize * kCaptureScale;
    m_depth = g.createTexture("ProbeCaptureDepth", depth);
    GraphTextureDesc draw;
    draw.width = draw.height = kFaceSize * kCaptureScale;
    draw.sampler = SamplerType::LinearClamp;
    draw.format = Renderer::kSceneColorFormat;
    m_drawEmissive = g.createTexture("ProbeDrawEmissive", draw);
    draw.format = Renderer::kSceneNormalFormat;
    m_drawNormal = g.createTexture("ProbeDrawNormal", draw);
    draw.format = Renderer::kSceneAlbedoFormat;
    m_drawAlbedo = g.createTexture("ProbeDrawAlbedo", draw);

    m_relightPipeline = renderer().createFullscreenPipeline({.fragment = "probe_relight.frag", .colorFormats = {Renderer::kSceneColorFormat}});
    m_blurPipeline = renderer().createFullscreenPipeline({.fragment = "probe_blur.frag", .colorFormats = {Renderer::kSceneColorFormat}});
    m_resolvePipeline = renderer().createFullscreenPipeline(
        {.fragment = "probe_resolve.frag",
         .colorFormats = {Renderer::kSceneColorFormat, Renderer::kSceneNormalFormat, Renderer::kSceneAlbedoFormat}});
}

void ReflectionProbePass::invalidate()
{
    for (Slot& s : m_slots) s = Slot{};
    m_camera = CameraProbe{};
}

bool ReflectionProbePass::ready(const void* probe) const
{
    for (const Slot& s : m_slots)
        if (s.probe == probe) return s.lit;
    return false;
}

void ReflectionProbePass::schedule(FrameData& frame)
{
    frame.probeCapture = ProbeCaptureView{};
    frame.globals.reflectionProbeInfo = glm::uvec4(0);
    frame.globals.reflectionProbeBlur = glm::uvec4(0);
    frame.globals.probeCapture = glm::vec4(0.0f);
    frame.globals.cameraProbe = glm::vec4(0.0f);
    frame.stats.reflectionProbes = 0;
    m_job = Job{};
    const ReflectionProbeSettings& settings = renderer().settings().reflectionProbes;
    if (!enabled || !settings.enabled || m_lit == kNoTexture) return;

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
        for (size_t i = 0; i < m_slots.size(); ++i)
            if (m_slots[i].probe == c.box->id) {
                if (m_slots[i].key != c.key) m_slots[i] = Slot{c.box->id, c.key}; // moved or resized: capture again
                c.slot = int(i);
                m_slots[i].seen = true;
                break;
            }
    for (Candidate& c : near) {
        if (c.slot >= 0) continue;
        for (size_t i = 0; i < m_slots.size(); ++i)
            if (!m_slots[i].seen) {
                m_slots[i] = Slot{c.box->id, c.key};
                m_slots[i].seen = true;
                c.slot = int(i);
                break;
            }
    }
    for (Slot& s : m_slots)
        if (!s.seen) s = Slot{};
    for (const Candidate& c : near) m_slots[size_t(c.slot)].position = c.box->capture;

    // --- What shaders read: the probes with a lit cube ------------------------------
    uint32_t count = 0;
    for (const Candidate& c : near) {
        if (!m_slots[size_t(c.slot)].lit) continue;
        GpuReflectionProbe& g = frame.globals.reflectionProbes[count++];
        const ReflectionProbeBox& box = *c.box;
        for (int a = 0; a < 3; ++a) g.rows[a] = glm::vec4(box.axes[a], -glm::dot(box.axes[a], box.center));
        const glm::vec3& half = box.halfExtents;
        g.halfExtents = glm::vec4(half, std::clamp(box.fade, 0.01f, std::min({half.x, half.y, half.z})));
        g.capture = glm::vec4(box.capture, float(c.slot));
        g.params = glm::vec4(box.intensity, 0.0f, 0.0f, 0.0f);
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
        const float nearPlane = camera ? std::clamp(settings.cameraProbeNear, kNear, 50.0f) : kNear;
        view.viewProj = glm::perspective(glm::radians(90.0f), 1.0f, nearPlane, kFar) * glm::lookAt(at, at + kDirs[face], kUps[face]);
        view.frustum = Frustum::fromMatrix(view.viewProj);
        if (frame.lights) frame.lights->shadowViews[kProbeCaptureView] = view.viewProj;
        frame.globals.probeCapture = glm::vec4(at, 0.0f);
    };
    // The boxes first: they are captured once.
    for (const Candidate& c : near) {
        const Slot& s = m_slots[size_t(c.slot)];
        if (s.captured < 6) return capture(uint32_t(c.slot), s.captured, c.box->capture, false);
    }
    // A cube that was never lit: all of it now, twice (the second time with the first's bounce).
    for (const Candidate& c : near)
        if (!m_slots[size_t(c.slot)].lit) {
            m_job = {Job::Kind::Relight, uint32_t(c.slot), 0, 6, true, true, false, false, c.box->capture};
            return;
        }
    // The next faces of the round over the boxes.
    Job round;
    if (settings.relightFaces > 0)
        for (uint32_t step = 0; step < kMaxReflectionProbes; ++step) {
            const uint32_t i = (m_cursor + step) % kMaxReflectionProbes;
            if (!m_slots[i].seen || !m_slots[i].lit) continue;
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
        ++(m_job.camera ? m_camera.captured : m_slots[m_job.slot].captured);
        ++m_captures;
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
    m_cursor = (m_job.slot + 1) % kMaxReflectionProbes;
}

void ReflectionProbePass::onGui()
{
    uint32_t used = 0, lit = 0;
    for (const Slot& s : m_slots) {
        used += s.probe ? 1 : 0;
        lit += s.lit ? 1 : 0;
    }
    ImGui::Text("%u probes (%u lit), %u faces captured, %u lit", used, lit, m_captures, m_relights);
    ReflectionProbeSettings& settings = renderer().settings().reflectionProbes;
    ImGui::Checkbox("Enabled##probes", &settings.enabled);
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
