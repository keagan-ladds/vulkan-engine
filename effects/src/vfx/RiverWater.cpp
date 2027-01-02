#include "vfx/RiverWater.hpp"

#include "vfx/Atmosphere.hpp"
#include "vfx/FoamSheet.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/assets/GeneratedData.hpp>
#include <ve/core/Engine.hpp>

#include <ve/render/FrameData.hpp>
#include <ve/render/Material.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/render/Texture.hpp>
#include <ve/scene/Scene.hpp>

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace vfx {

namespace {

uint32_t hash3(uint32_t x, uint32_t y, uint32_t seed)
{
    uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u ^ seed * 0xcb1ab31fu;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}

/// Value noise that repeats every `period` cells.
float periodicNoise(float x, float y, int period, uint32_t seed)
{
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float fx = x - float(x0), fy = y - float(y0);
    auto at = [&](int cx, int cy) {
        const uint32_t wx = uint32_t(((cx % period) + period) % period), wy = uint32_t(((cy % period) + period) % period);
        return float(hash3(wx, wy, seed) & 0xffffu) / 65535.0f;
    };
    const float sx = fx * fx * (3.0f - 2.0f * fx), sy = fy * fy * (3.0f - 2.0f * fy);
    const float a = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * sx;
    const float b = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * sx;
    return a + (b - a) * sy;
}

/// Ridged octaves of periodic noise over an n x n tile, normalised to 0..1.
std::vector<float> ridgedTile(int n, uint32_t seed, std::initializer_list<int> periods)
{
    std::vector<float> h(size_t(n) * size_t(n), 0.0f);
    float amp = 1.0f;
    for (int period : periods) {
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const float v = periodicNoise(float(x) * float(period) / float(n), float(y) * float(period) / float(n), period, seed);
                const float r = 1.0f - std::abs(2.0f * v - 1.0f);
                h[size_t(y) * size_t(n) + size_t(x)] += amp * r * r;
            }
        amp *= 0.5f;
        seed += 101;
    }
    const auto [lo, hi] = std::minmax_element(h.begin(), h.end());
    const float l = *lo, s = 1.0f / std::max(*hi - *lo, 1e-6f);
    for (float& v : h) v = (v - l) * s;
    return h;
}

/// The tiling ripple texture: rg = normal x, z (0.5 = flat), b = foam
/// pattern, a = height. Repeats every texture width.
std::vector<uint8_t> rippleTexture(int n)
{
    const std::vector<float> height = ridgedTile(n, 7, {4, 8, 16, 32});
    const std::vector<float> foam = ridgedTile(n, 31, {8, 16, 32});
    std::vector<glm::vec2> grad(size_t(n) * size_t(n));
    float most = 1e-6f;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            auto h = [&](int cx, int cy) { return height[size_t((cy + n) % n) * size_t(n) + size_t((cx + n) % n)]; };
            const glm::vec2 g(h(x + 1, y) - h(x - 1, y), h(x, y + 1) - h(x, y - 1));
            grad[size_t(y) * size_t(n) + size_t(x)] = g;
            most = std::max({most, std::abs(g.x), std::abs(g.y)});
        }
    std::vector<uint8_t> px(size_t(n) * size_t(n) * 4);
    auto byte = [](float v) { return uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    for (size_t i = 0; i < grad.size(); ++i) {
        // (a normal tilts away from the slope: -gradient)
        px[i * 4 + 0] = byte(0.5f - 0.5f * grad[i].x / most);
        px[i * 4 + 1] = byte(0.5f - 0.5f * grad[i].y / most);
        px[i * 4 + 2] = byte(foam[i]);
        px[i * 4 + 3] = byte(height[i]);
    }
    return px;
}

} // namespace

std::shared_ptr<ve::Texture> foamTexture(ve::Renderer& r)
{
    // (cooked with the game's assets; made here and cached when it wasn't)
    static std::weak_ptr<ve::Texture> shared;
    std::shared_ptr<ve::Texture> foam = shared.lock();
    if (!foam) {
        registerGeneratedData();
        std::filesystem::path cache;
        if (ve::Engine::exists()) cache = ve::Engine::get().assets().cooking().cacheDir;
        const std::vector<uint8_t> px = ve::loadGeneratedData(cache, kFoamSheetName);
        foam = ve::Texture::create2D(r, kFoamSheetSize, kFoamSheetSize, VK_FORMAT_R8G8B8A8_UNORM, px.data(), px.size(), true,
                                     ve::SamplerType::LinearRepeat, "water foam");
        shared = foam;
    }
    return foam;
}

