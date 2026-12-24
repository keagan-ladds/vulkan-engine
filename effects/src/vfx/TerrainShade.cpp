#include "vfx/TerrainShade.hpp"

#include <ve/render/FrameData.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/render/Texture.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/world/Terrain.hpp>

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace vfx {

namespace {
constexpr uint32_t kHeights = 256; // the height map's side; terrain_shade.frag assumes it
constexpr uint32_t kMap = 128;     // the shadow map's
struct ShadePush {               // must match terrain_shade.frag
    glm::vec4 sun;
    glm::vec4 area;
    uint32_t heights;
};
} // namespace

struct TerrainShade::Heights {
    std::vector<uint16_t> texels; // half floats, metres above rect.w
    glm::vec4 rect{0.0f};
    float top = 0.0f;
};

TerrainShade::~TerrainShade()
{
    m_job.cancel();
    if (m_renderer) m_renderer->destroyPipeline(m_pipeline);
}

void TerrainShade::setup(ve::Renderer& renderer, ve::RenderGraph& graph)
{
    m_renderer = &renderer;
    m_graph = &graph;
    m_map = graph.createTexture("TerrainShade", {.format = VK_FORMAT_R16G16_SFLOAT, .width = kMap, .height = kMap});
    m_pipeline = renderer.createFullscreenPipeline({.fragment = "terrain_shade.frag", .colorFormats = {VK_FORMAT_R16G16_SFLOAT}});
}

uint32_t TerrainShade::textureIndex() const { return m_heights ? m_graph->sampled(m_map) : ve::kInvalidIndex; }

void TerrainShade::request(const std::shared_ptr<const ve::TerrainData>& data, const glm::vec2& centre, float size)
{
    m_job.cancel();
    m_data = data;
    m_centre = centre;
    auto out = m_pending = std::make_shared<Heights>();
    m_job = ve::jobs::submit([data, centre, size, out](const std::atomic<bool>& cancelled) {
        // The generator itself: the cached height tiles belong to what is near the camera.
        const glm::vec2 corner = centre - 0.5f * size, lo = data->origin, hi = data->boundsMax();
        std::vector<float> heights(size_t(kHeights) * kHeights);
        for (uint32_t y = 0; y < kHeights; ++y) {
            if (cancelled) return;
            for (uint32_t x = 0; x < kHeights; ++x) {
                const glm::vec2 p = corner + (glm::vec2(float(x), float(y)) + 0.5f) * (size / float(kHeights));
                heights[size_t(y) * kHeights + x] = data->generateHeight(glm::clamp(p, lo, hi));
            }
        }
        const auto [low, high] = std::minmax_element(heights.begin(), heights.end());
        out->rect = {corner, 1.0f / size, *low};
        out->top = *high - *low;
        out->texels.reserve(heights.size());
        for (const float h : heights) out->texels.push_back(glm::packHalf1x16(h - *low));
    });
}

void TerrainShade::prepare(const ve::FrameData& frame)
{
    ve::Terrain* terrain = frame.scene ? m_terrain.get(*frame.scene) : nullptr;
    if (!terrain && frame.scene && m_searchIn-- == 0) {
        terrain = frame.scene->findFirst<ve::Terrain>();
        m_terrain = terrain;
        m_searchIn = 30;
    }
    if (!terrain) {
        if (m_data) m_job.cancel();
        m_data.reset();
        m_pending.reset();
        m_heights.reset();
        return;
    }
    m_searchIn = 0;

    const std::shared_ptr<const ve::TerrainData> data = terrain->data();
    const glm::vec2 extent = data->boundsMax() - data->origin;
    const float whole = std::max(extent.x, extent.y), size = std::min(whole, kMaxSize);
    const glm::vec2 camera(frame.camera.position.x, frame.camera.position.z);
    const glm::vec2 centre = whole <= kMaxSize ? data->origin + 0.5f * extent : camera;
    const bool far = glm::length(centre - m_centre) > kMaxSize / 8.0f;
    if (size > 0.0f && (data != m_data || far) && (!m_pending || far || m_job.done())) request(data, centre, size);

    if (m_pending && m_job.done()) {
        if (!m_pending->texels.empty()) {
            m_heights = ve::Texture::create2D(*m_renderer, kHeights, kHeights, VK_FORMAT_R16_SFLOAT, m_pending->texels.data(),
                                              m_pending->texels.size() * sizeof(uint16_t), false, ve::SamplerType::LinearClamp, "terrain shade heights");
            m_rect = m_pending->rect;
            m_top = m_pending->top;
            m_drawnFor = glm::vec4(0.0f);
        }
        m_pending.reset();
    }
}

void TerrainShade::declare(ve::PassBuilder& b) { b.use(m_map, ve::Access::ColorAttachment); }

void TerrainShade::render(ve::RenderContext& ctx, const glm::vec3& towardsSun, float sunRadius)
{
    const glm::vec4 wanted(towardsSun, sunRadius);
    if (m_heights && wanted != m_drawnFor) {
        ctx.fullscreen({{m_map}}, m_pipeline, ShadePush{wanted, {1.0f / m_rect.z, m_top, 0.0f, 0.0f}, m_heights->index()});
        m_drawnFor = wanted;
    }
    m_graph->transition(ctx.cmd, m_map, ve::Access::Sampled);
}

} // namespace vfx
