#include "vfx/WaterSim.hpp"

#include "vfx/Vfx.hpp"

#include <ve/render/FrameData.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/WaterInteraction.hpp>
#include <ve/world/WaterSurface.hpp>

#include <glm/gtc/packing.hpp>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace vfx {

namespace {

struct Push { // water_sim.frag
    uint32_t state;
    uint32_t flow;
    uint32_t impulses;
    uint32_t impulseCount;
    glm::vec2 origin;
    float size;
    float dt;
    glm::vec2 shift;
    glm::vec2 flowOrigin;
    float flowSize;
    float waveSpeed;
    float damping;
    float foamDecay;
    uint32_t flags;
    float texel;
    float frothDecay;
    float breakSpeed;
};
static_assert(sizeof(Push) <= ve::kPushConstantBytes);

constexpr uint32_t kReset = 1u, kImpulses = 2u, kFoam = 4u;
constexpr VkDeviceSize kImpulseBytes = WaterSimPass::kMaxImpulses * 2 * sizeof(glm::vec4);
constexpr VkDeviceSize kFlowBytes = WaterSimPass::kFlowSize * WaterSimPass::kFlowSize * 4 * sizeof(uint16_t);

ve::WaterSimSettings clamped(ve::WaterSimSettings s)
{
    s.cascades = std::clamp(s.cascades, 1, WaterSimPass::kMaxCascades);
    s.resolution = std::clamp(s.resolution, 64, 1024);
    s.innerSize = std::clamp(s.innerSize, 4.0f, 512.0f);
    s.lookAhead = std::clamp(s.lookAhead, 0.0f, 0.45f);
    s.maxDisturbers = std::clamp(s.maxDisturbers, 0, WaterSimPass::kMaxImpulses);
    return s;
}

/// Copies a host buffer region into a whole 2D image (in TransferDst).
void copyToImage(VkCommandBuffer cmd, VkBuffer src, VkDeviceSize offset, const ve::GraphTexture& dst)
{
    VkBufferImageCopy c{};
    c.bufferOffset = offset;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {dst.extent.width, dst.extent.height, 1};
    vkCmdCopyBufferToImage(cmd, src, dst.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
}

} // namespace

WaterSimPass::WaterSimPass() : RenderPass("Water simulation", ve::RenderStage::AfterOpaque, -100) {}

WaterSimPass::~WaterSimPass()
{
    ve::WaterSurface::setSimulationPanel(nullptr);
    if (m_upload.buffers[0].handle) {
        renderer().destroyPipeline(m_pipeline);
        m_upload.destroy(renderer().device());
    }
}

void WaterSimPass::setup(ve::RenderGraph& g)
{
    m_pipeline = renderer().createFullscreenPipeline({.fragment = "water_sim.frag", .colorFormats = {VK_FORMAT_R16G16B16A16_SFLOAT}});
    m_impulses = g.createTexture("WaterSimImpulses", {.format = VK_FORMAT_R32G32B32A32_SFLOAT,
                                                       .width = kMaxImpulses,
                                                       .height = 2,
                                                       .sampler = ve::SamplerType::NearestClamp});
    for (ve::Buffer& b : m_upload.buffers)
        b = renderer().device().createBuffer(kImpulseBytes + kFlowBytes * kMaxCascades, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                             ve::MemoryUsage::CpuToGpu, "water sim upload");
    m_settings = clamped(renderer().settings().waterSim);
    createTextures();
    ve::WaterSurface::setSimulationPanel([this]() {
        if (!m_active) {
            ImGui::TextDisabled("Simulation off");
            return;
        }
        ImGui::Text("%d steps of %.1f ms, %u impulses, flow grid %.2f ms (CPU), GPU %.2f ms", m_steps, m_dt * 1000.0f,
                    m_impulseCount, m_flowMs, gpuTimeMs);
        if (ImGui::BeginTable("##watersim", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Cascade");
            ImGui::TableSetupColumn("Size");
            ImGui::TableSetupColumn("Texel");
            ImGui::TableSetupColumn("Corner");
            ImGui::TableHeadersRow();
            int i = 0;
            for (const CascadeInfo& c : cascades()) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%d", i++);
                ImGui::TableNextColumn();
                ImGui::Text("%.0f m", c.size);
                ImGui::TableNextColumn();
                ImGui::Text("%.1f cm", c.texel * 100.0f);
                ImGui::TableNextColumn();
                ImGui::Text("%.0f, %.0f", c.origin.x, c.origin.y);
            }
            ImGui::EndTable();
        }
        const size_t bytes = size_t(m_count) * size_t(m_settings.resolution) * size_t(m_settings.resolution) * 8u * 2u;
        ImGui::TextDisabled("%.1f MB of state textures", double(bytes) / (1024.0 * 1024.0));
    });
}

void WaterSimPass::createTextures()
{
    ve::RenderGraph& g = graph();
    const uint32_t res = uint32_t(m_settings.resolution);
    for (int i = 0; i < m_settings.cascades; ++i) {
        Cascade& c = m_cascades[size_t(i)];
        for (int s = 0; s < 2; ++s) {
            const ve::GraphTextureDesc desc{.format = VK_FORMAT_R16G16B16A16_SFLOAT, .width = res, .height = res};
            if (c.state[s] == ve::kNoTexture)
                c.state[s] = g.createTexture("WaterSim" + std::to_string(i) + (s ? "b" : "a"), desc);
            else if (g.get(c.state[s]).extent.width != res)
                g.recreateTexture(c.state[s], desc);
        }
        if (c.flow == ve::kNoTexture)
            c.flow = g.createTexture("WaterSimFlow" + std::to_string(i),
                                     {.format = VK_FORMAT_R16G16B16A16_SFLOAT, .width = kFlowSize, .height = kFlowSize});
    }
    for (Cascade& c : m_cascades) {
        c.valid = false;
        c.flowValid = false;
    }
}

void WaterSimPass::fillFlow(const ve::Scene& scene, glm::vec2 centre, float size, uint16_t* out) const
{
    // Texel centres; rg = flow (m/s), b = 1 in the water (0 on land: waves die
    // out there), a unused.
    for (int y = 0; y < kFlowSize; ++y)
        for (int x = 0; x < kFlowSize; ++x) {
            const glm::vec2 p = centre + (glm::vec2(float(x), float(y)) + 0.5f) / float(kFlowSize) * size - size * 0.5f;
            const ve::WaterSample w = ve::waterAt(scene, p.x, p.y);
            const glm::vec4 v(w.flow, w.wet ? 1.0f : 0.0f, 0.0f);
            uint16_t* px = out + (size_t(y) * kFlowSize + size_t(x)) * 4;
            const uint32_t a = glm::packHalf2x16({v.x, v.y}), b = glm::packHalf2x16({v.z, v.w});
            px[0] = uint16_t(a & 0xffffu);
            px[1] = uint16_t(a >> 16);
            px[2] = uint16_t(b & 0xffffu);
            px[3] = uint16_t(b >> 16);
        }
}

void WaterSimPass::prepare(ve::FrameData& frame)
{
    ve::Renderer& r = renderer();
    const ve::WaterSimSettings want = clamped(r.settings().waterSim);
    if (!(want == m_settings)) {
        const bool rebuild = want.cascades != m_settings.cascades || want.resolution != m_settings.resolution ||
                             want.innerSize != m_settings.innerSize;
        m_settings = want;
        if (rebuild) createTextures();
    }
    frame.globals.globalParams[SlotWaterSimOrigins01] = glm::vec4(0.0f);
    frame.globals.globalParams[SlotWaterSimOrigins23] = glm::vec4(0.0f);
    frame.globals.globalParams[SlotWaterSimTextures] = glm::vec4(-1.0f);
    frame.globals.globalParams[SlotWaterSim] = glm::vec4(0.0f);
    m_active = false;
    m_impulseCount = 0;
    for (Cascade& c : m_cascades) c.flowUpload = false;
    const ve::WaterSurface* surface = frame.scene ? frame.scene->findFirst<ve::WaterSurface>() : nullptr;
    const ve::Terrain* terrain = frame.scene ? ve::Terrain::find(*frame.scene) : nullptr;
    if (!m_settings.enabled || !surface || (!terrain && surface->planes().empty())) return;
    m_active = true;
    m_count = m_settings.cascades;
    m_slot = FrameBuffers::slot(r);
    auto* bytes = static_cast<unsigned char*>(m_upload[m_slot].mapped);

    // The windows: ahead of the camera along its view, snapped to whole texels.
    const glm::vec2 cam(frame.camera.position.x, frame.camera.position.z);
    glm::vec2 fwd(frame.camera.forward.x, frame.camera.forward.z);
    fwd = glm::length(fwd) > 1e-4f ? glm::normalize(fwd) : glm::vec2(0.0f);
    float outer = 0.0f;
    for (int i = 0; i < m_count; ++i) {
        Cascade& c = m_cascades[size_t(i)];
        const float size = m_settings.innerSize * float(1 << i);
        const float texel = size / float(m_settings.resolution);
        const glm::vec2 centre = cam + fwd * (m_settings.lookAhead * size);
        c.next = glm::floor(centre / texel) * texel - size * 0.5f;
        outer = size;
    }

    // Flow grids: one cascade per frame at most, the finest that has moved a
    // tenth of its size from its grid's centre (or whose terrain changed).
    std::shared_ptr<const ve::TerrainData> td = terrain ? terrain->data() : nullptr;
    if (td != m_flowData || surface->planeChanges() != m_flowPlanes) {
        m_flowPlanes = surface->planeChanges();
        for (Cascade& c : m_cascades) c.flowValid = false;
        m_flowData = td;
    }
    {
        for (int i = 0; i < m_count; ++i) {
            Cascade& c = m_cascades[size_t(i)];
            const float size = m_settings.innerSize * float(1 << i);
            const glm::vec2 centre = c.next + size * 0.5f;
            if (c.flowValid && glm::distance(centre, c.flowCentre) < size * 0.1f) continue;
            const auto t0 = std::chrono::steady_clock::now();
            c.pendingCentre = centre;
            c.pendingSize = size * 1.25f;
            fillFlow(*frame.scene, c.pendingCentre, c.pendingSize,
                     reinterpret_cast<uint16_t*>(bytes + kImpulseBytes + kFlowBytes * VkDeviceSize(i)));
            c.flowUpload = true; // (valid once execute() copied it)
            m_flowMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
            break;
        }
    }

    // The impulses: the nearest the camera first, inside the outer window.
    std::vector<const ve::WaterImpulse*> near;
    for (const ve::WaterImpulse& i : surface->impulses())
        if (glm::distance(glm::vec2(i.position.x, i.position.z), cam) < outer + i.radius) near.push_back(&i);
    std::sort(near.begin(), near.end(), [&](const ve::WaterImpulse* a, const ve::WaterImpulse* b) {
        return glm::distance(glm::vec2(a->position.x, a->position.z), cam) < glm::distance(glm::vec2(b->position.x, b->position.z), cam);
    });
    m_impulseCount = uint32_t(std::min<size_t>(near.size(), size_t(m_settings.maxDisturbers)));
    auto* rows = reinterpret_cast<glm::vec4*>(bytes);
    for (uint32_t k = 0; k < m_impulseCount; ++k) {
        const ve::WaterImpulse& i = *near[k];
        rows[k] = glm::vec4(i.position, i.radius);
        rows[kMaxImpulses + k] = glm::vec4(i.velocity, i.push, m_settings.foam ? i.foam : 0.0f);
    }

    // Steps: as many as the finest cascade's texels need for the wave speed
    // (Courant number <= 0.5), the same for all.
    const float dt = std::min(frame.deltaTime, maxStep);
    const float fineTexel = m_settings.innerSize / float(m_settings.resolution);
    const float stepMax = 0.5f * fineTexel / std::max(waveSpeed, 0.01f);
    m_steps = dt > 0.0f ? std::clamp(int(std::ceil(dt / stepMax)), 1, 8) : 0;
    m_dt = m_steps > 0 ? dt / float(m_steps) : 0.0f;
    bool fresh = false;
    for (int i = 0; i < m_count; ++i) fresh |= !m_cascades[size_t(i)].valid;
    if (fresh && m_steps == 0) m_steps = 1; // (paused: still clear new textures once)

    // The shader's view of this frame's result (see the top of WaterSim.hpp).
    glm::vec4 origins[2]{glm::vec4(0.0f), glm::vec4(0.0f)};
    glm::vec4 textures(-1.0f);
    for (int i = 0; i < m_count; ++i) {
        const Cascade& c = m_cascades[size_t(i)];
        const int out = (c.current + m_steps) % 2;
        const glm::vec2 corner = m_steps > 0 ? c.next : c.origin; // (paused: where it was last stepped)
        origins[i / 2][(i % 2) * 2 + 0] = corner.x;
        origins[i / 2][(i % 2) * 2 + 1] = corner.y;
        textures[i] = float(graph().sampled(c.state[out]));
    }
    frame.globals.globalParams[SlotWaterSimOrigins01] = origins[0];
    frame.globals.globalParams[SlotWaterSimOrigins23] = origins[1];
    frame.globals.globalParams[SlotWaterSimTextures] = textures;
    frame.globals.globalParams[SlotWaterSim] = glm::vec4(m_settings.innerSize, float(m_count), 0.0f, 0.0f);
}

void WaterSimPass::declare(ve::PassBuilder& b)
{
    if (!m_active) return;
    b.use(m_impulses, ve::Access::TransferDst);
    for (int i = 0; i < m_count; ++i) {
        const Cascade& c = m_cascades[size_t(i)];
        b.use(c.state[c.current], ve::Access::Sampled);
        b.use(c.state[c.current ^ 1], ve::Access::ColorAttachment);
        b.use(c.flow, c.flowUpload ? ve::Access::TransferDst : ve::Access::Sampled);
    }
}

void WaterSimPass::execute(ve::RenderContext& ctx)
{
    if (!m_active) return;
    ve::RenderGraph& g = *ctx.graph;
    const VkBuffer src = m_upload[m_slot].handle;
    copyToImage(ctx.cmd, src, 0, g.get(m_impulses));
    g.transition(ctx.cmd, m_impulses, ve::Access::Sampled);
    for (int i = 0; i < m_count; ++i) {
        Cascade& c = m_cascades[size_t(i)];
        if (c.flowUpload) {
            copyToImage(ctx.cmd, src, kImpulseBytes + kFlowBytes * VkDeviceSize(i), g.get(c.flow));
            g.transition(ctx.cmd, c.flow, ve::Access::Sampled);
            c.flowCentre = c.pendingCentre;
            c.flowSize = c.pendingSize;
            c.flowValid = true;
        }
        if (m_steps == 0) continue;
        const float size = m_settings.innerSize * float(1 << i);
        const float texel = size / float(m_settings.resolution);
        Push p{};
        p.flow = c.flowValid ? g.sampled(c.flow) : ve::kInvalidIndex;
        p.impulses = g.sampled(m_impulses);
        p.impulseCount = m_impulseCount;
        p.origin = c.next;
        p.size = size;
        p.dt = m_dt;
        p.flowOrigin = c.flowCentre - c.flowSize * 0.5f;
        p.flowSize = c.flowSize;
        p.waveSpeed = waveSpeed;
        p.damping = damping;
        p.foamDecay = foamDecay;
        p.frothDecay = std::max(frothDecay, 0.0f);
        p.breakSpeed = std::max(breakSpeed, 0.0f);
        p.texel = texel;
        for (int s = 0; s < m_steps; ++s) {
            const int from = c.current, to = c.current ^ 1;
            p.state = g.sampled(c.state[from]);
            // The scroll: texel i of the new window is texel i + shift of the old one.
            p.shift = s == 0 && c.valid ? (c.next - c.origin) / texel : glm::vec2(0.0f);
            p.flags = (c.valid ? 0u : kReset) | (s == 0 ? kImpulses : 0u) | (m_settings.foam ? kFoam : 0u);
            if (s > 0) {
                g.transition(ctx.cmd, c.state[from], ve::Access::Sampled);
                g.transition(ctx.cmd, c.state[to], ve::Access::ColorAttachment);
            }
            ctx.fullscreen({{c.state[to]}}, m_pipeline, p);
            c.current = to;
            c.valid = true;
            c.origin = c.next;
        }
        // River and lake shaders sample the result.
        g.transition(ctx.cmd, c.state[c.current], ve::Access::Sampled);
    }
}

std::vector<WaterSimPass::CascadeInfo> WaterSimPass::cascades() const
{
    std::vector<CascadeInfo> out;
    if (!m_active) return out;
    for (int i = 0; i < m_count; ++i) {
        const Cascade& c = m_cascades[size_t(i)];
        const float size = m_settings.innerSize * float(1 << i);
        out.push_back({c.origin, size, size / float(m_settings.resolution), c.state[c.current]});
    }
    return out;
}

void WaterSimPass::onGui()
{
    ImGui::SliderFloat("Wave speed (m/s)", &waveSpeed, 0.1f, 5.0f);
    ImGui::SliderFloat("Damping (1/s)", &damping, 0.0f, 5.0f);
    ImGui::SliderFloat("Foam decay (1/s)", &foamDecay, 0.0f, 3.0f);
    ImGui::SliderFloat("Froth decay (1/s)", &frothDecay, 0.5f, 10.0f);
    ImGui::SliderFloat("Foams from (m/s)", &breakSpeed, 0.0f, 3.0f);
    ImGui::TextDisabled("Size and detail: F1 > Water (RendererSettings::waterSim)");
}

} // namespace vfx
