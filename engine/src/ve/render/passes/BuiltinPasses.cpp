#include "ve/render/passes/BuiltinPasses.hpp"

#include "ve/core/Jobs.hpp"

#include "ve/gfx/Pipeline.hpp"
#include "ve/render/Mesh.hpp"
#include "ve/render/Renderer.hpp"

#include <imgui.h>

#include <cstring>
#include <utility>

namespace ve {

namespace {

// 64-bit hash of a point-shadow face's inputs (see RendererSettings::cachePointShadows).
struct FaceHash {
    uint64_t h = 0x9E3779B97F4A7C15ull;
    void add(uint64_t v)
    {
        h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        h *= 0xFF51AFD7ED558CCDull;
        h ^= h >> 33;
    }
    void addBytes(const void* data, size_t size)
    {
        const auto* p = static_cast<const unsigned char*>(data);
        for (; size >= 8; size -= 8, p += 8) {
            uint64_t v;
            std::memcpy(&v, p, 8);
            add(v);
        }
        uint64_t tail = 0;
        std::memcpy(&tail, p, size);
        add(tail);
    }
};

} // namespace

// -----------------------------------------------------------------------------
// InstanceCullPass
// -----------------------------------------------------------------------------

void SkinningPass::execute(RenderContext& ctx)
{
    renderer().skinning().record(ctx.cmd);
}

void InstanceCullPass::declare(PassBuilder& b)
{
    if (!renderer().settings().occlusionCulling) return;
    if (const auto* hiz = graph().findPass<HiZPass>(); hiz && hiz->lastFrame(renderer().frameNumber()))
        for (TextureId t : hiz->textures()) b.use(t, Access::Sampled);
}

void InstanceCullPass::execute(RenderContext& ctx)
{
    const auto* hiz = graph().findPass<HiZPass>();
    renderer().instances().setOcclusion(renderer().settings().occlusionCulling && hiz ? hiz->lastFrame(ctx.frame->frameNumber) : nullptr);
    renderer().instances().recordCulling(ctx.cmd, ctx.frameSlot);
}

void RayTracingPass::execute(RenderContext& ctx)
{
    renderer().rayTracing().record(ctx.cmd, ctx.frameSlot);
}

void RayTracingPass::onGui()
{
    RayTracingSystem& rt = renderer().rayTracing();
    if (!rt.supported()) {
        ImGui::TextDisabled("Not supported by this GPU / driver (or VE_RAY_TRACING=0)");
        return;
    }
    RendererSettings& s = renderer().settings();
    ImGui::Checkbox("Ray tracing", &s.rayTracing);
    ImGui::Checkbox("Ray-traced sun shadows", &s.rayTracedShadows);
    ImGui::SliderFloat("Sun size (deg)", &s.sunAngularDiameter, 0.0f, 5.0f, "%.2f");
    ImGui::SliderFloat("Instance distance (m)", &s.rayTracingDistance, 50.0f, 3000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
    int bias = static_cast<int>(s.rayTracingLodBias);
    if (ImGui::SliderInt("LOD bias", &bias, 0, 3)) s.rayTracingLodBias = static_cast<uint32_t>(bias);
    if (renderer().device().features().opacityMicromaps) ImGui::Checkbox("Opacity micromaps", &s.rayTracingMicromaps);
    const RayTracingStats& st = rt.stats();
    ImGui::Text("Micromaps: %u meshes (%.1f MB)", st.micromapMeshes, double(st.micromapBytes) / (1024.0 * 1024.0));
    ImGui::Text("BLAS: %u (%u pending, %u built, %u skinned refits)", st.blasCount, st.blasPending, st.blasBuilt, st.dynamicBlas);
    ImGui::Text("BLAS memory: %.1f MB (%u compacted, %u evicted)", double(st.blasBytes) / (1024.0 * 1024.0), st.blasCompacted, st.blasEvicted);
    ImGui::Text("TLAS: %u mesh instances, %u group slots, %u records (%.1f MB)", st.meshInstances, st.groupInstanceSlots,
                st.geometryRecords, double(st.tlasBytes) / (1024.0 * 1024.0));
}

void OpaquePass::onGui()
{
    // Decals are applied by the material shaders while this pass draws.
    ImGui::Checkbox("Decals", &renderer().settings().decals);
    ImGui::Checkbox("Translucency", &renderer().settings().translucency);
    ImGui::SameLine();
    ImGui::Checkbox("Wireframe", &renderer().settings().wireframe);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Triangle edges over the textured scene.\nInstance LOD 0 green, 1 yellow, 2 orange, 3 red;\nimpostors magenta; other meshes white.");
    if (!renderer().device().features().fillModeNonSolid) {
        ImGui::SameLine();
        ImGui::TextDisabled("(not supported on this GPU)");
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%u in view, %u spawned", renderer().stats().decals, renderer().decals().count());
}

void InstanceCullPass::onGui()
{
    const InstanceStats& s = renderer().instances().stats();
    ImGui::Text("Groups: %u   Batches: %u   Instances: %u", s.groups, s.batches, s.instances);
    ImGui::Text("Visible: %u camera, %u shadow (instance draws)", s.visibleCamera, s.visibleShadow);
    ImGui::Text("Triangles: %.2f M camera, %.2f M shadow", double(s.trianglesLod[0] + s.trianglesLod[1] + s.trianglesLod[2] + s.trianglesLod[3]) * 1e-6,
                double(s.trianglesShadow) * 1e-6);
    ImGui::Text("Indirect draws: %u", s.drawCalls);
    ImGui::Text("Camera per LOD: %u / %u / %u / %u", s.visibleLod[0], s.visibleLod[1], s.visibleLod[2], s.visibleLod[3]);
    RendererSettings& rs = renderer().settings();
    // Static MeshRenderers as instances (StaticBatcher); off = drawn one by one (A/B).
    const StaticBatcher& sb = renderer().staticBatcher();
    ImGui::Checkbox("Static batching", &rs.staticBatching);
    ImGui::SameLine();
    ImGui::TextDisabled("%zu renderers, %u groups", sb.size(), sb.groupCount());
    ImGui::SliderFloat("LOD bias", &rs.lodBias, 0.25f, 4.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
    int shadowBias = static_cast<int>(rs.shadowLodBias);
    if (ImGui::SliderInt("Shadow LOD bias", &shadowBias, 0, 3)) rs.shadowLodBias = static_cast<uint32_t>(shadowBias);
    ImGui::Checkbox("LOD crossfade", &rs.lodCrossfade);
    ImGui::SliderFloat("Fade band", &rs.lodFadeBand, 0.01f, 0.5f);
}

// -----------------------------------------------------------------------------
// ShadowPass
// -----------------------------------------------------------------------------

ShadowPass::~ShadowPass() { renderer().destroyPipeline(m_outsidePipeline); }

void ShadowPass::setup(RenderGraph&)
{
    m_outsidePipeline = renderer().createFullscreenPipeline(
        {.fragment = "", .depthFormat = Renderer::kShadowFormat, .depthWrite = true, .vertex = "shadow_outside.vert"});
}

void ShadowPass::declare(PassBuilder& b)
{
    bool anyDir = false, anyPoint = false;
    for (const auto& sv : renderer().frameData().shadowViews) {
        (sv.point ? anyPoint : anyDir) = true;
    }
    if (anyDir) b.use(renderer().dirShadowMap(), Access::DepthAttachment);
    if (anyPoint) b.use(renderer().pointShadowMap(), Access::DepthAttachment);
}

void ShadowPass::execute(RenderContext& ctx)
{
    Renderer& r = renderer();
    const FrameData& frame = *ctx.frame;
    const RendererSettings& s = r.settings();

    // Shadow casters, once per frame (not per view): the flag on the renderer
    // and the shader's (unlit/transparent shaders cast nothing).
    m_casters.clear();
    for (uint32_t i = 0; i < frame.items.size(); ++i) {
        const DrawItem& it = frame.items[i];
        if (it.castShadows && it.material->shader().desc().castShadows) m_casters.push_back(i);
    }
    ++m_materialHashStamp;

    // 1. Which views to render and what's in each (main thread: cheap, and the
    //    point-face cache is shared state).
    m_jobCount = 0;
    size_t totalItems = 0;
    uint32_t rangeLight = kInvalidIndex; // point light whose casters m_lightCasters holds
    for (const ShadowView& sv : frame.shadowViews) {
        // Cull shadow casters against this view (cascade box or cube face +
        // light range). Casters outside the camera view still matter here!
        if (sv.point && sv.lightIndex != rangeLight) {
            // A point light's 6 faces are consecutive: range-cull once per light.
            rangeLight = sv.lightIndex;
            m_lightCasters.clear();
            for (uint32_t i : m_casters) {
                const DrawItem& it = frame.items[i];
                const glm::vec3 closest = glm::clamp(sv.lightPosition, it.bounds.min, it.bounds.max);
                if (glm::length(closest - sv.lightPosition) <= sv.range) m_lightCasters.push_back(i);
            }
        }
        if (m_jobs.size() <= m_jobCount) m_jobs.emplace_back();
        ViewJob& job = m_jobs[m_jobCount];
        job.view = &sv;
        job.items.clear();
        // Cascades: culled where they're recorded (on a worker, in parallel).
        job.cullLater = !sv.point;
        if (job.cullLater) {
            totalItems += m_casters.size();
            ++m_jobCount;
            continue;
        }
        for (uint32_t i : m_lightCasters) {
            // Batched statics: their instance groups draw them into cascades (below).
            if (!sv.point && frame.items[i].instanced) continue;
            if (sv.frustum.intersects(frame.items[i].bounds)) job.items.push_back(i);
        }

        // Faces with deforming (skinned) casters change even though the
        // inputs hashed below don't: never cache those.
        bool cacheable = sv.point && s.cachePointShadows;
        if (cacheable) {
            for (uint32_t i : job.items) {
                if (frame.items[i].deforming) {
                    cacheable = false;
                    break;
                }
            }
        }
        if (cacheable) {
            // Same light, same casters in the same places as last time: the
            // cube face still holds exactly what we'd render. Keep it.
            FaceHash fh;
            fh.add(r.contentEpoch());
            fh.addBytes(&sv.viewProj, sizeof(sv.viewProj));
            fh.add(uint64_t(sv.range * 1000.0f));
            for (uint32_t i : job.items) {
                const DrawItem& it = frame.items[i];
                fh.add(reinterpret_cast<uintptr_t>(it.mesh));
                fh.add(reinterpret_cast<uintptr_t>(it.submesh));
                fh.add(reinterpret_cast<uintptr_t>(&it.material->shader()));
                fh.addBytes(&it.world, sizeof(it.world));
                fh.add(materialHash(it.material->gpuIndex())); // cutout textures/params
            }
            const uint64_t hash = fh.h | 1; // never 0 (= nothing cached)
            if (m_pointFaceHash.size() <= sv.layer) m_pointFaceHash.resize(sv.layer + 1, 0);
            if (m_pointFaceHash[sv.layer] == hash) {
                ++m_pointFacesCached;
                continue;
            }
            m_pointFaceHash[sv.layer] = hash;
            ++m_pointFacesRendered;
        } else if (sv.point && sv.layer < m_pointFaceHash.size()) {
            m_pointFaceHash[sv.layer] = 0;
        }
        totalItems += job.items.size();
        ++m_jobCount;
    }

    // 2. Record. A few draws: right here. Many: one secondary command buffer
    //    per view, recorded on the job pool, run in order.
    const bool parallel = r.parallelRecording() && m_jobCount >= 2 && totalItems >= 128;
    if (!parallel) {
        for (size_t j = 0; j < m_jobCount; ++j) recordView(ctx, m_jobs[j], false);
        return;
    }
    // Workers only look pipelines up: ask for every one they could need now.
    bool anyCascade = false;
    for (size_t j = 0; j < m_jobCount; ++j) {
        anyCascade |= m_jobs[j].cullLater;
        if (m_jobs[j].cullLater) continue;
        for (uint32_t i : m_jobs[j].items) frame.items[i].material->shader().pipeline(PassKind::ShadowPoint);
    }
    if (anyCascade)
        for (uint32_t i : m_casters) frame.items[i].material->shader().pipeline(PassKind::ShadowDirectional);
    r.instances().requestPipelines(PassKind::ShadowDirectional);
    for (size_t j = 0; j < m_jobCount; ++j) {
        m_jobs[j].cmd = r.beginSecondary(ctx.frameSlot, uint32_t(j));
        m_jobs[j].stats = {};
    }
    jobs::parallelFor(m_jobCount, [&](size_t j) {
        RenderContext sub = ctx;
        sub.cmd = m_jobs[j].cmd;
        r.bindGlobalSets(sub.cmd);
        recordView(sub, m_jobs[j], true);
        VK_CHECK(vkEndCommandBuffer(sub.cmd));
    });
    const std::vector<ShadowCaster*>& casters = r.shadowCasters();
    for (size_t j = 0; j < m_jobCount; ++j) {
        ViewJob& job = m_jobs[j];
        vkCmdExecuteCommands(ctx.cmd, 1, &job.cmd);
        r.addDrawStats(job.stats);
        // Other casters (grass) record on this thread: a second, loading pass over the cascade.
        if (job.view->point || job.view->sky || casters.empty()) continue;
        const ShadowView& sv = *job.view;
        DepthTarget depth;
        depth.texture = r.dirShadowMap();
        depth.layer = static_cast<int>(sv.layer);
        ctx.beginRendering({}, depth);
        vkCmdSetDepthBias(ctx.cmd, s.shadowDepthBiasConstant, 0.0f, s.shadowDepthBiasSlope);
        for (ShadowCaster* caster : casters) caster->drawShadow(ctx, sv);
        ctx.endRendering();
    }
}

void ShadowPass::recordView(RenderContext& ctx, ViewJob& job, bool worker)
{
    Renderer& r = renderer();
    const RendererSettings& s = r.settings();
    const ShadowView& sv = *job.view;
    if (job.cullLater) {
        // A cascade's casters in its box (batched statics: their instance groups draw them).
        job.items.clear();
        const auto& items = ctx.frame->items;
        // Ray-traced directional shadows: rays see every mesh except
        // RayTracedSurface::None ones (and meshes whose BLAS is still being
        // built); only those still go into the cascades.
        // (The sky visibility map is no shadow: it holds everything.)
        const bool traced = r.rayTracedShadowsActive() && !sv.sky;
        for (uint32_t i : m_casters)
            if (!items[i].instanced && sv.frustum.intersects(items[i].bounds) &&
                (!traced || !items[i].material || items[i].material->shader().desc().rayTracing == RayTracedSurface::None ||
                 !r.rayTracing().traces(items[i].mesh, items[i].deforming)))
                job.items.push_back(i);
    }
    DepthTarget depth;
    depth.texture = sv.point ? r.pointShadowMap() : r.dirShadowMap();
    depth.clear = true;
    depth.clearValue = 1.0f;
    depth.layer = static_cast<int>(sv.layer);
    ctx.beginRendering({}, depth);
    if (sv.outside != std::array<glm::vec4, 4>{}) {
        // Nobody looks the map up there: with the nearest depth in it, the
        // casters' pixels are rejected before they are shaded.
        ctx.bindPipeline(m_outsidePipeline);
        vkCmdPushConstants(ctx.cmd, r.pipelineLayout(), VK_SHADER_STAGE_ALL, 0, sizeof(sv.outside), sv.outside.data());
        vkCmdDraw(ctx.cmd, 24, 1, 0, 0);
    }
    // Slope-scaled depth bias pushes depth away from the light to avoid
    // "shadow acne". Point shadows write their own depth (distance) in the
    // fragment shader, where raster bias doesn't apply; they bias in the shader.
    if (sv.point) vkCmdSetDepthBias(ctx.cmd, 0.0f, 0.0f, 0.0f);
    else vkCmdSetDepthBias(ctx.cmd, s.shadowDepthBiasConstant, 0.0f, s.shadowDepthBiasSlope);
    DrawState state;
    state.worker = worker;
    if (worker) state.stats = &job.stats;
    const PassKind kind = sv.point ? PassKind::ShadowPoint : PassKind::ShadowDirectional;
    const uint32_t flags = sv.point ? kDrawFlagPointShadow : 0;
    for (uint32_t i : job.items) r.drawItem(ctx, ctx.frame->items[i], kind, sv.viewIndex, sv.lightIndex, flags, state);
    if (!sv.point && sv.cullView != kInvalidIndex) {
        DrawState batches;
        batches.worker = worker;
        r.instances().draw(ctx, sv.cullView, PassKind::ShadowDirectional, sv.viewIndex, batches);
    }
    if (!sv.point && !sv.sky && !worker) { // (grass is no cover: not in the sky visibility map)
        for (ShadowCaster* caster : r.shadowCasters()) caster->drawShadow(ctx, sv);
    }
    ctx.endRendering();
}

uint64_t ShadowPass::materialHash(uint32_t gpuIndex)
{
    // Hashed at most once per material per frame, however many faces use it.
    if (m_materialHashes.size() <= gpuIndex) m_materialHashes.resize(gpuIndex + 1, {0, 0});
    auto& [stamp, hash] = m_materialHashes[gpuIndex];
    if (stamp != m_materialHashStamp) {
        FaceHash fh;
        fh.addBytes(&renderer().materialData(gpuIndex), sizeof(GpuMaterial));
        stamp = m_materialHashStamp;
        hash = fh.h;
    }
    return hash;
}

void ShadowPass::onGui()
{
    RendererSettings& s = renderer().settings();
    ImGui::Checkbox("Visualize cascades", &s.debugCascades);
    ImGui::Checkbox("Cache static point shadows", &s.cachePointShadows);
    ImGui::Text("Point faces: %u rendered, %u reused (since start)", m_pointFacesRendered, m_pointFacesCached);
    ImGui::SliderFloat("Normal bias (texels)", &s.shadowNormalBias, 0.0f, 5.0f);
    ImGui::SliderFloat("Depth bias constant", &s.shadowDepthBiasConstant, 0.0f, 10.0f);
    ImGui::SliderFloat("Depth bias slope", &s.shadowDepthBiasSlope, 0.0f, 10.0f);
    ImGui::SliderFloat("PCF radius (texels)", &s.shadowPcfRadius, 0.0f, 3.0f);
    int interval = static_cast<int>(s.shadowFarInterval);
    if (ImGui::SliderInt("Draw far cascades every", &interval, 1, 4, interval == 1 ? "frame" : "%d frames")) s.shadowFarInterval = static_cast<uint32_t>(interval);
    ImGui::Checkbox("Near cascades hold only the view", &s.shadowViewOnly);
    ImGui::SliderFloat("Split lambda", &s.cascadeSplitLambda, 0.0f, 1.0f);
    ImGui::SliderFloat("Max distance", &s.maxShadowDistance, 20.0f, 1000.0f);
    ImGui::SliderFloat("Sun direction step (deg)", &s.shadowDirectionStep, 0.0f, 1.0f, "%.2f");
    int cascades = static_cast<int>(s.cascadeCount);
    int dirCount = static_cast<int>(s.maxShadowedDirectionalLights);
    int pointCount = static_cast<int>(s.maxShadowedPointLights);
    bool changed = ImGui::SliderInt("Cascades", &cascades, 1, static_cast<int>(kMaxCascades));
    changed |= ImGui::SliderInt("Shadowed directional", &dirCount, 0, static_cast<int>(kMaxDirectionalLights));
    changed |= ImGui::SliderInt("Shadowed point", &pointCount, 0, 16);
    if (changed) {
        s.cascadeCount = static_cast<uint32_t>(cascades);
        s.maxShadowedDirectionalLights = static_cast<uint32_t>(dirCount);
        s.maxShadowedPointLights = static_cast<uint32_t>(pointCount);
        renderer().applySettings();
    }
}

// -----------------------------------------------------------------------------
// DepthPrepass
// -----------------------------------------------------------------------------

void DepthPrepass::declare(PassBuilder& b)
{
    if (!renderer().depthPrepassActive()) return;
    b.use(renderer().sceneNormal(), Access::ColorAttachment);
    b.use(renderer().sceneDepth(), Access::DepthAttachment);
}

void DepthPrepass::execute(RenderContext& ctx)
{
    Renderer& r = renderer();
    if (!r.depthPrepassActive()) return;
    ctx.beginRendering({{r.sceneNormal(), true, glm::vec4(0.0f)}}, {r.sceneDepth(), true, 0.0f}); // reversed-Z: 0 = infinitely far
    r.drawDepthPrepass(ctx);
    ctx.endRendering();
}

void DepthPrepass::onGui()
{
    ImGui::Checkbox("Depth pre-pass and light visibility", &renderer().settings().depthPrepass);
}

// -----------------------------------------------------------------------------
// LightVisibilityPass
// -----------------------------------------------------------------------------

namespace {
constexpr VkFormat kVisibilitySunFormat = VK_FORMAT_R8G8_UNORM, kVisibilitySkyFormat = VK_FORMAT_R8G8B8A8_UNORM,
                   kVisibilityDepthFormat = VK_FORMAT_R32_SFLOAT, kVisibilityLampListFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
}

LightVisibilityPass::~LightVisibilityPass()
{
    renderer().destroyPipeline(m_softPipeline);
    renderer().destroyPipeline(m_lampListPipeline);
    renderer().destroyPipeline(m_pipeline);
}

void LightVisibilityPass::setup(RenderGraph& g)
{
    m_soft = g.createTexture("LightVisibilitySoft", {.format = kVisibilitySkyFormat, .scale = 0.5f, .sampler = SamplerType::NearestClamp});
    m_softPipeline = renderer().createFullscreenPipeline({.fragment = "light_visibility_soft.frag", .colorFormats = {kVisibilitySkyFormat}});
    m_sun = g.createTexture("LightVisibilitySun", {.format = kVisibilitySunFormat, .sampler = SamplerType::NearestClamp});
    m_sky = g.createTexture("LightVisibilitySky", {.format = kVisibilitySkyFormat, .sampler = SamplerType::NearestClamp});
    m_depth = g.createTexture("LightVisibilityDepth", {.format = kVisibilityDepthFormat, .sampler = SamplerType::NearestClamp});
    m_lamps = g.createTexture("LightVisibilityLamps", {.format = kVisibilitySkyFormat, .sampler = SamplerType::NearestClamp});
    m_pipeline = renderer().createFullscreenPipeline(
        {.fragment = "light_visibility.frag", .colorFormats = {kVisibilitySunFormat, kVisibilitySkyFormat, kVisibilityDepthFormat, kVisibilitySkyFormat}});
    m_lampListPipeline = renderer().createFullscreenPipeline({.fragment = "light_visibility_lamps.frag", .colorFormats = {kVisibilityLampListFormat}});
}

void LightVisibilityPass::prepare(FrameData& frame)
{
    RenderGraph& g = graph();
    frame.globals.lightVisibility = glm::uvec4(~0u); // (kept between frames)
    frame.globals.lampVisibility.x = ~0u;
    m_lampsStored = false;
    if (!renderer().depthPrepassActive()) return;
    // The ray-traced lamps after the first four (16 bytes a pixel: made when first needed).
    if (frame.stats.rayTracedPointLights > 4) {
        if (m_lampList == kNoTexture)
            m_lampList = g.createTexture("LightVisibilityLampList", {.format = kVisibilityLampListFormat, .sampler = SamplerType::NearestClamp});
        m_lampsStored = true;
        frame.globals.lampVisibility.x = g.sampled(m_lampList);
    }
    frame.globals.lightVisibility = {g.sampled(m_sun), g.sampled(m_sky), g.sampled(m_depth), g.sampled(m_lamps)};
}

void LightVisibilityPass::declare(PassBuilder& b)
{
    Renderer& r = renderer();
    if (!r.depthPrepassActive()) return;
    b.use(r.sceneDepth(), Access::Sampled);
    b.use(r.sceneNormal(), Access::Sampled);
    b.use(r.dirShadowMap(), Access::Sampled);
    b.use(r.pointShadowMap(), Access::Sampled);
    for (TextureId t : {m_soft, m_sun, m_sky, m_depth, m_lamps}) b.use(t, Access::ColorAttachment);
    if (m_lampsStored) b.use(m_lampList, Access::ColorAttachment);
}

void LightVisibilityPass::execute(RenderContext& ctx)
{
    if (!renderer().depthPrepassActive()) return;
    ctx.beginRendering({{m_soft}});
    ctx.bindPipeline(m_softPipeline);
    ctx.drawFullscreen();
    ctx.endRendering();
    graph().transition(ctx.cmd, m_soft, Access::Sampled);
    ctx.beginRendering({{m_sun}, {m_sky}, {m_depth}, {m_lamps}});
    ctx.bindPipeline(m_pipeline);
    const uint32_t soft = graph().sampled(m_soft);
    ctx.pushConstants(&soft, sizeof(soft));
    ctx.drawFullscreen();
    ctx.endRendering();
    for (TextureId t : {m_sun, m_sky, m_depth, m_lamps}) graph().transition(ctx.cmd, t, Access::Sampled);
    if (!m_lampsStored) return;
    ctx.beginRendering({{m_lampList}});
    ctx.bindPipeline(m_lampListPipeline);
    ctx.drawFullscreen();
    ctx.endRendering();
    graph().transition(ctx.cmd, m_lampList, Access::Sampled);
}

// -----------------------------------------------------------------------------
// OpaquePass
// -----------------------------------------------------------------------------

void OpaquePass::declare(PassBuilder& b)
{
    Renderer& r = renderer();
    b.use(r.dirShadowMap(), Access::Sampled);
    b.use(r.pointShadowMap(), Access::Sampled);
    b.use(r.sceneColor(), Access::ColorAttachment);
    b.use(r.sceneNormal(), Access::ColorAttachment);
    b.use(r.sceneAlbedo(), Access::ColorAttachment);
    b.use(r.sceneDepth(), Access::DepthAttachment);
}

void OpaquePass::execute(RenderContext& ctx)
{
    Renderer& r = renderer();
    // Reversed-Z: clear depth to 0 (= infinitely far), unless the pre-pass filled it.
    // Mesh pipelines render to SceneColor + SceneNormal + SceneAlbedo (the
    // G-buffer cleared to 0 = "no surface").
    ctx.beginRendering({{r.sceneColor(), true, clearColor}, {r.sceneNormal(), !r.depthPrepassDrawn(), glm::vec4(0.0f)}, {r.sceneAlbedo(), true, glm::vec4(0.0f)}},
                       {r.sceneDepth(), !r.depthPrepassDrawn(), 0.0f});
    r.drawOpaque(ctx); // items and instance batches, nearest first
    r.drawWireframe(ctx); // debug overlay (RendererSettings::wireframe)
    ctx.endRendering();
}

// -----------------------------------------------------------------------------
// TransparentPass
// -----------------------------------------------------------------------------

void TransparentPass::prepare(FrameData& frame)
{
    m_shader = nullptr;
    if (!renderer().settings().surfacePass) return;
    for (uint32_t i : frame.transparent) {
        Shader& shader = frame.items[i].material->shader();
        if (!surfaceShaded(shader.desc())) continue;
        // (All three or none: until they are compiled, the plain way.)
        const VkPipeline surface = shader.pipeline(PassKind::Surface), shade = shader.pipeline(PassKind::SurfaceShade);
        if (surface && shade && shader.pipeline(PassKind::Forward)) m_shader = &shader;
        break;
    }
    if (!m_shader || m_surfaceDepth != kNoTexture) return;
    RenderGraph& g = graph();
    m_surfaceDepth = g.createTexture("SurfaceDepth", {.format = Renderer::kDepthFormat, .sampler = SamplerType::NearestClamp});
    m_surfaceData = g.createTexture("SurfaceData", {.format = Renderer::kSurfaceDataFormat, .sampler = SamplerType::NearestClamp});
    m_surfaceMaterial = g.createTexture("SurfaceMaterial", {.format = Renderer::kSurfaceMaterialFormat, .sampler = SamplerType::NearestClamp});
}

void TransparentPass::declare(PassBuilder& b)
{
    Renderer& r = renderer();
    b.use(r.dirShadowMap(), Access::Sampled);
    b.use(r.pointShadowMap(), Access::Sampled);
    b.use(r.sceneColor(), Access::ColorAttachment);
    b.use(r.sceneNormal(), Access::ColorAttachment); // bound (mesh pipelines have 3 targets) but not written
    b.use(r.sceneAlbedo(), Access::ColorAttachment);
    // Depth is tested but not written, and can be sampled (frame.builtinTextures.x)
    // at the same time, e.g. for soft water edges.
    b.use(r.sceneDepth(), Access::DepthRead);
    b.use(r.sceneDepth(), Access::Sampled);
    if (!m_shader) return;
    b.use(m_surfaceDepth, Access::DepthAttachment);
    b.use(m_surfaceData, Access::ColorAttachment);
    b.use(m_surfaceMaterial, Access::ColorAttachment);
}

void TransparentPass::drawSurfaces(RenderContext& ctx)
{
    Renderer& r = renderer();
    ctx.beginRendering({{m_surfaceData, true}, {m_surfaceMaterial, true}}, {m_surfaceDepth, true, 0.0f}); // reversed-Z: 0 = nothing there
    DrawState state;
    for (uint32_t i : ctx.frame->transparent) { // back to front: the last one at a pixel is the one seen
        const DrawItem& item = ctx.frame->items[i];
        if (&item.material->shader() == m_shader) r.drawItem(ctx, item, PassKind::Surface, 0, 0, 0, state);
    }
    ctx.endRendering();
    for (TextureId t : {m_surfaceDepth, m_surfaceData, m_surfaceMaterial}) graph().transition(ctx.cmd, t, Access::Sampled);
}

void TransparentPass::execute(RenderContext& ctx)
{
    if (ctx.frame->transparent.empty()) return;
    Renderer& r = renderer();
    if (m_shader) drawSurfaces(ctx);
    DepthTarget depth{r.sceneDepth(), false, 0.0f, -1, true};
    ctx.beginRendering({{r.sceneColor()}, {r.sceneNormal()}, {r.sceneAlbedo()}}, depth);
    DrawState state;
    bool shaded = false;
    for (uint32_t i : ctx.frame->transparent) {
        const DrawItem& item = ctx.frame->items[i];
        const bool surface = m_shader && &item.material->shader() == m_shader;
        if (surface && !shaded) {
            shaded = true;
            RenderGraph& g = graph();
            DrawPush push{};
            push.model = glm::mat4(1.0f);
            push.custom = {float(g.sampled(m_surfaceDepth)), float(g.sampled(m_surfaceData)), float(g.sampled(m_surfaceMaterial)), 0.0f};
            ctx.bindPipeline(m_shader->pipeline(PassKind::SurfaceShade));
            ctx.pushConstants(&push, sizeof(push));
            ctx.drawFullscreen();
            state = {}; // (another pipeline is bound)
        }
        r.drawItem(ctx, item, PassKind::Forward, 0, 0, surface ? kDrawFlagSurface : 0u, state);
    }
    ctx.endRendering();
}

void TransparentPass::onGui()
{
    ImGui::Checkbox("Water lit once per pixel", &renderer().settings().surfacePass);
}

// -----------------------------------------------------------------------------
// HiZPass
// -----------------------------------------------------------------------------

namespace {
struct HiZPush { // hiz.frag
    uint32_t source;   // SceneDepth (level 0) or the previous level
    uint32_t pad;
    glm::uvec2 sourceSize;
    glm::uvec2 size;   // this level's
};
constexpr uint32_t kHiZWidth = 512, kHiZHeight = 256;
} // namespace

HiZPass::~HiZPass()
{
    renderer().destroyPipeline(m_pipeline);
}

void HiZPass::setup(RenderGraph& g)
{
    for (uint32_t i = 0; i < kHiZLevels; ++i) {
        m_levels[i] = g.createTexture("HiZ" + std::to_string(i),
                                      {.format = VK_FORMAT_R32_SFLOAT,
                                       .width = std::max(kHiZWidth >> i, 1u),
                                       .height = std::max(kHiZHeight >> i, 1u),
                                       .sampler = SamplerType::NearestClamp});
    }
    m_pipeline = renderer().createFullscreenPipeline({.fragment = "hiz.frag", .colorFormats = {VK_FORMAT_R32_SFLOAT}});
}

void HiZPass::declare(PassBuilder& b)
{
    m_active = renderer().settings().occlusionCulling;
    if (!m_active) return;
    b.use(renderer().sceneDepth(), Access::Sampled);
    for (TextureId t : m_levels) b.use(t, Access::ColorAttachment);
}

void HiZPass::execute(RenderContext& ctx)
{
    if (!m_active) {
        m_builtFrame = ~0ull;
        return;
    }
    RenderGraph& g = graph();
    for (uint32_t i = 0; i < kHiZLevels; ++i) {
        const TextureId src = i == 0 ? renderer().sceneDepth() : m_levels[i - 1];
        const VkExtent3D e = g.get(src).image.extent, d = g.get(m_levels[i]).image.extent;
        ctx.fullscreen({{m_levels[i]}}, m_pipeline, HiZPush{g.sampled(src), 0u, {e.width, e.height}, {d.width, d.height}});
        g.transition(ctx.cmd, m_levels[i], Access::Sampled);
        m_indices[i] = g.sampled(m_levels[i]);
    }
    m_builtFrame = ctx.frame->frameNumber;
}

const std::array<uint32_t, kHiZLevels>* HiZPass::lastFrame(uint64_t frameNumber) const
{
    return m_builtFrame + 1 == frameNumber ? &m_indices : nullptr;
}

// -----------------------------------------------------------------------------
// VelocityPass
// -----------------------------------------------------------------------------

namespace {
struct VelocityPush { // velocity.vert
    glm::mat4 model;
    glm::mat4 prevModel;
};
} // namespace

VelocityPass::~VelocityPass()
{
    renderer().destroyPipeline(m_pipeline);
    renderer().destroyPipeline(m_skinnedPipeline);
    renderer().destroyPipeline(m_windPipeline);
    renderer().destroyPipeline(m_creaturePipeline);
}

namespace {
/// Sways in the wind: standard.vert's wind (StandardMaterial::setWind) is on.
bool swaysInWind(const Material& m, bool = false)
{
    if (m.shader().desc().vertex != "standard.vert") return false; // (params[10] is the wind only there)
    const glm::vec4 w = m.vector(StandardMaterial::kWindParam);
    return w.x > 0.0f || w.y > 0.0f || m.vector(StandardMaterial::kWindBranchParam).x > 0.0f;
}
/// An animal posed by creature.vert (ve::Flock).
bool isCreature(const Material& m, bool = false) { return m.shader().desc().vertex == "creature.vert"; }
/// GPU instances velocity_wind.vert places: they sway, or their group moves.
bool swaysOrMoves(const Material& m, bool moving) { return swaysInWind(m) || (moving && m.shader().desc().vertex == "standard.vert"); }
} // namespace

void VelocityPass::setup(RenderGraph& g)
{
    m_velocity = g.createTexture("Velocity", {.format = VK_FORMAT_R16G16_SFLOAT, .sampler = SamplerType::NearestClamp});
    Renderer& r = renderer();
    VkShaderModule vert = r.loadShader("velocity.vert"), frag = r.loadShader("velocity.frag");
    const auto binding = Vertex::binding();
    const auto attributes = Vertex::attributes();
    PipelineBuilder b;
    b.shaders(vert, frag)
        .vertexInput({&binding, 1}, attributes)
        .layout(r.pipelineLayout())
        .cull(CullMode::None)
        .colorAttachment(VK_FORMAT_R16G16_SFLOAT)
        .depthAttachment(Renderer::kDepthFormat)
        .depthTest(true, false, VK_COMPARE_OP_GREATER_OR_EQUAL);
    m_pipeline = b.build(r.device().handle());
    vkDestroyShaderModule(r.device().handle(), vert, nullptr);

    // Skinned meshes: positions now (binding 0) and last frame (binding 1, same layout).
    VkShaderModule skinnedVert = r.loadShader("velocity_skinned.vert");
    const VkVertexInputBindingDescription bindings[] = {Vertex::binding(), {1, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX}};
    const VkVertexInputAttributeDescription positions[] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
                                                           {1, 1, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)}};
    PipelineBuilder sb;
    sb.shaders(skinnedVert, frag)
        .vertexInput(bindings, positions)
        .layout(r.pipelineLayout())
        .cull(CullMode::None)
        .colorAttachment(VK_FORMAT_R16G16_SFLOAT)
        .depthAttachment(Renderer::kDepthFormat)
        .depthTest(true, false, VK_COMPARE_OP_GREATER_OR_EQUAL);
    m_skinnedPipeline = sb.build(r.device().handle());
    vkDestroyShaderModule(r.device().handle(), skinnedVert, nullptr);
    vkDestroyShaderModule(r.device().handle(), frag, nullptr);

    // Still things that sway: wind offset now and last frame, alpha-tested.
    VkShaderModule windVert = r.loadShader("velocity_wind.vert"), windFrag = r.loadShader("velocity_wind.frag");
    PipelineBuilder wb;
    wb.shaders(windVert, windFrag)
        .vertexInput({&binding, 1}, attributes)
        .layout(r.pipelineLayout())
        .cull(CullMode::None)
        .colorAttachment(VK_FORMAT_R16G16_SFLOAT)
        .depthAttachment(Renderer::kDepthFormat)
        .depthTest(true, false, VK_COMPARE_OP_GREATER_OR_EQUAL);
    m_windPipeline = wb.build(r.device().handle());
    vkDestroyShaderModule(r.device().handle(), windVert, nullptr);

    // Animals of a flock: posed as they are and were.
    VkShaderModule creatureVert = r.loadShader("velocity_creature.vert");
    PipelineBuilder cb;
    cb.shaders(creatureVert, windFrag)
        .vertexInput({&binding, 1}, attributes)
        .layout(r.pipelineLayout())
        .cull(CullMode::None)
        .colorAttachment(VK_FORMAT_R16G16_SFLOAT)
        .depthAttachment(Renderer::kDepthFormat)
        .depthTest(true, false, VK_COMPARE_OP_GREATER_OR_EQUAL);
    m_creaturePipeline = cb.build(r.device().handle());
    vkDestroyShaderModule(r.device().handle(), creatureVert, nullptr);
    vkDestroyShaderModule(r.device().handle(), windFrag, nullptr);
}

void VelocityPass::declare(PassBuilder& b)
{
    m_active = renderer().temporalAAActive() || renderer().activeVendorUpscaler() != nullptr;
    if (!m_active) return;
    b.use(m_velocity, Access::ColorAttachment);
    b.use(renderer().sceneDepth(), Access::DepthRead); // only the visible surface: hidden leaves are not even shaded
}

void VelocityPass::execute(RenderContext& ctx)
{
    if (!m_active) return;
    // Cleared to "not moving" (TAA then reprojects with the camera).
    DepthTarget depth;
    depth.texture = renderer().sceneDepth();
    depth.readOnly = true;
    ctx.beginRendering({{m_velocity, true, glm::vec4(100.0f)}}, depth);
    const FrameData& f = *ctx.frame;
    if (!f.moving.empty()) {
        VkPipeline current = VK_NULL_HANDLE;
        const Mesh* bound = nullptr;
        for (uint32_t idx : f.moving) {
            const DrawItem& item = f.items[idx];
            // Deforming meshes with last frame's vertices use the two-stream pipeline.
            const VkBuffer previous = item.deforming ? item.mesh->previousVertexBuffer() : VK_NULL_HANDLE;
            const VkPipeline want = previous ? m_skinnedPipeline : m_pipeline;
            if (want != current) {
                vkCmdBindPipeline(ctx.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, want);
                current = want;
                bound = nullptr;
            }
            if (item.mesh != bound) {
                item.mesh->bind(ctx.cmd);
                if (previous) {
                    const VkDeviceSize offset = item.mesh->previousVertexOffset();
                    vkCmdBindVertexBuffers(ctx.cmd, 1, 1, &previous, &offset);
                }
                bound = item.mesh;
            }
            ctx.push(VelocityPush{item.world, item.prevWorld});
            vkCmdDrawIndexed(ctx.cmd, item.submesh->indexCount, 1, item.submesh->firstIndex, 0, 0);
        }
    }
    // Wind sway: still draw items and GPU instances (foliage, static batches) whose material sways.
    // (Moving items above keep their object motion without the sway: the push constants
    // have room for one matrix with the material.)
    if (m_windPipeline) {
        bool bound = false;
        const Mesh* mesh = nullptr;
        for (uint32_t idx : f.opaque) {
            const DrawItem& item = f.items[idx];
            if (item.deforming || item.world != item.prevWorld || !item.material || !swaysInWind(*item.material)) continue;
            if (!bound) {
                vkCmdBindPipeline(ctx.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_windPipeline);
                bound = true;
            }
            if (item.mesh != mesh) {
                item.mesh->bind(ctx.cmd);
                mesh = item.mesh;
            }
            DrawPush push{};
            push.model = item.world;
            push.materialIndex = item.material->gpuIndex();
            ctx.push(push);
            vkCmdDrawIndexed(ctx.cmd, item.submesh->indexCount, 1, item.submesh->firstIndex, 0, 0);
        }
        renderer().instances().drawWith(ctx, 0, m_windPipeline, swaysOrMoves);
    }
    renderer().instances().drawWith(ctx, 0, m_creaturePipeline, isCreature);
    ctx.endRendering();
}

// -----------------------------------------------------------------------------
// TemporalAAPass
// -----------------------------------------------------------------------------

namespace {
struct TaaPush { // taa.frag
    uint32_t current;
    uint32_t history;
    uint32_t depth;
    uint32_t historyValid;
    float feedback;
    uint32_t velocity; // VelocityPass output (~0u = none)
};
} // namespace

TemporalAAPass::~TemporalAAPass()
{
    renderer().destroyPipeline(m_pipeline);
}

void TemporalAAPass::setup(RenderGraph& g)
{
    for (int i = 0; i < 2; ++i)
        m_history[i] = g.createTexture("TAAHistory" + std::to_string(i), {.format = Renderer::kSceneColorFormat, .outputSized = true});
    m_pipeline = renderer().createFullscreenPipeline({.fragment = "taa.frag", .colorFormats = {Renderer::kSceneColorFormat}});
}

void TemporalAAPass::declare(PassBuilder& b)
{
    m_active = renderer().temporalAAActive();
    if (!m_active) return;
    Renderer& r = renderer();
    const uint32_t w = m_frame & 1u;
    b.use(r.sceneDepth(), Access::Sampled);
    b.use(r.sceneColor(), Access::Sampled); // then the copy target (not upscaling)
    if (r.upscaling()) b.use(r.postColor(), Access::TransferDst); // the copy target
    b.use(m_history[w], Access::ColorAttachment);
    b.use(m_history[w ^ 1u], Access::Sampled);
    if (auto* v = graph().findPass<VelocityPass>(); v && v->enabled) b.use(v->velocity(), Access::Sampled);
}

void TemporalAAPass::execute(RenderContext& ctx)
{
    if (!m_active) {
        m_frame = 0; // history is stale when turned back on
        return;
    }
    Renderer& r = renderer();
    RenderGraph& g = graph();
    const uint32_t w = m_frame & 1u;
    const VkExtent2D renderSize = g.get(r.sceneColor()).extent;
    const VkExtent3D historySize = g.get(m_history[w]).image.extent;
    const bool valid = m_frame > 0 && ctx.frame->frameNumber == m_lastFrame + 1 && historySize.width == m_extent.width &&
                       historySize.height == m_extent.height && renderSize.width == m_renderSize.width &&
                       renderSize.height == m_renderSize.height;
    m_extent = historySize;
    m_renderSize = renderSize;
    m_lastFrame = ctx.frame->frameNumber;

    // 1. Resolve into this frame's history.
    const auto* vel = g.findPass<VelocityPass>();
    ctx.fullscreen({{m_history[w]}}, m_pipeline,
                   TaaPush{g.sampled(r.sceneColor()), g.sampled(m_history[w ^ 1u]), g.sampled(r.sceneDepth()), valid ? 1u : 0u,
                           feedback, vel && vel->enabled ? g.sampled(vel->velocity()) : ~0u});
    // 2. Copy it to what the following passes read: back over the scene
    // colour, or (upscaling) into the output-sized PostColor.
    const TextureId target = r.postColor();
    g.transition(ctx.cmd, m_history[w], Access::TransferSrc);
    g.transition(ctx.cmd, target, Access::TransferDst);
    VkImageCopy region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = historySize;
    vkCmdCopyImage(ctx.cmd, g.get(m_history[w]).image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   g.get(target).image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    ++m_frame;
}

void TemporalAAPass::onGui()
{
    ImGui::Checkbox("Enabled (jitters the camera)", &renderer().settings().temporalAA);
    if (renderer().activeUpscaler() == Renderer::ActiveUpscaler::Temporal)
        ImGui::TextDisabled("On for the Temporal upscaler (see Upscaling)");
    ImGui::SliderFloat("Feedback", &feedback, 0.5f, 0.98f);
}

// -----------------------------------------------------------------------------
// UpscalePass
// -----------------------------------------------------------------------------

namespace {
struct MotionPush { // dlss_motion.frag
    uint32_t depth;
    uint32_t velocity; // VelocityPass output (~0u = none)
};
struct GuidePush { // rr_guides.frag
    uint32_t depth;
    uint32_t normal;
    uint32_t albedo;
};

// READ_ONLY_OPTIMAL (the graph's sampled layout) <-> SHADER_READ_ONLY_OPTIMAL
// (what NGX expects of its inputs) around the DLSS evaluation.
void ngxInputBarrier(VkCommandBuffer cmd, const GraphTexture& t, bool toNgx)
{
    const VkImageAspectFlags aspect = vk::isDepthFormat(t.desc.format) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    const VkImageSubresourceRange range{aspect, 0, 1, 0, 1};
    constexpr VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    if (toNgx)
        vk::imageBarrier(cmd, t.image.handle, range, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                         stages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         VK_ACCESS_2_SHADER_READ_BIT);
    else
        vk::imageBarrier(cmd, t.image.handle, range, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL,
                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_READ_BIT, stages,
                         VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

UpscaleImage imageRef(const GraphTexture& t)
{
    return {t.image.handle, t.image.view, t.desc.format, t.extent,
            VkImageAspectFlags(vk::isDepthFormat(t.desc.format) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT)};
}
} // namespace

UpscalePass::~UpscalePass()
{
    renderer().destroyPipeline(m_motionPipeline);
    renderer().destroyPipeline(m_guidePipeline);
    renderer().destroyPipeline(m_depthPipeline);
}

void UpscalePass::setup(RenderGraph&)
{
    Renderer& r = renderer();
    m_motionPipeline = r.createFullscreenPipeline({.fragment = "dlss_motion.frag", .colorFormats = {VK_FORMAT_R16G16_SFLOAT}});
    m_guidePipeline = r.createFullscreenPipeline(
        {.fragment = "rr_guides.frag", .colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT}});
    VkShaderModule vert = r.loadShader("fullscreen.vert"), frag = r.loadShader("depth_resample.frag");
    PipelineBuilder b;
    b.shaders(vert, frag)
        .layout(r.pipelineLayout())
        .cull(CullMode::None)
        .depthAttachment(Renderer::kDepthFormat)
        .depthTest(true, true, VK_COMPARE_OP_ALWAYS);
    m_depthPipeline = b.build(r.device().handle());
    vkDestroyShaderModule(r.device().handle(), vert, nullptr);
    vkDestroyShaderModule(r.device().handle(), frag, nullptr);
}

void UpscalePass::prepare(FrameData&)
{
    Renderer& r = renderer();
    if (!r.upscaling()) m_mode = Mode::Off;
    else if (r.activeVendorUpscaler()) m_mode = Mode::Vendor;
    else if (r.temporalAAActive()) m_mode = Mode::DepthOnly; // TAA wrote PostColor
    else m_mode = Mode::Blit;
    m_drawMotion = m_mode == Mode::Vendor || r.generatedFrames() > 0;
    if (m_drawMotion && m_motion == kNoTexture)
        m_motion = graph().createTexture("UpscaleMotion", {.format = VK_FORMAT_R16G16_SFLOAT, .sampler = SamplerType::NearestClamp});
    m_guides = r.rayReconstructionActive() || buildRayReconstructionGuides;
    m_hitDistance = std::exchange(specularHitDistance, kNoTexture); // (set by the reflections, earlier in this frame)
    if (m_guides && m_diffuseGuide == kNoTexture) {
        m_diffuseGuide = graph().createTexture("RRDiffuseAlbedo", {.format = VK_FORMAT_R16G16B16A16_SFLOAT, .sampler = SamplerType::NearestClamp});
        m_specularGuide = graph().createTexture("RRSpecularAlbedo", {.format = VK_FORMAT_R16G16B16A16_SFLOAT, .sampler = SamplerType::NearestClamp});
        m_normalGuide = graph().createTexture("RRNormalRoughness", {.format = VK_FORMAT_R16G16B16A16_SFLOAT, .sampler = SamplerType::NearestClamp});
    }
}

void UpscalePass::declare(PassBuilder& b)
{
    Renderer& r = renderer();
    if (m_guides) {
        b.use(r.sceneDepth(), Access::Sampled);
        b.use(r.sceneNormal(), Access::Sampled);
        b.use(r.sceneAlbedo(), Access::Sampled);
        b.use(m_diffuseGuide, Access::ColorAttachment);
        b.use(m_specularGuide, Access::ColorAttachment);
        b.use(m_normalGuide, Access::ColorAttachment);
        if (m_hitDistance != kNoTexture) b.use(m_hitDistance, Access::Sampled);
        if (const auto* opaque = graph().findPass<OpaqueColorPass>(); opaque && opaque->copy() != kNoTexture) b.use(opaque->copy(), Access::Sampled);
    }
    if (m_drawMotion) {
        b.use(r.sceneDepth(), Access::Sampled);
        if (auto* v = graph().findPass<VelocityPass>(); v && v->enabled) b.use(v->velocity(), Access::Sampled);
        b.use(m_motion, Access::ColorAttachment);
    }
    if (m_mode == Mode::Off) return;
    b.use(r.sceneDepth(), Access::Sampled);
    b.use(r.outputDepth(), Access::DepthAttachment);
    if (m_mode == Mode::Blit) {
        b.use(r.sceneColor(), Access::TransferSrc);
        b.use(r.postColor(), Access::TransferDst);
    } else if (m_mode == Mode::Vendor) {
        b.use(r.sceneColor(), Access::Sampled);
        b.use(r.postColor(), Access::StorageWrite);
    }
}

DisplayEncodePass::~DisplayEncodePass()
{
    renderer().destroyPipeline(m_pipeline);
}

void DisplayEncodePass::declare(PassBuilder& b)
{
    if (!renderer().hdrFrame()) return;
    b.use(renderer().backbuffer(), Access::Sampled);
    b.use(renderer().displayTarget(), Access::ColorAttachment);
}

void DisplayEncodePass::execute(RenderContext& ctx)
{
    if (!renderer().hdrFrame()) return;
    ctx.beginRendering({{renderer().displayTarget()}});
    draw(ctx);
    ctx.endRendering();
}

void DisplayEncodePass::draw(RenderContext& ctx)
{
    Renderer& r = renderer();
    const VkFormat format = graph().get(r.displayTarget()).desc.format;
    if (!m_pipeline || m_format != format) {
        r.destroyPipeline(m_pipeline);
        m_pipeline = r.createFullscreenPipeline({.fragment = "display_encode.frag", .colorFormats = {format}});
        m_format = format;
    }
    const struct { // display_encode.frag
        uint32_t source;
        float white, peak;
        uint32_t scrgb;
    } push{graph().sampled(r.backbuffer()), std::clamp(r.settings().hdrInterfaceWhite, 80.0f, 500.0f), r.hdrPeak(), r.hdrLinear() ? 1u : 0u};
    ctx.bindPipeline(m_pipeline);
    ctx.push(push);
    ctx.drawFullscreen();
}

void HudlessPass::declare(PassBuilder& b)
{
    if (renderer().generatedFrames() == 0) return;
    b.use(renderer().backbuffer(), renderer().hdrFrame() ? Access::Sampled : Access::TransferSrc);
}

void HudlessPass::execute(RenderContext& ctx)
{
    Renderer& r = renderer();
    if (r.generatedFrames() == 0) return;
    const FramePresenter::Frame& f = *r.frameImages();
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (r.hdrFrame()) { // (as the display gets it: the backbuffer is linear)
        auto* encode = graph().findPass<DisplayEncodePass>();
        vk::imageBarrier(ctx.cmd, f.hudless.handle, range, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView = f.hudless.view;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        const VkExtent2D extent{f.hudless.extent.width, f.hudless.extent.height};
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea = {{0, 0}, extent};
        rendering.layerCount = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &color;
        vkCmdBeginRendering(ctx.cmd, &rendering);
        ctx.setViewport(extent);
        if (encode) encode->draw(ctx);
        vkCmdEndRendering(ctx.cmd);
        vk::imageBarrier(ctx.cmd, f.hudless.handle, range, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                         VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         VK_ACCESS_2_SHADER_READ_BIT);
        return;
    }
    vk::imageBarrier(ctx.cmd, f.hudless.handle, range, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = f.rendered.extent;
    vkCmdCopyImage(ctx.cmd, f.rendered.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, f.hudless.handle,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    vk::imageBarrier(ctx.cmd, f.hudless.handle, range, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                     VK_ACCESS_2_SHADER_READ_BIT);
}

void FrameGenerationPass::declare(PassBuilder& b)
{
    Renderer& r = renderer();
    if (r.generatedFrames() == 0) return;
    b.use(r.displayTarget(), Access::Sampled);
    b.use(r.sceneDepth(), Access::Sampled);
    if (const auto* up = graph().findPass<UpscalePass>(); up && up->motion() != kNoTexture) b.use(up->motion(), Access::Sampled);
}

void FrameGenerationPass::execute(RenderContext& ctx)
{
    Renderer& r = renderer();
    m_made = 0;
    const uint32_t count = r.generatedFrames();
    if (count == 0) return;
    const auto* up = graph().findPass<UpscalePass>();
    if (!up || up->motion() == kNoTexture) return;
    const FramePresenter::Frame& images = *r.frameImages();
    const GraphTexture& depth = graph().get(r.sceneDepth());
    const GraphTexture& motion = graph().get(up->motion());
    const GraphTexture& frame = graph().get(r.displayTarget());
    const FrameData& f = *ctx.frame;

    const VkExtent2D size{images.rendered.extent.width, images.rendered.extent.height};
    auto plain = [&](const Image& i, VkImageView view) {
        return UpscaleImage{i.handle, view, images.hudless.format, size, VK_IMAGE_ASPECT_COLOR_BIT};
    };
    FrameGenerationInputs in;
    in.frame = plain(images.rendered, images.rendered.secondView);
    in.hudless = plain(images.hudless, images.hudless.view);
    in.depth = imageRef(depth);
    in.motion = imageRef(motion);
    in.hdr = r.hdrFrame();
    in.count = count;
    in.jitter = glm::vec2(f.globals.jitter) * glm::vec2(f.globals.screenSize);
    in.viewToClip = f.camera.proj;
    in.clipToPrevClip = f.globals.prevViewProj * glm::inverse(f.camera.viewProjNoJitter);
    in.position = f.camera.position;
    in.up = f.camera.up;
    in.right = f.camera.right;
    in.forward = f.camera.forward;
    in.nearPlane = f.camera.nearPlane;
    in.farPlane = f.camera.farPlane;
    in.fovY = f.camera.fovY;
    in.aspect = f.camera.aspect;
    in.reset = f.frameNumber != m_lastFrame + 1;
    m_lastFrame = f.frameNumber;

    const GraphTexture* inputs[] = {&depth, &motion, &frame};
    for (const GraphTexture* t : inputs) ngxInputBarrier(ctx.cmd, *t, true);
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    bool ok = true;
    for (uint32_t i = 0; i < count; ++i) {
        const Image& out = images.generated[i];
        vk::imageBarrier(ctx.cmd, out.handle, range, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT);
        in.output = plain(out, out.view);
        in.index = i + 1;
        ok = ok && r.dlss().generateFrame(ctx.cmd, in);
        vk::imageBarrier(ctx.cmd, out.handle, range, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                         VK_ACCESS_2_TRANSFER_READ_BIT);
    }
    for (const GraphTexture* t : inputs) ngxInputBarrier(ctx.cmd, *t, false);
    m_made = ok && !in.reset ? count : 0;
}

void OpaqueColorPass::prepare(FrameData&)
{
    m_active = renderer().rayReconstructionActive();
    if (m_active && m_copy == kNoTexture)
        m_copy = graph().createTexture("RROpaqueColor", {.format = Renderer::kSceneColorFormat, .sampler = SamplerType::NearestClamp});
}

void OpaqueColorPass::declare(PassBuilder& b)
{
    if (!m_active) return;
    b.use(renderer().sceneColor(), Access::TransferSrc);
    b.use(m_copy, Access::TransferDst);
}

void OpaqueColorPass::execute(RenderContext& ctx)
{
    if (!m_active) return;
    const GraphTexture& src = graph().get(renderer().sceneColor());
    const GraphTexture& dst = graph().get(m_copy);
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {src.extent.width, src.extent.height, 1};
    vkCmdCopyImage(ctx.cmd, src.image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.image.handle,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

void UpscalePass::blit(RenderContext& ctx)
{
    Renderer& r = renderer();
    RenderGraph& g = graph();
    g.transition(ctx.cmd, r.sceneColor(), Access::TransferSrc);
    g.transition(ctx.cmd, r.postColor(), Access::TransferDst);
    const VkExtent2D src = g.get(r.sceneColor()).extent, dst = g.get(r.postColor()).extent;
    VkImageBlit region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.srcOffsets[1] = {int32_t(src.width), int32_t(src.height), 1};
    region.dstOffsets[1] = {int32_t(dst.width), int32_t(dst.height), 1};
    vkCmdBlitImage(ctx.cmd, g.get(r.sceneColor()).image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   g.get(r.postColor()).image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_LINEAR);
}

void UpscalePass::execute(RenderContext& ctx)
{
    Renderer& r = renderer();
    RenderGraph& g = graph();
    if (m_guides) { // Ray Reconstruction's albedo guides from the G-buffer
        ctx.fullscreen({{m_diffuseGuide}, {m_specularGuide}, {m_normalGuide}}, m_guidePipeline,
                       GuidePush{g.sampled(r.sceneDepth()), g.sampled(r.sceneNormal()), g.sampled(r.sceneAlbedo())});
        g.transition(ctx.cmd, m_diffuseGuide, Access::Sampled);
        g.transition(ctx.cmd, m_specularGuide, Access::Sampled);
        g.transition(ctx.cmd, m_normalGuide, Access::Sampled);
    }
    const uint32_t depthIndex = m_drawMotion || m_mode != Mode::Off ? g.sampled(r.sceneDepth()) : ~0u;
    if (m_drawMotion) { // motion for every pixel: VelocityPass's where something moved, else the camera's
        const auto* vel = g.findPass<VelocityPass>();
        ctx.fullscreen({{m_motion}}, m_motionPipeline, MotionPush{depthIndex, vel && vel->enabled ? g.sampled(vel->velocity()) : ~0u});
        g.transition(ctx.cmd, m_motion, Access::Sampled);
    }
    if (m_mode == Mode::Off) return;

    // Output-sized depth for what's drawn over the output (debug lines).
    DepthTarget depth;
    depth.texture = r.outputDepth();
    ctx.beginRendering({}, depth);
    ctx.bindPipeline(m_depthPipeline);
    ctx.push(depthIndex);
    ctx.drawFullscreen();
    ctx.endRendering();

    if (m_mode == Mode::Blit) {
        blit(ctx);
        return;
    }
    if (m_mode != Mode::Vendor) return;
    VendorUpscaler* vendor = r.activeVendorUpscaler();

    // The vendor upscaler: inputs in SHADER_READ_ONLY_OPTIMAL, output in GENERAL.
    const GraphTexture& color = g.get(r.sceneColor());
    const GraphTexture& sceneDepth = g.get(r.sceneDepth());
    const GraphTexture& motion = g.get(m_motion);
    const GraphTexture& out = g.get(r.postColor());
    std::vector<const GraphTexture*> inputs{&color, &sceneDepth, &motion};
    const bool rr = r.rayReconstructionActive() && vendor->supportsRayReconstruction();
    const auto* opaquePass = g.findPass<OpaqueColorPass>();
    const TextureId opaque = rr && opaquePass ? opaquePass->copy() : kNoTexture;
    if (rr) {
        inputs.push_back(&g.get(m_diffuseGuide));
        inputs.push_back(&g.get(m_specularGuide));
        inputs.push_back(&g.get(m_normalGuide));
        if (m_hitDistance != kNoTexture) inputs.push_back(&g.get(m_hitDistance));
        if (opaque != kNoTexture) inputs.push_back(&g.get(opaque));
    }
    for (const GraphTexture* t : inputs) ngxInputBarrier(ctx.cmd, *t, true);
    const FrameData& f = *ctx.frame;
    UpscaleInputs in;
    in.color = imageRef(color);
    in.depth = imageRef(sceneDepth);
    in.motion = imageRef(motion);
    in.output = imageRef(out);
    if (rr) {
        in.rayReconstruction = true;
        in.diffuseAlbedo = imageRef(g.get(m_diffuseGuide));
        in.specularAlbedo = imageRef(g.get(m_specularGuide));
        in.normals = imageRef(g.get(m_normalGuide));
        if (m_hitDistance != kNoTexture) in.specularHitDistance = imageRef(g.get(m_hitDistance));
        if (opaque != kNoTexture) in.colorBeforeTransparency = imageRef(g.get(opaque));
        in.worldToView = f.camera.view;
        in.viewToClip = f.camera.proj;
    }
    // DLSS wants FrameGlobals::jitter (how far the image moved, in UV) in
    // render pixels, as is. Measured on an RTX GPU: negating either axis puts
    // each frame's samples in the wrong place (thin lines break up and double,
    // and the image drifts 2-3x further from native). FSR and XeSS document
    // the same convention (the image's shift in pixels, x right, y down);
    // jitterSign flips an axis should a runtime disagree.
    in.jitter = glm::vec2(f.globals.jitter) * glm::vec2(f.globals.screenSize) * jitterSign;
    in.reset = f.frameNumber != m_lastVendorFrame + 1 || vendor != m_lastVendor;
    in.quality = r.settings().upscaleQuality;
    in.preset = rr ? r.settings().dlssRayReconstructionPreset : r.settings().dlssPreset;
    in.sharpness = r.settings().upscaleSharpness;
    in.frameTimeMs = std::max(0.1f, f.deltaTime * 1000.0f);
    in.cameraNear = f.camera.nearPlane;
    in.cameraFar = f.camera.farPlane;
    in.fovY = f.camera.fovY;
    const bool ok = vendor->evaluate(ctx.cmd, in);
    for (const GraphTexture* t : inputs) ngxInputBarrier(ctx.cmd, *t, false);
    m_lastVendorFrame = f.frameNumber;
    m_lastVendor = vendor;
    if (!ok) blit(ctx); // something to look at rather than garbage
}

void UpscalePass::onGui()
{
    Renderer& r = renderer();
    RendererSettings& s = r.settings();
    int upscaler = int(s.upscaler);
    if (ImGui::Combo("Upscaler", &upscaler, "None (native)\0Temporal (TAA)\0DLSS\0FSR\0XeSS\0Automatic\0")) s.upscaler = Upscaler(upscaler);
    if (s.upscaler == Upscaler::Temporal) ImGui::SliderFloat("Render scale", &s.renderScale, 0.33f, 1.0f, "%.2f");
    if (VendorUpscaler* vendor = r.vendorUpscaler(r.chosenUpscaler())) {
        int q = int(s.upscaleQuality);
        if (ImGui::Combo("Mode", &q, "Native AA\0Quality\0Balanced\0Performance\0Ultra Performance\0"))
            s.upscaleQuality = UpscaleQuality(q);
        if (r.chosenUpscaler() == Upscaler::Dlss) {
            static const char* kPresets[] = {"Default", "J", "K", "L", "M"};
            int preset = s.dlssPreset >= 10 && s.dlssPreset <= 13 ? int(s.dlssPreset) - 9 : 0;
            if (ImGui::Combo("DLSS preset", &preset, kPresets, IM_ARRAYSIZE(kPresets))) s.dlssPreset = preset == 0 ? 0u : uint32_t(preset + 9);
        }
        if (r.chosenUpscaler() == Upscaler::Fsr) ImGui::SliderFloat("Sharpness", &s.upscaleSharpness, 0.0f, 1.0f, "%.2f");
        if (r.chosenUpscaler() != Upscaler::Xess) ImGui::SliderFloat("Texture detail", &s.upscaleTextureBias, -1.5f, 0.0f, "%.2f mips");
        ImGui::TextDisabled("%s", vendor->status().c_str());
        if (r.chosenUpscaler() == Upscaler::Dlss) {
            ImGui::Checkbox("Ray Reconstruction", &s.dlssRayReconstruction);
            ImGui::SameLine();
            ImGui::TextDisabled("%s", r.rayReconstructionActive()      ? "(running)"
                                      : !r.rayTracing().active()       ? "(needs ray tracing)"
                                                                       : r.dlss().rayReconstructionStatus().c_str());
            static const char* kRRPresets[] = {"Default", "D", "E", "F"};
            int rrPreset = s.dlssRayReconstructionPreset >= 4 && s.dlssRayReconstructionPreset <= 6 ? int(s.dlssRayReconstructionPreset) - 3 : 0;
            if (ImGui::Combo("RR preset", &rrPreset, kRRPresets, IM_ARRAYSIZE(kRRPresets))) s.dlssRayReconstructionPreset = rrPreset == 0 ? 0u : uint32_t(rrPreset + 3);
            ImGui::Checkbox("Build RR guides", &buildRayReconstructionGuides);
        }
        bool flipX = jitterSign.x < 0.0f, flipY = jitterSign.y < 0.0f;
        if (ImGui::Checkbox("Flip jitter X", &flipX)) jitterSign.x = flipX ? -1.0f : 1.0f;
        ImGui::SameLine();
        if (ImGui::Checkbox("Flip jitter Y", &flipY)) jitterSign.y = flipY ? -1.0f : 1.0f;
    }
    int generate = int(s.frameGeneration);
    if (ImGui::SliderInt("Generated frames", &generate, 0, int(std::max(1u, r.dlss().maxGeneratedFrames())))) s.frameGeneration = uint32_t(std::max(generate, 0));
    if (s.frameGeneration > 0) ImGui::TextDisabled(r.generatedFrames() > 0 ? "%s, running" : "%s", r.dlss().frameGenerationStatus().c_str());
    int latency = int(s.lowLatency);
    if (ImGui::Combo("Low latency", &latency, "Off\0On\0On + boost\0")) s.lowLatency = LowLatency(latency);
    ImGui::SameLine();
    ImGui::TextDisabled(r.latency().reflex() ? "(NVIDIA Reflex)" : "(waits for the GPU)");
    const VkExtent2D in = r.renderExtent(), out = r.outputExtent();
    static const char* kActive[] = {"none", "temporal AA", "DLSS", "FSR", "XeSS"};
    ImGui::Text("Scene %ux%u -> output %ux%u (%s)", in.width, in.height, out.width, out.height,
                kActive[int(r.activeUpscaler())]);
}

// -----------------------------------------------------------------------------
// CompositePass
// -----------------------------------------------------------------------------

namespace {
struct CompositePush {
    uint32_t sceneColor;
    float exposure;
    float contrast;
    float saturation;
    glm::vec4 tint;    // rgb, w = vignette
    int tonemapper;
    uint32_t graded;   // 1 = input is already graded + tonemapped
};
} // namespace

CompositePass::CompositePass()
    : FullscreenPass("Composite", RenderStage::Composite, 0,
                     {.fragment = "composite.frag", .output = "Backbuffer", .inputs = {"PostColor"}})
{
}

void CompositePass::prepare(FrameData&)
{
    if (m_graded != kNoTexture) {
        setPush(CompositePush{graph().sampled(m_graded), 1.0f, 1.0f, 1.0f, glm::vec4(1.0f, 1.0f, 1.0f, vignette), 2, 1u});
    } else {
        setPush(CompositePush{inputIndex(0), effectiveExposure(), contrast, saturation, glm::vec4(tint, vignette), tonemapper, 0u});
    }
}

void CompositePass::declare(PassBuilder& b)
{
    FullscreenPass::declare(b);
    if (m_graded != kNoTexture) b.use(m_graded, Access::Sampled);
}

void CompositePass::execute(RenderContext& ctx)
{
    FullscreenPass::execute(ctx);
    m_graded = kNoTexture; // the grading pass sets it again next frame (if it's still enabled)
}

void CompositePass::onGui()
{
    Renderer& r = renderer();
    RendererSettings& s = r.settings();
    ImGui::Checkbox("HDR output", &s.hdrOutput);
    if (s.hdrOutput) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", r.hdrStatus().c_str());
        ImGui::SliderFloat("Display peak", &s.hdrPeak, 0.0f, 4000.0f, s.hdrPeak > 0.0f ? "%.0f cd/m2" : "as the system says");
        ImGui::SliderFloat("Scene white", &s.hdrSceneWhite, 80.0f, 500.0f, "%.0f cd/m2");
        ImGui::SliderFloat("Interface white", &s.hdrInterfaceWhite, 80.0f, 500.0f, "%.0f cd/m2");
    }
    if (m_graded != kNoTexture) ImGui::TextDisabled("Graded input: tonemapping is done by the grading pass");
    ImGui::SliderFloat("Exposure", &exposure, 0.05f, 8.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
    ImGui::SliderFloat("Contrast", &contrast, 0.5f, 1.5f);
    ImGui::SliderFloat("Saturation", &saturation, 0.0f, 2.0f);
    ImGui::SliderFloat("Vignette", &vignette, 0.0f, 1.0f);
    ImGui::ColorEdit3("Tint", &tint.x);
    ImGui::Combo("Tonemapper", &tonemapper, "ACES\0Reinhard\0None\0");
}

} // namespace ve