void riverWaterMaterial(ve::Renderer& r, const ve::WaterLook& look, const ve::WaterMaterialKind& kind, std::shared_ptr<ve::Material>& material)
{
    // The shader and texture are shared by every water body's material, and
    // live as long as one of those does (each holds them).
    static std::weak_ptr<ve::Shader> sharedShaders[2]; // full, far
    static std::weak_ptr<ve::Texture> sharedRipples;
    if (!material) {
        std::shared_ptr<ve::Shader> shader = sharedShaders[kind.far ? 1 : 0].lock();
        if (!shader) {
            ve::ShaderDesc desc;
            desc.name = kind.far ? "River water (far)" : "River water";
            desc.vertex = "river.vert";
            desc.fragment = kind.far ? "river_far.frag" : "river.frag";
            if (!kind.far) {
                // Split by distance near the camera and displaced by the
                // ripples (where the device can; see river.tesc).
                desc.tessControl = "river.tesc";
                desc.tessEvaluation = "river.tese";
                // Lit once per pixel, whatever the triangles' size (ve_surface.glsl).
                desc.surfaceFragment = "river_surface.frag";
                desc.surfaceShade = "river_shade.frag";
            }
            desc.blend = ve::BlendMode::AlphaBlend;
            desc.queue = ve::RenderQueue::Transparent;
            desc.depthWrite = false;
            desc.castShadows = false;
            desc.cull = ve::CullMode::None;
            shader = r.createShader(desc);
            sharedShaders[kind.far ? 1 : 0] = shader;
        }
        std::shared_ptr<ve::Texture> ripples = sharedRipples.lock();
        if (!ripples) {
            constexpr int kSize = 256;
            const std::vector<uint8_t> px = rippleTexture(kSize);
            ripples = ve::Texture::create2D(r, kSize, kSize, VK_FORMAT_R8G8B8A8_UNORM, px.data(), px.size(), true,
                                           ve::SamplerType::LinearRepeat, "river ripples");
            sharedRipples = ripples;
        }
        material = r.createMaterial(shader);
        // The atmosphere's sky LUT, as vfx::Water uses it.
        const ve::TextureId lut = r.graph().texture("SkyViewLUT");
        material->setTextureIndex(0, lut != ve::kNoTexture ? r.graph().sampled(lut) : ve::kInvalidIndex);
        material->setTexture(1, ripples);
        if (!kind.far) {
            material->setTexture(2, foamTexture(r));
        }
        if (!kind.far) {
            // The scene behind the water (WaterRefractionPass; none: blend over it instead).
            const ve::TextureId behind = r.graph().texture("WaterRefraction");
            material->setTextureIndex(3, behind != ve::kNoTexture ? r.graph().sampled(behind) : ve::kInvalidIndex);
        }
    }
    material->setVector(0, look.deepColor);
    material->setVector(1, look.shallowColor);
    material->setVector(2, {look.absorption, look.shoreFoam, look.rippleScale, look.rippleStrength});
    material->setVector(3, {look.rapidsFoam, std::max(look.flowScale, 0.25f), look.flowStrength,
                                kind.far ? 0.0f : std::max(kind.farDistance, 0.0f)});
    material->setVector(4, {std::max(look.caustics, 0.0f), std::max(look.causticScale, 0.25f), std::max(look.refraction, 0.0f),
                                std::clamp(look.causticDispersion, 0.0f, 1.0f)});
    if (!kind.far) {
        // Tessellation (river.tesc / river.tese; most levels 1 = off).
        const ve::WaterTessellationSettings& t = kind.tessellation;
        const bool on = t.enabled && r.device().features().tessellation;
        material->setVector(5, {std::clamp(t.edgePixels, 4.0f, 64.0f), std::clamp(t.minEdge, 0.02f, 1.0f), std::clamp(t.distance, 8.0f, 400.0f),
                                on ? float(std::clamp(t.maxLevel, 1, 64)) : 1.0f});
        material->setVector(6, {std::max(look.waveHeight, 0.0f), 0.0f, 0.0f, 0.0f});
    }
}

// --- WaterRefractionPass -----------------------------------------------------

WaterRefractionPass::WaterRefractionPass() : RenderPass("Water refraction", ve::RenderStage::AfterOpaque, 900) {}

void WaterRefractionPass::setup(ve::RenderGraph& g)
{
    m_copy = g.createTexture("WaterRefraction", {.format = ve::Renderer::kSceneColorFormat, .scale = 1.0f});
}

void WaterRefractionPass::prepare(ve::FrameData& frame)
{
    const auto* surface = frame.scene ? frame.scene->findFirst<ve::WaterSurface>() : nullptr;
    m_active = !m_filled || (surface && surface->drawsFullShader());
}

void WaterRefractionPass::declare(ve::PassBuilder& b)
{
    if (!m_active) return;
    b.use(renderer().sceneColor(), ve::Access::TransferSrc);
    b.use(m_copy, ve::Access::TransferDst);
}

void WaterRefractionPass::execute(ve::RenderContext& ctx)
{
    if (!m_active) return;
    ve::RenderGraph& g = *ctx.graph;
    const ve::GraphTexture& src = g.get(renderer().sceneColor());
    const ve::GraphTexture& dst = g.get(m_copy);
    VkImageCopy region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {std::min(src.extent.width, dst.extent.width), std::min(src.extent.height, dst.extent.height), 1};
    vkCmdCopyImage(ctx.cmd, src.image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.image.handle,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    g.transition(ctx.cmd, m_copy, ve::Access::Sampled);
    m_filled = true;
}

} // namespace vfx
