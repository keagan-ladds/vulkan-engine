// Rendering checks that need GPU results read back (TextureProbe):
//   - motion vectors of skinned meshes (a character animating in place still
//     moves on screen, so TAA and DLSS don't smear its limbs);
//   - wind sway (a material with setWind bends in the wind, its base still;
//     painted wind weights say which part of a mesh sways; plants sharing a
//     material each sway by their own wind),
//     and its motion vectors (so TAA / DLSS don't smear swaying trees);
//   - translucent leaves letting light through their shadows;
//   - alpha-tested textures keeping their coverage in the mips (far leaves
//     don't thin out);
//   - the vendor upscalers (DLSS, FSR, XeSS) falling back to temporal AA
//     where they can't run (their runtimes don't exist for this container);
//   - impostor cards drawn as strips fitted to the tree (same picture, fewer pixels);
//   - the wireframe overlay (lines over the textured scene, coloured by LOD);
//   - DLSS Ray Reconstruction's inputs: the albedo G-buffer and the diffuse /
//     specular albedo guides built from it (Ray Reconstruction itself needs
//     an RTX GPU), and DLSS staying plain where it can't run.

#include "Probe.hpp"
#include "TestUtil.hpp"

#include <ve/anim/Animation.hpp>
#include <ve/core/Time.hpp>
#include <ve/assets/AssetManager.hpp>
#include <ve/assets/DataAsset.hpp>
#include <ve/assets/GeneratedData.hpp>
#include <ve/core/Engine.hpp>
#include <ve/assets/TextureCook.hpp>
#include <ve/assets/MaterialAsset.hpp>
#include <ve/assets/Model.hpp>
#include <ve/render/Dlss.hpp>
#include <ve/assets/ModelCook.hpp>
#include <ve/render/Impostor.hpp>
#include <ve/ui/IconBaker.hpp>
#include <ve/world/LodModel.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/Grass.hpp>
#include <ve/world/Vegetation.hpp>
#include <ve/render/Texture.hpp>
#include <ve/render/RayTracing.hpp>
#include <ve/render/passes/BuiltinPasses.hpp>
#include <ve/scene/MeshComponents.hpp>
#include <ve/scene/Scene.hpp>

#include <vfx/Atmosphere.hpp>
#include <vfx/ColorGrading.hpp>
#include <vfx/ContactShadows.hpp>
#include <vfx/DayNight.hpp>
#include <vfx/DepthOfField.hpp>
#include <vfx/EffectSprites.hpp>
#include <vfx/Fire.hpp>
#include <vfx/Noise.hpp>
#include <vfx/Particles.hpp>
#include <vfx/ScreenSpaceGI.hpp>
#include <vfx/ScreenSpaceReflections.hpp>
#include <vfx/VolumetricFog.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <imgui.h>

#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>

namespace {

using namespace tb;

/// The Velocity texture (RG16F UV motion; > 10 = "not moving"), after VelocityPass.
TextureProbe& velocityProbe()
{
    return probe("Testbed velocity probe", ve::RenderStage::AfterOpaque, -999,
                 [](ve::Renderer& r, ve::RenderGraph& g) {
                     const auto* v = g.findPass<ve::VelocityPass>();
                     const bool active = v && v->enabled && (r.temporalAAActive() || r.activeUpscaler() == ve::Renderer::ActiveUpscaler::Dlss);
                     return active ? v->velocity() : ve::kNoTexture;
                 },
                 4);
}

/// SceneColor (RGBA16F, lit, before post-processing), after the opaque scene.
TextureProbe& colorProbe()
{
    return probe("Testbed colour probe", ve::RenderStage::AfterOpaque, 1000,
                 [](ve::Renderer& r, ve::RenderGraph&) { return r.sceneColor(); }, 8);
}

/// Still settling: before `frames` frames, or while pipelines compile in the background (a changed shader
/// recompiles its pipelines when a test first draws with it: until they're ready its objects aren't drawn).
bool settling(const Context& ctx, int frames)
{
    return ctx.frame() < frames || ve::GameObject::renderer().compileStatus().busy();
}

glm::vec4 rgba16f(const TextureProbe& p, uint32_t x, uint32_t y)
{
    const auto* px = static_cast<const uint16_t*>(p.data()) + (size_t(y) * p.width() + x) * 4;
    return {glm::unpackHalf1x16(px[0]), glm::unpackHalf1x16(px[1]), glm::unpackHalf1x16(px[2]), glm::unpackHalf1x16(px[3])};
}

/// An HDR10 pixel (A2B10G10R10, Rec.2020, PQ) -> linear Rec.709 light in cd/m².
glm::vec3 hdr10Light(const void* pixel)
{
    static const std::array<float, 1024> light = [] {
        std::array<float, 1024> t{};
        for (size_t i = 0; i < t.size(); ++i) {
            const float p = std::pow(float(i) / 1023.0f, 1.0f / 78.84375f);
            t[i] = std::pow(std::max(p - 0.8359375f, 0.0f) / (18.8515625f - 18.6875f * p), 1.0f / 0.1593017578125f) * 10000.0f;
        }
        return t;
    }();
    uint32_t v = 0;
    std::memcpy(&v, pixel, 4);
    const glm::vec3 c(light[v & 1023u], light[(v >> 10) & 1023u], light[(v >> 20) & 1023u]);
    return {1.660491f * c.r - 0.587641f * c.g - 0.072850f * c.b, -0.124550f * c.r + 1.132900f * c.g - 0.008349f * c.b,
            -0.018151f * c.r - 0.100579f * c.g + 1.118730f * c.b};
}

class SkinnedMotionVectors : public Test {
    ve::Animator* m_anim = nullptr;
    TextureProbe* m_probe = nullptr;
    bool m_taaBefore = false;
    int m_phase = 0;
    int m_frozenMoving = 0;

    /// Pixels whose motion is a real value (not the "not moving" clear) above 1e-4 UV.
    int movingPixels(float* maxMotion) const
    {
        const auto* px = static_cast<const uint16_t*>(m_probe->data());
        int n = 0;
        for (size_t i = 0, count = size_t(m_probe->width()) * m_probe->height(); i < count; ++i) {
            const glm::vec2 v(glm::unpackHalf1x16(px[i * 2]), glm::unpackHalf1x16(px[i * 2 + 1]));
            if (std::abs(v.x) > 10.0f) continue; // cleared: not drawn by the velocity pass
            const float m = glm::length(v);
            if (m > 1e-4f) ++n;
            if (maxMotion) *maxMotion = std::max(*maxMotion, m);
        }
        return n;
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_taaBefore = r.settings().temporalAA;
        r.settings().temporalAA = true; // motion vectors only exist with TAA / DLSS
        m_probe = &velocityProbe();
        auto model = ve::GameObject::assets().loadModel("models/villager.gltf");
        ve::GameObject& v = ctx.root().scene().instantiate(*model, &ctx.root());
        m_anim = v.getComponent<ve::Animator>();
        m_anim->play("Walk", 0.0f);
        m_anim->speed = 0.0f; // frozen first
        ctx.lookAt({0.0f, 0.7f, 2.4f}, {0.0f, 0.6f, 0.0f}); // legs fill the view
    }
    ~SkinnedMotionVectors() override { ve::GameObject::renderer().settings().temporalAA = m_taaBefore; }
    void update(Context& ctx, float) override
    {
        switch (m_phase) {
        case 0: // frozen pose: skinned, but nothing deforms
            if (settling(ctx, 5)) return;
            m_probe->arm();
            m_phase = 1;
            return;
        case 1:
            if (!m_probe->ready()) return;
            m_frozenMoving = movingPixels(nullptr);
            m_anim->speed = 1.0f; // now it walks (in place: its world matrix never changes)
            m_phase = 2;
            return;
        case 2:
            if (settling(ctx, 15)) return;
            m_probe->arm();
            m_phase = 3;
            return;
        default: {
            if (!m_probe->ready()) return;
            float maxMotion = 0.0f;
            const int walking = movingPixels(&maxMotion);
            ctx.check("frozen pose: no motion", m_frozenMoving < 20, std::to_string(m_frozenMoving) + " pixels move");
            ctx.check("walking in place: the limbs have motion vectors", walking > 200,
                      std::to_string(walking) + " pixels move, max " + fmt(maxMotion) + " UV/frame");
            ctx.pass();
        }
        }
    }
};
TB_TEST(SkinnedMotionVectors, "render.skinned_motion_vectors", "A villager walking in place gets motion vectors from its skinning");

class WindSway : public Test {
    TextureProbe* m_probe = nullptr;
    glm::vec4 m_windBefore{0.0f};
    int m_phase = 0;
    std::optional<float> m_stillTop, m_stillMid;
    uint32_t m_topRow = 0; ///< first image row the still pole reaches

    /// Mean column of the pole's pixels (bright against the black sky) in rows [y0, y1).
    std::optional<float> poleColumn(uint32_t y0, uint32_t y1) const
    {
        double sum = 0.0;
        int n = 0;
        for (uint32_t y = y0; y < y1 && y < m_probe->height(); ++y)
            for (uint32_t x = 0; x < m_probe->width(); ++x) {
                const glm::vec4 c = rgba16f(*m_probe, x, y);
                if (c.r + c.g + c.b > 0.3f) {
                    sum += x;
                    ++n;
                }
            }
        if (n < 3) return std::nullopt;
        return float(sum / n);
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_windBefore = r.globalParam(0);
        r.setGlobalParam(0, glm::vec4(0.0f)); // calm first
        m_probe = &colorProbe();
        // A 10 m pole with its origin at its foot (the wind bends by height
        // above it), in 1 m segments so the bend has vertices to follow.
        ve::MeshData data;
        for (int i = 0; i < 10; ++i) {
            ve::MeshData seg = ve::primitives::cube({0.5f, 1.0f, 0.5f});
            for (ve::Vertex& v : seg.vertices) v.position.y += 0.5f + float(i);
            data.append(seg);
        }
        auto mat = r.createStandardMaterial();
        mat->setBaseColor({0.9f, 0.9f, 0.9f, 1.0f}).setEmissive(glm::vec3(1.0f), 2.0f);
        mat->setWind(0.05f, 0.0f, 10.0f); // 0.5 m at the top in 10 m/s
        ve::GameObject& pole = ctx.spawn("Pole");
        pole.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, data), mat);
        // Looking along -Z at the pole: above the horizon the sky is black (no effects).
        ctx.lookAt({0.0f, 5.0f, 14.0f}, {0.0f, 5.0f, 0.0f});
    }
    ~WindSway() override { ve::GameObject::renderer().setGlobalParam(0, m_windBefore); }
    void update(Context& ctx, float) override
    {
        const uint32_t h = m_probe->height();
        switch (m_phase) {
        case 0:
            if (settling(ctx, 8)) return; // (pipelines and the mesh upload settle)
            m_probe->arm();
            m_phase = 1;
            return;
        case 1:
            if (!m_probe->ready()) return;
            for (m_topRow = 0; m_topRow < h / 2 && !poleColumn(m_topRow, m_topRow + 1); ++m_topRow) {}
            m_stillTop = poleColumn(m_topRow + 3, m_topRow + 15); // near the top
            m_stillMid = poleColumn(h / 2 - 4, h / 2 + 4); // half way up (the horizon row)
            ve::GameObject::renderer().setGlobalParam(0, glm::vec4(1.0f, 0.0f, 10.0f, 0.0f)); // 10 m/s towards +X
            m_phase = 2;
            return;
        case 2:
            if (settling(ctx, 20)) return;
            m_probe->arm();
            ctx.screenshot("windy");
            m_phase = 3;
            return;
        default: {
            if (!m_probe->ready()) return;
            const auto top = poleColumn(m_topRow + 3, m_topRow + 15), mid = poleColumn(h / 2 - 4, h / 2 + 4);
            const bool seen = m_stillTop && m_stillMid && top && mid;
            ctx.check("pole visible", seen, std::string("still top ") + (m_stillTop ? "y" : "n") + ", mid " + (m_stillMid ? "y" : "n") +
                                               ", windy top " + (top ? "y" : "n") + ", mid " + (mid ? "y" : "n") + ", top row " +
                                               std::to_string(m_topRow));
            if (seen) {
                const float topShift = *top - *m_stillTop, midShift = *mid - *m_stillMid;
                ctx.check("the top leans downwind (+X: right)", topShift > 3.0f, "top moved " + fmt(topShift) + " px");
                ctx.check("lower down it bends less", midShift < topShift * 0.5f, "half way up moved " + fmt(midShift) + " px");
            }
            ctx.pass();
        }
        }
    }
};
TB_TEST(WindSway, "render.wind_sway", "A pole with a wind material bends downwind at the top, less lower down");

/// Painted wind weights (Vertex::wind): the upper half of a pole is painted
/// as a branch, the lower half as wood. With only the branch sway on, the
/// upper half leans downwind and the lower half doesn't move at all.
class WindWeights : public Test {
    TextureProbe* m_probe = nullptr;
    glm::vec4 m_windBefore{0.0f};
    int m_phase = 0;
    std::optional<float> m_stillUpper, m_stillLower;
    uint32_t m_upperRow = 0, m_lowerRow = 0; ///< image rows of 7.5 m and 2.5 m up the pole

    /// Mean column of the pole's pixels (bright against the black sky) in rows [y0, y1).
    std::optional<float> poleColumn(uint32_t y0, uint32_t y1) const
    {
        double sum = 0.0;
        int n = 0;
        for (uint32_t y = y0; y < y1 && y < m_probe->height(); ++y)
            for (uint32_t x = 0; x < m_probe->width(); ++x) {
                const glm::vec4 c = rgba16f(*m_probe, x, y);
                if (c.r + c.g + c.b > 0.3f) {
                    sum += x;
                    ++n;
                }
            }
        if (n < 3) return std::nullopt;
        return float(sum / n);
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_windBefore = r.globalParam(0);
        r.setGlobalParam(0, glm::vec4(0.0f)); // calm first
        m_probe = &colorProbe();
        ve::MeshData data;
        for (int i = 0; i < 10; ++i) {
            ve::MeshData seg = ve::primitives::cube({0.5f, 1.0f, 0.5f});
            for (ve::Vertex& v : seg.vertices) {
                v.position.y += 0.5f + float(i);
                v.wind = i >= 5 ? glm::u8vec4(255, 0, 0, 255) : glm::u8vec4(0, 0, 0, 255); // branch above 5 m, wood below
            }
            data.append(seg);
        }
        auto mat = r.createStandardMaterial();
        mat->setBaseColor({0.9f, 0.9f, 0.9f, 1.0f}).setEmissive(glm::vec3(1.0f), 2.0f);
        mat->setWind(0.0f, 0.0f, 10.0f).setWindBranch(0.2f); // no whole-plant bend: 0.2-2 m of branch lean in 10 m/s
        ve::GameObject& pole = ctx.spawn("Pole");
        pole.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, data), mat);
        ctx.lookAt({0.0f, 5.0f, 14.0f}, {0.0f, 5.0f, 0.0f});
    }
    ~WindWeights() override { ve::GameObject::renderer().setGlobalParam(0, m_windBefore); }
    void update(Context& ctx, float) override
    {
        const uint32_t h = m_probe->height();
        switch (m_phase) {
        case 0:
            if (settling(ctx, 8)) return;
            m_probe->arm();
            m_phase = 1;
            return;
        case 1: {
            if (!m_probe->ready()) return;
            uint32_t top = 0; // first row the still pole reaches: 10 m up, the horizon row is 5 m up
            for (; top < h / 2 && !poleColumn(top, top + 1); ++top) {}
            const uint32_t quarter = (h / 2 - top) / 2;
            m_upperRow = h / 2 - quarter;
            m_lowerRow = h / 2 + quarter;
            m_stillUpper = poleColumn(m_upperRow - 3, m_upperRow + 3);
            m_stillLower = poleColumn(m_lowerRow - 3, m_lowerRow + 3);
            ve::GameObject::renderer().setGlobalParam(0, glm::vec4(1.0f, 0.0f, 10.0f, 0.0f)); // 10 m/s towards +X
            m_phase = 2;
            return;
        }
        case 2:
            if (settling(ctx, 20)) return;
            m_probe->arm();
            ctx.screenshot("windy");
            m_phase = 3;
            return;
        default: {
            if (!m_probe->ready()) return;
            const auto upper = poleColumn(m_upperRow - 3, m_upperRow + 3), lower = poleColumn(m_lowerRow - 3, m_lowerRow + 3);
            const bool seen = m_stillUpper && m_stillLower && upper && lower;
            ctx.check("pole visible", seen, std::string("still upper ") + (m_stillUpper ? "y" : "n") + ", lower " + (m_stillLower ? "y" : "n") +
                                               ", windy upper " + (upper ? "y" : "n") + ", lower " + (lower ? "y" : "n"));
            if (seen) {
                const float upperShift = *upper - *m_stillUpper, lowerShift = *lower - *m_stillLower;
                ctx.check("the half painted as a branch leans downwind (+X: right)", upperShift > 3.0f, "moved " + fmt(upperShift) + " px");
                ctx.check("the half painted as wood stays put", std::abs(lowerShift) < 0.5f, "moved " + fmt(lowerShift) + " px");
            }
            ctx.pass();
        }
        }
    }
};
TB_TEST(WindWeights, "render.wind_weights", "Painted wind weights: the half of a pole painted as a branch sways, the half painted as wood doesn't");

/// Two FoliageTypes whose models name the same material file, one tall and
/// one short, with a sway of their own: each bends by its own, also after
/// the file is edited while they use it.
class SharedWindMaterial : public Test {
    std::filesystem::path m_dir = std::filesystem::temp_directory_path() / "ve_testbed_wind_material";
    std::string m_path;
    TextureProbe* m_probe = nullptr;
    glm::vec4 m_windBefore{0.0f};
    int m_phase = 0, m_from = 0;
    static constexpr float kDistance = 16.0f, kWind = 10.0f;
    static constexpr float kTall = 10.0f, kShort = 4.0f;            ///< heights (m)
    static constexpr float kTallSway = 0.05f, kShortSway = 0.1f;    ///< m per m/s at the top
    float m_fov = 65.0f;
    std::optional<float> m_stillTall, m_stillShort;

    /// Mean column of the bright pixels in the 10 rows under the topmost one, in columns [x0, x1), and their mean colour.
    std::optional<float> top(uint32_t x0, uint32_t x1, glm::vec3* color = nullptr) const
    {
        auto bright = [&](uint32_t x, uint32_t y) {
            const glm::vec4 c = rgba16f(*m_probe, x, y);
            return c.r + c.g + c.b > 0.5f;
        };
        for (uint32_t y = 0; y + 13 < m_probe->height() / 2 + m_probe->height() / 4; ++y) {
            bool any = false;
            for (uint32_t x = x0; x < x1 && !any; ++x) any = bright(x, y);
            if (!any) continue;
            double sum = 0.0;
            glm::vec3 total(0.0f);
            int n = 0;
            for (uint32_t row = y + 3; row < y + 13; ++row)
                for (uint32_t x = x0; x < x1; ++x)
                    if (bright(x, row)) {
                        sum += x;
                        total += glm::vec3(rgba16f(*m_probe, x, row));
                        ++n;
                    }
            if (n < 3) return std::nullopt;
            if (color) *color = total / float(n);
            return float(sum / n);
        }
        return std::nullopt;
    }
    /// The least a pole may lean, as a share of its sway: 0.5 of it at the swing's turn (ve_wind.glsl), less for the
    /// rows top() looks at, which are up to 13 pixels below the tip, and a pixel and a half for finding its middle.
    static float least(float height, float want, float metre)
    {
        const float below = 1.0f - 13.0f / metre / height;
        return 0.5f * below * below - 1.5f / metre / want;
    }
    /// Both poles' tops lean as far as their own sway says (0.5..1 of it: it swings), in metres.
    void checkLean(Context& ctx, const std::string& when, glm::vec3* color = nullptr)
    {
        const uint32_t w = m_probe->width();
        const auto tall = top(0, w / 2), low = top(w / 2, w, color);
        if (!ctx.check(when + ": both poles in view", tall && low && m_stillTall && m_stillShort)) return;
        const float metre = float(m_probe->height()) / (2.0f * kDistance * std::tan(glm::radians(m_fov) * 0.5f)); // pixels
        const float a = (*tall - *m_stillTall) / metre, b = (*low - *m_stillShort) / metre;
        const float wantA = kTallSway * kWind, wantB = kShortSway * kWind;
        ctx.check(when + ": the tall one leans by its own sway", a > least(kTall, wantA, metre) * wantA && a < 1.1f * wantA, fmt(a) + " m of " + fmt(least(kTall, wantA, metre) * wantA) + " to " + fmt(wantA));
        ctx.check(when + ": the short one by its own", b > least(kShort, wantB, metre) * wantB && b < 1.1f * wantB, fmt(b) + " m of " + fmt(least(kShort, wantB, metre) * wantB) + " to " + fmt(wantB));
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_windBefore = r.globalParam(0);
        r.setGlobalParam(0, glm::vec4(0.0f)); // calm first
        m_probe = &colorProbe();
        std::filesystem::create_directories(m_dir);
        m_path = (m_dir / "pole.material").generic_string();
        std::ofstream(m_path, std::ios::binary) << R"({"baseColor": [0, 0, 0, 1], "emissive": [1, 0, 0], "emissiveIntensity": 2})";
        const auto pole = [path = m_path](float height) {
            return [path, height](ve::Renderer& renderer) {
                ve::MeshData data;
                for (int i = 0; i < 10; ++i) {
                    ve::MeshData seg = ve::primitives::cube({0.4f, height * 0.1f, 0.4f});
                    for (ve::Vertex& v : seg.vertices) v.position.y += height * 0.1f * (0.5f + float(i));
                    data.append(seg);
                }
                ve::InstanceLod lod;
                lod.mesh = ve::Mesh::create(renderer, data);
                lod.materials = {ve::GameObject::assets().loadMaterial(path)};
                ve::FoliageMeshes m;
                m.variants = {{lod}};
                return m;
            };
        };
        ve::MeshLibrary::add("testbed tall pole", pole(kTall));
        ve::MeshLibrary::add("testbed short pole", pole(kShort));
        const auto plant = [&](const char* library, float sway, float x) {
            auto& type = ctx.spawn(library).addComponent<ve::FoliageType>();
            type.library = library;
            type.states = "Cut = testbed short pole";
            type.windSway = sway;
            const auto meshes = type.meshes(r);
            const ve::InstanceLod& lod = meshes->variants.at(0).at(0);
            ve::GameObject& o = ctx.spawn("Pole");
            o.transform().setPosition({x, 0.0f, 0.0f});
            o.addComponent<ve::MeshRenderer>(lod.mesh, lod.materials.at(0));
            return &type;
        };
        ve::FoliageType* tall = plant("testbed tall pole", kTallSway, -5.0f);
        ve::FoliageType* low = plant("testbed short pole", kShortSway, 3.0f);
        const auto material = [&](ve::FoliageType& t) { return t.meshes(r)->variants.at(0).at(0).materials.at(0); };
        const auto shared = ve::GameObject::assets().loadMaterial(m_path);
        ctx.check("the file's own material stays still", shared->windSway() == 0.0f);
        ctx.check("a state that uses the plant's material sways with it, by the plant's height",
                  tall->stateMeshes().at(0).second->variants.at(0).at(0).materials.at(0) == material(*tall));
        ctx.check("the meshes are still the library's", low->meshes(r)->variants.at(0).at(0).mesh == ve::MeshLibrary::get(r, "testbed short pole")->variants.at(0).at(0).mesh);
        auto& same = ctx.spawn("Same").addComponent<ve::FoliageType>();
        same.library = "testbed tall pole";
        same.windSway = kTallSway;
        ctx.check("the same wind and height is the same material", material(same) == material(*tall));
        same.windSway = 0.0f;
        ctx.check("no wind: the file's own", material(same) == shared);
        ctx.root().scene().forEach<ve::Camera>([&](ve::Camera& c) { m_fov = c.fovDegrees; });
        ctx.lookAt({0.0f, 2.0f, kDistance}, {0.0f, 2.0f, 0.0f}); // (both tops above the horizon: against the black sky)
    }
    ~SharedWindMaterial() override
    {
        ve::GameObject::renderer().setGlobalParam(0, m_windBefore);
        if (!m_path.empty()) ve::DataAssets::revert(m_path);
        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
    }
    void update(Context& ctx, float) override
    {
        switch (m_phase) {
        case 0:
        case 2:
        case 4:
            if (settling(ctx, m_from + 10)) return;
            m_probe->arm();
            if (m_phase == 2) ctx.screenshot("windy");
            ++m_phase;
            return;
        case 1:
            if (!m_probe->ready()) return;
            m_stillTall = top(0, m_probe->width() / 2);
            m_stillShort = top(m_probe->width() / 2, m_probe->width());
            ve::GameObject::renderer().setGlobalParam(0, glm::vec4(1.0f, 0.0f, kWind, 0.0f)); // towards +X
            break;
        case 3: {
            if (!m_probe->ready()) return;
            checkLean(ctx, "in the wind");
            ve::Json edited = *ve::DataAssets::get(m_path);
            edited["emissive"] = {0.0f, 1.0f, 0.0f};
            ve::DataAssets::set(m_path, edited);
            break;
        }
        default: {
            if (!m_probe->ready()) return;
            glm::vec3 color(0.0f);
            checkLean(ctx, "the file edited", &color);
            ctx.check("and the edit shows", color.g > 3.0f * color.r, "red " + fmt(color.r) + ", green " + fmt(color.g));
            ctx.pass();
            return;
        }
        }
        m_from = ctx.frame();
        ++m_phase;
    }
};
TB_TEST(SharedWindMaterial, "render.wind_shared_material", "FoliageTypes that share a material file each sway by their own wind and height, also after the file is edited");

template <bool Static>
class WindMotionVectors : public Test {
    TextureProbe* m_probe = nullptr;
    glm::vec4 m_windBefore{0.0f};
    bool m_taaBefore = false;
    float m_time = 0.0f, m_dt = 0.0f; ///< game time and step of the probed frame
    float m_fov = 65.0f;
    bool m_armed = false;
    static constexpr float kSway = 0.05f, kWind = 50.0f, kDistance = 14.0f;

    /// The top's x offset at time t: ve_wind.glsl for this pole (origin at
    /// (0,0,0): phase 0; no gusts or flutter; at its reference height: bend 1).
    static float topOffset(float t) { return kSway * kWind * (0.75f + 0.25f * std::sin(t * 1.3f)); }

    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_windBefore = r.globalParam(0);
        m_taaBefore = r.settings().temporalAA;
        r.settings().temporalAA = true; // motion vectors only exist with TAA / DLSS
        r.setGlobalParam(0, glm::vec4(1.0f, 0.0f, kWind, 0.0f)); // a gale towards +X: big, visible sway
        m_probe = &velocityProbe();
        ve::MeshData data;
        for (int i = 0; i < 10; ++i) {
            ve::MeshData seg = ve::primitives::cube({0.5f, 1.0f, 0.5f});
            for (ve::Vertex& v : seg.vertices) v.position.y += 0.5f + float(i);
            data.append(seg);
        }
        auto mat = r.createStandardMaterial();
        mat->setBaseColor({0.9f, 0.9f, 0.9f, 1.0f});
        mat->setWind(kSway, 0.0f, 10.0f);
        ve::GameObject& pole = ctx.spawn("Pole");
        pole.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, data), mat);
        if (Static) pole.setStatic(true); // batched into GPU instances, like foliage
        ctx.root().scene().forEach<ve::Camera>([&](ve::Camera& c) { m_fov = c.fovDegrees; });
        ctx.lookAt({0.0f, 5.0f, kDistance}, {0.0f, 5.0f, 0.0f});
    }
    ~WindMotionVectors() override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        r.setGlobalParam(0, m_windBefore);
        r.settings().temporalAA = m_taaBefore;
    }
    void update(Context& ctx, float) override
    {
        if (!m_armed) {
            if (settling(ctx, 10)) return;
            m_probe->arm();
            m_time = ve::GameObject::time().time;
            m_dt = ve::GameObject::time().deltaTime;
            m_armed = true;
            return;
        }
        if (!m_probe->ready()) return;
        const uint32_t w = m_probe->width(), h = m_probe->height();
        const auto* px = static_cast<const uint16_t*>(m_probe->data());
        auto at = [&](uint32_t x, uint32_t y) {
            return glm::vec2(glm::unpackHalf1x16(px[(size_t(y) * w + x) * 2]), glm::unpackHalf1x16(px[(size_t(y) * w + x) * 2 + 1]));
        };
        // Mean motion of the pole's pixels in a band of rows (drawn: not the > 10 "not moving" clear).
        auto band = [&](uint32_t y0, uint32_t y1, int* count) {
            glm::vec2 sum(0.0f);
            int n = 0;
            for (uint32_t y = y0; y < y1 && y < h; ++y)
                for (uint32_t x = 0; x < w; ++x)
                    if (const glm::vec2 v = at(x, y); std::abs(v.x) < 10.0f) {
                        sum += v;
                        ++n;
                    }
            if (count) *count = n;
            return n ? sum / float(n) : sum;
        };
        uint32_t top = 0;
        int n = 0;
        for (; top < h; ++top) {
            band(top, top + 1, &n);
            if (n > 0) break;
        }
        int topCount = 0, baseCount = 0;
        const glm::vec2 measured = band(top + 2, top + 5, &topCount);
        // 0.5-1.5 m up the pole (bend ~(h/10)^2: about 1 % of the top's), rows from the projection.
        const float halfHeight = kDistance * std::tan(glm::radians(m_fov) * 0.5f); // metres from centre to edge at the pole
        const auto rowAt = [&](float y) { return uint32_t(float(h) * (0.5f + 0.5f * (5.0f - y) / halfHeight)); };
        const glm::vec2 base = band(rowAt(1.5f), rowAt(0.5f), &baseCount);
        ctx.check("the swaying pole is in the motion vectors", topCount > 3 && baseCount > 3,
                  std::to_string(topCount) + " top pixels, " + std::to_string(baseCount) + " low ones");
        // Expected: last frame's top minus this frame's, projected (UV, unjittered).
        const float aspect = float(w) / float(h);
        const float uvPerMetre = 0.5f / (halfHeight * aspect);
        const float expected = (topOffset(m_time - m_dt) - topOffset(m_time)) * uvPerMetre;
        ctx.check("the top's motion matches the sway between frames", std::abs(measured.x - expected) < 0.1f * std::abs(expected) + 2e-5f,
                  "measured " + fmt(measured.x * float(w), 3) + " px, expected " + fmt(expected * float(w), 3) + " px (t " + fmt(m_time) + ")");
        ctx.check("low down it barely moves", std::abs(base.x) < 0.05f * std::abs(expected) + 2e-5f,
                  fmt(base.x * float(w), 4) + " px (top " + fmt(measured.x * float(w), 3) + " px)");
        ctx.pass();
    }
};
using WindMotionVectorsItem = WindMotionVectors<false>;
using WindMotionVectorsInstanced = WindMotionVectors<true>;
TB_TEST(WindMotionVectorsItem, "render.wind_motion_vectors", "A swaying pole's motion vectors match its sway between frames (top), near zero low down");
TB_TEST(WindMotionVectorsInstanced, "render.wind_motion_vectors_instanced", "The same with the pole static: batched into GPU instances, the path foliage takes");

/// Light through translucent leaves' shadows: three pale leaf cards high
/// above the ground (opaque cutout; translucency 0.5; two translucency-0.5
/// cards stacked). The ground in each shadow is compared with the open ground
/// beside it: the share of the sun that gets through.
class LeafShadowTransmission : public Test {
    TextureProbe* m_probe = nullptr;
    bool m_translucencyBefore = true;
    float m_fov = 65.0f;
    int m_phase = 0;
    float m_on[2] = {0.0f, 0.0f}; ///< single, stacked: share of the sun with translucency on
    static constexpr float kHeight = 4.0f;
    static constexpr glm::vec3 kEye{0.0f, 20.0f, 6.0f};
    static constexpr float kCardX[3] = {-5.0f, 0.0f, 5.0f}; ///< opaque, translucent, two translucent
    static constexpr float kCardZ = 4.0f;
    static constexpr glm::vec3 kAlbedo{0.8f, 0.95f, 0.6f}; ///< pale: a lot gets through
    static constexpr float kAmount = 0.5f;
    /// Expected share per leaf: luminance(albedo x white) x amount (ve.glsl).
    static float expected() { return kAmount * glm::dot(kAlbedo, glm::vec3(0.2126f, 0.7152f, 0.0722f)); }

    /// Where the sun ((-0.4, -0.8, -0.45), main.cpp) puts the shadow of a point `h` up at (x, z).
    static glm::vec3 shadowOf(float x, float z, float h) { return {x - h * 0.5f, 0.0f, z - h * 0.5625f}; }

    /// Mean luminance of SceneColor in a 7x7 window around world point `p`.
    float lumaAt(const glm::vec3& p) const
    {
        const float w = float(m_probe->width()), h = float(m_probe->height());
        const glm::mat4 view = glm::lookAt(kEye, glm::vec3(0.0f), glm::vec3(0, 1, 0));
        const glm::vec4 clip = glm::perspective(glm::radians(m_fov), w / h, 0.1f, 100.0f) * view * glm::vec4(p, 1.0f);
        const int cx = int((clip.x / clip.w * 0.5f + 0.5f) * w), cy = int((0.5f - 0.5f * clip.y / clip.w) * h);
        double sum = 0.0;
        int n = 0;
        for (int y = cy - 3; y <= cy + 3; ++y)
            for (int x = cx - 3; x <= cx + 3; ++x)
                if (x >= 0 && y >= 0 && x < int(w) && y < int(h)) {
                    const glm::vec4 c = rgba16f(*m_probe, uint32_t(x), uint32_t(y));
                    sum += 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b;
                    ++n;
                }
        return n ? float(sum / n) : 0.0f;
    }
    /// {single, stacked} share of the sun reaching the ground under the
    /// translucent cards, from the opaque card's shadow (0) and open ground (1).
    std::pair<float, float> measure(Context& ctx, const std::string& label) const
    {
        const float open = lumaAt(shadowOf(1.0f, kCardZ, kHeight)); // between the shadows
        float shade[3];
        for (int i = 0; i < 3; ++i) shade[i] = lumaAt(shadowOf(kCardX[i], kCardZ, kHeight));
        const float span = std::max(open - shade[0], 1e-4f);
        const float single = (shade[1] - shade[0]) / span, stacked = (shade[2] - shade[0]) / span;
        ctx.check(label + ": the opaque card's shadow is dark", shade[0] < open * 0.6f,
                  "open " + fmt(open, 3) + ", opaque card's shadow " + fmt(shade[0], 3));
        return {single, stacked};
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_translucencyBefore = r.settings().translucency;
        r.settings().translucency = true;
        m_probe = &colorProbe();
        auto leaf = [&](float amount) {
            auto mat = r.createStandardMaterial(ve::StandardMaterial::Mode::Cutout);
            mat->setBaseColor(glm::vec4(kAlbedo, 1.0f)).setAlphaCutoff(0.5f);
            if (amount > 0.0f) mat->setTranslucency(amount);
            return mat;
        };
        auto card = ve::Mesh::create(r, ve::primitives::plane(1.6f, 1.6f));
        auto place = [&](const char* name, float x, float h, std::shared_ptr<ve::Material> mat) {
            ve::GameObject& o = ctx.spawn(name);
            o.addComponent<ve::MeshRenderer>(card, std::move(mat));
            o.transform().setPosition({x, h, kCardZ});
        };
        place("Opaque leaf", kCardX[0], kHeight, leaf(0.0f));
        auto translucent = leaf(kAmount);
        place("Translucent leaf", kCardX[1], kHeight, translucent);
        place("Stacked leaf low", kCardX[2], kHeight, translucent);
        place("Stacked leaf high", kCardX[2], kHeight + 0.3f, translucent);
        ctx.root().scene().forEach<ve::Camera>([&](ve::Camera& c) { m_fov = c.fovDegrees; });
        ctx.lookAt(kEye, glm::vec3(0.0f));
    }
    ~LeafShadowTransmission() override { ve::GameObject::renderer().settings().translucency = m_translucencyBefore; }
    void update(Context& ctx, float) override
    {
        switch (m_phase) {
        case 0:
            if (settling(ctx, 10)) return;
            m_probe->arm();
            ctx.screenshot("translucent");
            m_phase = 1;
            return;
        case 1: {
            if (!m_probe->ready()) return;
            const auto [single, stacked] = measure(ctx, "translucency on");
            m_on[0] = single;
            m_on[1] = stacked;
            const float e = expected();
            ctx.check("a translucent leaf lets its share of the sun through its shadow", std::abs(single - e) < 0.1f,
                      fmt(single * 100.0f) + " %, expected " + fmt(e * 100.0f) + " %");
            ctx.check("two stacked let less through, about its square", stacked > e * e * 0.5f && stacked < single * 0.8f,
                      fmt(stacked * 100.0f) + " %, expected about " + fmt(e * e * 100.0f) + " %");
            ve::GameObject::renderer().settings().translucency = false; // the quality option: solid shadows again
            m_phase = 2;
            return;
        }
        case 2:
            if (settling(ctx, 20)) return;
            m_probe->arm();
            ctx.screenshot("translucency_off");
            m_phase = 3;
            return;
        default: {
            if (!m_probe->ready()) return;
            const auto [single, stacked] = measure(ctx, "translucency off");
            ctx.check("with RendererSettings::translucency off the shadows are solid", single < 0.05f && stacked < 0.05f,
                      "single " + fmt(single * 100.0f) + " %, stacked " + fmt(stacked * 100.0f) + " %");
            ctx.pass();
        }
        }
    }
};
TB_TEST(LeafShadowTransmission, "render.leaf_shadow_transmission",
        "Translucent leaves let part of the sun through their shadows (luminance(albedo) x amount; less for two layers)");

/// Parallax occlusion mapping (ve_parallax.glsl): two square holes 0.3 m deep in flat ground, seen from
/// above at an angle, one in a StandardMaterial (setParallax, a height map) on a plane at x > 0 and one a
/// decal (Decal::parallaxDepth) on the testbed's ground at x < 0. Each hole's floor is red. With parallax
/// the floor looks sunk: seen from above at an angle, it drops down the screen (the far wall fills the top
/// of the opening) and the near rim hides part of it. With the self-shadow on, the rim towards the sun
/// shades part of the floor.
class Parallax : public Test {
    static constexpr int kTex = 256;
    static constexpr float kSize = 2.4f, kDepth = 0.3f;
    static constexpr glm::vec3 kEye{0.0f, 4.0f, 5.0f};
    TextureProbe* m_probe = nullptr;
    std::shared_ptr<ve::StandardMaterial> m_material;
    ve::Decal m_decal;
    ve::DecalSystem::Handle m_decalHandle = ve::DecalSystem::kNone;
    int m_phase = 0, m_wait = 0;
    struct Red {
        int count = 0;
        float y = 0.0f, luma = 0.0f; ///< mean screen row and mean luminance of the red pixels
        int darker = 0;              ///< red pixels at least 15 % darker than in `before`
    };
    std::vector<float> m_luma; ///< the last measured frame's luminance per pixel
    Red m_flat[2], m_deep[2]; // [0] the material's hole (right half), [1] the decal's (left half)

    /// The hole: height 1 (the surface) outside the middle 40 %, 0 inside.
    static bool inHole(int x, int y) { return x >= kTex * 3 / 10 && x < kTex * 7 / 10 && y >= kTex * 3 / 10 && y < kTex * 7 / 10; }

    /// The red (hole floor) pixels in the left or right half of the frame. `compare`: count those darker
    /// than in the frame measured before (m_luma); the frame's luminance is kept for the next one.
    Red measure(bool left, bool compare = false)
    {
        std::vector<float> before = m_luma;
        m_luma.resize(size_t(m_probe->width()) * m_probe->height());
        Red r;
        const uint32_t w = m_probe->width(), h = m_probe->height();
        double ys = 0.0, ls = 0.0;
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = left ? 0 : w / 2; x < (left ? w / 2 : w); ++x) {
                const glm::vec4 c = rgba16f(*m_probe, x, y);
                const float l = 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
                const size_t at = size_t(y) * w + x;
                m_luma[at] = l;
                if (c.r > 0.02f && c.r > 2.0f * c.g && c.r > 2.0f * c.b) {
                    ++r.count;
                    ys += y;
                    ls += l;
                    r.darker += compare && at < before.size() && l < 0.85f * before[at];
                }
            }
        if (r.count) r.y = float(ys / r.count), r.luma = float(ls / r.count);
        return r;
    }
    void setParallax(float depth, float shadow)
    {
        m_material->setParallax(depth, shadow);
        ve::DecalSystem& decals = ve::GameObject::renderer().decals();
        if (m_decalHandle != ve::DecalSystem::kNone) decals.remove(m_decalHandle);
        m_decal.parallaxDepth = depth;
        m_decal.parallaxShadow = shadow;
        m_decalHandle = decals.spawn(m_decal, ve::DecalSystem::onSurface({-1.5f, 0.0f, 0.0f}, {0, 1, 0}, {kSize, kSize}, 1.0f));
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_probe = &colorProbe();
        // Textures: height (R: 1 outside the hole), the material's albedo (red in the hole, pale grey around),
        // the decal's albedo (red in the hole, transparent around: the ground shows).
        std::vector<uint8_t> height, albedo, decal;
        for (int y = 0; y < kTex; ++y)
            for (int x = 0; x < kTex; ++x) {
                const bool hole = inHole(x, y);
                const uint8_t h = hole ? 0 : 255;
                height.insert(height.end(), {h, h, h, 255});
                albedo.insert(albedo.end(), hole ? std::initializer_list<uint8_t>{200, 20, 20, 255} : std::initializer_list<uint8_t>{170, 170, 170, 255});
                // (the decal's grey rim reaches a little past the hole: its walls are drawn at the step's texels)
                const bool rim = x >= kTex / 4 && x < kTex * 3 / 4 && y >= kTex / 4 && y < kTex * 3 / 4;
                decal.insert(decal.end(), hole ? std::initializer_list<uint8_t>{200, 20, 20, 255}
                                          : rim ? std::initializer_list<uint8_t>{120, 115, 110, 255} : std::initializer_list<uint8_t>{0, 0, 0, 0});
            }
        auto tex = [&](const std::vector<uint8_t>& px, VkFormat format, const char* name) {
            return ve::Texture::create2D(r, kTex, kTex, format, px.data(), px.size(), true, ve::SamplerType::LinearClamp, name);
        };
        auto heightTex = tex(height, VK_FORMAT_R8G8B8A8_UNORM, "parallax height");
        m_material = r.createStandardMaterial();
        m_material->setAlbedoTexture(tex(albedo, VK_FORMAT_R8G8B8A8_SRGB, "parallax albedo")).setRoughness(0.9f);
        m_material->setHeightTexture(heightTex);
        ve::GameObject& plane = ctx.spawn("Parallax plane");
        plane.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::plane(kSize, kSize)), m_material);
        plane.transform().setPosition({1.5f, 0.02f, 0.0f}); // (just above the testbed's ground)
        m_decal.albedoTexture = tex(decal, VK_FORMAT_R8G8B8A8_SRGB, "parallax decal");
        m_decal.heightTexture = heightTex;
        m_decal.roughness = 0.9f;
        m_decal.roughnessOpacity = 1.0f;
        setParallax(0.0f, 0.0f);
        ctx.lookAt(kEye, glm::vec3(0.0f));
    }
    ~Parallax() override
    {
        if (m_decalHandle != ve::DecalSystem::kNone) ve::GameObject::renderer().decals().remove(m_decalHandle);
    }
    void update(Context& ctx, float) override
    {
        if (m_wait > 0) {
            --m_wait;
            return;
        }
        switch (m_phase) {
        case 0: // flat
            if (settling(ctx, 40)) return; // (the pipelines compile in the background)
            m_probe->arm();
            ctx.screenshot("flat");
            ++m_phase;
            return;
        case 1:
            if (!m_probe->ready()) return;
            m_flat[0] = measure(false);
            m_flat[1] = measure(true);
            ctx.check("both holes' floors seen flat", m_flat[0].count > 500 && m_flat[1].count > 500,
                      "red pixels: material " + std::to_string(m_flat[0].count) + ", decal " + std::to_string(m_flat[1].count));
            setParallax(kDepth, 0.0f);
            m_wait = 5;
            ++m_phase;
            return;
        case 2: // parallax, no self-shadow
            m_probe->arm();
            ctx.screenshot("parallax");
            ++m_phase;
            return;
        case 3: {
            if (!m_probe->ready()) return;
            const char* names[2] = {"material", "decal"};
            for (int i = 0; i < 2; ++i) {
                m_deep[i] = measure(i == 1);
                ctx.check(std::string(names[i]) + ": the floor drops down the screen", m_deep[i].y > m_flat[i].y + 1.5f,
                          "mean row " + fmt(m_flat[i].y) + " -> " + fmt(m_deep[i].y));
                ctx.check(std::string(names[i]) + ": the near rim hides part of it",
                          m_deep[i].count < m_flat[i].count * 0.95f && m_deep[i].count > m_flat[i].count * 0.4f,
                          std::to_string(m_flat[i].count) + " -> " + std::to_string(m_deep[i].count) + " red pixels");
            }
            setParallax(kDepth, 1.0f);
            m_wait = 5;
            ++m_phase;
            return;
        }
        case 4: // and the self-shadow
            m_probe->arm();
            ctx.screenshot("parallax_shadow");
            ++m_phase;
            return;
        case 5: {
            if (!m_probe->ready()) return;
            const char* names[2] = {"material", "decal"};
            for (int i = 0; i < 2; ++i) {
                const Red shaded = measure(i == 1, true);
                // The sun (from +x, +z, 53 degrees up) puts a strip about 0.15 m wide along the hole's +x wall in shade.
                ctx.check(std::string(names[i]) + ": the rim shades the floor from the sun", shaded.darker > shaded.count / 25,
                          std::to_string(shaded.darker) + " of " + std::to_string(shaded.count) + " floor pixels 15 % darker, mean luminance " +
                              fmt(m_deep[i].luma, 3) + " -> " + fmt(shaded.luma, 3));
            }
            setParallax(0.004f, 1.0f);
            m_wait = 5;
            ++m_phase;
            return;
        }
        case 6: // relief under a pixel deep from here
            m_probe->arm();
            ++m_phase;
            return;
        case 7: {
            if (!m_probe->ready()) return;
            const Red fine = measure(false);
            ctx.check("material: relief under a pixel deep is left out", fine.count == m_flat[0].count && std::abs(fine.luma - m_flat[0].luma) < 1e-3f,
                      std::to_string(fine.count) + " red pixels (flat " + std::to_string(m_flat[0].count) + "), luminance " + fmt(fine.luma, 3) + " (" + fmt(m_flat[0].luma, 3) + ")");
            ctx.pass();
        }
        }
    }
};
TB_TEST(Parallax, "render.parallax", "Parallax occlusion: a material's and a decal's height maps sink a hole's floor, hide it behind the rim and shade it");

/// The building shader (standard_building.frag): a grey surface on the ground, painted half worn (vertex G), that a
/// mask texture opens in the middle, down to a red layer 0.3 m below. Measures the red seen flat (no depth), sunk
/// (parallax: it drops down the screen and the near edge hides part of it), shaded by the edge, with the paint gone
/// (none may show) and with dirt painted over the surface (it takes the dirt's colour).
class BuildingShader : public Test {
    static constexpr int kTex = 256;
    static constexpr float kSize = 2.4f, kDepth = 0.3f;
    TextureProbe* m_probe = nullptr;
    std::shared_ptr<ve::StandardMaterial> m_material;
    ve::MeshRenderer* m_plane = nullptr;
    int m_phase = 0, m_wait = 0;
    struct Seen {
        int red = 0, darker = 0;           ///< red pixels, and those 15 % darker than in the picture before
        float row = 0.0f;                  ///< their mean screen row
        glm::vec3 surface{0.0f};           ///< the surface's colour beside the opening
    };
    std::vector<float> m_luma; ///< the last measured picture's luminance
    Seen m_flat, m_deep;

    Seen measure()
    {
        std::vector<float> before = std::move(m_luma);
        const uint32_t w = m_probe->width(), h = m_probe->height();
        m_luma.assign(size_t(w) * h, 0.0f);
        Seen r;
        double rows = 0.0;
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                const glm::vec4 c = rgba16f(*m_probe, x, y);
                const size_t at = size_t(y) * w + x;
                m_luma[at] = 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
                if (c.r > 0.02f && c.r > 2.0f * c.g && c.r > 2.0f * c.b) {
                    ++r.red;
                    rows += y;
                    r.darker += at < before.size() && m_luma[at] < 0.85f * before[at];
                }
            }
        if (r.red) r.row = float(rows / r.red);
        const glm::vec4 clip = ve::GameObject::renderer().frameData().camera.viewProj * glm::vec4(0.9f, 0.02f, 0.0f, 1.0f);
        r.surface = glm::vec3(rgba16f(*m_probe, uint32_t((clip.x / clip.w * 0.5f + 0.5f) * float(w)), uint32_t((clip.y / clip.w * 0.5f + 0.5f) * float(h))));
        return r;
    }
    void paint(const glm::vec4& color)
    {
        ve::MeshData d = ve::primitives::plane(kSize, kSize);
        for (ve::Vertex& v : d.vertices) v.color = color;
        m_plane->mesh = ve::Mesh::create(ve::GameObject::renderer(), d);
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_probe = &colorProbe();
        std::vector<uint8_t> mask, grey, red, black;
        for (int y = 0; y < kTex; ++y)
            for (int x = 0; x < kTex; ++x) {
                const bool hole = x >= kTex * 3 / 10 && x < kTex * 7 / 10 && y >= kTex * 3 / 10 && y < kTex * 7 / 10;
                const uint8_t v = hole ? 255 : 0;
                mask.insert(mask.end(), {v, 128, 0, 255});
                grey.insert(grey.end(), {170, 170, 170, 255});
                red.insert(red.end(), {200, 20, 20, 255});
                black.insert(black.end(), {0, 0, 0, 255});
            }
        auto tex = [&](const std::vector<uint8_t>& px, VkFormat format, const char* name) {
            return ve::Texture::create2D(r, kTex, kTex, format, px.data(), px.size(), true, ve::SamplerType::LinearClamp, name);
        };
        m_material = r.createStandardMaterial();
        ve::MaterialAsset asset;
        asset.fragmentShader = "standard_building.frag";
        asset.apply(*m_material, ve::GameObject::assets());
        ctx.check("the engine ships the shader", m_material->shader().desc().fragment == "standard_building.frag", m_material->shader().desc().fragment);
        ctx.check("reflection probes may capture it", m_material->shader().desc().probeCapture, "ShaderDesc::probeCapture");
        m_material->setAlbedoTexture(tex(grey, VK_FORMAT_R8G8B8A8_SRGB, "building surface")).setRoughness(0.9f);
        m_material->setTexture(5, tex(red, VK_FORMAT_R8G8B8A8_SRGB, "building under"));
        m_material->setTexture(8, tex(mask, VK_FORMAT_R8G8B8A8_UNORM, "building mask"));
        m_material->setHeightTexture(tex(black, VK_FORMAT_R8G8B8A8_UNORM, "building relief"));
        m_material->setVector(4, {1.0f, 1.0f, 1.0f, 1.0f});
        m_material->setVector(5, {0.02f, 0.02f, 0.3f, 0.95f});     // blue dirt
        m_material->setVector(6, {1.0f, 1.0f, kDepth * 0.5f, 1.0f}); // half the depth is the surface's thickness, half relief
        m_material->setVector(7, {1.0f, 8.0f, 0.65f, 0.2f});
        m_material->setParallax(0.0f, 0.0f);
        ve::GameObject& plane = ctx.spawn("Building surface");
        m_plane = &plane.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::plane(kSize, kSize)), m_material);
        plane.transform().setPosition({0.0f, 0.02f, 0.0f});
        paint({0.0f, 0.5f, 0.0f, 1.0f});
        ctx.lookAt({0.0f, 4.0f, 4.0f}, glm::vec3(0.0f));
    }
    void next(int wait) { m_wait = wait, ++m_phase; }
    void update(Context& ctx, float) override
    {
        if (m_wait > 0) {
            --m_wait;
            return;
        }
        if (m_phase % 2 == 0) { // take a picture
            if (m_phase == 0 && settling(ctx, 40)) return;
            m_probe->arm();
            static constexpr const char* kNames[] = {"building_flat", "building_sunk", "building_shaded", "building_whole", "building_dirty"};
            ctx.screenshot(kNames[m_phase / 2]);
            ++m_phase;
            return;
        }
        if (!m_probe->ready()) return;
        const Seen now = measure();
        switch (m_phase / 2) {
        case 0:
            m_flat = now;
            ctx.check("the layer below shows where the mask and the paint open the surface", now.red > 1000, std::to_string(now.red) + " red pixels");
            m_material->setParallax(kDepth, 0.0f);
            break;
        case 1:
            m_deep = now;
            ctx.check("it lies below the surface: it drops down the screen", now.row > m_flat.row + 1.5f, "mean row " + fmt(m_flat.row) + " -> " + fmt(now.row));
            ctx.check("the near edge hides part of it", now.red < m_flat.red * 0.95f && now.red > m_flat.red * 0.4f,
                      std::to_string(m_flat.red) + " -> " + std::to_string(now.red) + " red pixels");
            m_material->setParallax(kDepth, 1.0f);
            break;
        case 2:
            ctx.check("the edge shades it from the sun", now.darker > now.red / 25, std::to_string(now.darker) + " of " + std::to_string(now.red) + " red pixels 15 % darker");
            paint({0.0f, 0.0f, 0.0f, 1.0f});
            break;
        case 3:
            ctx.check("no wear painted: the surface is whole", now.red == 0, std::to_string(now.red) + " red pixels");
            m_flat = now;
            paint({1.0f, 0.0f, 0.0f, 1.0f});
            break;
        default:
            ctx.check("painted dirt covers the surface", now.surface.b > 3.0f * now.surface.r && m_flat.surface.b < 2.0f * m_flat.surface.r,
                      "rgb " + fmt(m_flat.surface.r, 3) + " " + fmt(m_flat.surface.g, 3) + " " + fmt(m_flat.surface.b, 3) + " -> " + fmt(now.surface.r, 3) + " " +
                          fmt(now.surface.g, 3) + " " + fmt(now.surface.b, 3));
            ctx.pass();
            return;
        }
        next(5);
    }
};
TB_TEST(BuildingShader, "render.building_shader", "standard_building.frag: where paint and mask open a surface, the layer below shows sunk behind its edge; dirt covers it");

/// Retro-reflection (StandardMaterial::setRetroReflection), on two signs (a white disc with a
/// red ring). One faces the sun: from the sun's own direction (the sun behind the eye) it must be
/// far brighter with retro-reflection than without, from 22 degrees off that axis about the same.
/// The other faces away from the sun, lit by a point light (a torch): held at the eye it must
/// blaze, held 1.5 m aside not. A spot-light torch with a cookie (a dark disc in the middle, as
/// from a bulb) must leave the sign's middle dark and light the rest: the cookie masks the
/// retro-reflection as it masks the light. Then the colour splitting: the torch a lobe's width off
/// the eye, the rainbow on, must colour the sign; and a hexagonal prism-cell mask must break it
/// into cells.
class RetroReflection : public Test {
    static constexpr float kGain = 300.0f, kSpread = 1.0f, kDistance = 4.0f;
    static constexpr float kMaskTiling = 3.0f; // (real cells are millimetres; these are big enough to see at 4 m)
    static constexpr int kTex = 256;
    struct Shot {
        const char* name;
        int sign;        ///< 0 faces the sun, 1 faces away (the torch)
        float offAxis;   ///< sign 0: how far the eye is off the sun's axis (radians)
        int torch;       ///< sign 1: 0 at the eye, 1 1.5 m aside, 2 a lobe's width off the eye, 3 a spot light with a cookie at the eye
        float rainbow;   ///< 0 = no retro-reflection at all, otherwise its rainbow + 1
        bool mask;
    };
    // (Each shot with retro-reflection follows the same view without it.)
    static constexpr Shot kShots[] = {
        {"sun_off", 0, 0.0f, 0, 0.0f, false},          {"sun_behind_eye", 0, 0.0f, 0, 1.0f, false},
        {"sun_aside_off", 0, 0.4f, 0, 0.0f, false},    {"sun_aside", 0, 0.4f, 0, 1.0f, false},
        {"torch_off", 1, 0.0f, 0, 0.0f, false},        {"torch_at_eye", 1, 0.0f, 0, 1.0f, false},
        {"torch_aside_off", 1, 0.0f, 1, 0.0f, false},  {"torch_aside", 1, 0.0f, 1, 1.0f, false},
        {"cookie_torch_off", 1, 0.0f, 3, 0.0f, false}, {"cookie_torch", 1, 0.0f, 3, 1.0f, false},
        {"torch_halo_white", 1, 0.0f, 2, 1.0f, false}, {"torch_halo_rainbow", 1, 0.0f, 2, 2.0f, false},
        {"torch_halo_hex", 1, 0.0f, 2, 2.0f, true},
    };
    struct Result {
        float luma = 0, saturation = 0, variation = 0;
        float side = 0; ///< mean luminance in two small boxes 0.3 m left and right of the middle (the cookie's lit ring)
    };
    TextureProbe* m_probe = nullptr;
    std::shared_ptr<ve::StandardMaterial> m_material[2];
    std::shared_ptr<ve::Texture> m_mask;
    glm::vec3 m_center[2], m_normal[2];
    ve::GameObject* m_torch = nullptr;
    ve::GameObject* m_spot = nullptr; ///< the torch as a spot light with a cookie
    Result m_results[std::size(kShots)];
    size_t m_shot = 0;
    int m_phase = 0, m_wait = 0;

    static glm::vec3 sunDirection() { return glm::normalize(glm::vec3(-0.4f, -0.8f, -0.45f)); } // (testbed main.cpp: the way the light travels)
    glm::vec3 eye(const Shot& s) const
    {
        const glm::vec3 n = m_normal[s.sign], side = glm::normalize(glm::cross(n, glm::vec3(0, 1, 0)));
        return m_center[s.sign] + kDistance * glm::normalize(n * std::cos(s.offAxis) + side * std::sin(s.offAxis));
    }
    /// Mean luminance, saturation and luminance variation (std / mean) in a box round the frame's middle.
    Result measure(int half, int dx = 0) const
    {
        const uint32_t w = m_probe->width(), h = m_probe->height();
        double l = 0, l2 = 0, sat = 0;
        int n = 0;
        for (int y = int(h / 2) - half; y <= int(h / 2) + half; ++y)
            for (int x = int(w / 2) + dx - half; x <= int(w / 2) + dx + half; ++x) {
                const glm::vec3 c = glm::vec3(rgba16f(*m_probe, uint32_t(x), uint32_t(y)));
                const float lum = 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
                const float hi = std::max({c.r, c.g, c.b}), lo = std::min({c.r, c.g, c.b});
                l += lum, l2 += double(lum) * lum, sat += (hi - lo) / std::max(hi, 1e-5f), ++n;
            }
        Result r;
        r.luma = float(l / n);
        r.saturation = float(sat / n);
        r.variation = float(std::sqrt(std::max(0.0, l2 / n - (l / n) * (l / n))) / std::max(l / n, 1e-9));
        return r;
    }
    /// Prism cells: pointy-top hexagons, 7 across and 8 rows down a square tile (1 % off true
    /// hexagons). R 1 in a cell, 0 on the seams; G a random hue offset per cell.
    static std::vector<uint8_t> hexMask()
    {
        const float s3 = std::sqrt(3.0f), px = 7.0f * s3, py = 12.0f; // the tile, in cell radii
        std::vector<uint8_t> out;
        out.reserve(size_t(kTex) * kTex * 4);
        for (int y = 0; y < kTex; ++y)
            for (int x = 0; x < kTex; ++x) {
                const float X = (x + 0.5f) / kTex * px, Y = (y + 0.5f) / kTex * py;
                float d1 = 1e9f, d2 = 1e9f;
                int best = 0;
                for (int j = int(Y / 1.5f) - 1; j <= int(Y / 1.5f) + 2; ++j)
                    for (int i = int(X / s3) - 2; i <= int(X / s3) + 2; ++i) {
                        const float cx = s3 * (float(i) + 0.5f * float(j & 1)), cy = 1.5f * float(j);
                        float dx = std::fabs(X - cx), dy = std::fabs(Y - cy);
                        dx = std::min(dx, px - dx), dy = std::min(dy, py - dy); // (the tile repeats)
                        const float d = std::sqrt(dx * dx + dy * dy);
                        const int id = ((i % 7) + 7) % 7 + 7 * (((j % 8) + 8) % 8);
                        if (d < d1) d2 = d1, d1 = d, best = id;
                        else if (d < d2) d2 = d;
                    }
                const float edge = std::clamp((d2 - d1 - 0.06f) / 0.1f, 0.0f, 1.0f); // (d2 - d1: twice the distance to the seam)
                const uint32_t hash = uint32_t(best) * 2654435761u;
                out.insert(out.end(), {uint8_t(edge * 255.0f), uint8_t(hash >> 24), 0, 255});
            }
        return out;
    }

public:
    void setup(Context& ctx) override
    {
        m_probe = &colorProbe();
        ve::Renderer& r = ve::GameObject::renderer();
        // The sign's face: white inside a red ring, transparent-free (the plane is the disc's square).
        std::vector<uint8_t> face;
        for (int y = 0; y < kTex; ++y)
            for (int x = 0; x < kTex; ++x) {
                const float d = glm::length(glm::vec2(x + 0.5f, y + 0.5f) / float(kTex) - 0.5f) * 2.0f;
                const bool ring = d > 0.78f && d < 0.98f;
                face.insert(face.end(), ring ? std::initializer_list<uint8_t>{200, 20, 25, 255} : std::initializer_list<uint8_t>{235, 235, 235, 255});
            }
        auto faceTex = ve::Texture::create2D(r, kTex, kTex, VK_FORMAT_R8G8B8A8_SRGB, face.data(), face.size(), true, ve::SamplerType::LinearClamp, "sign face");
        const std::vector<uint8_t> mask = hexMask();
        m_mask = ve::Texture::create2D(r, kTex, kTex, VK_FORMAT_R8G8B8A8_UNORM, mask.data(), mask.size(), true, ve::SamplerType::LinearRepeat, "prism mask");
        const glm::vec3 toSun = -sunDirection();
        m_center[0] = {0.0f, 2.5f, 0.0f};
        m_normal[0] = toSun;
        m_center[1] = {-5.0f, 1.6f, -3.0f};
        m_normal[1] = glm::normalize(glm::vec3(-0.4f, 0.0f, -0.45f)); // (away from the sun: its back is lit)
        for (int i = 0; i < 2; ++i) {
            m_material[i] = r.createStandardMaterial();
            m_material[i]->setAlbedoTexture(faceTex).setRoughness(0.6f);
            ve::GameObject& sign = ctx.spawn(i == 0 ? "Sign facing the sun" : "Sign facing away");
            sign.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::plane(1.0f, 1.0f)), m_material[i]);
            // (The plane's +y becomes the sign's normal, its x stays level: the sign stands upright.)
            const glm::vec3 x = glm::normalize(glm::cross(glm::vec3(0, 1, 0), m_normal[i]));
            sign.transform().setRotation(glm::quat_cast(glm::mat3(x, m_normal[i], glm::cross(x, m_normal[i]))));
            sign.transform().setPosition(m_center[i]);
        }
        m_torch = &ctx.spawn("Torch");
        auto& light = m_torch->addComponent<ve::PointLight>();
        light.color = glm::vec3(1.0f);
        light.intensity = 10.0f;
        light.range = 12.0f;
        m_torch->setActive(false);
        // The cookie: dark in a disc 0.3 of the beam's radius across the middle, white round it.
        constexpr int kCookie = 128;
        std::vector<uint8_t> cookie;
        for (int y = 0; y < kCookie; ++y)
            for (int x = 0; x < kCookie; ++x) {
                const float d = glm::length(glm::vec2(x + 0.5f, y + 0.5f) / float(kCookie) - 0.5f) * 2.0f;
                const uint8_t v = uint8_t(255.0f * std::clamp((d - 0.27f) / 0.06f, 0.0f, 1.0f));
                cookie.insert(cookie.end(), {v, v, v, 255});
            }
        m_spot = &ctx.spawn("Cookie torch");
        auto& spot = m_spot->addComponent<ve::SpotLight>();
        spot.color = glm::vec3(1.0f);
        spot.range = 12.0f;
        spot.innerAngle = 9.5f;
        spot.outerAngle = 10.0f; // (the cookie's edge 0.7 m out at 4 m: the sign is inside it)
        spot.cookieTexture = ve::Texture::create2D(r, kCookie, kCookie, VK_FORMAT_R8G8B8A8_UNORM, cookie.data(), cookie.size(), true,
                                                   ve::SamplerType::LinearClamp, "cookie");
        m_spot->setActive(false);
    }
    void update(Context& ctx, float) override
    {
        if (m_wait > 0) {
            --m_wait;
            return;
        }
        if (m_phase == 0 && settling(ctx, 40)) return;
        if (m_phase == 0) { // set the shot up
            const Shot& s = kShots[m_shot];
            const glm::vec3 e = eye(s);
            ctx.lookAt(e, m_center[s.sign]);
            ve::StandardMaterial& mat = *m_material[s.sign];
            mat.setRetroReflection(s.rainbow > 0.0f ? kGain : 0.0f, kSpread, std::max(s.rainbow - 1.0f, 0.0f));
            mat.setRetroReflectionMask(s.mask ? m_mask : nullptr, kMaskTiling);
            m_torch->setActive(s.sign == 1 && s.torch != 3);
            m_spot->setActive(s.torch == 3);
            const glm::vec3 side = glm::normalize(glm::cross(m_normal[1], glm::vec3(0, 1, 0)));
            const glm::vec3 offsets[3] = {{0.0f, 0.02f, 0.0f}, side * 1.5f, glm::vec3(0, 1, 0) * (kDistance * std::tan(glm::radians(1.3f * kSpread)))};
            m_torch->transform().setPosition(e + offsets[s.torch]);
            // (Dimmer in the halo shots, so their screenshots show its colours instead of clipping to white.)
            m_torch->getComponent<ve::PointLight>()->intensity = s.torch == 2 ? 0.15f : 10.0f;
            if (s.torch == 3) {
                const glm::vec3 at = e + glm::vec3(0.0f, 0.02f, 0.0f);
                m_spot->transform().setPosition(at);
                m_spot->transform().setRotation(glm::quatLookAt(glm::normalize(m_center[1] - at), glm::vec3(0, 1, 0)));
                m_spot->getComponent<ve::SpotLight>()->intensity = 0.3f; // (dim, so the screenshot shows the cookie)
            }
            m_wait = 10; // (the temporal filters settle)
            m_phase = 1;
            return;
        }
        if (m_phase == 1) {
            m_probe->arm();
            ctx.screenshot(std::string("retro_") + kShots[m_shot].name);
            m_phase = 2;
            return;
        }
        if (!m_probe->ready()) return;
        // (Sun: only the antisolar spot, a lobe's width round the middle, retro-reflects. Torch: all of the white.)
        m_results[m_shot] = measure(kShots[m_shot].torch == 3 ? 4 : kShots[m_shot].sign == 0 ? 3 : 18);
        m_results[m_shot].side = 0.5f * (measure(3, -21).luma + measure(3, 21).luma); // (0.3 m: the sign is about 70 px across)
        m_wait = 3;
        m_phase = 0;
        if (++m_shot < std::size(kShots)) return;

        auto at = [&](const char* name) {
            for (size_t i = 0; i < std::size(kShots); ++i)
                if (std::string(kShots[i].name) == name) return m_results[i];
            return Result{};
        };
        auto gain = [&](const char* on, const char* off) { return at(on).luma / std::max(at(off).luma, 1e-6f); };
        const float sunOn = gain("sun_behind_eye", "sun_off"), sunAside = gain("sun_aside", "sun_aside_off");
        const float torchOn = gain("torch_at_eye", "torch_off"), torchAside = gain("torch_aside", "torch_aside_off");
        ctx.check("the sun behind the eye: the sign blazes", sunOn > 5.0f, "x" + fmt(sunOn, 1) + " with retro-reflection");
        ctx.check("22 degrees off the sun's axis: an ordinary sign", sunAside < 1.3f, "x" + fmt(sunAside, 2));
        ctx.check("a torch at the eye: the sign blazes", torchOn > 5.0f, "x" + fmt(torchOn, 1));
        ctx.check("the torch 1.5 m aside: an ordinary sign", torchAside < 1.3f, "x" + fmt(torchAside, 2));
        const Result cookie = at("cookie_torch"), cookieOff = at("cookie_torch_off");
        ctx.check("a torch's cookie masks it: its dark middle stays dark, the rest blazes",
                  cookie.side > 4.0f * cookie.luma && cookie.side > 5.0f * cookieOff.side,
                  "middle " + fmt(cookie.luma, 3) + ", 0.3 m out " + fmt(cookie.side, 3) + " (without retro-reflection " + fmt(cookieOff.side, 3) + ")");
        ctx.check("the rainbow colours the halo", at("torch_halo_rainbow").saturation > at("torch_halo_white").saturation + 0.15f,
                  "saturation " + fmt(at("torch_halo_white").saturation, 2) + " -> " + fmt(at("torch_halo_rainbow").saturation, 2));
        ctx.check("the hex mask breaks it into cells", at("torch_halo_hex").variation > 2.0f * at("torch_halo_rainbow").variation + 0.05f,
                  "luminance variation " + fmt(at("torch_halo_rainbow").variation, 2) + " -> " + fmt(at("torch_halo_hex").variation, 2));
        ctx.pass();
    }
};
TB_TEST(RetroReflection, "render.retro_reflection",
        "Retro-reflective signs: blaze with the sun behind the eye or a torch at it, ordinary off-axis; rainbow halo; hexagonal prism-cell mask");

/// Tonemapper::GranTurismo7: thirteen scene-linear colours through the pass, against what the published operator makes
/// of them (values computed with the C++ version in Google's Filament, which builds on the authors' code; scene-linear
/// 1.0 is 250 cd/m2, the display's white).
class Gt7Tonemap : public Test {
    struct Swatch {
        glm::vec3 scene, shown; ///< linear Rec.709: what goes in, what the display shows
    };
    static constexpr Swatch kSwatches[] = {
        {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}},
        {{0.02f, 0.02f, 0.02f}, {0.0105f, 0.0105f, 0.0105f}},
        {{0.18f, 0.18f, 0.18f}, {0.1794f, 0.1794f, 0.1794f}},
        {{0.5f, 0.5f, 0.5f}, {0.4979f, 0.4979f, 0.4979f}},
        {{1.0f, 1.0f, 1.0f}, {0.8352f, 0.8352f, 0.8352f}},
        {{2.0f, 2.0f, 2.0f}, {1.0f, 1.0f, 1.0f}},
        {{8.0f, 8.0f, 8.0f}, {1.0f, 1.0f, 1.0f}},
        {{0.5f, 0.05f, 0.02f}, {0.4846f, 0.0416f, 0.0140f}},
        {{4.0f, 0.8f, 0.1f}, {1.0f, 0.7627f, 0.2338f}},
        {{16.0f, 5.0f, 0.6f}, {1.0f, 1.0f, 1.0f}},
        {{0.1f, 0.3f, 2.0f}, {0.1373f, 0.2765f, 1.0f}},
        {{0.05f, 1.2f, 0.1f}, {0.0944f, 0.9786f, 0.0965f}},
        {{60.0f, 40.0f, 20.0f}, {1.0f, 1.0f, 1.0f}},
    };
    static constexpr float kSpacing = 0.5f;
    TextureProbe* m_probe = nullptr;
    vfx::ColorGradingPass* m_grade = nullptr;
    bool m_added = false, m_wasEnabled = false;
    vfx::ColorGradingSettings m_before;
    int m_wait = 0;
    bool m_armed = false;

    static glm::vec3 place(size_t i) { return {(float(i) - 6.0f) * kSpacing, 0.0f, 0.0f}; }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_grade = r.graph().findPass<vfx::ColorGradingPass>();
        if (!m_grade) {
            m_grade = &r.graph().addPass<vfx::ColorGradingPass>();
            m_added = true;
        }
        m_wasEnabled = !m_added && m_grade->enabled;
        m_before = m_grade->settings;
        m_grade->enabled = true;
        m_grade->settings = vfx::ColorGradingSettings::neutral();
        m_grade->settings.tonemapper = vfx::ColorGradingSettings::Tonemapper::GranTurismo7;
        if (const auto* composite = r.graph().findPass<ve::CompositePass>())
            m_grade->settings.exposureEV = -std::log2(composite->effectiveExposure());
        m_probe = &probe("Testbed graded probe", ve::RenderStage::PostProcess, 101, // (right after the pass)
                         [](ve::Renderer&, ve::RenderGraph& g) { return g.texture("GradedColor"); }, 8);
        for (size_t i = 0; i < std::size(kSwatches); ++i) {
            auto mat = r.createMaterial(r.builtinShader(ve::BuiltinShader::Unlit));
            mat->setVector(0, glm::vec4(kSwatches[i].scene, 1.0f));
            mat->setVector(3, {1.0f, 1.0f, 0.0f, 0.0f}); // (uv scale; no vertex colour)
            ve::GameObject& o = ctx.spawn("Swatch");
            o.transform().setPosition(place(i));
            o.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(glm::vec3(kSpacing, 2.0f, 0.1f))), mat);
        }
        ctx.lookAt({0.0f, 0.0f, 6.0f}, {0.0f, 0.0f, 0.0f});
    }
    ~Gt7Tonemap() override
    {
        if (!m_grade) return;
        m_grade->enabled = m_wasEnabled; // (a pass the test added stays, switched off: its texture can't be created twice)
        m_grade->settings = m_before;
    }
    void update(Context& ctx, float) override
    {
        if (!m_armed) {
            if (settling(ctx, 10) || ++m_wait < 4) return;
            m_probe->arm();
            ctx.screenshot("swatches");
            m_armed = true;
            return;
        }
        if (!m_probe->ready()) return;
        const glm::mat4& viewProj = ve::GameObject::renderer().frameData().camera.viewProj;
        float worst = 0.0f;
        std::string where;
        for (size_t i = 0; i < std::size(kSwatches); ++i) {
            const Swatch& s = kSwatches[i];
            const glm::vec4 clip = viewProj * glm::vec4(place(i), 1.0f);
            const glm::vec3 got = glm::vec3(rgba16f(*m_probe, uint32_t((clip.x / clip.w * 0.5f + 0.5f) * float(m_probe->width())),
                                                    uint32_t((clip.y / clip.w * 0.5f + 0.5f) * float(m_probe->height()))));
            const glm::vec3 d = glm::abs(got - s.shown);
            const float off = std::max({d.r, d.g, d.b});
            if (off > worst) {
                worst = off;
                where = "scene " + fmt(s.scene.r, 2) + " " + fmt(s.scene.g, 2) + " " + fmt(s.scene.b, 2) + " shows " + fmt(got.r, 4) + " " + fmt(got.g, 4) +
                        " " + fmt(got.b, 4) + ", expected " + fmt(s.shown.r, 4) + " " + fmt(s.shown.g, 4) + " " + fmt(s.shown.b, 4);
            }
        }
        ctx.check("every colour shows as the published operator maps it", worst < 0.006f, "furthest off by " + fmt(worst, 4) + ": " + where);
        ctx.pass();
    }
};
TB_TEST(Gt7Tonemap, "render.gt7_tonemap", "ColorGradingPass: the Gran Turismo 7 tonemapper shows known colours as the published operator does");

/// RendererSettings::hdrOutput, headless (as if the display were HDR): the signal, decoded back to light. Mid
/// tones stay as bright as in SDR with every tonemapper, highlights go past white but not past the display's
/// peak, a table (LUT) keeps working, the interface's white has its own brightness, photos stay SDR pictures, and
/// switched off the picture is the SDR one again.
class HdrOutput : public Test {
    static constexpr float kPeak = 1000.0f, kSceneWhite = 200.0f, kInterfaceWhite = 250.0f; // cd/m²
    static constexpr float kScene[] = {0.18f, 1.0f, 4.0f, 60.0f}; ///< the swatches, linear grey
    static constexpr float kSpacing = 1.0f;
    using Curve = vfx::ColorGradingSettings::Tonemapper;
    struct Look {
        const char* name;
        int curve; ///< a Tonemapper, or -1 for CompositePass's own
        bool lut;
    };
    static constexpr Look kLooks[] = {{"Gran Turismo 7", int(Curve::GranTurismo7), false}, {"ACES (fitted)", int(Curve::AcesFitted), false},
                                      {"ACES (Hill)", int(Curve::AcesHill), false},        {"AgX", int(Curve::AgX), false},
                                      {"Filmic", int(Curve::Filmic), false},              {"Reinhard", int(Curve::Reinhard), false},
                                      {"Khronos Neutral", int(Curve::KhronosNeutral), false}, {"none", int(Curve::None), false},
                                      {"Gran Turismo 7 and a LUT", int(Curve::GranTurismo7), true}, {"the built-in one", -1, false}};
    static constexpr size_t kLookCount = std::size(kLooks);

    ve::RendererSettings m_before;
    vfx::ColorGradingPass* m_grade = nullptr;
    ve::CompositePass* m_composite = nullptr;
    bool m_added = false, m_wasEnabled = false;
    vfx::ColorGradingSettings m_gradeBefore;
    float m_vignetteBefore = 0.0f;
    std::shared_ptr<ve::Texture> m_lut;
    TextureProbe *m_probe = nullptr, *m_photo = nullptr;
    std::array<std::array<float, 4>, kLookCount> m_sdr{}, m_hdr{}; ///< light of each swatch, in multiples of the scene's white
    size_t m_look = 0;
    int m_phase = 0; ///< 0 SDR, 1 HDR, 2 the interface, 3 a photo, 4 off again
    int m_since = 0;
    bool m_armed = false;
    std::filesystem::path m_file;

    static float srgbLight(uint8_t v)
    {
        const float c = float(v) / 255.0f;
        return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }
    static glm::vec3 place(size_t i) { return {(float(i) - 1.5f) * kSpacing, 0.0f, 0.0f}; }
    glm::uvec2 pixel(size_t i, const TextureProbe& p) const
    {
        const glm::vec4 clip = ve::GameObject::renderer().frameData().camera.viewProjNoJitter * glm::vec4(place(i), 1.0f);
        return {uint32_t((clip.x / clip.w * 0.5f + 0.5f) * float(p.width())), uint32_t((clip.y / clip.w * 0.5f + 0.5f) * float(p.height()))};
    }
    static const uint8_t* at(const TextureProbe& p, glm::uvec2 px) { return static_cast<const uint8_t*>(p.data()) + (size_t(px.y) * p.width() + px.x) * 4; }
    void apply(const Look& look)
    {
        m_grade->enabled = look.curve >= 0;
        m_grade->settings = vfx::ColorGradingSettings::neutral();
        if (look.curve >= 0) m_grade->settings.tonemapper = Curve(look.curve);
        if (look.lut) m_grade->settings.lut = m_lut;
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_before = r.settings();
        m_grade = r.graph().findPass<vfx::ColorGradingPass>();
        m_added = !m_grade;
        if (!m_grade) m_grade = &r.graph().addPass<vfx::ColorGradingPass>();
        m_wasEnabled = !m_added && m_grade->enabled;
        m_gradeBefore = m_grade->settings;
        m_composite = r.graph().findPass<ve::CompositePass>();
        m_vignetteBefore = std::exchange(m_composite->vignette, 0.0f);
        // A LUT that changes nothing: two slices of 2 x 2.
        std::array<uint8_t, 4 * 2 * 4> texels{};
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 4; ++x) {
                uint8_t* t = &texels[size_t(y * 4 + x) * 4];
                t[0] = x % 2 ? 255 : 0, t[1] = y ? 255 : 0, t[2] = x / 2 ? 255 : 0, t[3] = 255;
            }
        m_lut = ve::Texture::create2D(r, 4, 2, VK_FORMAT_R8G8B8A8_UNORM, texels.data(), texels.size(), false, ve::SamplerType::LinearClamp);
        m_probe = &probe("Testbed display probe", ve::RenderStage::Overlay, (1 << 21) + 1, [](ve::Renderer& rr, ve::RenderGraph&) { return rr.displayTarget(); }, 4);
        m_photo = &probe("Testbed photo probe", ve::RenderStage::Composite, 1 << 20, // (photos draw nothing after)
                         [](ve::Renderer& rr, ve::RenderGraph&) { return rr.photoCaptureActive() ? rr.displayTarget() : ve::kNoTexture; }, 4);
        for (size_t i = 0; i < std::size(kScene); ++i) {
            auto mat = r.createMaterial(r.builtinShader(ve::BuiltinShader::Unlit));
            mat->setVector(0, glm::vec4(glm::vec3(kScene[i] / m_composite->effectiveExposure()), 1.0f));
            mat->setVector(3, {1.0f, 1.0f, 0.0f, 0.0f}); // (uv scale; no vertex colour)
            ve::GameObject& o = ctx.spawn("Swatch");
            o.transform().setPosition(place(i));
            o.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(glm::vec3(kSpacing, 2.0f, 0.1f))), mat);
        }
        ctx.lookAt({0.0f, 0.0f, 6.0f}, {0.0f, 0.0f, 0.0f});
        r.settings().hdrOutput = false;
        r.settings().hdrPeak = kPeak;
        r.settings().hdrSceneWhite = kSceneWhite;
        r.settings().hdrInterfaceWhite = kInterfaceWhite;
        apply(kLooks[0]);
    }
    ~HdrOutput() override
    {
        if (!m_grade) return;
        ve::GameObject::renderer().settings() = m_before;
        m_grade->enabled = m_wasEnabled;
        m_grade->settings = m_gradeBefore;
        m_composite->vignette = m_vignetteBefore;
        std::error_code ec;
        if (!m_file.empty()) std::filesystem::remove(m_file, ec);
    }
    void next(int phase)
    {
        m_phase = phase;
        m_since = 0;
        m_armed = false;
    }
    void judge(Context& ctx)
    {
        for (size_t l = 0; l < kLookCount; ++l) {
            const std::string name = kLooks[l].name;
            const auto &sdr = m_sdr[l], &hdr = m_hdr[l];
            const std::string values = "SDR " + fmt(sdr[0], 3) + " " + fmt(sdr[1], 3) + " " + fmt(sdr[2], 3) + " " + fmt(sdr[3], 3) + ", HDR " + fmt(hdr[0], 3) + " " +
                                       fmt(hdr[1], 3) + " " + fmt(hdr[2], 3) + " " + fmt(hdr[3], 3) + " x white";
            ctx.check(name + ": mid grey stays as it is", std::abs(hdr[0] - sdr[0]) < 0.03f * sdr[0] + 0.004f, values);
            ctx.check(name + ": highlights go past white, in order, up to the peak",
                      hdr[1] >= sdr[1] - 0.02f && hdr[2] > hdr[1] + 0.3f && hdr[3] > hdr[2] + 0.3f && hdr[3] > 4.0f && hdr[3] < kPeak / kSceneWhite * 1.02f, values);
        }
    }
    void update(Context& ctx, float) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        if (!r.settings().headless) { // (on screen it depends on the display)
            r.settings().hdrOutput = true;
            if (++m_since < 10) return;
            ctx.check("HDR is on, or says why not", r.hdrActive() || !r.hdrStatus().empty(), r.hdrStatus());
            ctx.pass();
            return;
        }
        if (m_phase == 2) ImGui::GetForegroundDrawList()->AddRectFilled({0.0f, 0.0f}, {80.0f, 80.0f}, IM_COL32_WHITE);
        if (ctx.frame() < 5 || r.compileStatus().busy()) return;
        TextureProbe& p = m_phase == 3 ? *m_photo : *m_probe;
        if (!m_armed) {
            if (++m_since < 5) return;
            if (m_phase == 3) {
                m_file = std::filesystem::temp_directory_path() / "testbed_hdr_photo.png";
                r.beginPhotoCapture({.samples = 6, .warmupFrames = 2, .path = m_file.string()});
            }
            p.arm();
            m_armed = true;
            return;
        }
        if (!p.ready()) return;
        switch (m_phase) {
        case 0:
        case 1:
            for (size_t i = 0; i < std::size(kScene); ++i) {
                const uint8_t* px = at(p, pixel(i, p));
                (m_phase ? m_hdr : m_sdr)[m_look][i] = m_phase ? hdr10Light(px).g / kSceneWhite : srgbLight(px[1]);
            }
            m_look = (m_look + 1) % kLookCount;
            apply(kLooks[m_look]);
            next(m_phase);
            if (m_look != 0) return;
            if (m_phase == 1) {
                ctx.check("HDR is on", r.hdrActive() && r.hdrFrame() && r.backbuffer() != r.displayTarget(), r.hdrStatus());
                judge(ctx);
                ctx.screenshot("hdr"); // (saved as an SDR display shows it)
            }
            r.settings().hdrOutput = true;
            next(m_phase + 1);
            return;
        case 2: {
            const glm::vec3 light = hdr10Light(at(p, {30, 30}));
            ctx.check("the interface's white has its own brightness", std::abs(light.g - kInterfaceWhite) < 0.02f * kInterfaceWhite && std::abs(light.r - light.b) < 5.0f,
                      fmt(light.r, 0) + " " + fmt(light.g, 0) + " " + fmt(light.b, 0) + " cd/m2, asked for " + fmt(kInterfaceWhite, 0));
            next(3);
            return;
        }
        case 3: {
            if (r.photoCaptureActive()) return;
            const float grey = srgbLight(at(p, pixel(0, p))[1]), white = srgbLight(at(p, pixel(3, p))[1]);
            ctx.check("a photo is an SDR picture", std::abs(grey - m_sdr[0][0]) < 0.01f && white > 0.98f && std::filesystem::exists(m_file),
                      "mid grey " + fmt(grey, 3) + ", expected " + fmt(m_sdr[0][0], 3) + "; the brightest " + fmt(white, 3));
            r.settings().hdrOutput = false;
            next(4);
            return;
        }
        default: {
            const float grey = srgbLight(at(p, pixel(0, p))[1]);
            ctx.check("switched off, it is the SDR picture again", !r.hdrActive() && r.backbuffer() == r.displayTarget() && std::abs(grey - m_sdr[0][0]) < 0.01f, fmt(grey, 3));
            ctx.pass();
        }
        }
    }
};
TB_TEST(HdrOutput, "render.hdr_output", "HDR output: mid tones as in SDR, highlights up to the display's peak, the interface at its own brightness, SDR photos");

/// DayNightCycle::sunPathYaw: the sun's path turned round the scene, and nothing else about it.
class SunPath : public Test {
    vfx::DayNightCycle* m_cycle = nullptr;
    void setup(Context& ctx) override
    {
        const auto near = [](const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b) < 1e-3f; };
        const glm::vec3 set = vfx::DayNightCycle::sunDirection(18.0f), turned = vfx::DayNightCycle::sunDirection(18.0f, 90.0f);
        ctx.check("the sun sets in the west, and in the south with its path turned by 90 degrees", near(set, {-1, 0, 0}) && near(turned, {0, 0, 1}),
                  fmt(set.x, 2) + " " + fmt(set.z, 2) + " -> " + fmt(turned.x, 2) + " " + fmt(turned.z, 2));
        float off = 0.0f;
        for (float h = 0.0f; h < 24.0f; h += 0.5f)
            off = std::max(off, std::abs(vfx::DayNightCycle::sunDirection(h).y - vfx::DayNightCycle::sunDirection(h, 122.0f).y));
        ctx.check("its height at every hour stays", off < 1e-4f, "off by " + fmt(off, 5));
        // Sunset: the light goes without a jump, first from the ground, then from the clouds 2 km up.
        const auto light = [](float degrees, float altitude) {
            const float a = glm::radians(degrees);
            return vfx::AtmospherePass::sunTransmittance({std::cos(a), std::sin(a), 0.0f}, 1.5f, altitude).r;
        };
        float jump = 0.0f;
        for (const float altitude : {2.0f, 2000.0f})
            for (float e = 5.0f; e > -5.0f; e -= 0.02f) jump = std::max(jump, std::abs(light(e, altitude) - light(e - 0.02f, altitude)) / light(5.0f, altitude));
        ctx.check("the sunlight fades out at sunset without a jump", jump < 0.02f, "largest change over 0.02 degrees: " + fmt(100.0f * jump, 2) + " % of its light at 5 degrees");
        ctx.check("the ground is dark once the sun is a degree down, the clouds not yet", light(-1.0f, 2.0f) == 0.0f && light(-1.0f, 2000.0f) > 0.01f && light(-3.0f, 2000.0f) == 0.0f,
                  "clouds " + fmt(light(-1.0f, 2000.0f), 3) + " at 1 degree down");
        m_cycle = &ctx.spawn<vfx::DayNightCycle>();
        m_cycle->timeOfDay = 17.5f;
        m_cycle->sunPathYaw = 122.0f;
    }
    void update(Context& ctx, float) override
    {
        if (ctx.frame() < 3) return;
        const glm::vec3 want = vfx::DayNightCycle::sunDirection(m_cycle->timeOfDay, 122.0f);
        const ve::DirectionalLight* sun = m_cycle->sun();
        const float along = sun ? glm::dot(-sun->transform().forward(), want) : 0.0f;
        ctx.check("the sun light follows the turned path", along > 0.9999f, "cosine " + fmt(along, 5));
        for (ve::DirectionalLight* l : {m_cycle->sun(), m_cycle->moon()})
            if (l) l->gameObject().destroy();
        ctx.pass();
    }
};
TB_TEST(SunPath, "render.sun_path", "DayNightCycle::sunPathYaw turns where the sun rises and sets, not how high it stands; its light fades out at sunset, later on the clouds");

/// VolumetricFogPass::surfaceDistance: a wall 1.5 km away, in an even haze of 0.001 a metre, is seen through 900 m of it by
/// default (maxDistance) and through all 1.5 km with a surfaceDistance beyond the wall; the sky beside it stays as it was.
class FogDistance : public Test {
    vfx::VolumetricFogPass* m_fog = nullptr;
    vfx::AtmospherePass* m_sky = nullptr;
    TextureProbe* m_haze = nullptr;
    int m_shot = 0, m_wait = 0;
    bool m_armed = false;
    float m_wall[2]{}, m_beside[2]{}; ///< what passes the haze (0..1) with surfaceDistance 0 and 3000
    /// The passes' settings before the test.
    struct {
        bool sky, clouds, ambient, fog, temporal;
        float density, falloff, noise, reach;
    } m_before{};

    template <class T>
    static T* pass(ve::RenderGraph& g)
    {
        T* p = g.findPass<T>();
        if (!p) {
            p = &g.addPass<T>();
            p->enabled = false; // (stays, switched off, when the test ends)
        }
        return p;
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_sky = pass<vfx::AtmospherePass>(r.graph());
        m_fog = pass<vfx::VolumetricFogPass>(r.graph());
        m_before = {m_sky->enabled, m_sky->clouds, m_sky->driveAmbient, m_fog->enabled, m_fog->temporal, m_fog->density, m_fog->heightFalloff, m_fog->noise, m_fog->surfaceDistance};
        m_sky->enabled = m_fog->enabled = true;
        m_sky->clouds = m_sky->driveAmbient = false;
        m_fog->temporal = false; // every frame is the whole picture
        m_fog->density = 0.001f;
        m_fog->heightFalloff = 0.0f;
        m_fog->noise = 0.0f;
        m_haze = &probe("Testbed fog probe", ve::RenderStage::Transparent, 60, [](ve::Renderer&, ve::RenderGraph& g) { return g.texture("FogBuffer"); }, 8u);
        ve::GameObject& wall = ctx.spawn("Wall");
        wall.transform().setPosition({0.0f, 0.0f, -1505.0f});
        wall.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(glm::vec3(400.0f, 4000.0f, 10.0f))), r.createStandardMaterial());
        ctx.lookAt({0.0f, 30.0f, 0.0f}, {0.0f, 90.0f, -100.0f});
    }
    ~FogDistance() override
    {
        if (!m_fog) return;
        m_sky->enabled = m_before.sky;
        m_sky->clouds = m_before.clouds;
        m_sky->driveAmbient = m_before.ambient;
        m_fog->enabled = m_before.fog;
        m_fog->temporal = m_before.temporal;
        m_fog->density = m_before.density;
        m_fog->heightFalloff = m_before.falloff;
        m_fog->noise = m_before.noise;
        m_fog->surfaceDistance = m_before.reach;
    }
    void update(Context& ctx, float) override
    {
        m_fog->surfaceDistance = m_shot ? 3000.0f : 0.0f;
        if (!m_armed) {
            if (settling(ctx, 10) || ++m_wait < 4) return;
            m_wait = 0;
            m_haze->arm();
            m_armed = true;
            return;
        }
        if (!m_haze->ready()) return;
        m_armed = false;
        const uint32_t w = m_haze->width(), h = m_haze->height();
        m_wall[m_shot] = rgba16f(*m_haze, w / 2, h / 2).a;
        m_beside[m_shot] = rgba16f(*m_haze, w / 16, h / 4).a;
        if (++m_shot < 2) return;
        // (The view climbs 31 degrees: the wall is 1500 / cos(31) = 1750 m along it.)
        ctx.check("by default the haze in front of a far wall ends at maxDistance", std::abs(m_wall[0] - std::exp(-0.9f)) < 0.05f, fmt(m_wall[0], 3) + " passes, expected 0.407");
        ctx.check("with a surfaceDistance beyond it all of the way counts", std::abs(m_wall[1] - std::exp(-1.75f)) < 0.05f, fmt(m_wall[1], 3) + " passes, expected 0.174");
        ctx.check("the sky's haze stays as it was", std::abs(m_beside[0] - m_beside[1]) < 0.01f, fmt(m_beside[0], 3) + " and " + fmt(m_beside[1], 3));
        ctx.pass();
    }
};
TB_TEST(FogDistance, "render.fog_distance", "VolumetricFogPass::surfaceDistance: how far off the haze in front of the land still grows, apart from the sky's");

/// Smoke in haze (EffectSpritePass after VolumetricFogPass): black smoke 200 m off gets the haze of 200 m, whether a wall
/// 1.5 km away stands behind it or the sky. Hazed by what is behind it, it would vanish in front of the wall.
class SmokeInHaze : public Test {
    vfx::VolumetricFogPass* m_fog = nullptr;
    vfx::AtmospherePass* m_sky = nullptr;
    vfx::EffectSpritePass* m_particles = nullptr;
    vfx::FirePass* m_flames = nullptr;
    TextureProbe* m_scene = nullptr;
    int m_wait = 0, m_shot = 0;
    bool m_armed = false;
    float m_flame = 0.0f; ///< what the flames add to the picture without haze
    /// The passes' settings before the test.
    struct {
        bool sky, clouds, ambient, fog, temporal, particles, flames;
        float density, falloff, noise, reach;
    } m_before{};

    template <class T>
    static T* pass(ve::RenderGraph& g)
    {
        T* p = g.findPass<T>();
        if (!p) {
            p = &g.addPass<T>();
            p->enabled = false; // (stays, switched off, when the test ends)
        }
        return p;
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_sky = pass<vfx::AtmospherePass>(r.graph());
        m_fog = pass<vfx::VolumetricFogPass>(r.graph());
        m_particles = pass<vfx::EffectSpritePass>(r.graph());
        m_flames = pass<vfx::FirePass>(r.graph());
        m_before = {m_sky->enabled, m_sky->clouds, m_sky->driveAmbient, m_fog->enabled, m_fog->temporal, m_particles->enabled, m_flames->enabled,
                    m_fog->density, m_fog->heightFalloff, m_fog->noise, m_fog->surfaceDistance};
        m_sky->enabled = m_fog->enabled = m_particles->enabled = m_flames->enabled = true;
        m_sky->clouds = m_sky->driveAmbient = false;
        m_fog->temporal = false; // every frame is the whole picture
        m_fog->density = 0.001f;
        m_fog->heightFalloff = 0.0f;
        m_fog->noise = 0.0f;
        m_fog->surfaceDistance = 3000.0f;
        m_scene = &probe("Testbed smoke probe", ve::RenderStage::Transparent, 900, [](ve::Renderer& rr, ve::RenderGraph&) { return rr.sceneColor(); }, 8u);
        // The wall fills the left half of the view; a bank of smoke stands before both halves, below the middle.
        ve::GameObject& wall = ctx.spawn("Wall");
        wall.transform().setPosition({-2000.0f, 0.0f, -1505.0f});
        wall.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(glm::vec3(4000.0f, 4000.0f, 10.0f))), r.createStandardMaterial());
        for (const float x : {-40.0f, 40.0f}) {
            ve::GameObject& smoke = ctx.spawn("Smoke");
            smoke.transform().setPosition({x, 100.0f, -200.0f});
            vfx::ParticleSettings& s = smoke.addComponent<vfx::ParticleEmitter>().settings;
            s.rate = 100.0f;
            s.maxParticles = 20; // (one over the other: solid in the middle)
            s.lifetimeMin = s.lifetimeMax = 1000.0f;
            s.velocity = s.velocityRandom = glm::vec3(0.0f);
            s.sizeStart = s.sizeEnd = 30.0f;
            s.sizeRandom = 0.0f;
            s.colorStart = s.colorMid = s.colorEnd = {0.0f, 0.0f, 0.0f, 1.0f};
            s.prewarm = 1.0f;
        }
        ve::GameObject& fire = ctx.spawn("Fire");
        fire.transform().setPosition({-110.0f, 60.0f, -200.0f});
        auto& flames = fire.addComponent<vfx::Fire>();
        flames.height = 40.0f;
        flames.radius = 14.0f;
        flames.intensity = 50.0f;
        flames.speed = 0.0f; // (the same flames in both pictures)
        flames.haze = flames.coals = 0.0f;
        ctx.lookAt({0.0f, 130.0f, 0.0f}, {0.0f, 130.0f, -100.0f});
    }
    ~SmokeInHaze() override
    {
        if (!m_particles) return;
        m_sky->enabled = m_before.sky;
        m_sky->clouds = m_before.clouds;
        m_sky->driveAmbient = m_before.ambient;
        m_fog->enabled = m_before.fog;
        m_fog->temporal = m_before.temporal;
        m_fog->density = m_before.density;
        m_fog->heightFalloff = m_before.falloff;
        m_fog->noise = m_before.noise;
        m_fog->surfaceDistance = m_before.reach;
        m_particles->enabled = true; // (it costs nothing while nothing plays, and other tests need it)
        m_flames->enabled = m_before.flames;
    }
    void update(Context& ctx, float) override
    {
        m_fog->density = m_shot ? 0.001f : 0.0f; // first without haze, then with it
        if (!m_armed) {
            if (settling(ctx, 10) || ++m_wait < 4) return;
            m_scene->arm();
            m_armed = true;
            return;
        }
        if (!m_scene->ready()) return;
        m_armed = false;
        m_wait = 0;
        const auto brightness = [&](const glm::vec3& world) {
            const glm::vec4 clip = ve::GameObject::renderer().frameData().camera.viewProj * glm::vec4(world, 1.0f);
            const glm::vec2 uv = glm::vec2(clip) / clip.w * 0.5f + 0.5f;
            const glm::vec4 c = rgba16f(*m_scene, uint32_t(uv.x * float(m_scene->width())), uint32_t(uv.y * float(m_scene->height())));
            return (c.r + c.g + c.b) / 3.0f;
        };
        // (The wall a little to the side is as bright as behind the flames.)
        const float flame = brightness({-110.0f, 70.0f, -200.0f}) - brightness({-150.0f, 70.0f, -200.0f});
        if (m_shot++ == 0) {
            m_flame = flame;
            return;
        }
        ctx.check("flames shine through the haze in front of them, not all the way to the wall", m_flame > 0.5f && std::abs(flame / m_flame - std::exp(-0.235f)) < 0.05f,
                  fmt(flame / m_flame, 3) + " of " + fmt(m_flame, 2) + " passes, expected 0.791");
        const float smokeOnWall = brightness({-40.0f, 100.0f, -200.0f}), smokeOnSky = brightness({40.0f, 100.0f, -200.0f});
        const float wall = brightness({-40.0f, 160.0f, -200.0f});
        ctx.check("the haze lies on the smoke", smokeOnWall > 0.02f * wall, fmt(smokeOnWall, 4) + " in front of the wall (" + fmt(wall, 4) + ")");
        ctx.check("the smoke stays dark before the hazed wall", smokeOnWall < 0.4f * wall, fmt(smokeOnWall / wall, 2) + " of the wall's brightness");
        ctx.check("and the same before the sky", std::abs(smokeOnWall / smokeOnSky - 1.0f) < 0.2f, fmt(smokeOnWall, 4) + " and " + fmt(smokeOnSky, 4));
        ctx.pass();
    }
};
TB_TEST(SmokeInHaze, "render.smoke_in_haze", "Particles and flames after the fog: smoke is hazed by its own distance, not by that of the hills or the sky behind it");

/// vfx::TerrainShade and the fog that reads it: a hill's shadow over a plain far beyond the sun's shadow cascades. Its map
/// against the terrain's own heights, and the haze of the valley as the sun sinks behind the hill: it fades, where it used
/// to go out within a step or two when the shadow reached the camera.
class HazeAtSunset : public Test {
    static constexpr float kFrom = 14.0f, kTo = 1.0f, kStep = 0.5f; // the sun's elevation (degrees)
    ve::Terrain* m_terrain = nullptr;
    ve::DirectionalLight* m_sun = nullptr;
    vfx::AtmospherePass* m_sky = nullptr;
    vfx::VolumetricFogPass* m_fog = nullptr;
    TextureProbe* m_map = nullptr;
    TextureProbe* m_haze = nullptr;
    float m_elevation = kFrom;
    std::vector<float> m_light;                  ///< the haze's light at each elevation
    static constexpr size_t kColumns = 16;
    std::vector<std::array<float, kColumns>> m_columns; ///< ... in columns across the picture
    int m_wait = 0;
    bool m_armed = false, m_mapChecked = false;

    glm::vec3 towardsSun() const
    {
        const float e = glm::radians(m_elevation);
        return {-std::cos(e), std::sin(e), 0.0f};
    }
    void aim() { m_sun->transform().setRotation(glm::quatLookAt(-towardsSun(), glm::vec3(0, 1, 0))); }

    template <class T>
    static T* pass(ve::RenderGraph& g)
    {
        T* p = g.findPass<T>();
        if (!p) {
            p = &g.addPass<T>();
            p->enabled = false; // (stays, switched off, when the test ends: its textures can't be created twice)
        }
        return p;
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_sky = pass<vfx::AtmospherePass>(r.graph());
        m_fog = pass<vfx::VolumetricFogPass>(r.graph());
        m_before = {m_sky->enabled, m_sky->clouds, m_sky->driveAmbient, m_fog->enabled, m_fog->temporal, m_fog->density, m_fog->heightFalloff, m_fog->noise};
        m_sky->enabled = m_fog->enabled = true;
        m_sky->clouds = m_sky->driveAmbient = false;
        m_fog->temporal = false; // every frame is the whole picture
        m_fog->density = 0.002f;
        m_fog->heightFalloff = 0.03f;
        m_fog->noise = 0.0f;
        const auto texture = [](const char* name) { return [name](ve::Renderer&, ve::RenderGraph& g) { return g.texture(name); }; };
        m_map = &probe("Testbed terrain shade probe", ve::RenderStage::Transparent, 60, texture("TerrainShade"), 4u);
        m_haze = &probe("Testbed fog probe", ve::RenderStage::Transparent, 60, texture("FogBuffer"), 8u);

        m_terrain = &ctx.spawn<ve::Terrain>();
        m_terrain->size = 1024.0f;
        m_terrain->cellSize = 4.0f;
        m_terrain->baseHeight = 0.0f;
        m_terrain->noiseAmplitude = 0.0f;
        m_terrain->borderHeight = 0.0f;
        m_terrain->borderNoise = 0.0f;
        m_terrain->waterLevel = -100.0f;
        ve::GameObject& hill = ctx.spawn("Hill");
        hill.setParent(m_terrain);
        hill.transform().setPosition({-300.0f, 0.0f, 0.0f});
        auto& stamp = hill.addComponent<ve::TerrainStamp>();
        stamp.mode = ve::TerrainStampShape::Mode::Raise;
        stamp.height = 40.0f;
        stamp.radius = 40.0f;
        stamp.falloff = 60.0f;
        // A barn near the camera, its shadow in the haze in front of it: that says nothing about the haze beyond.
        auto material = r.createStandardMaterial();
        ve::GameObject& barn = ctx.spawn("Barn");
        barn.transform().setPosition({-45.0f, 3.0f, 12.0f});
        barn.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(glm::vec3(6.0f, 6.0f, 14.0f))), material);
        ve::GameObject* sun = m_terrain->scene().find("Sun"); // (the testbed's own)
        m_sun = sun ? sun->getComponent<ve::DirectionalLight>() : nullptr;
        if (!ctx.check("the testbed has a sun", m_sun != nullptr)) {
            ctx.pass();
            return;
        }
        m_before.sun = sun->transform().rotation();
        m_before.shadows = r.settings().maxShadowDistance;
        r.settings().maxShadowDistance = 50.0f; // as the homestead's scenes: the hill is far outside
        m_sky->setSun(m_sun);
        aim();
        ctx.lookAt({0.0f, 3.0f, 0.0f}, {-100.0f, 6.0f, 0.0f}); // at the hill and the sun
    }
    ~HazeAtSunset() override
    {
        if (!m_fog) return;
        if (m_sun) {
            m_sun->transform().setRotation(m_before.sun);
            ve::GameObject::renderer().settings().maxShadowDistance = m_before.shadows;
        }
        m_sky->sunObject.reset();
        m_sky->enabled = m_before.sky;
        m_sky->clouds = m_before.clouds;
        m_sky->driveAmbient = m_before.ambient;
        m_fog->enabled = m_before.fog;
        m_fog->temporal = m_before.temporal;
        m_fog->density = m_before.density;
        m_fog->heightFalloff = m_before.falloff;
        m_fog->noise = m_before.noise;
    }
    /// The map against a march over the terrain's own heights, along the hill's shadow.
    void checkMap(Context& ctx)
    {
        const auto* texels = static_cast<const uint16_t*>(m_map->data());
        const float size = 1024.0f, tangent = std::tan(glm::radians(m_elevation));
        float worst = 0.0f, tallest = 0.0f;
        std::string where;
        for (uint32_t x = 4; x < m_map->width() - 4; ++x) {
            const float px = m_terrain->data()->origin.x + (float(x) + 0.5f) / float(m_map->width()) * size;
            if (px < -190.0f) continue; // (on the hill, or in front of it)
            float want = -1000.0f;
            for (float s = 6.0f; px - s > -0.5f * size; s += 1.0f) want = std::max(want, m_terrain->height(px - s, 0.0f) - s * tangent);
            const float got = m_fog->terrainShade().rect().w + glm::unpackHalf1x16(texels[(size_t(m_map->height() / 2) * m_map->width() + x) * 2]);
            if (want < 1.0f) continue; // (no shadow worth the name there)
            tallest = std::max(tallest, want);
            if (std::abs(got - want) > worst) {
                worst = std::abs(got - want);
                where = "at x " + fmt(px, 0) + ": " + fmt(got, 1) + " m, expected " + fmt(want, 1) + " m";
            }
        }
        ctx.check("the map holds how high the hill's shadow stands over the plain", tallest > 15.0f && worst < 1.0f, "furthest off " + where + "; hill " + fmt(m_terrain->height(-300.0f, 0.0f), 0) + " m, plain " + fmt(m_terrain->height(0.0f, 0.0f), 0) + " m, tallest shadow " + fmt(tallest, 1) + " m");
    }
    void update(Context& ctx, float) override
    {
        if (!m_armed) {
            // (The hill and the map's heights come from worker threads: a fast GPU is many frames ahead of them.)
            if (m_fog->terrainShade().textureIndex() == ve::kInvalidIndex || m_terrain->height(-300.0f, 0.0f) < 39.0f) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                m_wait = 0;
                return;
            }
            if (settling(ctx, 10) || ++m_wait < (m_light.empty() ? 20 : 2)) return;
            m_wait = 0;
            m_haze->arm();
            if (!m_mapChecked) m_map->arm();
            if (m_elevation == 6.0f) ctx.screenshot("shadow_in_the_haze");
            m_armed = true;
            return;
        }
        if (!m_haze->ready() || (!m_mapChecked && !m_map->ready())) return;
        m_armed = false;
        if (!m_mapChecked) checkMap(ctx);
        m_mapChecked = true;
        // The haze in the picture's middle: over the plain between the camera and the hill.
        std::array<float, kColumns> columns{};
        for (uint32_t y = m_haze->height() * 2 / 5; y < m_haze->height() * 3 / 5; ++y)
            for (uint32_t x = 0; x < m_haze->width(); ++x) columns[x * kColumns / m_haze->width()] += rgba16f(*m_haze, x, y).g;
        m_columns.push_back(columns);
        m_light.push_back(std::accumulate(columns.begin(), columns.end(), 0.0f));
        if (m_elevation > kTo) {
            m_elevation -= kStep;
            aim();
            return;
        }
        float drop = 0.0f, at = 0.0f;
        for (size_t i = 1; i < m_light.size(); ++i)
            if (m_light[i - 1] - m_light[i] > drop) {
                drop = m_light[i - 1] - m_light[i];
                at = kFrom - kStep * float(i);
            }
        const float all = *std::max_element(m_light.begin(), m_light.end());
        ctx.check("the haze darkens as the sun sinks behind the hill", m_light.back() < 0.4f * all, "to " + fmt(100.0f * m_light.back() / all, 0) + " % of its brightest");
        ctx.check("bit by bit", drop < 0.16f * all, "largest drop in half a degree: " + fmt(100.0f * drop / all, 1) + " %, at " + fmt(at, 1) + " degrees");
        float rise = 0.0f, when = 0.0f;
        for (size_t i = 1; i < m_columns.size(); ++i)
            for (size_t c = 0; c < kColumns; ++c)
                if (const float more = (m_columns[i][c] - m_columns[i - 1][c]) / m_columns[0][c]; more > rise) {
                    rise = more;
                    when = kFrom - kStep * float(i);
                }
        ctx.check("nowhere does it light up on the way, the barn's shadow or not", rise < 0.01f, "largest rise in half a degree: " + fmt(100.0f * rise, 1) + " %, at " + fmt(when, 1) + " degrees");
        ctx.pass();
    }
    /// The passes' settings before the test.
    struct Before {
        bool sky = false, clouds = false, ambient = false, fog = false, temporal = false;
        float density = 0.0f, falloff = 0.0f, noise = 0.0f, shadows = 0.0f;
        glm::quat sun{1.0f, 0.0f, 0.0f, 0.0f};
    } m_before;
};
TB_TEST(HazeAtSunset, "render.haze_at_sunset", "VolumetricFogPass: a far hill's shadow climbs through the haze as the sun sets (TerrainShade)");

/// Storm cells (AtmospherePass::storms): the cooked storm map and what the sky shows of it.
class StormClouds : public Test {
    TextureProbe* m_probe = nullptr;
    vfx::AtmospherePass* m_sky = nullptr;
    bool m_added = false; ///< the test added the pass (the testbed runs without the effects unless --fx)
    bool m_wasEnabled = false; ///< the pass's `enabled` before the test (false for one the test added)
    int m_phase = 0, m_wait = 0;
    std::vector<glm::vec3> m_clear; ///< the sky without clouds, one colour per probed pixel
    size_t m_few = 0;               ///< pixels a few cells changed
    size_t m_crisp = 0;             ///< pixels the cloud layer covers with crisp edges
    /// Pixels by their angle from the sun's middle: next to its disc, and far from it.
    struct Sun {
        size_t near = 0, far = 0;
    };
    Sun m_covered; ///< of those, how many an overcast sky covers without a clearing
    /// The pass's settings before the test (restored when the pass wasn't the test's own).
    struct Saved {
        bool clouds, temporalClouds, driveAmbient;
        float coverage, storms, wisps, clearing;
        glm::vec2 wind;
    } m_saved{};

    /// The sky above the horizon (the image's upper 45 %), every 2nd pixel.
    std::vector<glm::vec3> sky() const
    {
        std::vector<glm::vec3> px;
        for (uint32_t y = 0; y < m_probe->height() * 45 / 100; y += 2)
            for (uint32_t x = 0; x < m_probe->width(); x += 2) px.emplace_back(rgba16f(*m_probe, x, y));
        return px;
    }
    /// How many pixels of `now` differ from the clear sky by more than `by` (linear scene colour).
    size_t changed(const std::vector<glm::vec3>& now, float by) const
    {
        size_t n = 0;
        for (size_t i = 0; i < now.size() && i < m_clear.size(); ++i) {
            const glm::vec3 d = glm::abs(now[i] - m_clear[i]);
            if (std::max({d.r, d.g, d.b}) > by) ++n;
        }
        return n;
    }
    /// How many pixels of the whole image differ from `m_clear` within `inner` degrees of the sun's middle and beyond
    /// `outer`, and in `all` how many there are of each. An empty `m_clear` takes this image as the clear one.
    Sun changedAroundSun(float inner, float outer, Sun& all)
    {
        const glm::mat4 toWorld = glm::inverse(ve::GameObject::renderer().frameData().camera.viewProj);
        const uint32_t w = m_probe->width(), h = m_probe->height();
        const bool first = m_clear.empty();
        Sun out;
        size_t i = 0;
        for (uint32_t y = 0; y < h; y += 2)
            for (uint32_t x = 0; x < w; x += 2, ++i) {
                const glm::vec3 now = rgba16f(*m_probe, x, y);
                if (first) {
                    m_clear.push_back(now);
                    continue;
                }
                const glm::vec2 ndc{(float(x) + 0.5f) / float(w) * 2.0f - 1.0f, (float(y) + 0.5f) / float(h) * 2.0f - 1.0f};
                const glm::vec4 a = toWorld * glm::vec4(ndc, 1.0f, 1.0f), b = toWorld * glm::vec4(ndc, 0.5f, 1.0f);
                const glm::vec3 ray = glm::normalize(glm::vec3(b) / b.w - glm::vec3(a) / a.w);
                const float angle = glm::degrees(std::acos(std::min(glm::dot(ray, m_sky->towardsSun()), 1.0f)));
                const glm::vec3 d = glm::abs(now - m_clear[i]);
                const bool differs = std::max({d.r, d.g, d.b}) > 0.02f;
                if (angle < inner) {
                    ++all.near;
                    out.near += differs;
                } else if (angle > outer) {
                    ++all.far;
                    out.far += differs;
                }
            }
        return out;
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_sky = r.graph().findPass<vfx::AtmospherePass>();
        if (!m_sky) {
            m_sky = &r.graph().addPass<vfx::AtmospherePass>();
            m_added = true;
        }
        m_wasEnabled = !m_added && m_sky->enabled;
        m_sky->enabled = true;
        m_saved = {m_sky->clouds, m_sky->temporalClouds, m_sky->driveAmbient, m_sky->coverage, m_sky->storms, m_sky->cloudWisps, m_sky->sunClearing, m_sky->windVelocity};
        m_sky->clouds = false;
        m_sky->coverage = 0.0f; // no cloud layer: only the storm cells are measured
        m_sky->storms = 0.0f;
        m_sky->cloudWisps = 0.0f;
        m_sky->sunClearing = 0.0f;
        m_sky->temporalClouds = false; // every frame is the whole picture
        m_sky->windVelocity = {0.0f, 0.0f};
        m_sky->driveAmbient = false;
        m_probe = &colorProbe();
        ctx.lookAt({0.0f, 2.0f, 0.0f}, {-100.0f, 22.0f, 30.0f});

        // The storm map itself (CPU).
        const uint32_t n = 256;
        const std::vector<uint8_t> map = vfx::generateStormMap(n);
        const auto* texels = reinterpret_cast<const uint16_t*>(map.data()); // the first of its two RGBA16 layers
        size_t towers = 0, anvils = 0, firstCells = 0, lastCells = 0;
        double seam = 0.0, inner = 0.0;
        for (uint32_t y = 0; y < n; ++y) {
            for (uint32_t x = 0; x < n; ++x) {
                const uint16_t* px = texels + (size_t(y) * n + x) * 4;
                towers += px[0] > 32767;
                anvils += px[1] > 32767;
                firstCells += px[3] < 6554;
                lastCells += px[3] > 58981;
            }
            // Tiling: the step across the tile's edge is like a step inside it.
            seam += std::abs(int(texels[(size_t(y) * n + n - 1) * 4]) - int(texels[size_t(y) * n * 4])) / 257.0;
            inner += std::abs(int(texels[(size_t(y) * n + n / 2) * 4]) - int(texels[(size_t(y) * n + n / 2 + 1) * 4])) / 257.0;
        }
        const float towerShare = float(towers) / float(n * n), anvilShare = float(anvils) / float(n * n);
        ctx.check("the storm map has towers, and wider anvils around them", towerShare > 0.03f && towerShare < 0.25f && anvilShare > towerShare * 1.5f,
                  "towers " + fmt(towerShare * 100.0f, 1) + " % of the tile, anvils " + fmt(anvilShare * 100.0f, 1) + " %");
        ctx.check("its cells are ordered from first to last (so any amount of storms has some)", firstCells > 0 && lastCells > 0,
                  std::to_string(firstCells) + " texels of the first cells, " + std::to_string(lastCells) + " of the last");
        // Its second layer and the heights: what gives the cells their growth and their shape.
        const uint16_t* second = texels + size_t(n) * n * 4;
        size_t early = 0, late = 0, tall = 0, low = 0;
        for (size_t i = 0; i < size_t(n) * n; ++i) {
            if (texels[i * 4 + 1] > 32767) {
                const float arrival = float(second[i * 4]) / 65535.0f * vfx::kStormArrivalMax;
                early += arrival <= 0.35f;
                late += arrival <= 1.0f;
            }
            if (texels[i * 4] > 32767) {
                const float top = float(texels[i * 4 + 2]) / 65535.0f * vfx::kStormTopMax;
                tall += top > 0.9f;
                low += top < 0.6f;
            }
        }
        ctx.check("its anvils spread as the storms rise, to all of their outline", early > 0 && late > early * 2 && late * 10 >= anvils * 9,
                  std::to_string(early) + " texels under an anvil at storms 0.35, " + std::to_string(late) + " at 1, of " + std::to_string(anvils));
        ctx.check("every turret is a dome of its own: the towers stand at many heights", tall > towers / 20 && low > towers / 20,
                  std::to_string(tall) + " texels above 0.9 of the layer, " + std::to_string(low) + " below 0.6, of " + std::to_string(towers));
        ctx.check("it tiles", seam / n < inner / n + 3.0, "mean step across the edge " + fmt(float(seam / n), 2) + " / 255, inside " + fmt(float(inner / n), 2));
        ctx.check("it is the same every time", map == vfx::generateStormMap(n));

        // Cooking: the pass registered its data; a cook writes it and a load then reads it back.
        const ve::GeneratedData* block = nullptr;
        for (const ve::GeneratedData& g : ve::generatedData())
            if (g.name.starts_with("storm_map")) block = &g;
        size_t noise = 0;
        for (const ve::GeneratedData& g : ve::generatedData()) noise += g.name.starts_with("cloud_noise");
        if (ctx.check("the clouds' noise and the storm map are registered for cooking", block && noise == 1,
                      std::to_string(ve::generatedData().size()) + " generated blocks")) {
            const std::filesystem::path cache = std::filesystem::temp_directory_path() / "ve_testbed_generated";
            std::error_code ec;
            std::filesystem::remove_all(cache, ec);
            const bool before = ve::generatedDataCooked(cache, *block);
            const std::vector<uint8_t> cooked = ve::cookGeneratedData(cache, *block);
            bool computed = true;
            const std::vector<uint8_t> loaded = ve::loadGeneratedData(cache, block->name, &computed);
            ctx.check("a cook writes the storm map to the cache", !before && ve::generatedDataCooked(cache, *block) && cooked.size() == block->bytes,
                      ve::generatedDataPath(cache, block->name).string());
            ctx.check("the game then loads it without computing it", !computed && loaded == cooked);
            bool again = false;
            const std::vector<uint8_t> fresh = ve::loadGeneratedData({}, block->name, &again);
            ctx.check("without a cache it is computed, to the same bytes", again && fresh == cooked);
            std::filesystem::remove_all(cache, ec);
        }
    }
    ~StormClouds() override
    {
        if (!m_sky) return;
        // (a pass the test added stays, switched off: its graph textures can't be created twice)
        m_sky->enabled = m_wasEnabled;
        m_sky->clouds = m_saved.clouds;
        m_sky->temporalClouds = m_saved.temporalClouds;
        m_sky->driveAmbient = m_saved.driveAmbient;
        m_sky->coverage = m_saved.coverage;
        m_sky->storms = m_saved.storms;
        m_sky->cloudWisps = m_saved.wisps;
        m_sky->sunClearing = m_saved.clearing;
        m_sky->windVelocity = m_saved.wind;
    }
    void update(Context& ctx, float) override
    {
        switch (m_phase) {
        case 0: // the sky without clouds
        case 2: // no storms, no cloud layer
        case 4: // a few cells
        case 6: // all of them
        case 8: // the cloud layer alone
        case 10: // the same clouds, frayed
        case 12: // looking at the sun: no clouds
        case 14: // overcast
        case 16: // overcast, with a clearing around the sun
            if (settling(ctx, 10) || ++m_wait < 4) return;
            m_wait = 0;
            m_probe->arm();
            if (m_phase == 6) {
                ctx.screenshot("storms");
            } else if (m_phase == 10) {
                ctx.screenshot("wisps");
            } else if (m_phase == 16) {
                ctx.screenshot("clearing");
            }
            ++m_phase;
            return;
        case 1:
            if (!m_probe->ready()) return;
            m_clear = sky();
            m_sky->clouds = true;
            ++m_phase;
            return;
        case 3: {
            if (!m_probe->ready()) return;
            const size_t n = changed(sky(), 0.002f);
            ctx.check("without storms and without a cloud layer the sky is untouched", n == 0, std::to_string(n) + " pixels changed");
            m_sky->storms = 0.3f;
            ++m_phase;
            return;
        }
        case 5:
            if (!m_probe->ready()) return;
            m_few = changed(sky(), 0.02f);
            m_sky->storms = 1.0f;
            ++m_phase;
            return;
        case 9:
            if (!m_probe->ready()) return;
            m_crisp = changed(sky(), 0.02f);
            m_sky->cloudWisps = 1.0f;
            ++m_phase;
            return;
        case 11: {
            if (!m_probe->ready()) return;
            const size_t frayed = changed(sky(), 0.02f);
            ctx.check("cloudWisps eats into the clouds' edges and leaves their middles", frayed < m_crisp * 98 / 100 && frayed > m_crisp / 2,
                      std::to_string(m_crisp) + " pixels of cloud, " + std::to_string(frayed) + " frayed");
            const glm::vec3 eye{0.0f, 2.0f, 0.0f};
            ctx.lookAt(eye, eye + m_sky->towardsSun() * 100.0f);
            m_sky->clouds = false;
            m_sky->cloudWisps = 0.0f;
            m_sky->storms = 0.0f;
            m_sky->coverage = 1.0f;
            m_clear.clear();
            ++m_phase;
            return;
        }
        case 13:
        case 15:
        case 17: {
            if (!m_probe->ready()) return;
            const float disc = 0.27f * m_sky->sunDiskSize, clearing = 12.0f; // (degrees)
            Sun all;
            const Sun now = changedAroundSun(disc + clearing * 0.25f, disc + clearing + 1.0f, all);
            if (m_phase == 13) {
                m_sky->clouds = true;
            } else if (m_phase == 15) {
                m_covered = now;
                m_sky->sunClearing = clearing;
            } else {
                ctx.check("sunClearing keeps the clouds off the sun", all.near > 20 && m_covered.near > all.near * 9 / 10 && now.near == 0,
                          std::to_string(now.near) + " of " + std::to_string(all.near) + " pixels around the disc covered, " + std::to_string(m_covered.near) + " without it");
                ctx.check("and leaves them alone further off", m_covered.far > all.far / 2 && now.far * 100 >= m_covered.far * 98,
                          std::to_string(now.far) + " of " + std::to_string(all.far) + " pixels covered, " + std::to_string(m_covered.far) + " without it");
                ctx.pass();
            }
            ++m_phase;
            return;
        }
        default: {
            if (!m_probe->ready()) return;
            const std::vector<glm::vec3> now = sky();
            const size_t all = changed(now, 0.02f);
            const float share = float(all) / float(std::max<size_t>(now.size(), 1));
            ctx.check("storm cells stand in the sky", m_few > 50, std::to_string(m_few) + " pixels at storms 0.3");
            ctx.check("more storms, more cells", all > m_few * 5 / 4,
                      std::to_string(all) + " pixels at storms 1 (" + fmt(share * 100.0f, 1) + " % of the sky), " + std::to_string(m_few) + " at 0.3");
            ctx.check("with sky left between them", share < 0.9f, fmt(share * 100.0f, 1) + " % of the sky covered");
            // A tower's sunlit side is brighter than the clear sky behind it, its shaded side and base darker.
            size_t brighter = 0, darker = 0;
            for (size_t i = 0; i < now.size() && i < m_clear.size(); ++i) {
                const float d = (now[i].r + now[i].g + now[i].b) - (m_clear[i].r + m_clear[i].g + m_clear[i].b);
                brighter += d > 0.06f;
                darker += d < -0.06f;
            }
            ctx.check("they are lit by the sun and shade themselves", brighter > 50 && darker > 50,
                      std::to_string(brighter) + " pixels brighter than the clear sky, " + std::to_string(darker) + " darker");
            m_sky->storms = 0.0f;
            m_sky->coverage = 0.45f;
            ++m_phase;
        }
        }
    }
};
TB_TEST(StormClouds, "render.storm_clouds",
        "Storm cells (cumulonimbus): the storm map's towers, anvils and tiling, cooking it, and the towers the sky draws from it; and the cloud layer's frayed edges (cloudWisps)");

/// GrassLayer::tintBiomes: a grass layer's tint that follows the terrain. On a terrain whose second biome ("Wet")
/// covers everything, a layer tinted by "Wet" bakes a mask whose colour mix is 1 (all the way to tintColor)
/// whatever the noise, a layer tinted by the biome that is nowhere ("Dry") stays in the lower half (its own
/// colorA / colorB noise mix), and a layer with no tintBiomes keeps the plain mix and is not marked tinted. The
/// packing (ve::grassColorMix) and the colour the shader makes of it (ve::grassTint) hold their ends: no tint
/// leaves the A / B mix as it was, full tint is tintColor, and the tint only ever moves a clump towards it.
class GrassBiomeTint : public Test {
    ve::GrassLayer* m_wet = nullptr;
    ve::GrassLayer* m_dry = nullptr;
    ve::GrassLayer* m_plain = nullptr;

    void setup(Context& ctx) override
    {
        auto& terrain = ctx.spawn<ve::Terrain>();
        terrain.setName("Terrain");
        terrain.size = 128.0f;
        terrain.cellSize = 2.0f;
        terrain.borderHeight = 0.0f;
        ve::TerrainBiome dry, wet;
        dry.name = "Dry";
        wet.name = "Wet";
        wet.coverage = 1.0f;
        wet.coverageFrequency = 0.0f; // everywhere
        terrain.biomes = {dry, wet};
        auto layer = [&](const char* name, const char* tint) {
            auto& g = ctx.spawn<ve::GrassLayer>();
            g.setName(name);
            g.tintBiomes = tint;
            g.tintColor = {0.1f, 0.9f, 0.1f};
            g.colorA = {0.8f, 0.6f, 0.3f};
            g.colorB = {0.6f, 0.5f, 0.2f};
            g.radius = 30.0f;
            return &g;
        };
        m_wet = layer("Tinted by Wet", "Wet:1");
        m_dry = layer("Tinted by Dry", "Dry:1");
        m_plain = layer("Plain", "");
    }
    void update(Context& ctx, float) override
    {
        if (!m_wet->pass() || !m_dry->pass() || !m_plain->pass()) return; // (built on the layers' first updates)
        auto range = [](const ve::GrassLayer& g) {
            const auto mask = g.maskFunction();
            float lo = 1.0f, hi = 0.0f;
            int grown = 0;
            for (float z = -40.0f; z <= 40.0f; z += 8.0f)
                for (float x = -40.0f; x <= 40.0f; x += 8.0f) {
                    const glm::vec4 m = mask(glm::vec2(x, z));
                    if (m.x <= 0.0f) continue;
                    ++grown;
                    lo = std::min(lo, m.y);
                    hi = std::max(hi, m.y);
                }
            return glm::vec3(lo, hi, float(grown));
        };
        const glm::vec3 wet = range(*m_wet), dry = range(*m_dry), plain = range(*m_plain);
        ctx.check("grass grows on the test terrain", wet.z > 50.0f && dry.z == wet.z && plain.z == wet.z, std::to_string(int(wet.z)) + " samples");
        ctx.check("tinted by the biome that is everywhere: the mix is 1 at every sample", m_wet->pass()->desc().tinted && wet.x > 0.99f,
                  fmt(wet.x, 3) + " - " + fmt(wet.y, 3));
        ctx.check("tinted by the biome that is nowhere: the mix stays in the lower half (the A / B noise)",
                  m_dry->pass()->desc().tinted && dry.y <= 0.5f && dry.y > dry.x, fmt(dry.x, 3) + " - " + fmt(dry.y, 3));
        ctx.check("no tintBiomes: not tinted, and the plain mix is twice the packed one", !m_plain->pass()->desc().tinted &&
                  std::abs(plain.x - 2.0f * dry.x) < 1e-4f && std::abs(plain.y - 2.0f * dry.y) < 1e-4f, fmt(plain.x, 3) + " - " + fmt(plain.y, 3));
        const ve::GrassDesc& d = m_wet->pass()->desc();
        const glm::vec3 tintedColour = ve::grassTint(d, wet.x);
        ctx.check("the colour at full tint is tintColor", glm::distance(tintedColour, d.tintColor) < 0.02f,
                  fmt(tintedColour.r, 2) + ", " + fmt(tintedColour.g, 2) + ", " + fmt(tintedColour.b, 2));
        // The packing and the colour made of it.
        ve::GrassDesc plainDesc = d;
        plainDesc.tinted = false;
        bool same = true, monotonic = true;
        for (float n = 0.0f; n <= 1.0f; n += 0.125f) {
            same = same && glm::distance(ve::grassTint(d, ve::grassColorMix(n, 0.0f)), ve::grassTint(plainDesc, n)) < 1e-5f;
            float before = -1.0f;
            for (float t = 0.0f; t <= 1.0f; t += 0.125f) {
                const float y = ve::grassColorMix(n, t);
                monotonic = monotonic && y >= before && y <= 1.0f;
                before = y;
            }
            monotonic = monotonic && std::abs(before - 1.0f) < 1e-6f;
        }
        ctx.check("with no tint the packed mix gives the colour the plain A / B mix gives", same, same ? "all noise values" : "differs");
        ctx.check("the mix only rises with the tint, and reaches 1 at full tint whatever the noise", monotonic, monotonic ? "all noise values" : "not");
        ctx.pass();
    }
};
TB_TEST(GrassBiomeTint, "render.grass_biome_tint",
        "GrassLayer::tintBiomes: the grass mask's colour mix follows a biome's weight, to tintColor where the biome is");

/// GrassLayer::backlight: looking over a field into a sun 6 degrees high, the blades glow more the higher it is,
/// and with the sun behind the camera it changes nothing.
class GrassBacklight : public Test {
    static constexpr float kLights[3] = {0.0f, 1.0f, 8.0f};
    ve::GrassLayer* m_grass = nullptr;
    ve::GameObject* m_sun = nullptr;
    glm::quat m_sunWas{1.0f, 0.0f, 0.0f, 0.0f};
    TextureProbe* m_probe = nullptr;
    int m_shot = 0, m_wait = 0;
    bool m_armed = false;
    float m_red[6]{}; ///< into the sun at each of kLights, then away from it

    void setup(Context& ctx) override
    {
        auto& terrain = ctx.spawn<ve::Terrain>();
        terrain.setName("Terrain");
        terrain.size = 128.0f;
        terrain.cellSize = 2.0f;
        terrain.borderHeight = 0.0f;
        m_grass = &ctx.spawn<ve::GrassLayer>();
        m_grass->spacing = 0.3f;
        m_grass->bladesPerClump = 8;
        m_grass->radius = 40.0f;
        m_grass->colorA = m_grass->colorB = {0.8f, 0.6f, 0.3f};
        m_grass->castShadows = false;
        m_sun = ctx.root().scene().find("Sun");
        if (m_sun) m_sunWas = m_sun->transform().rotation();
        m_probe = &colorProbe();
    }
    void update(Context& ctx, float) override
    {
        const auto* terrain = ve::Terrain::find(ctx.root().scene());
        if (!m_sun || !terrain) return ctx.fail("no sun or no terrain");
        if (!m_grass->pass()) return;
        const float eye = terrain->height(0.0f, 0.0f) + 2.0f;
        const bool into = m_shot < 3;
        m_grass->backlight = kLights[m_shot % 3];
        // (The sun stands 6 degrees over -z; the camera looks down on the field, towards it or away from it.)
        m_sun->transform().setRotation(glm::angleAxis(glm::pi<float>(), glm::vec3(0, 1, 0)) * glm::angleAxis(glm::radians(-6.0f), glm::vec3(1, 0, 0)));
        ctx.lookAt({0.0f, eye, 0.0f}, {0.0f, eye - 0.5f, into ? -4.0f : 4.0f});
        if (!m_armed) {
            if (++m_wait < (m_shot == 0 ? 40 : 8)) return; // (the field's heights and masks arrive over the first frames)
            m_probe->arm();
            m_armed = true;
            if (m_shot == 2) ctx.screenshot("backlight_8");
            return;
        }
        if (!m_probe->ready()) return;
        double sum = 0.0;
        int n = 0;
        for (uint32_t y = m_probe->height() * 6 / 10; y < m_probe->height(); y += 2)
            for (uint32_t x = m_probe->width() / 4; x < m_probe->width() * 3 / 4; x += 2, ++n) sum += rgba16f(*m_probe, x, y).r;
        m_red[m_shot] = float(sum / std::max(n, 1));
        m_armed = false;
        m_wait = 0;
        if (++m_shot < 6) return;
        m_sun->transform().setRotation(m_sunWas);
        const float faint = m_red[1] - m_red[0], strong = m_red[2] - m_red[0];
        const std::string seen = fmt(m_red[0], 3) + ", " + fmt(m_red[1], 3) + ", " + fmt(m_red[2], 3);
        ctx.check("looking into the sun the blades glow, eight times as much at 8 as at 1", faint > 0.0f && strong > faint * 6.0f && strong < faint * 10.0f, seen);
        ctx.check("at 8 the field is clearly brighter than without", m_red[2] > m_red[0] * 1.3f, seen);
        ctx.check("with the sun behind the camera nothing changes", std::abs(m_red[5] - m_red[3]) < 0.02f * m_red[3], fmt(m_red[3], 3) + " and " + fmt(m_red[5], 3));
        ctx.pass();
    }
};
TB_TEST(GrassBacklight, "render.grass_backlight", "GrassLayer::backlight: blades glow against a low sun, and only against it");

/// GrassLayer::bladeLight: a sun 6 degrees high strikes upright blades square, so the field is far brighter lit as
/// blades than as ground, seen from either side; a sun overhead lights both alike.
class GrassBladeLight : public Test {
    ve::GrassLayer* m_grass = nullptr;
    ve::GameObject* m_sun = nullptr;
    glm::quat m_sunWas{1.0f, 0.0f, 0.0f, 0.0f};
    TextureProbe* m_probe = nullptr;
    int m_shot = 0, m_wait = 0;
    bool m_armed = false;
    float m_red[6]{}; ///< into the low sun, away from it, at noon: each without and with bladeLight

    void setup(Context& ctx) override
    {
        auto& terrain = ctx.spawn<ve::Terrain>();
        terrain.setName("Terrain");
        terrain.size = 128.0f;
        terrain.cellSize = 2.0f;
        terrain.borderHeight = 0.0f;
        m_grass = &ctx.spawn<ve::GrassLayer>();
        m_grass->spacing = 0.3f;
        m_grass->bladesPerClump = 8;
        m_grass->radius = 40.0f;
        m_grass->colorA = m_grass->colorB = {0.8f, 0.6f, 0.3f};
        m_grass->castShadows = false;
        m_grass->backlight = 0.0f;
        m_sun = ctx.root().scene().find("Sun");
        if (m_sun) m_sunWas = m_sun->transform().rotation();
        m_probe = &colorProbe();
    }
    void update(Context& ctx, float) override
    {
        const auto* terrain = ve::Terrain::find(ctx.root().scene());
        if (!m_sun || !terrain) return ctx.fail("no sun or no terrain");
        if (!m_grass->pass()) return;
        const float eye = terrain->height(0.0f, 0.0f) + 2.0f;
        m_grass->bladeLight = float(m_shot % 2);
        const float high = m_shot < 4 ? 6.0f : 85.0f; // (over -z)
        m_sun->transform().setRotation(glm::angleAxis(glm::pi<float>(), glm::vec3(0, 1, 0)) * glm::angleAxis(glm::radians(-high), glm::vec3(1, 0, 0)));
        ctx.lookAt({0.0f, eye, 0.0f}, {0.0f, eye - 0.5f, m_shot / 2 == 1 ? 4.0f : -4.0f});
        if (!m_armed) {
            if (++m_wait < (m_shot == 0 ? 40 : 8)) return; // (the field's heights and masks arrive over the first frames)
            m_probe->arm();
            m_armed = true;
            if (m_shot == 1) ctx.screenshot("blades");
            return;
        }
        if (!m_probe->ready()) return;
        double sum = 0.0;
        int n = 0;
        for (uint32_t y = m_probe->height() * 6 / 10; y < m_probe->height(); y += 2)
            for (uint32_t x = m_probe->width() / 4; x < m_probe->width() * 3 / 4; x += 2, ++n) sum += rgba16f(*m_probe, x, y).r;
        m_red[m_shot] = float(sum / std::max(n, 1));
        m_armed = false;
        m_wait = 0;
        if (++m_shot < 6) return;
        m_sun->transform().setRotation(m_sunWas);
        const auto seen = [&](int i) { return fmt(m_red[i], 3) + " -> " + fmt(m_red[i + 1], 3); };
        ctx.check("a low sun shines through the blades in front of it", m_red[1] > m_red[0] * 1.3f, seen(0));
        ctx.check("and lights the ones across from it", m_red[3] > m_red[2] * 1.3f, seen(2));
        ctx.check("the noon sun lights them as it did", std::abs(m_red[5] - m_red[4]) < 0.2f * m_red[4], seen(4));
        ctx.pass();
    }
};
TB_TEST(GrassBladeLight, "render.grass_blade_light", "GrassLayer::bladeLight: a low sun lights grass as upright blades, a high one as before");

/// GrassDesc::shadowLod: tufts seen at one level cast the next one's shadow. The second level here is next to nothing,
/// so the ground between the tufts goes from shaded to sunlit.
class GrassShadowLod : public Test {
    ve::GrassPass* m_pass = nullptr;
    TextureProbe* m_probe = nullptr;
    int m_shot = 0, m_wait = 0;
    bool m_armed = false;
    float m_light[2]{};

    void setup(Context& ctx) override
    {
        auto& ground = ctx.spawn<ve::Terrain>();
        ground.setName("Terrain");
        ground.size = 64.0f;
        ground.cellSize = 2.0f;
        ground.borderHeight = 0.0f;
        ve::GrassDesc d;
        d.name = "Shadow LOD grass";
        d.boundsMin = glm::vec2(-15.0f);
        d.boundsMax = glm::vec2(15.0f);
        d.height = [&ground](glm::vec2 at) { return ground.height(at.x, at.y); };
        d.spacing = 1.0f;
        d.minHeight = d.maxHeight = 1.0f;
        d.shadowMaxTexel = 1.0f;
        d.lods = {{ve::GrassDesc::cardMeshCrossed(3, 0.8f), nullptr, 60.0f, {}}, {ve::GrassDesc::cardMeshCrossed(2, 0.01f), nullptr, 200.0f, {}}};
        m_pass = &ve::GameObject::renderer().graph().addPass<ve::GrassPass>(std::move(d));
        m_probe = &colorProbe();
        const float up = ground.height(0.0f, 0.0f);
        ctx.lookAt({0.0f, up + 12.0f, 0.1f}, {0.0f, up, 0.0f});
    }
    ~GrassShadowLod() override
    {
        if (m_pass) m_pass->enabled = false; // (it stays in the graph, switched off)
    }
    void update(Context& ctx, float) override
    {
        m_pass->desc().shadowLod = m_shot;
        if (!m_armed) {
            if (settling(ctx, 10) || ++m_wait < (m_shot ? 10 : 40)) return; // (the field's heights arrive over the first frames)
            m_probe->arm();
            m_armed = true;
            ctx.screenshot(m_shot ? "next_level" : "same_level");
            return;
        }
        if (!m_probe->ready()) return;
        double sum = 0.0;
        int n = 0;
        for (uint32_t y = m_probe->height() / 4; y < m_probe->height() * 3 / 4; y += 2)
            for (uint32_t x = m_probe->width() / 4; x < m_probe->width() * 3 / 4; x += 2, ++n) sum += rgba16f(*m_probe, x, y).g;
        m_light[m_shot] = float(sum / std::max(n, 1));
        m_armed = false;
        m_wait = 0;
        if (++m_shot < 2) return;
        ctx.check("with the next level's (tiny) shape in the shadow map the ground is brighter", m_light[1] > m_light[0] * 1.1f,
                  fmt(m_light[0], 3) + " -> " + fmt(m_light[1], 3));
        ctx.pass();
    }
};
TB_TEST(GrassShadowLod, "render.grass_shadow_lod", "GrassDesc::shadowLod: tufts cast their shadows from a simpler level than the one seen");

/// GrassLod::variant: a field of three variants, each a flat square of its own colour seen from above. They stand there
/// equally often, and the levels of one change with the distance on their own. A GrassLayer makes them of a list of models.
class GrassVariants : public Test {
    ve::GrassPass* m_pass = nullptr;
    ve::GrassLayer* m_layer = nullptr;
    TextureProbe* m_probe = nullptr;
    int m_wait = 0;
    bool m_armed = false;

    static ve::MeshData square(const glm::vec3& color)
    {
        ve::MeshData md;
        for (const glm::vec2 c : {glm::vec2(-1, -1), glm::vec2(-1, 1), glm::vec2(1, 1), glm::vec2(1, -1)}) {
            ve::Vertex v;
            v.position = {c.x * 0.2f, 1.0f, c.y * 0.2f};
            v.normal = {0.0f, 1.0f, 0.0f};
            v.color = glm::vec4(color, 1.0f);
            md.vertices.push_back(v);
        }
        md.indices = {0, 1, 2, 0, 2, 3};
        return md;
    }
    void setup(Context& ctx) override
    {
        auto& ground = ctx.spawn<ve::Terrain>();
        ground.setName("Terrain");
        ground.size = 64.0f;
        ground.cellSize = 2.0f;
        ground.borderHeight = 0.0f;
        ve::GrassDesc d;
        d.name = "Grass of three variants";
        d.boundsMin = glm::vec2(-16.0f);
        d.boundsMax = glm::vec2(16.0f);
        d.height = [&ground](glm::vec2 at) { return ground.height(at.x, at.y); };
        d.spacing = 0.7f;
        d.minHeight = d.maxHeight = 0.5f;
        d.maxTilt = d.sway = d.lodBlend = 0.0f;
        d.colorA = d.colorB = glm::vec3(1.0f);
        d.castShadows = false;
        const auto level = [](const glm::vec3& color, float to, uint32_t variant) {
            ve::GrassLod l;
            l.mesh = square(color);
            l.maxDistance = to;
            l.variant = variant;
            return l;
        };
        d.lods = {level({1, 0, 0}, 400.0f, 0), level({0, 0, 1}, 400.0f, 1), level({1, 0, 1}, 4.0f, 2), level({0, 1, 1}, 400.0f, 2)};
        m_pass = &ve::GameObject::renderer().graph().addPass<ve::GrassPass>(std::move(d));
        m_layer = &ctx.spawn<ve::GrassLayer>();
        m_layer->mesh = "models/villager.gltf | models/villager.gltf";
        m_layer->radius = 1.0f; // (only its variants matter)
        m_probe = &colorProbe();
        const float up = ground.height(0.0f, 0.0f);
        ctx.lookAt({0.0f, up + 14.0f, 0.1f}, {0.0f, up, 0.0f});
    }
    ~GrassVariants() override
    {
        if (m_pass) m_pass->enabled = false; // (it stays in the graph, switched off)
    }
    void update(Context& ctx, float) override
    {
        if (!m_armed) {
            if (settling(ctx, 10) || ++m_wait < 40 || !m_layer->pass()) return; // (the field's heights arrive over the first frames)
            m_probe->arm();
            m_armed = true;
            ctx.screenshot("field");
            return;
        }
        if (!m_probe->ready()) return;
        int red = 0, blue = 0, near = 0, far = 0, wrong = 0;
        const glm::vec2 middle(float(m_probe->width()) * 0.5f, float(m_probe->height()) * 0.5f);
        // (Seen from 14 m up; the squares are half a metre nearer.)
        const float metre = middle.y / (std::tan(glm::radians(ve::GameObject::engine().scene().mainCamera()->fovDegrees) * 0.5f) * 13.5f);
        for (uint32_t y = 0; y < m_probe->height(); ++y)
            for (uint32_t x = 0; x < m_probe->width(); ++x) {
                const glm::vec4 c = rgba16f(*m_probe, x, y);
                const bool r = c.r > 2.0f * c.g, b = c.b > 2.0f * std::min(c.r, c.g), g = c.g > 2.0f * c.r;
                if (!r && !b) continue;
                const float away = glm::distance(glm::vec2(float(x), float(y)), middle) / metre;
                if (r && b) ++near, wrong += away > 4.6f;
                else if (r) ++red;
                else if (g) ++far, wrong += away < 3.4f;
                else ++blue;
            }
        const int third = near + far, all = red + blue + third;
        const auto fair = [&](int n) { return std::abs(float(n) / float(std::max(all, 1)) - 1.0f / 3.0f) < 0.07f; };
        const std::string seen = std::to_string(red) + " red, " + std::to_string(blue) + " blue, " + std::to_string(near) + " + " + std::to_string(far) + " of the third";
        ctx.check("the three variants cover about as much each", all > 1000 && fair(red) && fair(blue) && fair(third), seen);
        ctx.check("the third one's levels change at their distance", near > 0 && far > 0 && wrong == 0, seen + ", " + std::to_string(wrong) + " at the wrong distance");
        ctx.check("the pass has three variants of four levels", m_pass->variantCount() == 3 && m_pass->lodCount() == 4);
        ctx.check("a layer with two models has two", m_layer->pass()->variantCount() == 2, std::to_string(m_layer->pass()->variantCount()));
        ctx.pass();
    }
};
TB_TEST(GrassVariants, "render.grass_variants", "GrassLod::variant, GrassLayer::mesh: the clumps of a field have one of several meshes each, equally often");

/// RendererSettings::depthPrepass: the pre-pass, the light visibility pass and the shaders that read it draw the same
/// picture as lighting every fragment on its own. A yard with everything that takes a path of its own: a wall under a
/// roof (sky visibility), a lamp under it (its shadow is stored too), cut-out and tinted cards, grass and terrain.
class DepthPrepass : public Test {
    static constexpr uint32_t kBlock = 16;
    TextureProbe* m_probe = nullptr;
    int m_shot = 0, m_wait = 0;
    bool m_armed = false, m_before = true;
    bool m_drawn[2]{};
    std::string m_contact, m_bounce; ///< the passes this test added
    std::vector<glm::vec3> m_blocks[2]; ///< mean colour of every kBlock x kBlock pixels: with the pre-pass, then without
    std::shared_ptr<ve::Impostor> m_crown;

    /// A material file's own fragment program goes through the pre-pass if it is marked `// @ve-light-visibility`.
    static void checkOwnPrograms(Context& ctx)
    {
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "ve-testbed-own-programs";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        auto prepass = [&](const char* fragment) {
            const std::filesystem::path file = dir / (std::string(fragment) + ".material");
            std::ofstream(file) << "{\"fragmentShader\": \"" << fragment << "\"}";
            const auto m = ve::GameObject::engine().assets().loadMaterial(file);
            return m && !m->shader().desc().depthFragment.empty();
        };
        ctx.check("a material's own program with the marker goes through the pre-pass, one without it doesn't",
                  prepass("standard_painted.frag") && !prepass("unlit.frag"));
        std::filesystem::remove_all(dir, ec);
    }

    float timeout() const override { return 180.0f; } // (drivers without a pipeline cache compile the lighting first)
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_before = r.settings().depthPrepass;
        auto& terrain = ctx.spawn<ve::Terrain>();
        terrain.setName("Terrain");
        terrain.size = 128.0f;
        terrain.cellSize = 2.0f;
        terrain.borderHeight = 0.0f;
        const float up = terrain.height(0.0f, 0.0f);
        auto& grass = ctx.spawn<ve::GrassLayer>();
        grass.spacing = 0.4f;
        grass.bladesPerClump = 6;
        grass.radius = 30.0f;
        const glm::vec4 plaster(0.7f, 0.5f, 0.35f, 1.0f), wood(0.35f, 0.25f, 0.18f, 1.0f);
        box(ctx, "Wall", {0.0f, up + 1.5f, -3.0f}, {4.0f, 1.5f, 0.1f}, plaster, ve::BodyType::Static, false);
        box(ctx, "Roof", {0.0f, up + 3.1f, -1.5f}, {4.5f, 0.1f, 2.0f}, wood, ve::BodyType::Static, false);
        for (int i = 0; i < 4; ++i) box(ctx, "Post", {-3.9f + 2.6f * float(i), up + 1.5f, 0.2f}, {0.08f, 1.5f, 0.08f}, wood, ve::BodyType::Static, false);
        ve::GameObject& lamp = ctx.spawn("Lamp");
        lamp.transform().setPosition({1.2f, up + 2.4f, -1.2f});
        auto& light = lamp.addComponent<ve::PointLight>();
        light.color = {1.0f, 0.7f, 0.4f};
        light.intensity = 3.0f;
        light.range = 8.0f;
        light.castShadows = true;
        // A card with holes: its vertices' alpha cuts it, as leaves with vertex opacity.
        ve::MeshData card = ve::primitives::cube(glm::vec3(1.6f, 1.6f, 0.02f));
        for (ve::Vertex& v : card.vertices) v.color = {0.4f, 0.7f, 0.3f, v.position.x > 0.0f ? 1.0f : 0.0f};
        auto cut = r.createStandardMaterial();
        cut->setAlphaCutoff(0.5f);
        cut->setVertexColorWeight(1.0f);
        ve::GameObject& leaf = ctx.spawn("Leaf");
        leaf.transform().setPosition({-3.0f, up + 1.0f, 2.0f});
        leaf.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, card), cut);
        // A floor in the roof's shade with a program the pre-pass doesn't know, as a game's own: the passes that
        // light it again must not take it for sunlit (with ray tracing the cascades alone don't shade it).
        ve::ShaderDesc own = r.createStandardMaterial()->shader().desc();
        own.name = "Without a pre-pass";
        own.depthFragment.clear();
        auto floorMaterial = r.createStandardMaterial();
        floorMaterial->setShader(r.createShader(own));
        floorMaterial->setBaseColor(plaster);
        ve::GameObject& floor = ctx.spawn("Floor");
        floor.transform().setPosition({0.0f, up + 0.95f, -1.4f});
        floor.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(glm::vec3(8.4f, 0.1f, 2.8f))), floorMaterial);
        // Pegs close together on it, each in the way of the next one's contact shadow lookups.
        auto peg = ve::Mesh::create(r, ve::primitives::cube(glm::vec3(0.25f, 0.6f, 0.25f)));
        for (int i = 0; i < 17 * 4; ++i) {
            ve::GameObject& o = ctx.spawn("Peg");
            o.transform().setPosition({-3.6f + 0.45f * float(i % 17), up + 1.3f, -2.4f + 0.45f * float(i / 17)});
            o.addComponent<ve::MeshRenderer>(peg, floorMaterial);
        }
        // Impostors, half in the roof's shade: the pre-pass cuts their outline out of the atlas and writes its depth.
        ve::ImpostorSettings is;
        is.frames = 8;
        is.frameResolution = 64;
        auto crown = ve::Mesh::create(r, ve::primitives::sphere(0.5f, 16, 10));
        auto green = r.createStandardMaterial();
        green->setBaseColor({0.3f, 0.5f, 0.2f, 1.0f}).setRoughness(0.8f);
        m_crown = ve::Impostor::bake(r, *crown, {std::shared_ptr<ve::Material>(green)}, is);
        ctx.check("impostors have a pre-pass program", !m_crown->material()->shader().desc().depthFragment.empty());
        for (int i = 0; i < 4; ++i) {
            ve::GameObject& o = ctx.spawn("Crown");
            o.transform().setPosition({-1.6f + 1.1f * float(i), up + 1.5f, 0.9f - 0.5f * float(i)});
            o.addComponent<ve::MeshRenderer>(m_crown->mesh(), m_crown->material());
        }
        checkOwnPrograms(ctx);
        if (!r.graph().findPass<vfx::ContactShadowsPass>()) {
            m_contact = r.graph().addPass<vfx::ContactShadowsPass>().name();
            m_bounce = r.graph().addPass<vfx::ScreenSpaceGIPass>().name();
        }
        m_probe = &colorProbe();
        ctx.lookAt({2.5f, up + 2.4f, 4.2f}, {-0.6f, up + 1.2f, -1.4f});
    }
    ~DepthPrepass() override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        r.settings().depthPrepass = m_before;
        for (const std::string& pass : {m_contact, m_bounce})
            if (!pass.empty()) r.graph().removePass(pass);
    }
    void update(Context& ctx, float) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        r.settings().depthPrepass = m_shot == 0;
        if (!m_armed) {
            // (The field and the terrain arrive over the first frames, and each way of drawing compiles its own pipelines.)
            if (r.compileStatus().busy()) m_wait = std::min(m_wait, 11);
            if (++m_wait < (m_shot == 0 ? 40 : 24)) return;
            m_probe->arm();
            m_armed = true;
            m_drawn[m_shot] = r.depthPrepassActive();
            ctx.screenshot(m_shot == 0 ? "prepass" : "plain");
            return;
        }
        if (!m_probe->ready()) return;
        for (uint32_t y = 0; y + kBlock <= m_probe->height(); y += kBlock)
            for (uint32_t x = 0; x + kBlock <= m_probe->width(); x += kBlock) {
                glm::vec3 sum(0.0f);
                for (uint32_t j = 0; j < kBlock; ++j)
                    for (uint32_t i = 0; i < kBlock; ++i) sum += glm::vec3(rgba16f(*m_probe, x + i, y + j));
                m_blocks[m_shot].push_back(sum / float(kBlock * kBlock));
            }
        m_armed = false;
        m_wait = 0;
        if (++m_shot < 2) return;
        ctx.check("the pre-pass ran when it was on, and only then", m_drawn[0] && !m_drawn[1]);
        const size_t n = std::min(m_blocks[0].size(), m_blocks[1].size());
        glm::vec3 mean[2]{};
        size_t off = 0;
        float worst = 0.0f;
        for (size_t i = 0; i < n; ++i) {
            const glm::vec3 a = m_blocks[0][i], b = m_blocks[1][i];
            mean[0] += a / float(n);
            mean[1] += b / float(n);
            const glm::vec3 d = glm::abs(a - b);
            worst = std::max(worst, glm::max(d.r, glm::max(d.g, d.b)) / std::max(glm::max(b.r, glm::max(b.g, b.b)), 0.05f));
            // (An edge may land in the next block by a pixel, and the wind moves the grass between the two pictures.)
            if (glm::max(d.r, glm::max(d.g, d.b)) > 0.15f * glm::max(b.r, glm::max(b.g, b.b)) + 0.01f) ++off;
        }
        ctx.check("the picture is as bright, in every channel", n > 0 && glm::length(mean[0] - mean[1]) < 0.02f * glm::length(mean[1]),
                  fmt(mean[0], 3) + " and " + fmt(mean[1], 3));
        ctx.check("and the same all over", float(off) < 0.02f * float(n) && worst < 0.12f, std::to_string(off) + " of " + std::to_string(n) + " blocks differ, the most by " + fmt(worst * 100.0f, 1) + " %");
        ctx.pass();
    }
};
TB_TEST(DepthPrepass, "render.depth_prepass", "RendererSettings::depthPrepass: the picture is the same with the pre-pass and light visibility pass as without");

/// Two pictures of one place, compared by the mean colour of their blocks of 16 x 16 pixels.
struct BlockPicture {
    std::vector<glm::vec3> blocks;
    void take(const TextureProbe& p)
    {
        blocks.clear();
        for (uint32_t y = 0; y + 16 <= p.height(); y += 16)
            for (uint32_t x = 0; x + 16 <= p.width(); x += 16) {
                glm::vec3 sum(0.0f);
                for (uint32_t j = 0; j < 16; ++j)
                    for (uint32_t i = 0; i < 16; ++i) sum += glm::vec3(rgba16f(p, x + i, y + j));
                blocks.push_back(sum / 256.0f);
            }
    }
    /// Share of the blocks more than `share` (of `o`'s) apart in some channel.
    float differing(const BlockPicture& o, float share) const
    {
        size_t off = 0;
        const size_t n = std::min(blocks.size(), o.blocks.size());
        for (size_t i = 0; i < n; ++i) {
            const glm::vec3 d = glm::abs(blocks[i] - o.blocks[i]), c = o.blocks[i];
            if (glm::max(d.r, glm::max(d.g, d.b)) > share * glm::max(c.r, glm::max(c.g, c.b)) + 0.005f) ++off;
        }
        return n > 0 ? float(off) / float(n) : 1.0f;
    }
};

/// RendererSettings::shadowFarInterval: rows of posts out to 150 m, their shadows in the far cascades. A camera that
/// walks and turns keeps some shadow maps from frame to frame; right after a cut to another place the picture is the
/// one that drawing every map every frame gives there.
class FarShadowInterval : public Test {
    TextureProbe* m_probe = nullptr;
    uint32_t m_before = 2;
    int m_shot = 0, m_frame = 0;
    uint32_t m_kept = 0, m_keptAlways = 0;
    BlockPicture m_pictures[3]; ///< every map every frame, kept maps after a cut, no shadows
    ve::DirectionalLight* m_sun = nullptr;
    static constexpr glm::vec3 kEye{0.0f, 9.0f, 90.0f}, kAt{0.0f, 0.0f, 10.0f};

    float timeout() const override { return 180.0f; } // (drivers without a pipeline cache compile the lighting first)
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_before = r.settings().shadowFarInterval;
        auto post = ve::Mesh::create(r, ve::primitives::cube({1.5f, 5.0f, 1.5f}));
        auto grey = r.createStandardMaterial();
        grey->setBaseColor({0.6f, 0.5f, 0.4f, 1.0f}).setRoughness(0.9f);
        for (int z = -9; z <= 9; ++z)
            for (int x = -5; x <= 5; ++x) {
                ve::GameObject& o = ctx.spawn("Post");
                o.transform().setPosition({float(x) * 9.0f, 2.5f, float(z) * 9.0f});
                o.addComponent<ve::MeshRenderer>(post, grey).isStatic = x % 2 == 0; // instanced and drawn one by one
            }
        ctx.root().scene().forEach<ve::DirectionalLight>([&](ve::DirectionalLight& l) { m_sun = &l; });
        m_probe = &colorProbe();
    }
    ~FarShadowInterval() override
    {
        ve::GameObject::renderer().settings().shadowFarInterval = m_before;
        if (m_sun) m_sun->castShadows = true;
    }
    void update(Context& ctx, float) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        ve::RendererSettings& s = r.settings();
        s.shadowFarInterval = m_shot == 1 ? 4 : 1;
        if (m_sun) m_sun->castShadows = m_shot != 2;
        const int still = 30;
        if (m_frame == 0 && r.compileStatus().busy()) return;
        if (m_frame < still) {
            // Shot 1 walks somewhere else first, turning, and cuts to the place on the last frame.
            const float t = float(m_frame);
            if (m_shot == 1) ctx.lookAt({-40.0f, 6.0f, -20.0f + 0.2f * t}, {-40.0f + 30.0f * std::sin(0.05f * t), 0.0f, -20.0f - 30.0f * std::cos(0.05f * t)});
            else ctx.lookAt(kEye, kAt);
            if (m_frame > 5) (m_shot == 1 ? m_kept : m_keptAlways) += r.stats().shadowViewsKept;
            ++m_frame;
            return;
        }
        if (m_frame == still) {
            ctx.lookAt(kEye, kAt);
            m_probe->arm();
            ctx.screenshot(m_shot == 0 ? "every_frame" : m_shot == 1 ? "kept_after_cut" : "no_shadows");
            ++m_frame;
            return;
        }
        if (!m_probe->ready()) return;
        m_pictures[m_shot].take(*m_probe);
        m_frame = 0;
        if (++m_shot < 3) return;
        ctx.check("shadow maps are kept between frames, and none at an interval of 1", m_kept >= 24 && m_keptAlways == 0,
                  std::to_string(m_kept) + " over 24 frames, " + std::to_string(m_keptAlways) + " at an interval of 1");
        const float same = m_pictures[1].differing(m_pictures[0], 0.02f), shadows = m_pictures[2].differing(m_pictures[0], 0.02f);
        ctx.check("right after a cut the picture is as with every map drawn", same < 0.01f, fmt(same * 100.0f, 2) + " % of the blocks differ");
        ctx.check("which it is not without the shadows", shadows > 0.05f, fmt(shadows * 100.0f, 1) + " % of the blocks differ");
        ctx.pass();
    }
};
TB_TEST(FarShadowInterval, "render.far_shadow_interval", "RendererSettings::shadowFarInterval: far cascades kept between frames give the picture they give drawn every frame, also after a cut");

/// RendererSettings::shadowViewOnly: posts all around the camera and high roofs above and beside the view, whose shadows
/// fall into it from outside. The near cascades hold less, and the pictures are the same, from any side.
class ShadowViewOnly : public Test {
    TextureProbe* m_probe = nullptr;
    bool m_before = true, m_rayTracing = true;
    int m_shot = 0, m_frame = 0;
    uint64_t m_triangles[2]{}; ///< drawn into shadow maps: with it, without
    BlockPicture m_with, m_without;
    ve::DirectionalLight* m_sun = nullptr;
    float m_shadows = 1.0f, m_worst = 0.0f;
    static constexpr int kViews = 5; ///< four sides, and down from above

    float timeout() const override { return 180.0f; } // (drivers without a pipeline cache compile the lighting first)
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_before = r.settings().shadowViewOnly;
        m_rayTracing = r.settings().rayTracing;
        r.settings().rayTracing = false; // (rays hit surfaces outside the view: it does nothing with them)
        auto grey = r.createStandardMaterial();
        grey->setBaseColor({0.6f, 0.5f, 0.4f, 1.0f}).setRoughness(0.9f);
        auto place = [&](const std::shared_ptr<ve::Mesh>& mesh, const glm::vec3& at, bool isStatic) {
            ve::GameObject& o = ctx.spawn("Caster");
            o.transform().setPosition(at);
            o.addComponent<ve::MeshRenderer>(mesh, grey).isStatic = isStatic;
        };
        auto post = ve::Mesh::create(r, ve::primitives::cube({0.4f, 3.0f, 0.4f})), roof = ve::Mesh::create(r, ve::primitives::cube({3.0f, 0.2f, 3.0f}));
        for (int z = -8; z <= 8; ++z)
            for (int x = -8; x <= 8; ++x) {
                if (x == 0 && z == 0) continue; // (the camera)
                place(post, {float(x) * 3.0f, 1.5f, float(z) * 3.0f}, x % 2 == 0); // instanced and drawn one by one
                if (x % 3 == 0 && z % 3 == 0) place(roof, {float(x) * 3.0f + 1.5f, 14.0f, float(z) * 3.0f}, z % 2 == 0);
            }
        ctx.root().scene().forEach<ve::DirectionalLight>([&](ve::DirectionalLight& l) { m_sun = &l; });
        m_probe = &colorProbe();
    }
    ~ShadowViewOnly() override
    {
        ve::RendererSettings& s = ve::GameObject::renderer().settings();
        s.shadowViewOnly = m_before;
        s.rayTracing = m_rayTracing;
        if (m_sun) m_sun->castShadows = true;
    }
    void update(Context& ctx, float) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        const int view = m_shot / 3, kind = m_shot % 3; // per view: with it, without it, without shadows
        r.settings().shadowViewOnly = kind == 0;
        if (m_sun) m_sun->castShadows = kind != 2;
        const float turn = glm::radians(20.0f + 90.0f * float(view));
        const glm::vec3 eye{0.0f, view == 4 ? 10.0f : 2.0f, 0.0f};
        ctx.lookAt(eye, view == 4 ? glm::vec3(0.5f, 0.0f, -2.0f) : glm::vec3(20.0f * std::cos(turn), 0.0f, 20.0f * std::sin(turn)));
        if (m_frame == 0 && r.compileStatus().busy()) return;
        if (++m_frame < 24) return;
        if (m_frame == 24) {
            if (kind < 2) m_triangles[kind] += r.instances().stats().trianglesShadow;
            m_probe->arm();
            if (kind < 2) ctx.screenshot("view" + std::to_string(view) + (kind == 0 ? "_view_only" : "_all"));
            return;
        }
        if (!m_probe->ready()) return;
        if (kind == 0) m_with.take(*m_probe);
        else if (kind == 1) {
            m_without.take(*m_probe);
            m_worst = std::max(m_worst, m_with.differing(m_without, 0.01f));
        } else {
            BlockPicture none;
            none.take(*m_probe);
            m_shadows = std::min(m_shadows, none.differing(m_without, 0.02f));
        }
        m_frame = 0;
        if (++m_shot < 3 * kViews) return;
        ctx.check("fewer casters are drawn into the shadow maps", m_triangles[0] > 0 && m_triangles[0] < m_triangles[1],
                  std::to_string(m_triangles[0]) + " triangles, " + std::to_string(m_triangles[1]) + " without it");
        ctx.check("the pictures are the same", m_worst < 0.002f, "at most " + fmt(m_worst * 100.0f, 2) + " % of the blocks differ");
        ctx.check("and have shadows", m_shadows > 0.05f, "at least " + fmt(m_shadows * 100.0f, 1) + " % of the blocks differ without");
        ctx.pass();
    }
};
TB_TEST(ShadowViewOnly, "render.shadow_view_only", "RendererSettings::shadowViewOnly: near cascades that hold only what falls into the view give the same picture");

/// Opacity micromaps: cards with holes over the ground, two of them sharing a mesh with different textures. Ray traced
/// on a GPU that has them, their shadows look the same with and without; elsewhere no mesh has any.
class RayTracedMicromaps : public Test {
    TextureProbe* m_probe = nullptr;
    bool m_before = true, m_armed = false;
    int m_shot = 0, m_wait = 0;
    uint32_t m_meshes = 0;
    BlockPicture m_pictures[3]; ///< with micromaps, without, without shadows
    ve::DirectionalLight* m_sun = nullptr;

    float timeout() const override { return 180.0f; } // (drivers without a pipeline cache compile the lighting first)
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_before = r.settings().rayTracingMicromaps;
        // Leaves as discs: `count` to a side, the rest of the card is a hole.
        auto leaves = [&](int count, const char* name) {
            constexpr int kSize = 128;
            std::vector<uint8_t> px(size_t(kSize) * kSize * 4);
            for (int y = 0; y < kSize; ++y)
                for (int x = 0; x < kSize; ++x) {
                    const glm::vec2 cell = glm::fract((glm::vec2(x, y) + 0.5f) * float(count) / float(kSize)) - 0.5f;
                    const size_t at = (size_t(y) * kSize + size_t(x)) * 4;
                    px[at] = 90; px[at + 1] = 150; px[at + 2] = 60;
                    px[at + 3] = glm::length(cell) < 0.38f ? 255 : 0;
                }
            auto m = r.createStandardMaterial(ve::StandardMaterial::Mode::Cutout);
            m->setAlbedoTexture(ve::Texture::create2D(r, kSize, kSize, VK_FORMAT_R8G8B8A8_SRGB, px.data(), px.size(), true, ve::SamplerType::LinearRepeat, name));
            m->setAlphaCutoff(0.5f);
            return m;
        };
        auto card = ve::Mesh::create(r, ve::primitives::plane(4.0f, 4.0f)), other = ve::Mesh::create(r, ve::primitives::plane(3.0f, 3.0f));
        auto few = leaves(2, "few leaves"), many = leaves(5, "many leaves");
        auto place = [&](const std::shared_ptr<ve::Mesh>& mesh, const std::shared_ptr<ve::Material>& m, const glm::vec3& at) {
            ve::GameObject& o = ctx.spawn("Leaves");
            o.transform().setPosition(at);
            o.addComponent<ve::MeshRenderer>(mesh, m);
        };
        place(card, few, {-3.5f, 3.0f, 2.0f});
        place(card, many, {1.5f, 3.0f, 2.0f}); // the micromaps of `card` are for one of the two: the other must not use them
        place(other, many, {5.5f, 2.0f, 1.0f});
        ctx.root().scene().forEach<ve::DirectionalLight>([&](ve::DirectionalLight& l) { m_sun = &l; });
        m_probe = &colorProbe();
        ctx.lookAt({0.0f, 9.0f, 9.0f}, {0.0f, 0.0f, 0.0f});
    }
    ~RayTracedMicromaps() override
    {
        ve::GameObject::renderer().settings().rayTracingMicromaps = m_before;
        if (m_sun) m_sun->castShadows = true;
    }
    void update(Context& ctx, float) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        r.settings().rayTracingMicromaps = m_shot == 0; // (on while the meshes' acceleration structures are built)
        if (m_sun) m_sun->castShadows = m_shot != 2;
        if (!m_armed) {
            if (r.compileStatus().busy()) m_wait = std::min(m_wait, 11);
            if (++m_wait < 40) return;
            if (m_shot == 0) m_meshes = r.rayTracing().stats().micromapMeshes;
            m_probe->arm();
            m_armed = true;
            ctx.screenshot(m_shot == 0 ? "micromaps" : m_shot == 1 ? "without" : "no_shadows");
            return;
        }
        if (!m_probe->ready()) return;
        m_pictures[m_shot].take(*m_probe);
        m_armed = false;
        m_wait = 0;
        if (++m_shot < 3) return;
        const bool expected = r.rayTracing().active() && r.device().features().opacityMicromaps;
        ctx.check(expected ? "both leaf meshes have micromaps" : "no ray tracing with micromaps here: no mesh has any", m_meshes == (expected ? 2u : 0u), std::to_string(m_meshes));
        const float same = m_pictures[0].differing(m_pictures[1], 0.03f), shadows = m_pictures[2].differing(m_pictures[1], 0.03f);
        ctx.check("the leaves' shadows look the same with them as without", same < 0.005f, fmt(same * 100.0f, 2) + " % of the blocks differ");
        ctx.check("and are there", shadows > 0.05f, fmt(shadows * 100.0f, 1) + " % of the blocks differ without shadows");
        ctx.pass();
    }
};
TB_TEST(RayTracedMicromaps, "render.ray_traced_micromaps", "RendererSettings::rayTracingMicromaps: shadows through cutout leaves are the same with opacity micromaps as without");

/// LightVisibilityPass stores lamp shadows, from cube maps the four lamps' that have one, ray traced (--rt) also those
/// of the lamps after them: forty lamps over a floor with posts look the same as when each surface looks its shadows
/// up itself. Ray traced that is more lamps at a pixel than the pass has room for: the rest are traced as they are lit.
class LampShadowsStored : public Test {
    static constexpr uint32_t kBlock = 16;
    TextureProbe* m_probe = nullptr;
    std::vector<ve::PointLight*> m_lamps;
    ve::DirectionalLight* m_sun = nullptr;
    float m_sunBefore = 0.0f;
    int m_shot = 0, m_wait = 0; ///< shots: with the pass, without the pre-pass, with it but no lamp casting shadows
    bool m_armed = false, m_before = true;
    bool m_drawn[3]{};
    uint32_t m_traced[3]{}, m_views[3]{}; ///< lamps with ray-traced shadows, shadow map views
    std::vector<glm::vec3> m_blocks[3]; ///< mean colour of every kBlock x kBlock pixels

    float timeout() const override { return 180.0f; } // (drivers without a pipeline cache compile the lighting first)
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_before = r.settings().depthPrepass;
        if (ve::GameObject* sun = ctx.root().scene().find("Sun")) { // (off: it would drown what forty lamps' shadows take)
            m_sun = sun->getComponent<ve::DirectionalLight>();
            m_sunBefore = std::exchange(m_sun->intensity, 0.0f);
        }
        const glm::vec4 plaster(0.7f, 0.6f, 0.5f, 1.0f);
        box(ctx, "Floor", {0.0f, -0.1f, 0.0f}, {8.0f, 0.1f, 8.0f}, plaster, ve::BodyType::Static, false);
        for (int i = 0; i < 12; ++i)
            box(ctx, "Post", {-3.3f + 2.2f * float(i % 4), 0.6f, -2.5f + 2.2f * float(i / 4)}, {0.12f, 0.6f, 0.12f}, plaster, ve::BodyType::Static, false);
        const glm::vec3 eye(0.0f, 4.5f, 7.0f);
        for (int i = 0; i < 40; ++i) {
            ve::GameObject& o = ctx.spawn("Lamp");
            // The first four hang nearest the camera and cast none: the lamps stored are not simply the nearest.
            const glm::vec3 p = i < 4 ? glm::vec3(-0.9f + 0.6f * float(i), 2.6f, 4.0f)
                                      : glm::vec3(-3.6f + 0.9f * float((i - 4) % 9), 1.6f, -3.4f + 1.5f * float((i - 4) / 9));
            o.transform().setPosition(p);
            auto& light = o.addComponent<ve::PointLight>();
            light.color = {i % 3 == 0 ? 1.0f : 0.5f, i % 3 == 1 ? 1.0f : 0.5f, i % 3 == 2 ? 1.0f : 0.5f};
            light.intensity = i < 4 ? 0.05f : 1.0f;
            light.range = 9.0f;
            light.castShadows = i >= 4;
            if (i >= 4) m_lamps.push_back(&light);
        }
        m_probe = &colorProbe();
        ctx.lookAt(eye, {0.0f, 0.2f, -0.6f});
    }
    ~LampShadowsStored() override
    {
        ve::GameObject::renderer().settings().depthPrepass = m_before;
        if (m_sun) m_sun->intensity = m_sunBefore;
    }
    /// Blocks of shots `a` and `b` more than `share` apart, of all.
    float differing(int a, int b, float share) const
    {
        size_t off = 0;
        const size_t n = std::min(m_blocks[a].size(), m_blocks[b].size());
        for (size_t i = 0; i < n; ++i) {
            const glm::vec3 d = glm::abs(m_blocks[a][i] - m_blocks[b][i]), c = m_blocks[b][i];
            if (glm::max(d.r, glm::max(d.g, d.b)) > share * glm::max(c.r, glm::max(c.g, c.b)) + 0.005f) ++off;
        }
        return n > 0 ? float(off) / float(n) : 1.0f;
    }
    void update(Context& ctx, float) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        r.settings().depthPrepass = m_shot != 1;
        for (ve::PointLight* l : m_lamps) l->castShadows = m_shot != 2;
        if (!m_armed) {
            if (r.compileStatus().busy()) m_wait = std::min(m_wait, 11);
            if (++m_wait < 40) return;
            m_probe->arm();
            m_armed = true;
            m_drawn[m_shot] = r.depthPrepassActive();
            m_traced[m_shot] = r.stats().rayTracedPointLights;
            m_views[m_shot] = r.stats().shadowViews;
            ctx.screenshot(m_shot == 0 ? "stored" : m_shot == 1 ? "looked_up" : "no_shadows");
            return;
        }
        if (!m_probe->ready()) return;
        for (uint32_t y = 0; y + kBlock <= m_probe->height(); y += kBlock)
            for (uint32_t x = 0; x + kBlock <= m_probe->width(); x += kBlock) {
                glm::vec3 sum(0.0f);
                for (uint32_t j = 0; j < kBlock; ++j)
                    for (uint32_t i = 0; i < kBlock; ++i) sum += glm::vec3(rgba16f(*m_probe, x + i, y + j));
                m_blocks[m_shot].push_back(sum / float(kBlock * kBlock));
            }
        m_armed = false;
        m_wait = 0;
        if (++m_shot < 3) return;
        ctx.check("the pre-pass ran when it was on, and only then", m_drawn[0] && !m_drawn[1] && m_drawn[2]);
        const uint32_t cubes = (m_views[0] - std::min(m_views[2], m_views[0])) / 6;
        ctx.check("lamps cast shadows, ray traced or from cube maps, in the first two pictures",
                  m_traced[0] == m_traced[1] && m_views[0] == m_views[1] && m_traced[2] == 0 &&
                      (m_traced[0] == 36 || (m_traced[0] == 0 && cubes == r.settings().maxShadowedPointLights)),
                  std::to_string(m_traced[0]) + " traced, " + std::to_string(cubes) + " with a cube map");
        // (Four lamps of forty have a cube map: their shadows take little of the light, so the measure is fine.)
        const float same = differing(0, 1, 0.01f), shadows = differing(2, 1, 0.01f);
        ctx.check("the picture is the same as with every shadow looked up where it is lit", same < 0.002f, fmt(same * 100.0f, 2) + " % of the blocks differ");
        ctx.check("which it would not be without those shadows", shadows > 0.01f, fmt(shadows * 100.0f, 1) + " % of the blocks differ");
        ctx.pass();
    }
};
TB_TEST(LampShadowsStored, "render.lamp_shadows_stored", "LightVisibilityPass: the shadows of forty lamps, stored once per pixel, give the picture they give looked up at every surface");

/// GrassPass culls its clumps on the GPU, for the shadow maps by where their shadows fall: grass that stands out of
/// view with a low sun behind it still darkens the ground in view.
class GrassShadowOffScreen : public Test {
    ve::GrassPass* m_pass = nullptr;
    ve::GameObject* m_sun = nullptr;
    glm::quat m_sunWas{1.0f, 0.0f, 0.0f, 0.0f};
    TextureProbe* m_probe = nullptr;
    float m_up = 0.0f, m_light[2]{}; ///< with the grass, without
    int m_shot = 0, m_wait = 0;
    bool m_armed = false;

    void setup(Context& ctx) override
    {
        auto& ground = ctx.spawn<ve::Terrain>();
        ground.setName("Terrain");
        ground.size = 64.0f;
        ground.cellSize = 2.0f;
        ground.borderHeight = 0.0f;
        m_up = ground.height(0.0f, 0.0f);
        ve::GrassDesc d;
        d.name = "Off-screen grass";
        d.boundsMin = {6.0f, -8.0f};
        d.boundsMax = {9.0f, 8.0f};
        d.height = [&ground](glm::vec2 at) { return ground.height(at.x, at.y); };
        d.spacing = 0.3f;
        d.minHeight = d.maxHeight = 3.0f;
        d.shadowMaxTexel = 1.0f;
        d.lods = {{ve::GrassDesc::cardMeshCrossed(3, 0.8f), nullptr, 60.0f, {}}};
        m_pass = &ve::GameObject::renderer().graph().addPass<ve::GrassPass>(std::move(d));
        m_sun = ctx.root().scene().find("Sun");
        if (m_sun) {
            m_sunWas = m_sun->transform().rotation();
            // (Its light travels along the object's -z: here towards -x, 25 degrees down.)
            m_sun->transform().setRotation(glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 1, 0)) * glm::angleAxis(glm::radians(-25.0f), glm::vec3(1, 0, 0)));
        }
        m_probe = &colorProbe();
        ctx.lookAt({2.0f, m_up + 4.0f, 0.1f}, {2.0f, m_up, 0.0f}); // straight down on the ground beside the field
    }
    ~GrassShadowOffScreen() override
    {
        if (m_pass) m_pass->enabled = false; // (it stays in the graph, switched off)
        if (m_sun) m_sun->transform().setRotation(m_sunWas);
    }
    void update(Context& ctx, float) override
    {
        if (!m_sun) return ctx.fail("no sun");
        m_pass->enabled = m_shot == 0;
        if (!m_armed) {
            if (ve::GameObject::renderer().compileStatus().busy()) return; // (the grass appears once its shaders are there)
            if (++m_wait < 20) return;
            m_probe->arm();
            m_armed = true;
            ctx.screenshot(m_shot ? "no_grass" : "grass");
            return;
        }
        if (!m_probe->ready()) return;
        double sum = 0.0;
        int n = 0;
        for (uint32_t y = m_probe->height() / 4; y < m_probe->height() * 3 / 4; y += 2)
            for (uint32_t x = m_probe->width() * 2 / 5; x < m_probe->width() * 3 / 5; x += 2, ++n) sum += rgba16f(*m_probe, x, y).r;
        m_light[m_shot] = float(sum / std::max(n, 1));
        m_armed = false;
        m_wait = 0;
        if (++m_shot < 2) return;
        ctx.check("the shadow of grass out of view reaches the ground in view", m_light[0] < 0.8f * m_light[1], fmt(m_light[0], 3) + " of " + fmt(m_light[1], 3));
        ctx.pass();
    }
};
TB_TEST(GrassShadowOffScreen, "render.grass_shadow_off_screen", "GrassPass's GPU culling keeps the clumps whose shadows fall into view");

/// Coverage-preserving mips: an alpha-tested image (random 2x2-texel specks,
/// 30 % opaque, like twigs and needles) keeps 30 % of its texels above the
/// 0.5 cutoff in every mip (CPU check), and drawn far away, a card with it
/// stays about 30 % covered, where the plainly averaged one thins out.
class AlphaCoverageMips : public Test {
    static constexpr uint32_t kSize = 512;
    static constexpr float kDistance = 70.0f, kCard = 6.0f;
    TextureProbe* m_probe = nullptr;
    float m_fov = 65.0f;
    bool m_armed = false;

    /// 512x512 red specks: 2x2-texel blocks, 30 % opaque at random.
    static std::vector<uint8_t> specks()
    {
        std::vector<uint8_t> px(size_t(kSize) * kSize * 4);
        for (uint32_t y = 0; y < kSize; ++y)
            for (uint32_t x = 0; x < kSize; ++x) {
                uint32_t h = (x / 2) * 73856093u ^ (y / 2) * 19349663u;
                h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
                uint8_t* p = &px[(size_t(y) * kSize + x) * 4];
                p[0] = 255; p[1] = 40; p[2] = 40;
                p[3] = (h % 1000u) < 300u ? 255 : 0;
            }
        return px;
    }
    /// Share of the card's screen square (centred at x = `centreX` metres) that is drawn (red).
    float covered(float centreX) const
    {
        const float w = float(m_probe->width()), h = float(m_probe->height());
        const float halfHeight = kDistance * std::tan(glm::radians(m_fov) * 0.5f);
        const float pxPerMetre = 0.5f * h / halfHeight;
        const int cx = int(w * 0.5f + centreX * pxPerMetre), cy = int(h * 0.5f);
        const int r = int(kCard * 0.5f * pxPerMetre) - 2; // inside the edges
        int n = 0, red = 0;
        for (int y = cy - r; y <= cy + r; ++y)
            for (int x = cx - r; x <= cx + r; ++x) {
                const glm::vec4 c = rgba16f(*m_probe, uint32_t(x), uint32_t(y));
                red += c.r > 1.0f && c.r > 2.0f * c.g;
                ++n;
            }
        return n ? float(red) / float(n) : 0.0f;
    }
    void setup(Context& ctx) override
    {
        const std::vector<uint8_t> px = specks();
        // CPU: the chain the cooker and the loader build.
        const float cutoff = ve::detectAlphaCutoff(px.data(), kSize, kSize);
        ctx.check("cut-out alpha is detected (cutoff 0.5)", cutoff == 0.5f, fmt(cutoff));
        ctx.check("an opaque image isn't", [] {
            std::vector<uint8_t> opaque(64 * 64 * 4, 255);
            return ve::detectAlphaCutoff(opaque.data(), 64, 64) == 0.0f;
        }());
        const float base = ve::alphaCoverage(px.data(), kSize, kSize, 0.5f);
        std::vector<uint8_t> kept, plain;
        std::vector<VkDeviceSize> keptOffsets, plainOffsets;
        ve::buildRgbaMipChain(px.data(), kSize, kSize, ve::TextureType::Color, 0.5f, kept, keptOffsets);
        ve::buildRgbaMipChain(px.data(), kSize, kSize, ve::TextureType::Color, 0.0f, plain, plainOffsets);
        std::string keptList, plainList;
        float worstKept = 0.0f, plainAt5 = 1.0f;
        for (uint32_t level = 1; level <= 6; ++level) {
            const uint32_t size = kSize >> level;
            const float k = ve::alphaCoverage(kept.data() + keptOffsets[level], size, size, 0.5f);
            const float p = ve::alphaCoverage(plain.data() + plainOffsets[level], size, size, 0.5f);
            worstKept = std::max(worstKept, std::abs(k - base));
            if (level == 5) plainAt5 = p;
            keptList += fmt(k * 100.0f, 0) + " ";
            plainList += fmt(p * 100.0f, 0) + " ";
        }
        // (Coverage moves in steps here: a 2x2 average of specks is 0, 1/4, 1/2...,
        // so the scale lands on the nearest step, a few % off.)
        ctx.check("every mip keeps mip 0's coverage", worstKept < 0.06f,
                  "mip 0 " + fmt(base * 100.0f) + " %, mips 1-6: " + keptList + "%");
        ctx.check("(plain averaging loses it)", plainAt5 < base * 0.5f, "mips 1-6: " + plainList + "%");

        // GPU: two cards far away, the same image with and without.
        ve::Renderer& r = ve::GameObject::renderer();
        const std::filesystem::path file = std::filesystem::temp_directory_path() / "ve_testbed_specks.png";
        ve::savePng(file, ve::ImagePixels{int(kSize), int(kSize), px});
        // The cooker (BC7) keeps it too.
        {
            const std::filesystem::path cooked = std::filesystem::temp_directory_path() / "ve_testbed_specks.ktx2";
            const ve::TextureCookResult cook = ve::cookTexture(file, ve::TextureSettings{}, cooked);
            ve::Ktx2Texture ktx;
            std::vector<uint8_t> level4;
            uint32_t w4 = 0, h4 = 0;
            const bool read = cook.ok && ve::readKtx2(cooked, ktx) && ve::decodeCookedTexture(ktx, 4, w4, h4, level4);
            const float c4 = read ? ve::alphaCoverage(level4.data(), w4, h4, 0.5f) : 0.0f;
            ctx.check("the cooked texture's mip 4 keeps it too", read && std::abs(c4 - base) < 0.06f,
                      read ? fmt(c4 * 100.0f) + " %" : "cook failed: " + cook.error);
            std::filesystem::remove(cooked);
        }
        auto card = ve::Mesh::create(r, ve::primitives::plane(kCard, kCard));
        auto place = [&](const char* name, float x, float alphaCutoff) {
            auto mat = r.createStandardMaterial(ve::StandardMaterial::Mode::Cutout);
            mat->setBaseColor({1.0f, 1.0f, 1.0f, 1.0f}).setAlphaCutoff(0.5f).setEmissive(glm::vec3(1.0f), 4.0f);
            mat->setAlbedoTexture(ve::loadTextureFile(r, file, true, true, ve::SamplerType::LinearRepeat, alphaCutoff));
            mat->setEmissiveTexture(mat->texture(0));
            ve::GameObject& o = ctx.spawn(name);
            o.addComponent<ve::MeshRenderer>(card, mat);
            o.transform().setPosition({x, 30.0f, -kDistance});
            o.transform().setRotation(glm::angleAxis(glm::radians(90.0f), glm::vec3(1, 0, 0))); // facing +Z (the camera)
        };
        place("Specks kept", -kCard, -1.0f); // auto: detected
        place("Specks plain", kCard, 0.0f);
        m_probe = &colorProbe();
        ctx.root().scene().forEach<ve::Camera>([&](ve::Camera& c) { m_fov = c.fovDegrees; });
        ctx.lookAt({0.0f, 30.0f, 0.0f}, {0.0f, 30.0f, -kDistance});
    }
    void update(Context& ctx, float) override
    {
        if (!m_armed) {
            if (settling(ctx, 10)) return;
            m_probe->arm();
            ctx.screenshot("far_cards");
            m_armed = true;
            return;
        }
        if (!m_probe->ready()) return;
        const float kept = covered(-kCard), plain = covered(kCard);
        // (Bilinear filtering between the texels of a far mip rounds a few
        // specks away: most of the 30 % stays.)
        ctx.check("far away, the card keeps most of its 30 % coverage", kept > 0.17f && kept < 0.42f, fmt(kept * 100.0f) + " %");
        ctx.check("(the plainly averaged one thins out)", plain < kept * 0.5f, fmt(plain * 100.0f) + " %");
        ctx.pass();
    }
};
TB_TEST(AlphaCoverageMips, "render.alpha_coverage_mips", "Alpha-tested textures keep their coverage in every mip, so far leaves don't thin out");

/// What an impostor keeps of its material. The atlas: a leaf card with a
/// tilted normal map, roughness 0.3 and translucency 0.6 bakes its tilt,
/// roughness and translucency into the normal atlas (seen from straight above:
/// the middle frame of 3 x 3), with nothing in the empty texels. On screen: a
/// card lit from behind by the sun, drawn as a mesh and as its impostor, is
/// about as bright both ways (the light coming through it), brighter than an
/// impostor of the same card without translucency; with
/// RendererSettings::translucency off both impostors look the same. Shadows:
/// the same cards lying flat overhead, as impostors: the translucent one's
/// shadow lets its share of the sun through (as a leaf mesh's does), the
/// opaque one's doesn't. A cooked copy (BC7 atlases, loaded as a game does)
/// looks like the one baked at load.
class ImpostorMaterial : public Test {
    TextureProbe* m_probe = nullptr;
    bool m_translucencyBefore = true;
    float m_fov = 65.0f;
    int m_phase = 0;
    float m_on[3] = {}; ///< mesh, impostor, opaque impostor (translucency on)
    std::shared_ptr<ve::Impostor> m_leafImpostor, m_opaqueImpostor;
    std::shared_ptr<ve::Impostor> m_flat[2]; ///< the flat cards overhead: translucent, opaque
    std::shared_ptr<ve::Impostor> m_cooked;  ///< the translucent impostor through cooking
    static constexpr glm::vec3 kEye{0.0f, 1.5f, -6.0f};
    static constexpr float kX[3] = {-2.2f, 0.0f, 2.2f}; ///< mesh, impostor, opaque impostor
    static constexpr glm::vec3 kCookedAt{0.0f, 3.4f, 0.0f}; ///< the cooked impostor: above the baked one
    static constexpr glm::vec3 kAlbedo{0.45f, 0.7f, 0.25f};
    static constexpr glm::vec3 kTint{1.0f, 1.0f, 0.7f};
    static constexpr float kFlatX[2] = {5.0f, -5.0f}; ///< flat cards overhead: translucent, opaque impostor
    static constexpr float kFlatY = 3.0f, kFlatZ = 6.0f;
    /// Where the sun ((-0.4, -0.8, -0.45), main.cpp) puts the shadow of a point `h` up at (x, z).
    static glm::vec3 shadowOf(float x, float z, float h) { return {x - h * 0.5f, 0.0f, z - h * 0.5625f}; }
    /// The share of the sun reaching the ground under the translucent flat
    /// impostor, from the opaque one's shadow and open ground beside each.
    float shadowShare() const
    {
        const glm::vec3 t = shadowOf(kFlatX[0], kFlatZ, kFlatY), o = shadowOf(kFlatX[1], kFlatZ, kFlatY);
        const float open = 0.5f * (lumaAt(t + glm::vec3(2.2f, 0, 0)) + lumaAt(o + glm::vec3(-2.2f, 0, 0)));
        const float shadeO = lumaAt(o);
        return (lumaAt(t) - shadeO) / std::max(open - shadeO, 1e-4f);
    }
    /// The expected share: luminance(albedo x colour) x amount (veStandardShadowTransmission).
    static float expectedShare() { return 0.6f * glm::dot(kAlbedo * kTint, glm::vec3(0.2126f, 0.7152f, 0.0722f)); }

    /// Mean luminance of SceneColor in a 9x9 window around world point `p`.
    float lumaAt(const glm::vec3& p) const
    {
        const float w = float(m_probe->width()), h = float(m_probe->height());
        const glm::mat4 view = glm::lookAt(kEye, glm::vec3(0.0f, 1.5f, 0.0f), glm::vec3(0, 1, 0));
        const glm::vec4 clip = glm::perspective(glm::radians(m_fov), w / h, 0.1f, 100.0f) * view * glm::vec4(p, 1.0f);
        const int cx = int((clip.x / clip.w * 0.5f + 0.5f) * w), cy = int((0.5f - 0.5f * clip.y / clip.w) * h);
        double sum = 0.0;
        int n = 0;
        for (int y = cy - 4; y <= cy + 4; ++y)
            for (int x = cx - 4; x <= cx + 4; ++x)
                if (x >= 0 && y >= 0 && x < int(w) && y < int(h)) {
                    const glm::vec4 c = rgba16f(*m_probe, uint32_t(x), uint32_t(y));
                    sum += 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b;
                    ++n;
                }
        return n ? float(sum / n) : 0.0f;
    }

    void checkAtlas(Context& ctx, ve::Renderer& r, const ve::Impostor& imp, bool normalMap, const std::string& what)
    {
        const ve::Impostor::Pixels px = imp.readPixels(r);
        const uint32_t res = px.size / 3, mid = res + res / 2; // the middle frame's centre: seen from straight above
        auto texel = [&](const std::vector<uint8_t>& atlas, uint32_t x, uint32_t y) {
            const uint8_t* t = &atlas[(size_t(y) * px.size + x) * 4];
            return glm::vec4(t[0], t[1], t[2], t[3]) / 255.0f;
        };
        const glm::vec4 n = texel(px.normal, mid, mid), a = texel(px.albedo, mid, mid);
        const glm::vec2 xy = glm::vec2(n) * 2.0f - 1.0f;
        if (normalMap) {
            // The map tilts the normal 30 degrees towards the tangent (+x): sin 30 = 0.5 along the frame's x.
            ctx.check(what + ": the normal map's tilt is baked", std::abs(std::abs(xy.x) - 0.5f) < 0.08f && std::abs(xy.y) < 0.08f,
                      "x " + fmt(xy.x, 2) + ", y " + fmt(xy.y, 2));
        } else {
            ctx.check(what + ": a flat card bakes straight up", glm::length(xy) < 0.06f, "x " + fmt(xy.x, 2) + ", y " + fmt(xy.y, 2));
        }
        ctx.check(what + ": covered", a.a > 0.99f, fmt(a.a, 2));
        ctx.check(what + ": roughness 0.3 baked", std::abs(n.b - 0.3f) < 0.02f, fmt(n.b, 3));
        const float t = imp.framing().translucencyColor == kTint ? 0.6f : 0.0f;
        ctx.check(what + ": translucency baked", std::abs(n.a - t) < 0.02f, fmt(n.a, 3) + ", expected " + fmt(t, 1));
        const glm::vec4 empty = texel(px.normal, res + 1, res + 1);
        ctx.check(what + ": empty texels hold nothing (0.5, 0.5, 0, 0)",
                  std::abs(empty.r - 0.5f) < 0.01f && std::abs(empty.g - 0.5f) < 0.01f && empty.b == 0.0f && empty.a == 0.0f,
                  fmt(empty.r, 2) + " " + fmt(empty.g, 2) + " " + fmt(empty.b, 2) + " " + fmt(empty.a, 2));
    }

    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_translucencyBefore = r.settings().translucency;
        r.settings().translucency = true;
        m_probe = &colorProbe();
        // A normal map tilting every normal 30 degrees towards +u (the tangent).
        const uint8_t texel[4] = {191, 128, 238, 255};
        std::vector<uint8_t> pixels;
        for (int i = 0; i < 16; ++i) pixels.insert(pixels.end(), texel, texel + 4);
        auto tilt = ve::Texture::create2D(r, 4, 4, VK_FORMAT_R8G8B8A8_UNORM, pixels.data(), pixels.size(), true,
                                          ve::SamplerType::LinearRepeat, "tilted normal");
        auto leaf = [&](float amount, std::shared_ptr<ve::Texture> normal) {
            auto mat = r.createStandardMaterial(ve::StandardMaterial::Mode::Cutout);
            mat->setBaseColor(glm::vec4(kAlbedo, 1.0f)).setRoughness(0.3f).setAlphaCutoff(0.5f);
            if (amount > 0.0f) mat->setTranslucency(amount, kTint);
            if (normal) mat->setNormalTexture(std::move(normal));
            return mat;
        };
        auto card = ve::Mesh::create(r, ve::primitives::plane(1.6f, 1.6f));
        ve::ImpostorSettings is;
        is.frames = 3;
        is.frameResolution = 32;
        // The atlas, with the normal map.
        auto tilted = ve::Impostor::bake(r, *card, {std::shared_ptr<ve::Material>(leaf(0.6f, tilt))}, is);
        checkAtlas(ctx, r, *tilted, true, "normal-mapped leaf");
        ctx.check("the translucency colour is the material's", tilted->framing().translucencyColor == kTint);
        // On screen: flat cards (so the mesh and its impostor shade alike).
        auto translucent = leaf(0.6f, nullptr);
        m_leafImpostor = ve::Impostor::bake(r, *card, {std::shared_ptr<ve::Material>(translucent)}, is);
        m_opaqueImpostor = ve::Impostor::bake(r, *card, {std::shared_ptr<ve::Material>(leaf(0.0f, nullptr))}, is);
        checkAtlas(ctx, r, *m_opaqueImpostor, false, "opaque leaf");
        // Through cooking: block-compressed and rebuilt as a game loads it.
        {
            ve::ModelData data;
            data.lods.emplace_back();
            ve::ModelImpostorData& d = data.lods.back().impostor;
            ve::Impostor::Pixels px = m_leafImpostor->readPixels(r);
            d.albedoFormat = VK_FORMAT_R8G8B8A8_SRGB;
            d.normalFormat = VK_FORMAT_R8G8B8A8_UNORM;
            d.size = px.size;
            d.levelOffsets.assign(px.levelOffsets.begin(), px.levelOffsets.end());
            d.albedo = std::move(px.albedo);
            d.normal = std::move(px.normal);
            const auto& f = m_leafImpostor->framing();
            d.centre = f.centre;
            d.radius = f.radius;
            d.frames = f.frames;
            d.alphaCutoff = f.alphaCutoff;
            d.translucencyColor = f.translucencyColor;
            d.outline = m_leafImpostor->outline();
            const bool compressed = ve::compressModelImpostors(data) && d.normalFormat == VK_FORMAT_BC7_UNORM_BLOCK;
            m_cooked = ve::impostorFromCooked(r, d);
            ctx.check("cooked: compressed and loaded, with its outline (drawn as a strip)",
                      compressed && m_cooked && m_cooked->framing().translucencyColor == kTint && !m_cooked->outline().empty());
        }
        ctx.check("no translucency: white", m_opaqueImpostor->framing().translucencyColor == glm::vec3(1.0f));
        // Upright, facing the camera (-z); the sun ((-0.4, -0.8, -0.45)) shines on their backs.
        const glm::quat upright = glm::angleAxis(glm::radians(-90.0f), glm::vec3(1, 0, 0));
        auto place = [&](const char* name, float x, std::shared_ptr<ve::Mesh> mesh, std::shared_ptr<ve::Material> mat, float y = 1.5f) {
            ve::GameObject& o = ctx.spawn(name);
            o.addComponent<ve::MeshRenderer>(std::move(mesh), std::move(mat));
            o.transform().setPosition({x, y, 0.0f});
            o.transform().setRotation(upright);
        };
        place("Leaf mesh", kX[0], card, translucent);
        place("Leaf impostor", kX[1], m_leafImpostor->mesh(), m_leafImpostor->material());
        place("Opaque leaf impostor", kX[2], m_opaqueImpostor->mesh(), m_opaqueImpostor->material());
        if (m_cooked) place("Cooked leaf impostor", kCookedAt.x, m_cooked->mesh(), m_cooked->material(), kCookedAt.y);
        // (12 x 12 views: with 3 x 3 all but the middle one look from the horizon, edge-on to a flat card.)
        is.frames = 12;
        m_flat[0] = ve::Impostor::bake(r, *card, {std::shared_ptr<ve::Material>(translucent)}, is);
        m_flat[1] = ve::Impostor::bake(r, *card, {std::shared_ptr<ve::Material>(leaf(0.0f, nullptr))}, is);
        for (int i = 0; i < 2; ++i) {
            const auto& imp = m_flat[i];
            ve::GameObject& o = ctx.spawn(i == 0 ? "Flat leaf impostor" : "Flat opaque impostor");
            o.addComponent<ve::MeshRenderer>(imp->mesh(), imp->material());
            o.transform().setPosition({kFlatX[i], kFlatY, kFlatZ});
        }
        ctx.root().scene().forEach<ve::Camera>([&](ve::Camera& c) { m_fov = c.fovDegrees; });
        ctx.lookAt(kEye, glm::vec3(0.0f, 1.5f, 0.0f));
    }
    ~ImpostorMaterial() override { ve::GameObject::renderer().settings().translucency = m_translucencyBefore; }
    void update(Context& ctx, float) override
    {
        switch (m_phase) {
        case 0:
            if (settling(ctx, 10)) return;
            m_probe->arm();
            ctx.screenshot("backlit");
            m_phase = 1;
            return;
        case 1: {
            if (!m_probe->ready()) return;
            for (int i = 0; i < 3; ++i) m_on[i] = lumaAt({kX[i], 1.5f, 0.0f});
            const float cooked = lumaAt(kCookedAt);
            ctx.check("the cooked copy looks the same", std::abs(cooked - m_on[1]) < 0.05f * m_on[1],
                      "cooked " + fmt(cooked, 3) + ", baked " + fmt(m_on[1], 3));
            ctx.check("the backlit impostor is about as bright as its mesh", std::abs(m_on[1] - m_on[0]) < 0.2f * m_on[0],
                      "mesh " + fmt(m_on[0], 3) + ", impostor " + fmt(m_on[1], 3));
            ctx.check("light comes through it: brighter than without translucency", m_on[1] > m_on[2] * 1.3f,
                      "translucent " + fmt(m_on[1], 3) + ", opaque " + fmt(m_on[2], 3));
            const float share = shadowShare(), e = expectedShare();
            ctx.check("its shadow lets its share of the sun through", std::abs(share - e) < 0.12f,
                      fmt(share * 100.0f) + " %, expected " + fmt(e * 100.0f) + " %");
            ve::GameObject::renderer().settings().translucency = false;
            m_phase = 2;
            return;
        }
        case 2:
            if (settling(ctx, 20)) return;
            m_probe->arm();
            ctx.screenshot("translucency_off");
            m_phase = 3;
            return;
        default: {
            if (!m_probe->ready()) return;
            const float on = lumaAt({kX[1], 1.5f, 0.0f}), off = lumaAt({kX[2], 1.5f, 0.0f});
            ctx.check("translucency off: both impostors look the same", std::abs(on - off) < 0.05f * off + 1e-3f,
                      "translucent " + fmt(on, 3) + ", opaque " + fmt(off, 3));
            const float share = shadowShare();
            ctx.check("and its shadow is solid", share < 0.05f, fmt(share * 100.0f) + " %");
            ctx.pass();
        }
        }
    }
};
TB_TEST(ImpostorMaterial, "render.impostor_material",
        "Impostors keep normal maps, roughness and translucency: a backlit leaf card glows like its mesh");

/// Impostor cards drawn as strips fitted to the frames' outlines: a "tree"
/// (thin trunk, wide flat crown) baked into an impostor, drawn as its strip and
/// as the full square card (the same atlases without an outline), from ground
/// level and from above. Both look the same (the strip keeps every pixel the
/// card shows), and cast the same shadow (its shadow strip faces the sun); with
/// the alpha test off (every rasterised pixel shows) the strip covers a
/// fraction of the card's pixels.
class ImpostorStrip : public Test {
    TextureProbe* m_probe = nullptr;
    std::shared_ptr<ve::Impostor> m_strip, m_card;
    ve::MeshRenderer* m_renderers[2] = {}; ///< strip, card
    /// background, strip, card, strip / card without the alpha test, strip / card casting shadows
    std::vector<glm::vec4> m_shots[7];
    int m_view = 0, m_shot = 0, m_wait = 0;
    bool m_armed = false, m_skyBefore = true;
    static constexpr glm::vec3 kAt{0.0f, 0.0f, 4.0f};
    static constexpr int kViews = 2;

    void show(int shot)
    {
        m_renderers[0]->visible = shot == 1 || shot == 3 || shot == 5;
        m_renderers[1]->visible = shot == 2 || shot == 4 || shot == 6;
        for (ve::MeshRenderer* mr : m_renderers) mr->castShadows = shot >= 5;
        const float cutoff = shot == 3 || shot == 4 ? 0.0f : m_strip->framing().alphaCutoff;
        for (const auto& imp : {m_strip, m_card}) {
            glm::vec4 p = imp->material()->vector(1);
            p.y = cutoff;
            imp->material()->setVector(1, p);
        }
    }
    void view(Context& ctx, int v)
    {
        // Ground level and 40 degrees up, about 9 radii away (where trees turn into impostors).
        const float r = m_strip->framing().radius, d = 9.0f * r;
        const glm::vec3 centre = kAt + m_strip->framing().centre;
        const float e = glm::radians(v == 0 ? 2.0f : 40.0f), a = glm::radians(v == 0 ? 20.0f : -35.0f);
        ctx.lookAt(centre + d * glm::vec3(std::cos(e) * std::sin(a), std::sin(e), -std::cos(e) * std::cos(a)), centre);
    }
    std::vector<glm::vec4> grab() const
    {
        std::vector<glm::vec4> px(size_t(m_probe->width()) * m_probe->height());
        for (uint32_t y = 0; y < m_probe->height(); ++y)
            for (uint32_t x = 0; x < m_probe->width(); ++x) px[size_t(y) * m_probe->width() + x] = rgba16f(*m_probe, x, y);
        return px;
    }
    static bool differs(const glm::vec4& a, const glm::vec4& b)
    {
        const glm::vec3 d = glm::abs(glm::vec3(a) - glm::vec3(b));
        return std::max({d.x, d.y, d.z}) > 0.02f;
    }

    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        // The sun's shadow is what's compared: keep the sky visibility map's
        // ambient term (a top-down view of the same casters, blurred) out of
        // the frames, so a sub-texel difference there doesn't count.
        m_skyBefore = r.settings().skyVisibility;
        r.settings().skyVisibility = false;
        m_probe = &colorProbe();
        // A thin trunk under a wide, flattened round crown (as acacias have):
        // most of the square around it is empty.
        ve::MeshData tree;
        auto add = [&](ve::MeshData part, const glm::vec3& scale, const glm::vec3& at) {
            const auto base = uint32_t(tree.vertices.size());
            for (ve::Vertex v : part.vertices) {
                v.position = v.position * scale + at;
                v.normal = glm::normalize(v.normal / scale);
                tree.vertices.push_back(v);
            }
            for (uint32_t i : part.indices) tree.indices.push_back(base + i);
        };
        add(ve::primitives::cube({0.3f, 2.8f, 0.3f}), glm::vec3(1.0f), {0.0f, 1.4f, 0.0f});
        add(ve::primitives::sphere(1.0f), {1.8f, 0.6f, 1.5f}, {0.0f, 3.0f, 0.0f});
        auto mesh = ve::Mesh::create(r, tree);
        auto mat = r.createStandardMaterial();
        mat->setBaseColor({0.35f, 0.6f, 0.25f, 1.0f}).setRoughness(0.8f);
        ve::ImpostorSettings is;
        is.frames = 12;
        is.frameResolution = 64;
        m_strip = ve::Impostor::bake(r, *mesh, {std::shared_ptr<ve::Material>(mat)}, is);
        m_card = ve::Impostor::fromAtlases(r, m_strip->albedoAtlas(), m_strip->normalAtlas(), m_strip->framing());
        const size_t expected = size_t(12 * 12) * 4 * ve::kImpostorOutlineTexels;
        ctx.check("the bake records each frame's outline, per mip",
                  !m_strip->outline().empty() && m_strip->outline().size() % expected == 0 && m_card->outline().empty(),
                  std::to_string(m_strip->outline().size() / std::max<size_t>(expected, 1)) + " mip level(s)");
        for (int i = 0; i < 2; ++i) {
            const auto& imp = i == 0 ? m_strip : m_card;
            ve::GameObject& o = ctx.spawn(i == 0 ? "Strip impostor" : "Card impostor");
            auto& mr = o.addComponent<ve::MeshRenderer>(imp->mesh(), imp->material());
            mr.castShadows = false; // (shadows would differ from the background shot)
            m_renderers[i] = &mr;
            o.transform().setPosition(kAt);
        }
        show(0);
        view(ctx, 0);
    }
    ~ImpostorStrip() override
    {
        ve::GameObject::renderer().settings().skyVisibility = m_skyBefore;
        // Back to the baked cutoff (the materials die with the test anyway).
        for (const auto& imp : {m_strip, m_card})
            if (imp) {
                glm::vec4 p = imp->material()->vector(1);
                p.y = imp->framing().alphaCutoff;
                imp->material()->setVector(1, p);
            }
    }
    void update(Context& ctx, float) override
    {
        if (settling(ctx, 10)) return;
        if (!m_armed) {
            if (++m_wait < 3) return; // (the change reaches the frame in flight)
            m_probe->arm();
            if (m_shot == 2 || m_shot == 1) ctx.screenshot(std::string(m_shot == 1 ? "strip" : "card") + std::to_string(m_view));
            m_armed = true;
            return;
        }
        if (!m_probe->ready()) return;
        m_shots[m_shot] = grab();
        m_armed = false;
        m_wait = 0;
        if (++m_shot < 7) {
            show(m_shot);
            return;
        }
        // One view done: compare.
        const std::vector<glm::vec4>& bg = m_shots[0];
        size_t covered = 0, mismatched = 0, stripArea = 0, cardArea = 0, missed = 0, shadowed = 0, shadowMismatched = 0;
        for (size_t i = 0; i < bg.size(); ++i) {
            shadowed += differs(m_shots[6][i], m_shots[2][i]);
            shadowMismatched += differs(m_shots[5][i], m_shots[6][i]);
            const bool tree = differs(m_shots[2][i], bg[i]);
            covered += tree;
            mismatched += differs(m_shots[1][i], m_shots[2][i]);
            const bool strip = differs(m_shots[3][i], bg[i]);
            stripArea += strip;
            cardArea += differs(m_shots[4][i], bg[i]);
            missed += tree && !strip;
        }
        const std::string name = m_view == 0 ? "from the ground" : "from above";
        const float share = cardArea ? float(stripArea) / float(cardArea) : 1.0f;
        ctx.check(name + ": the impostor is on screen", covered > 300, std::to_string(covered) + " pixels");
        ctx.check(name + ": the strip looks like the full card", mismatched <= covered / 200,
                  std::to_string(mismatched) + " of " + std::to_string(covered) + " pixels differ");
        ctx.check(name + ": the strip covers every pixel the card shows", missed == 0, std::to_string(missed) + " missed");
        ctx.check(name + ": and casts the same shadow", shadowed > 100 && shadowMismatched <= shadowed / 100,
                  std::to_string(shadowMismatched) + " of " + std::to_string(shadowed) + " shadowed pixels differ");
        ctx.check(name + ": and draws a fraction of the card's pixels", share < 0.45f,
                  std::to_string(stripArea) + " vs " + std::to_string(cardArea) + " pixels (" + fmt(share * 100.0f) +
                      " %; the tree itself: " + fmt(100.0f * float(covered) / float(std::max<size_t>(cardArea, 1))) + " %)");
        if (++m_view == kViews) {
            ctx.pass();
            return;
        }
        m_shot = 0;
        show(0);
        view(ctx, m_view);
    }
};
TB_TEST(ImpostorStrip, "render.impostor_strip",
        "Impostor cards are strips fitted to the tree's outline: the same picture as the full card, a fraction of its pixels");

/// PartsRenderer: a lopsided block drawn on its own, and its impostor from the
/// same camera: about the same outline and colour, and smaller further away.
class PartsPreview : public Test {
    struct Seen {
        int pixels = 0;
        glm::vec3 colour{0.0f}; ///< average, 0..255
        std::vector<bool> covered;
    };
    static constexpr uint32_t kWidth = 240, kHeight = 160;
    static Seen seen(const std::vector<uint8_t>& rgba)
    {
        Seen s;
        for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
            s.covered.push_back(rgba[i + 3] > 127);
            if (!s.covered.back()) continue;
            ++s.pixels;
            s.colour += glm::vec3(rgba[i], rgba[i + 1], rgba[i + 2]);
        }
        if (s.pixels) s.colour /= float(s.pixels);
        return s;
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        std::shared_ptr<ve::Material> material;
        {
            auto m = r.createStandardMaterial();
            m->setBaseColor({0.7f, 0.3f, 0.15f, 1.0f}).setRoughness(0.9f);
            material = m;
        }
        ve::LodChainDesc chain;
        chain.levels.push_back({ve::primitives::cube({1.0f, 2.0f, 0.5f}), {}, {material}});
        chain.impostor = true;
        chain.cacheImpostor = false;
        chain.impostorSettings.frames = 12;
        chain.impostorSettings.frameResolution = 128;
        const std::vector<ve::InstanceLod> levels = ve::buildLodChain(r, std::move(chain));
        ctx.check("a block and its impostor", levels.size() == 2);
        if (levels.size() != 2) return ctx.pass();
        ve::ui::PartsRenderer parts(r);
        ve::ui::PartsCamera camera{.distance = 4.0f, .yawDegrees = 30.0f, .pitchDegrees = 20.0f};
        const auto draw = [&](size_t level) { return seen(parts.render({{levels[level].mesh, levels[level].materials}}, kWidth, kHeight, camera)); };
        const Seen block = draw(0), card = draw(1);
        // 2 m high, 4 m away, 60 degrees: 43% of the picture's height, or somewhat more with its depth.
        ctx.check("as large as the camera sees it", block.pixels > 1700 && block.pixels < 5000, std::to_string(block.pixels) + " pixels");
        int both = 0, either = 0;
        for (size_t i = 0; i < std::min(block.covered.size(), card.covered.size()); ++i) {
            both += block.covered[i] && card.covered[i];
            either += block.covered[i] || card.covered[i];
        }
        ctx.check("the impostor covers the same pixels", either > 0 && float(both) > 0.85f * float(either), std::to_string(both) + " of " + std::to_string(either));
        ctx.check("in the same colour", glm::length(block.colour - card.colour) < 30.0f,
                  std::to_string(glm::length(block.colour - card.colour)) + " apart");
        camera.distance = 8.0f;
        const Seen far = draw(0), farCard = draw(1);
        ctx.check("a quarter of it twice as far away", std::abs(float(far.pixels) / float(block.pixels) - 0.25f) < 0.06f && std::abs(float(farCard.pixels) / float(card.pixels) - 0.25f) < 0.06f,
                  std::to_string(far.pixels) + " and " + std::to_string(farCard.pixels));
        // Edges: in their colour on the mesh, the rest of the picture as it was.
        if (r.device().features().fillModeNonSolid) {
            camera.distance = 4.0f;
            for (size_t level : {size_t(0), size_t(1)}) {
                const std::vector<ve::ui::IconPart> part{{levels[level].mesh, levels[level].materials}};
                const auto plain = parts.render(part, kWidth, kHeight, camera), wired = parts.render(part, kWidth, kHeight, camera, {}, glm::vec3(0.0f, 1.0f, 0.0f));
                int edges = 0, same = 0;
                for (size_t i = 0; i + 3 < std::min(plain.size(), wired.size()); i += 4) {
                    edges += wired[i + 1] > plain[i + 1] + 60;
                    same += plain[i + 3] > 127 && wired[i] == plain[i] && wired[i + 1] == plain[i + 1] && wired[i + 2] == plain[i + 2];
                }
                ctx.check(level ? "the edges of the impostor's card" : "the edges of the block's triangles", edges > 100 && same > 1000, std::to_string(edges) + " pixels, " + std::to_string(same) + " as before");
            }
        }
        ctx.check("nothing without parts", parts.render({}, kWidth, kHeight, camera).empty());
        ctx.pass();
    }
    void update(Context&, float) override {}
};
TB_TEST(PartsPreview, "render.parts_preview",
        "PartsRenderer (the editor's Preview window): a mesh and its impostor drawn on their own in perspective look alike, with their edges if asked");

/// The wireframe overlay (RendererSettings::wireframe): the textured scene
/// stays, with each mesh's triangle edges drawn over it in the colour of what
/// drew it. A cube drawn on its own (white lines), a static cube (batched
/// into a GPU instance group: LOD 0, green) and a cube's impostor card
/// (magenta), seen with the overlay off and then on.
class Wireframe : public Test {
    TextureProbe* m_probe = nullptr;
    bool m_before = false;
    float m_fov = 65.0f;
    int m_phase = 0;
    std::vector<glm::vec4> m_off; ///< SceneColor with the overlay off
    std::shared_ptr<ve::Impostor> m_impostor;
    static constexpr glm::vec3 kEye{0.0f, 1.5f, -6.0f};
    static constexpr float kX[3] = {-2.2f, 0.0f, 2.2f}; ///< plain mesh, static mesh, impostor

    /// Pixel of world point `p` in the probe.
    glm::ivec2 pixelOf(const glm::vec3& p) const
    {
        const float w = float(m_probe->width()), h = float(m_probe->height());
        const glm::mat4 view = glm::lookAt(kEye, glm::vec3(0.0f, 1.5f, 0.0f), glm::vec3(0, 1, 0));
        const glm::vec4 clip = glm::perspective(glm::radians(m_fov), w / h, 0.1f, 100.0f) * view * glm::vec4(p, 1.0f);
        return {int((clip.x / clip.w * 0.5f + 0.5f) * w), int((0.5f - 0.5f * clip.y / clip.w) * h)};
    }
    std::vector<glm::vec4> grab() const
    {
        std::vector<glm::vec4> px(size_t(m_probe->width()) * m_probe->height());
        for (uint32_t y = 0; y < m_probe->height(); ++y)
            for (uint32_t x = 0; x < m_probe->width(); ++x) px[size_t(y) * m_probe->width() + x] = rgba16f(*m_probe, x, y);
        return px;
    }

    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_before = r.settings().wireframe;
        r.settings().wireframe = false;
        m_probe = &colorProbe();
        auto grey = [&] {
            auto m = r.createStandardMaterial();
            m->setBaseColor({0.5f, 0.5f, 0.5f, 1.0f}).setRoughness(0.8f);
            return m;
        };
        auto cube = ve::Mesh::create(r, ve::primitives::cube({1.2f, 1.2f, 1.2f}));
        for (int i = 0; i < 2; ++i) {
            ve::GameObject& o = ctx.spawn(i == 0 ? "Plain cube" : "Static cube");
            auto& mr = o.addComponent<ve::MeshRenderer>(cube, std::shared_ptr<ve::Material>(grey()));
            mr.isStatic = i == 1;
            o.transform().setPosition({kX[i], 1.5f, 0.0f});
            o.transform().setRotation(glm::angleAxis(glm::radians(30.0f), glm::vec3(0, 1, 0)));
        }
        ve::ImpostorSettings is;
        is.frames = 8;
        is.frameResolution = 64;
        m_impostor = ve::Impostor::bake(r, *cube, {std::shared_ptr<ve::Material>(grey())}, is);
        ve::GameObject& o = ctx.spawn("Cube impostor");
        o.addComponent<ve::MeshRenderer>(m_impostor->mesh(), m_impostor->material());
        o.transform().setPosition({kX[2], 1.5f, 0.0f});
        ctx.root().scene().forEach<ve::Camera>([&](ve::Camera& c) { m_fov = c.fovDegrees; });
        ctx.lookAt(kEye, glm::vec3(0.0f, 1.5f, 0.0f));
        ctx.check("the GPU can draw triangles as lines (fillModeNonSolid)", r.device().features().fillModeNonSolid);
    }
    ~Wireframe() override { ve::GameObject::renderer().settings().wireframe = m_before; }
    void update(Context& ctx, float) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        switch (m_phase) {
        case 0:
            if (settling(ctx, 10)) return;
            m_probe->arm();
            m_phase = 1;
            return;
        case 1:
            if (!m_probe->ready()) return;
            m_off = grab();
            r.settings().wireframe = true;
            m_phase = 2;
            return;
        case 2:
            if (settling(ctx, 25)) return; // (the line pipelines compile on first use)
            m_probe->arm();
            ctx.screenshot("wireframe");
            m_phase = 3;
            return;
        default: {
            if (!m_probe->ready()) return;
            const std::vector<glm::vec4> on = grab();
            const char* names[3] = {"plain mesh: white lines", "static (instanced) mesh: LOD 0 green lines", "impostor: magenta lines"};
            const uint32_t w = m_probe->width(), h = m_probe->height();
            for (int i = 0; i < 3; ++i) {
                // A window over the object: the pixels the lines changed, and their colour.
                const glm::ivec2 c = pixelOf({kX[i], 1.5f, 0.0f});
                const int half = int(0.06f * float(h));
                int total = 0, changed = 0;
                glm::vec3 delta(0.0f);
                for (int y = c.y - half; y <= c.y + half; ++y)
                    for (int x = c.x - half; x <= c.x + half; ++x) {
                        if (x < 0 || y < 0 || x >= int(w) || y >= int(h)) continue;
                        const size_t k = size_t(y) * w + size_t(x);
                        const glm::vec3 d = glm::vec3(on[k]) - glm::vec3(m_off[k]);
                        ++total;
                        if (glm::length(d) > 0.05f) {
                            ++changed;
                            delta += d;
                        }
                    }
                const float share = total ? float(changed) / float(total) : 0.0f;
                if (changed) delta /= float(changed);
                const glm::vec3 col = glm::max(glm::vec3(m_off[size_t(c.y) * w + size_t(c.x)]) + delta, glm::vec3(0.0f));
                bool hue = false;
                if (i == 0) hue = std::max({col.r, col.g, col.b}) - std::min({col.r, col.g, col.b}) < 0.25f * col.g;
                if (i == 1) hue = col.g > 1.5f * col.r && col.g > 1.5f * col.b;
                if (i == 2) hue = col.r > 1.5f * col.g && col.b > 1.5f * col.g;
                ctx.check(std::string(names[i]) + " over the fill", share > 0.01f && share < 0.5f && hue,
                          fmt(share * 100.0f) + " % of pixels changed, line colour " + fmt(col.r, 2) + " " + fmt(col.g, 2) + " " +
                              fmt(col.b, 2));
            }
            ctx.pass();
        }
        }
    }
};
TB_TEST(Wireframe, "render.wireframe",
        "The wireframe overlay draws triangle edges over the textured scene, coloured by LOD (impostors magenta)");

/// A mesh as a decal: its material is in Ground mode and it lies exactly in the
/// surface of a floor and a wall, with other triangles than theirs and far from
/// the origin, where two transforms round differently.
class MeshDecal : public Test {
    TextureProbe* m_probe = nullptr;
    float m_fov = 65.0f;
    static constexpr glm::vec3 kAt{811.3f, 0.0f, -637.7f};
    static constexpr glm::vec3 kEye{0.0f, 1.6f, -6.0f}, kLook{0.0f, 1.0f, 0.0f}; ///< from kAt

    glm::vec4 colorAt(const glm::vec3& p) const
    {
        const float w = float(m_probe->width()), h = float(m_probe->height());
        const glm::mat4 view = glm::lookAt(kEye, kLook, glm::vec3(0, 1, 0));
        const glm::vec4 clip = glm::perspective(glm::radians(m_fov), w / h, 0.1f, 100.0f) * view * glm::vec4(p, 1.0f);
        return rgba16f(*m_probe, uint32_t((clip.x / clip.w * 0.5f + 0.5f) * w), uint32_t((0.5f - 0.5f * clip.y / clip.w) * h));
    }
    /// The share of a grid of points that the red decal covers.
    /// @param at its centre, from kAt
    /// @param u,v half its sides
    float covered(const glm::vec3& at, const glm::vec3& u, const glm::vec3& v) const
    {
        int red = 0, all = 0;
        for (float a = -0.9f; a <= 0.9f; a += 0.06f)
            for (float b = -0.9f; b <= 0.9f; b += 0.06f, ++all) {
                const glm::vec4 c = colorAt(at + u * a + v * b);
                red += c.r > 2.0f * c.g;
            }
        return float(red) / float(all);
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_probe = &colorProbe();
        auto grey = r.createStandardMaterial();
        grey->setBaseColor({0.5f, 0.5f, 0.5f, 1.0f}).setRoughness(0.9f);
        auto red = r.createStandardMaterial(ve::StandardMaterial::Mode::Ground);
        red->setBaseColor({0.8f, 0.02f, 0.02f, 1.0f}).setRoughness(0.9f);
        auto place = [&](const char* name, std::shared_ptr<ve::Mesh> mesh, std::shared_ptr<ve::Material> mat, const glm::vec3& at, const glm::quat& turn) {
            ve::GameObject& o = ctx.spawn(name);
            o.addComponent<ve::MeshRenderer>(std::move(mesh), std::move(mat));
            o.transform().setPosition(kAt + at);
            o.transform().setRotation(turn);
        };
        const glm::quat none(1, 0, 0, 0), up = glm::angleAxis(glm::radians(-90.0f), glm::vec3(1, 0, 0));
        place("Floor", ve::Mesh::create(r, ve::primitives::plane(37.0f, 37.0f)), grey, {0.0f, 0.0f, 0.0f}, none);
        place("Wall", ve::Mesh::create(r, ve::primitives::plane(13.0f, 7.0f)), grey, {0.0f, 0.0f, 3.0f}, up);
        place("Floor decal", ve::Mesh::create(r, ve::primitives::plane(3.0f, 2.0f)), red, {0.0f, 0.0f, -1.0f}, glm::angleAxis(0.3f, glm::vec3(0, 1, 0)));
        place("Wall decal", ve::Mesh::create(r, ve::primitives::plane(2.0f, 1.0f)), red, {0.0f, 2.2f, 3.0f}, up);
        ctx.root().scene().forEach<ve::Camera>([&](ve::Camera& c) { m_fov = c.fovDegrees; });
        ctx.lookAt(kAt + kEye, kAt + kLook);
    }
    void update(Context& ctx, float) override
    {
        if (settling(ctx, 15)) return;
        if (!m_armed) {
            m_probe->arm();
            ctx.screenshot("mesh_decal");
            m_armed = true;
            return;
        }
        if (!m_probe->ready()) return;
        const glm::quat turn = glm::angleAxis(0.3f, glm::vec3(0, 1, 0));
        const float floor = covered({0.0f, 0.0f, -1.0f}, turn * glm::vec3(1.5f, 0, 0), turn * glm::vec3(0, 0, 1.0f));
        const float wall = covered({0.0f, 2.2f, 3.0f}, {1.0f, 0, 0}, {0, 0.5f, 0});
        ctx.check("it covers the floor it lies in, whole", floor > 0.995f, fmt(floor * 100.0f) + " %");
        ctx.check("and the wall", wall > 0.995f, fmt(wall * 100.0f) + " %");
        const glm::vec4 beside = colorAt({2.6f, 0.0f, -1.0f});
        ctx.check("the floor beside it is its own", beside.r < 1.5f * beside.g, fmt(beside.r, 3) + " " + fmt(beside.g, 3));
        ctx.pass();
    }
    bool m_armed = false;
};
TB_TEST(MeshDecal, "render.mesh_decal", "A mesh with a Ground material is a decal: it may lie exactly in the surface it is on, without flicker");

/// A savanna with posts and grass, a desert in it, and what sub-biomes make of them: a clearing with its own
/// ground texture where only stones grow, and a salt pan that lies all over the desert by itself.
class SubBiomes : public Test {
    TextureProbe* m_probe = nullptr;
    ve::Terrain* m_terrain = nullptr;
    std::filesystem::path m_file = std::filesystem::temp_directory_path() / "testbed_sub_biome.tga";
    float m_fov = 65.0f;
    int m_step = 0, m_frames = 0;
    static constexpr float kGround = 10.0f;
    static constexpr glm::vec2 kSavanna{0.0f, 0.0f}, kClearing{-40.0f, 0.0f}, kDesert{40.0f, 0.0f};
    static constexpr glm::vec3 kEye{0.0f, kGround + 70.0f, 30.0f}, kLook{0.0f, kGround, 0.0f};

    glm::vec3 colorAt(glm::vec2 p) const
    {
        const float w = float(m_probe->width()), h = float(m_probe->height());
        const glm::vec4 clip = glm::perspective(glm::radians(m_fov), w / h, 0.1f, 500.0f) * glm::lookAt(kEye, kLook, glm::vec3(0, 1, 0)) * glm::vec4(p.x, kGround, p.y, 1.0f);
        return glm::vec3(rgba16f(*m_probe, uint32_t((clip.x / clip.w * 0.5f + 0.5f) * w), uint32_t((0.5f - 0.5f * clip.y / clip.w) * h)));
    }
    void files()
    {
        using ve::Json;
        ve::MeshLibrary::add("testbed sub-biome post", [](ve::Renderer& r) {
            ve::InstanceLod lod;
            lod.mesh = ve::Mesh::create(r, ve::primitives::cube({0.1f, 0.3f, 0.1f}));
            lod.materials = {r.createStandardMaterial()};
            ve::FoliageMeshes m;
            m.variants = {{lod}};
            return m;
        });
        for (const char* n : {"testbed/SbPosts.foliage", "testbed/SbStones.foliage"}) ve::DataAssets::set(n, {{"library", "testbed sub-biome post"}, {"spacing", 4.0f}});
        ve::DataAssets::set("testbed/SbLawn.grass", {{"spacing", 1.5f}, {"minHeight", 0.02f}, {"maxHeight", 0.03f}, {"heightFrequency", 0.0f}});
        const auto plants = [](const char* type) { return Json::array({{{"type", type}, {"density", 1.0f}}}); };
        const Json green = {0.05f, 0.5f, 0.05f}, blue = {0.05f, 0.05f, 0.6f};
        ve::DataAssets::set("testbed/SbSavanna.biome", {{"name", "Savanna"}, {"color", green}, {"foliage", plants("testbed/SbPosts.foliage")}, {"grass", plants("testbed/SbLawn.grass")}});
        ve::DataAssets::set("testbed/SbDesert.biome", {{"name", "Desert"}, {"color", green}, {"foliage", plants("testbed/SbPosts.foliage")}});
        // (A 2 x 2 TGA, orange: 18 bytes of header, then BGR.)
        std::vector<uint8_t> tga{0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 24, 0};
        for (int i = 0; i < 4; ++i) tga.insert(tga.end(), {20, 110, 230});
        std::ofstream(m_file, std::ios::binary).write(reinterpret_cast<const char*>(tga.data()), std::streamsize(tga.size()));
        ve::DataAssets::set("testbed/SbClearing.subbiome",
                            {{"name", "Clearing"}, {"ownGround", true}, {"color", green}, {"material", {{"albedo", m_file.generic_string()}, {"biomeColor", 0.0f}}},
                             {"foliage", Json::array({{{"type", "*"}, {"times", 0.0f}}, {{"type", "testbed/SbStones.foliage"}, {"density", 1.0f}}})},
                             {"grass", Json::array({{{"type", "*"}, {"times", 0.0f}}})}});
        ve::DataAssets::set("testbed/SbPan.subbiome", {{"name", "Salt pan"}, {"parent", "Desert"}, {"coverage", 1.0f}, {"coverageFrequency", 0.0f}, {"ownGround", true}, {"color", blue},
                                                       {"foliage", Json::array({{{"type", "testbed/SbPosts.foliage"}, {"times", 0.25f}}})}});
    }
    void setup(Context& ctx) override
    {
        m_probe = &colorProbe();
        files();
        auto& stamp = ctx.spawn("Desert").addComponent<ve::TerrainStamp>();
        stamp.transform().setPosition({kDesert.x, kGround, kDesert.y});
        stamp.biome = "Desert";
        stamp.biomeRadius = 20.0f;
        stamp.biomeFalloff = 1.0f;
        auto& mask = ctx.spawn("Clearing").addComponent<ve::TerrainMask>();
        mask.transform().setPosition({kClearing.x, kGround, kClearing.y});
        mask.subBiome = "Clearing";
        mask.radius = 15.0f;
        mask.falloff = 1.0f;
        m_terrain = &ctx.spawn<ve::Terrain>();
        m_terrain->size = 256.0f;
        m_terrain->baseHeight = kGround;
        m_terrain->noiseAmplitude = 0.0f;
        m_terrain->waves = glm::vec3(0.0f);
        m_terrain->borderHeight = m_terrain->borderNoise = 0.0f;
        m_terrain->foliageMargin = 5.0f;
        m_terrain->foliageFocus.clear();
        m_terrain->biomes = {ve::loadBiomeAsset("testbed/SbSavanna.biome"), ve::loadBiomeAsset("testbed/SbDesert.biome")};
        m_terrain->subBiomes = {ve::loadSubBiomeAsset("testbed/SbClearing.subbiome"), ve::loadSubBiomeAsset("testbed/SbPan.subbiome")};
        ctx.root().scene().forEach<ve::Camera>([&](ve::Camera& c) { m_fov = c.fovDegrees; });
        ctx.lookAt(kEye, kLook);
    }
    float timeout() const override { return 60.0f; } // (the first run may compile the shaders)
    void rules(Context& ctx)
    {
        using What = ve::Terrain::Spread;
        const auto d = m_terrain->data();
        const auto at = [&](What what, const char* name, glm::vec2 p) {
            const auto f = m_terrain->spread(what, name);
            return f ? f(p) : -1.0f;
        };
        const auto row = [&](What what, const char* name) { return glm::vec3(at(what, name, kSavanna), at(what, name, kClearing), at(what, name, kDesert)); };
        const auto is = [](const glm::vec3& v, const glm::vec3& want) { return glm::all(glm::lessThan(glm::abs(v - want), glm::vec3(0.02f))); };
        const auto check = [&](const char* what, const glm::vec3& got, const glm::vec3& want) { ctx.check(what, is(got, want), fmt(got) + " (savanna, clearing, desert)"); };
        check("the clearing lies where it was laid", row(What::SubBiome, "Clearing"), {0, 1, 0});
        check("the pan lies all over its biome by itself, and nowhere else", row(What::SubBiome, "Salt pan"), {0, 0, 1});
        check("the biome stays what it is", row(What::Biome, "Savanna"), {1, 1, 0});
        check("nothing of the biome's foliage grows in the clearing; a part of it on the pan", row(What::Foliage, "SbPosts"), {1, 0, 0.25f});
        check("what the clearing adds grows there only", row(What::Foliage, "SbStones"), {0, 1, 0});
        check("no grass in it either", row(What::Grass, "SbLawn"), {1, 0, 0});
        ctx.check("nothing of another name", !m_terrain->spread(What::Foliage, "Nothing") && !m_terrain->spread(What::SubBiome, "Nothing"));
        const auto* plants = m_terrain->foliage()->system();
        const auto count = [&](const char* layer, glm::vec2 p) { return plants->query(uint32_t(m_terrain->foliage()->layerIndex(layer)), p, 12.0f).size(); };
        ctx.check("and so they stand", count("SbPosts", kSavanna) > 10 && count("SbPosts", kClearing) == 0 && count("SbStones", kClearing) > 10 && count("SbStones", kSavanna) == 0,
                  std::to_string(count("SbPosts", kSavanna)) + " " + std::to_string(count("SbPosts", kClearing)) + " " + std::to_string(count("SbStones", kClearing)));
        // Files: what is written is what was read, and older ones mean what they meant.
        for (const ve::TerrainSubBiome& s : m_terrain->subBiomes)
            ctx.check("a file is written as it was read: " + s.name, ve::subBiomeToJson(ve::subBiomeFromJson(ve::subBiomeToJson(s))) == ve::subBiomeToJson(s) && s.foliage.size() > 0);
        const ve::TerrainSubBiome old = ve::subBiomeFromJson({{"name", "Old"}, {"foliage", 0.5f}, {"layers", "Rocks:1, Bushes:0.3"}, {"grass", 1.0f}, {"grassHeight", 0.45f}});
        using Amount = ve::SubBiomePlant::Amount;
        std::vector<ve::SubBiomePlant> foliage, grass;
        foliage.push_back({"foliage/Rocks.foliage", Amount::Times, 1.0f, 1.0f});
        foliage.push_back({"foliage/Bushes.foliage", Amount::Times, 0.3f, 1.0f});
        foliage.push_back({"*", Amount::Times, 0.5f, 1.0f});
        grass.push_back({"*", Amount::Times, 1.0f, 0.45f});
        ctx.check("an older file's factors", old.foliage == foliage && old.grass == grass && !old.ownGround && old.coverage == 0.0f);
    }
    void update(Context& ctx, float) override
    {
        if (settling(ctx, 20) || !m_terrain->foliage() || !m_terrain->foliage()->system() || m_terrain->loadProgress() < 1.0f) return;
        if (m_step == 0) {
            if (++m_frames < 20) return;
            rules(ctx);
            m_probe->arm();
            ctx.screenshot("sub_biomes");
            m_step = 1;
            return;
        }
        if (m_step == 2 && ++m_frames < 10) return;
        if (m_step == 2) {
            m_probe->arm();
            ctx.screenshot("sub_biomes_overlay");
            m_step = 3;
            return;
        }
        if (!m_probe->ready()) return;
        // (Between the posts: each place at several points.)
        const auto mean = [&](glm::vec2 p) {
            glm::vec3 sum(0.0f);
            for (int i = 0; i < 25; ++i) sum += colorAt(p + glm::vec2(float(i % 5) - 2.0f, float(i / 5) - 2.0f) * 1.7f);
            return sum / 25.0f;
        };
        const glm::vec3 savanna = mean(kSavanna), clearing = mean(kClearing), desert = mean(kDesert);
        const std::string seen = fmt(savanna) + ", " + fmt(clearing) + ", " + fmt(desert);
        if (m_step == 1) {
            ctx.check("the savanna's ground is green", savanna.g > 1.5f * savanna.r, seen);
            ctx.check("the clearing's has its own texture", clearing.r > 1.5f * clearing.g, seen);
            ctx.check("the pan's its own colour", desert.b > 1.5f * desert.g, seen);
            // A picture over the left half of the ground, half see-through, its first row at the lowest z.
            const std::vector<uint8_t> white(4 * 4, 255);
            m_terrain->setOverlay(ve::Texture::create2D(ve::GameObject::renderer(), 2, 2, VK_FORMAT_R8G8B8A8_SRGB, white.data(), white.size(), false, ve::SamplerType::LinearClamp, "Testbed overlay"),
                                  {-60.0f, -20.0f, -20.0f, 20.0f});
            m_frames = 0;
            m_step = 2;
            return;
        }
        ctx.check("a picture over the ground covers its area only", clearing.b > 0.7f * clearing.r && savanna.g > 1.5f * savanna.r, seen);
        ctx.pass();
    }

public:
    ~SubBiomes() override
    {
        std::error_code ec;
        std::filesystem::remove(m_file, ec);
    }
};
TB_TEST(SubBiomes, "world.sub_biomes", "Sub-biomes: a clearing that replaces what grows and has its own ground texture, one that lies all over its biome by itself, older files; a picture over the ground");

/// The impostor cache: a first bake is compressed in the background, written
/// to <cook cache>/generated/impostors/ and swapped into the live impostor;
/// the next request loads the file (no bake). Synchronous cooking writes it at
/// once; another colour or resolution is another file.
class ImpostorCache : public Test {
    ve::AssetManager::CookOptions m_before;
    std::filesystem::path m_dir, m_file;
    std::shared_ptr<ve::Mesh> m_mesh;
    ve::MeshData m_data;
    std::shared_ptr<ve::Material> m_material;
    ve::ImpostorSettings m_settings;
    std::shared_ptr<ve::Impostor> m_first, m_second;
    std::vector<ve::InstanceLod> m_chain;
    uint32_t m_bakes = 0;
    int m_phase = 0;
    int m_waitFrom = 0;
    static bool bc7(const ve::Impostor& imp)
    {
        return imp.albedoAtlas()->image().format == VK_FORMAT_BC7_SRGB_BLOCK && imp.normalAtlas()->image().format == VK_FORMAT_BC7_UNORM_BLOCK;
    }
    bool chainCompressed() const
    {
        const auto& atlas = m_chain.back().materials.front()->texture(0);
        return atlas && atlas->image().format == VK_FORMAT_BC7_SRGB_BLOCK;
    }
    // A `.model` file's atlas size counts without `"impostor": true` too (foliage that bakes at load).
    void checkModelSettings(Context& ctx)
    {
        ve::AssetManager& assets = ve::GameObject::engine().assets();
        const std::filesystem::path source = assets.resolve("models/villager.gltf"), dir = m_dir / "model";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        for (const auto& f : std::filesystem::directory_iterator(source.parent_path(), ec))
            if (f.path().stem() == source.stem()) std::filesystem::copy_file(f.path(), dir / f.path().filename(), std::filesystem::copy_options::overwrite_existing, ec);
        std::ofstream(dir / "villager.gltf.model") << R"({"impostorFrames": 6, "impostorResolution": 32})";
        const ve::LodModel model = ve::loadLodModel(assets, (dir / "villager.gltf").string());
        ctx.check("a .model file sets the atlas size of impostors baked at load",
                  !model.variants.empty() && model.variants.front().settings.impostorFrames == 6 &&
                      model.variants.front().settings.impostorResolution == 32);
    }
    std::shared_ptr<ve::Material> material(const glm::vec3& colour) const
    {
        auto m = ve::GameObject::renderer().createStandardMaterial();
        m->setBaseColor(glm::vec4(colour, 1.0f)).setRoughness(0.7f);
        return m;
    }
    void show(const char* name, const ve::Impostor& imp, float x)
    {
        ve::GameObject& o = m_ctx->spawn(name);
        o.addComponent<ve::MeshRenderer>(imp.mesh(), imp.material());
        o.transform().setPosition({x, 1.5f, 0.0f});
    }
    Context* m_ctx = nullptr;

public:
    float timeout() const override { return 60.0f; }
    void setup(Context& ctx) override
    {
        m_ctx = &ctx;
        ve::Renderer& r = ve::GameObject::renderer();
        ve::AssetManager& assets = ve::GameObject::engine().assets();
        m_before = assets.cooking();
        m_dir = std::filesystem::temp_directory_path() / "ve-testbed-impostor-cache";
        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
        assets.setCooking({.cacheDir = m_dir, .useCooked = true, .cookOnDemand = true, .synchronous = false});
        // A small tree: trunk and crown.
        m_data = ve::primitives::cube({0.3f, 1.6f, 0.3f});
        ve::MeshData crown = ve::primitives::sphere(0.9f, 12, 8);
        const uint32_t base = uint32_t(m_data.vertices.size());
        for (ve::Vertex v : crown.vertices) {
            v.position += glm::vec3(0.0f, 1.3f, 0.0f);
            m_data.vertices.push_back(v);
        }
        for (uint32_t i : crown.indices) m_data.indices.push_back(base + i);
        m_mesh = ve::Mesh::create(r, m_data);
        m_material = material({0.3f, 0.5f, 0.2f});
        m_settings.frames = 8;
        m_settings.frameResolution = 64;
        m_file = ve::impostorCachePath(m_data, {}, {m_material}, m_settings);
        ctx.check("the cache file is under generated/impostors/",
                  m_file.parent_path() == m_dir / "generated" / "impostors" && m_file.extension() == ".veimpostor", m_file.string());
        ve::ImpostorSettings sharper = m_settings;
        sharper.frameResolution = 32;
        ctx.check("another colour or resolution: another file",
                  ve::impostorCachePath(m_data, {}, {material({0.6f, 0.5f, 0.2f})}, m_settings) != m_file &&
                      ve::impostorCachePath(m_data, {}, {m_material}, sharper) != m_file &&
                      ve::impostorCachePath(m_data, {}, {material({0.3f, 0.5f, 0.2f})}, m_settings) == m_file);
        m_bakes = ve::Impostor::bakeCount();
        m_first = ve::bakeImpostorCached(r, *m_mesh, m_data, {}, {m_material}, m_settings);
        ctx.check("not in the cache yet: baked, uncompressed for now", m_first && ve::Impostor::bakeCount() == m_bakes + 1 && !bc7(*m_first));
        show("Impostor (baked)", *m_first, -1.6f);
        checkModelSettings(ctx);
        // A LOD chain, which is all that foliage keeps of its impostors.
        ve::LodChainDesc chain;
        chain.levels.push_back({m_data, {}, {material({0.2f, 0.4f, 0.5f})}});
        chain.impostor = true;
        chain.impostorSettings = m_settings;
        m_chain = ve::buildLodChain(r, std::move(chain));
        ctx.check("a LOD chain ends with the impostor", m_chain.size() == 2 && !chainCompressed());
        ctx.lookAt({0.0f, 1.5f, -6.0f}, glm::vec3(0.0f, 1.5f, 0.0f));
    }
    ~ImpostorCache() override
    {
        ve::GameObject::engine().assets().setCooking(m_before);
        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
    }
    void update(Context& ctx, float) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        switch (m_phase) {
        case 0: {
            // Compressed in the background (BC7 at 512 x 512 takes a moment on the CPU).
            std::error_code ec;
            if (!std::filesystem::exists(m_file, ec) || !bc7(*m_first) || !chainCompressed()) return;
            ctx.check("written to the cache and swapped into the live impostor, and into the LOD chain's", true);
            const uint32_t hits = ve::impostorCacheHits();
            m_bakes = ve::Impostor::bakeCount();
            m_second = ve::bakeImpostorCached(r, *m_mesh, m_data, {}, {m_material}, m_settings);
            ctx.check("the second request loads the cache file: no bake",
                      m_second && ve::Impostor::bakeCount() == m_bakes && ve::impostorCacheHits() == hits + 1 && bc7(*m_second));
            ctx.check("same framing and outline as the bake",
                      m_second && m_second->outline() == m_first->outline() && m_second->framing().radius == m_first->framing().radius &&
                          m_second->framing().frames == m_settings.frames &&
                          m_second->albedoAtlas()->width() == m_settings.frames * m_settings.frameResolution);
            if (m_second) show("Impostor (from the cache)", *m_second, 1.6f);
            // Synchronous cooking (VE_COOK=sync, vecook --world): written before the call returns.
            ve::AssetManager& assets = ve::GameObject::engine().assets();
            assets.setCooking({.cacheDir = m_dir, .useCooked = true, .cookOnDemand = true, .synchronous = true});
            auto other = material({0.6f, 0.45f, 0.2f});
            auto sync = ve::bakeImpostorCached(r, *m_mesh, m_data, {}, {other}, m_settings);
            ctx.check("synchronous cooking: written and compressed at once",
                      sync && bc7(*sync) && std::filesystem::exists(ve::impostorCachePath(m_data, {}, {other}, m_settings), ec));
            m_waitFrom = ctx.frame();
            m_phase = 1;
            return;
        }
        case 1:
            if (ctx.frame() < m_waitFrom + 5) return;
            ctx.screenshot("cached");
            ctx.pass();
            return;
        }
    }
};
TB_TEST(ImpostorCache, "render.impostor_cache",
        "Impostor bakes are compressed into the impostor cache in the background and loaded from it next time (no bake)");

/// DLSS, FSR and XeSS in turn at Performance (half size per axis): where one
/// can't run (no SDK compiled in, no runtime library, unsupported GPU) it says
/// why and temporal AA upscales at the same render size; where it runs, it
/// writes the output. Either way the scene reaches the output image.
class VendorUpscalerFallback : public Test {
    ve::RendererSettings m_before;
    TextureProbe* m_probe = nullptr;
    int m_index = 0, m_startFrame = 0;
    bool m_armed = false;
    static constexpr ve::Upscaler kUpscalers[] = {ve::Upscaler::Dlss, ve::Upscaler::Fsr, ve::Upscaler::Xess};

    void start(Context& ctx)
    {
        ve::RendererSettings& s = ve::GameObject::renderer().settings();
        s.upscaler = kUpscalers[m_index];
        s.upscaleQuality = ve::UpscaleQuality::Performance;
        m_startFrame = ctx.frame();
        m_armed = false;
    }
    void setup(Context& ctx) override
    {
        m_before = ve::GameObject::renderer().settings();
        m_probe = &probe("Testbed post colour probe", ve::RenderStage::PostProcess, 1000,
                         [](ve::Renderer& r, ve::RenderGraph&) { return r.postColor(); }, 8);
        ve::Renderer& r = ve::GameObject::renderer();
        auto mat = r.createStandardMaterial();
        mat->setBaseColor({0.8f, 0.2f, 0.1f, 1.0f});
        ve::GameObject& box = ctx.spawn("Box");
        box.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube({2.0f, 2.0f, 2.0f})), mat);
        box.transform().setPosition({0.0f, 1.0f, 0.0f});
        ctx.lookAt({0.0f, 3.0f, 7.0f}, {0.0f, 1.0f, 0.0f});
        start(ctx);
    }
    ~VendorUpscalerFallback() override { ve::GameObject::renderer().settings() = m_before; }
    void update(Context& ctx, float) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        if (!m_armed) {
            if (ctx.frame() < m_startFrame + 6) return;
            m_probe->arm();
            m_armed = true;
            return;
        }
        if (!m_probe->ready()) return;
        ve::VendorUpscaler* vendor = r.vendorUpscaler(kUpscalers[m_index]);
        const std::string name = vendor ? vendor->name() : "?";
        const VkExtent2D in = r.renderExtent(), out = r.outputExtent();
        const bool runs = r.activeVendorUpscaler() == vendor && vendor && vendor->available();
        const bool fellBack = r.activeUpscaler() == ve::Renderer::ActiveUpscaler::Temporal && vendor && !vendor->available();
        ctx.check(name + ": runs, or says why not and temporal AA upscales instead", runs || fellBack,
                  std::string(runs ? "running" : fellBack ? "fell back" : "NEITHER") + " - " + (vendor ? vendor->status() : "no wrapper"));
        if (fellBack) {
            const bool half = std::abs(int(in.width) - int(out.width / 2)) <= 1 && std::abs(int(in.height) - int(out.height / 2)) <= 1;
            ctx.check(name + ": the fallback renders at the mode's size (Performance: half)", half,
                      std::to_string(in.width) + "x" + std::to_string(in.height) + " -> " + std::to_string(out.width) + "x" +
                          std::to_string(out.height));
        }
        // The box (red) reaches the output-sized image.
        int red = 0;
        for (uint32_t y = 0; y < m_probe->height(); y += 2)
            for (uint32_t x = 0; x < m_probe->width(); x += 2) {
                const glm::vec4 c = rgba16f(*m_probe, x, y);
                red += c.r > 0.05f && c.r > 2.0f * c.g;
            }
        ctx.check(name + ": the upscaled image shows the scene", m_probe->width() == out.width && red > 50,
                  std::to_string(red) + " red samples in " + std::to_string(m_probe->width()) + "x" + std::to_string(m_probe->height()));
        if (++m_index == int(std::size(kUpscalers))) {
            ctx.pass();
            return;
        }
        start(ctx);
    }
};
TB_TEST(VendorUpscalerFallback, "render.vendor_upscaler_fallback",
        "DLSS, FSR and XeSS run, or say why not and temporal AA upscales at their render size instead");

/// Upscaler::Auto takes an upscaler that runs here (never "Auto" itself), at
/// the size its quality mode says, and DLSS and FSR sample textures sharper by
/// RendererSettings::upscaleTextureBias on top of what the smaller size asks for.
class UpscalerAuto : public Test {
    ve::RendererSettings m_before;
    int m_frame = 0;

    void setup(Context& ctx) override
    {
        ve::RendererSettings& s = ve::GameObject::renderer().settings();
        m_before = s;
        s.upscaler = ve::Upscaler::Auto;
        s.upscaleQuality = ve::UpscaleQuality::Performance;
        s.renderScale = 1.0f; // (Temporal's own: Auto must not use it)
        s.upscaleTextureBias = -0.75f;
        ctx.lookAt({0.0f, 3.0f, 7.0f}, {0.0f, 1.0f, 0.0f});
    }
    ~UpscalerAuto() override { ve::GameObject::renderer().settings() = m_before; }
    void update(Context& ctx, float) override
    {
        if (++m_frame < 6) return;
        ve::Renderer& r = ve::GameObject::renderer();
        const ve::Upscaler chosen = r.chosenUpscaler();
        const ve::VendorUpscaler* vendor = r.vendorUpscaler(chosen);
        ctx.check("it stands for an upscaler that runs here", chosen == ve::Upscaler::Temporal || (vendor && vendor->available() && r.activeVendorUpscaler() == vendor),
                  vendor ? vendor->name() : "temporal AA");
        if (chosen == ve::Upscaler::Temporal)
            ctx.check("temporal only where none of the others runs", !r.vendorUpscaler(ve::Upscaler::Fsr)->available() && !r.vendorUpscaler(ve::Upscaler::Xess)->available() &&
                                                                         !r.dlss().available());
        const float ratio = float(r.renderExtent().width) / float(r.outputExtent().width);
        ctx.check("it renders at the quality mode's size (Performance: half)", std::abs(ratio - 0.5f) < 0.02f, fmt(ratio, 3));
        const float bias = r.frameData().globals.jitter.z;
        const float expected = std::log2(ratio) - (chosen == ve::Upscaler::Dlss || chosen == ve::Upscaler::Fsr ? 0.75f : 0.0f);
        ctx.check("textures are sampled as sharp as it asks for", std::abs(bias - expected) < 0.01f, fmt(bias, 2) + " mips, expected " + fmt(expected, 2));
        ctx.pass();
    }
};
TB_TEST(UpscalerAuto, "render.upscaler_auto", "Upscaler::Auto takes the best upscaler this computer runs, at the quality mode's size and with its texture bias");

/// DLSS Frame Generation: a glowing box moves across a still view; the frame
/// made up between two rendered ones must show it halfway between where they
/// do. Where the GPU can't, the setting does nothing. (Headless: the images are made but not shown.)
class FrameGeneration : public Test {
    /// Copies the frame and what was generated before it, for two frames in a row.
    class Reader : public ve::RenderPass {
    public:
        Reader() : RenderPass("Testbed frame generation reader", ve::RenderStage::Overlay, 1 << 21) {}
        ~Reader() override
        {
            for (ve::Buffer& b : buffers) renderer().device().destroyBuffer(b);
        }
        void declare(ve::PassBuilder& b) override
        {
            if (renderer().frameImages()) b.use(renderer().displayTarget(), ve::Access::TransferSrc);
        }
        void execute(ve::RenderContext& ctx) override
        {
            const auto* images = renderer().frameImages();
            if (!images || left == 0) return;
            const auto copy = [&](const ve::Image& image, ve::Buffer& to) {
                width = image.extent.width, height = image.extent.height;
                if (!to.handle)
                    to = renderer().device().createBuffer(VkDeviceSize(width) * height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, ve::MemoryUsage::GpuToCpu, "testbed frame");
                VkBufferImageCopy region{};
                region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                region.imageExtent = image.extent;
                vkCmdCopyImageToBuffer(ctx.cmd, image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.handle, 1, &region);
            };
            hdr = images->rendered.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32;
            bgr = images->rendered.format == VK_FORMAT_B8G8R8A8_SRGB || images->rendered.format == VK_FORMAT_B8G8R8A8_UNORM;
            if (left == 2) copy(images->rendered, buffers[0]);
            if (left == 1) {
                copy(images->generated[0], buffers[1]);
                copy(images->rendered, buffers[2]);
                last = ctx.frame->frameNumber;
            }
            --left;
        }
        /// Mean x (pixels) of the green box in the image of buffer `i`, and how many pixels it has.
        std::pair<float, int> box(int i) const
        {
            const auto* px = static_cast<const uint8_t*>(buffers[i].mapped);
            double sum = 0.0;
            int n = 0;
            for (uint32_t y = 0; y < height; ++y)
                for (uint32_t x = 0; x < width; ++x) {
                    const uint8_t* p = px + (size_t(y) * width + x) * 4;
                    if (hdr) {
                        const glm::vec3 light = hdr10Light(p);
                        if (light.g > 80.0f && light.r < 0.3f * light.g && light.b < 0.3f * light.g) sum += x, ++n;
                    } else if (p[1] > 150 && p[0] < 110 && p[2] < 110) sum += x, ++n;
                }
            return {n ? float(sum / n) : -1.0f, n};
        }
        ve::Buffer buffers[3];
        uint32_t width = 0, height = 0;
        uint64_t last = 0;
        int left = 0;
        bool bgr = false, hdr = false;
    };
    ve::RendererSettings m_before;
    Reader* m_reader = nullptr;
    ve::GameObject* m_box = nullptr;
    int m_frame = 0, m_off = 0;
    uint64_t m_shown = 0, m_rendered = 0; ///< presented and rendered frames when it had settled

protected:
    bool m_hdr = false; ///< (render.frame_generation_hdr)

private:
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_before = r.settings();
        r.settings().frameGeneration = 1;
        r.settings().hdrOutput = m_hdr;
        m_reader = &r.graph().addPass<Reader>();
        auto mat = r.createStandardMaterial();
        mat->setBaseColor({0.0f, 0.3f, 0.0f, 1.0f}).setEmissive({0.0f, 1.0f, 0.0f}, 1.5f);
        m_box = &ctx.spawn("Box");
        m_box->addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube({1.2f, 1.2f, 1.2f})), mat);
        ctx.lookAt({0.0f, 2.0f, 9.0f}, {0.0f, 1.5f, 0.0f});
    }
public:
    ~FrameGeneration() override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        r.settings() = m_before;
        if (m_reader) r.graph().removePass(*m_reader);
    }

private:
    void update(Context& ctx, float) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        // (Back and forth is no use: DLSS needs steady motion. It crosses the view in 60 frames, again and again until the shaders are there.)
        m_box->transform().setPosition({-3.5f + 0.12f * float(m_frame % 60), 1.5f, 0.0f});
        if (m_frame % 60 == 0 && r.compileStatus().busy()) return;
        ++m_frame;
        if (m_frame == 4 && r.generatedFrames() == 0) {
            ctx.check("without a GPU for it the setting does nothing", r.dlss().maxGeneratedFrames() == 0 && !r.frameImages(), r.dlss().frameGenerationStatus());
            ctx.pass();
            return;
        }
        if (m_off > 0) { // switched off again: frames go straight to the window
            if (m_frame < m_off + 4) return;
            ctx.check("switched off, it stops", r.generatedFrames() == 0 && !r.frameImages());
            ctx.pass();
            return;
        }
        if (m_frame == 5) r.onResize(); // (a new swapchain while it runs)
        if (m_frame == 10) m_shown = r.presentedFrames(), m_rendered = r.frameNumber();
        if (m_frame == 30) m_reader->left = 2;
        if (m_frame < 30 || m_reader->left > 0 || r.frameNumber() <= m_reader->last + ve::Device::kFramesInFlight) return;
        const auto before = m_reader->box(0), between = m_reader->box(1), after = m_reader->box(2);
        if (r.settings().headless) ctx.check(m_hdr ? "the frames are HDR10" : "the frames are SDR", m_reader->hdr == m_hdr);
        ctx.check("the box moved between the rendered frames", before.second > 100 && after.first > before.first + 3.0f,
                  fmt(before.first, 1) + " -> " + fmt(after.first, 1) + " px");
        const float at = (between.first - before.first) / std::max(after.first - before.first, 0.01f);
        ctx.check("the frame made up between them shows it halfway", std::abs(at - 0.5f) < 0.15f && std::abs(between.second - after.second) < after.second / 4,
                  fmt(at * 100.0f, 0) + " % of the way, " + std::to_string(between.second) + " px of " + std::to_string(after.second));
        if (!r.settings().headless) { // (VE_HEADLESS=0: on screen)
            const uint64_t shown = r.presentedFrames() - m_shown, rendered = r.frameNumber() - m_rendered;
            ctx.check("twice as many frames are shown as rendered", shown + 6 >= 2 * rendered && shown <= 2 * rendered + 6,
                      std::to_string(shown) + " shown, " + std::to_string(rendered) + " rendered");
        }
        r.settings().frameGeneration = 0;
        m_off = m_frame;
    }
};
class FrameGenerationHdr : public FrameGeneration {
public:
    FrameGenerationHdr() { m_hdr = true; }
};
TB_TEST(FrameGenerationHdr, "render.frame_generation_hdr", "DLSS Frame Generation between two frames of an HDR display (HDR10), as render.frame_generation");
TB_TEST(FrameGeneration, "render.frame_generation", "DLSS Frame Generation puts a moving box halfway between two rendered frames, and stays off where it can't run");

/// Ray Reconstruction's guides from the G-buffer, for three materials (red
/// plastic, gold, half-metal grey) and the sky: SceneAlbedo holds each base
/// colour and metallic; the diffuse guide is base × (1 − metallic) at every
/// pixel; the specular guide is the environment BRDF (coloured for the metal,
/// a few percent grey for the plastic); the sky passes through (1 / 0). Then
/// DLSS with Ray Reconstruction asked for, where it can't run: it stays off
/// and the ray-traced effects keep their own accumulation.
class RayReconstructionGuides : public Test {
    ve::RendererSettings m_before;
    TextureProbe *m_albedo = nullptr, *m_diffuse = nullptr, *m_specular = nullptr, *m_normal = nullptr;
    ve::UpscalePass* m_upscale = nullptr;
    int m_frame = 0, m_fallbackFrame = 0;
    bool m_armed = false;
    struct Mat {
        const char* name;
        glm::vec3 base;
        float metallic;
        float roughness;
    };
    static constexpr Mat kMats[] = {{"plastic", {0.8f, 0.1f, 0.1f}, 0.0f, 0.5f},
                                    {"gold", {1.0f, 0.78f, 0.34f}, 1.0f, 0.3f},
                                    {"half-metal", {0.5f, 0.5f, 0.5f}, 0.5f, 0.6f}};
    static float srgbToLinear(uint8_t v)
    {
        const float c = float(v) / 255.0f;
        return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }

public:
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_before = r.settings();
        m_upscale = r.graph().findPass<ve::UpscalePass>();
        m_upscale->buildRayReconstructionGuides = true;
        m_albedo = &probe("Testbed albedo probe", ve::RenderStage::PostProcess, 1000,
                          [](ve::Renderer& rr, ve::RenderGraph&) { return rr.sceneAlbedo(); }, 4);
        m_diffuse = &probe("Testbed RR diffuse probe", ve::RenderStage::PostProcess, 1001,
                           [this](ve::Renderer&, ve::RenderGraph&) { return m_upscale->diffuseAlbedoGuide(); }, 8);
        m_specular = &probe("Testbed RR specular probe", ve::RenderStage::PostProcess, 1002,
                            [this](ve::Renderer&, ve::RenderGraph&) { return m_upscale->specularAlbedoGuide(); }, 8);
        m_normal = &probe("Testbed RR normal probe", ve::RenderStage::PostProcess, 1003,
                          [this](ve::Renderer&, ve::RenderGraph&) { return m_upscale->normalRoughnessGuide(); }, 8);
        for (int i = 0; i < 3; ++i) {
            auto mat = r.createStandardMaterial();
            mat->setBaseColor(glm::vec4(kMats[i].base, 1.0f)).setMetallic(kMats[i].metallic).setRoughness(kMats[i].roughness);
            if (i == 2) mat->setVertexOcclusion(1.0f); // the G-buffer stores its roughness negative; the guide must not
            ve::GameObject& box = ctx.spawn(std::string("Box ") + kMats[i].name);
            box.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube({1.6f, 1.6f, 1.6f})), mat);
            box.transform().setPosition({float(i - 1) * 2.2f, 1.5f, 0.0f});
        }
        // Looking up a little: the boxes against the sky.
        ctx.lookAt({0.0f, 0.8f, 6.0f}, {0.0f, 2.2f, 0.0f});
    }
    ~RayReconstructionGuides() override
    {
        ve::GameObject::renderer().settings() = m_before;
        if (m_upscale) m_upscale->buildRayReconstructionGuides = false;
    }
    void update(Context& ctx, float) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        if (++m_frame < 5) return;
        if (!m_armed) {
            m_albedo->arm();
            m_diffuse->arm();
            m_specular->arm();
            m_normal->arm();
            m_armed = true;
            return;
        }
        if (m_fallbackFrame > 0) {
            if (m_frame < m_fallbackFrame + 4) return;
            // DLSS + Ray Reconstruction where neither runs: it stays off, honestly.
            ve::Dlss& dlss = r.dlss();
            const bool ok = r.rayReconstructionActive() ? dlss.supportsRayReconstruction() && r.rayTracing().active()
                                                        : !dlss.supportsRayReconstruction() || !r.rayTracing().active();
            ctx.check("Ray Reconstruction runs exactly where DLSS has it and ray tracing is on", ok,
                      std::string(r.rayReconstructionActive() ? "running" : "off") + " - " + dlss.status() + "; " +
                          dlss.rayReconstructionStatus() + "; ray tracing " + (r.rayTracing().active() ? "on" : "off"));
            ctx.pass();
            return;
        }
        if (!m_albedo->ready() || !m_diffuse->ready() || !m_specular->ready() || !m_normal->ready()) return;
        const uint32_t w = m_albedo->width(), h = m_albedo->height();
        ctx.check("the guides are render-sized like the G-buffer", m_diffuse->width() == w && m_specular->height() == h,
                  std::to_string(w) + "x" + std::to_string(h) + " vs " + std::to_string(m_diffuse->width()) + "x" +
                      std::to_string(m_diffuse->height()));
        const auto* alb = static_cast<const uint8_t*>(m_albedo->data());
        int counts[3] = {}, sky = 0, skyBad = 0;
        glm::dvec4 sums[3]{};
        glm::dvec3 specSums[3]{};
        float roughErr[3] = {}, normalErr = 0.0f;
        float diffuseErr = 0.0f;
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                const uint8_t* a = alb + (size_t(y) * w + x) * 4;
                const glm::vec4 base{srgbToLinear(a[0]), srgbToLinear(a[1]), srgbToLinear(a[2]), float(a[3]) / 255.0f};
                const glm::vec4 diff = rgba16f(*m_diffuse, x, y), spec = rgba16f(*m_specular, x, y), nrm = rgba16f(*m_normal, x, y);
                if (a[0] == 0 && a[1] == 0 && a[2] == 0 && a[3] == 0) { // nothing drawn: sky
                    ++sky;
                    skyBad += glm::any(glm::greaterThan(glm::abs(glm::vec3(diff) - 0.5f), glm::vec3(0.01f))) || nrm != glm::vec4(0.0f) ||
                              glm::any(glm::greaterThan(glm::vec3(spec), glm::vec3(0.01f)));
                    continue;
                }
                diffuseErr = std::max(diffuseErr, glm::length(glm::vec3(diff) - glm::vec3(base) * (1.0f - base.a)));
                int best = -1;
                for (int i = 0; i < 3; ++i)
                    if (glm::length(glm::vec4(base) - glm::vec4(kMats[i].base, kMats[i].metallic)) < 0.03f) best = i;
                if (best < 0) continue; // the ground
                ++counts[best];
                roughErr[best] = std::max(roughErr[best], std::abs(nrm.a - kMats[best].roughness));
                normalErr = std::max(normalErr, std::abs(glm::length(glm::vec3(nrm)) - 1.0f));
                sums[best] += glm::dvec4(base);
                specSums[best] += glm::dvec3(spec);
            }
        ctx.check("the sky as the integration guide asks (diffuse 0.5, specular and normal 0)", sky > 100 && skyBad == 0,
                  std::to_string(sky) + " sky pixels, " + std::to_string(skyBad) + " wrong");
        ctx.check("diffuse guide = base colour x (1 - metallic) everywhere", diffuseErr < 0.01f, "max error " + fmt(diffuseErr, 4));
        ctx.check("the normal guide holds unit normals", normalErr < 0.02f, "off by up to " + fmt(normalErr, 4));
        for (int i = 0; i < 3; ++i) {
            const Mat& m = kMats[i];
            ctx.check(std::string(m.name) + ": the normal guide holds its roughness", roughErr[i] < 0.01f, "off by up to " + fmt(roughErr[i], 4));
            if (counts[i] < 50) {
                ctx.check(std::string(m.name) + ": found in SceneAlbedo", false, std::to_string(counts[i]) + " pixels");
                continue;
            }
            const glm::vec4 mean = glm::vec4(sums[i] / double(counts[i]));
            const glm::vec3 spec = glm::vec3(specSums[i] / double(counts[i]));
            ctx.check(std::string(m.name) + ": SceneAlbedo holds its base colour and metallic",
                      glm::length(mean - glm::vec4(m.base, m.metallic)) < 0.01f,
                      std::to_string(counts[i]) + " px, mean (" + fmt(mean.r, 3) + ", " + fmt(mean.g, 3) + ", " +
                          fmt(mean.b, 3) + ", m " + fmt(mean.a, 3) + ")");
            // F0 * A + B with A + B <= 1 and B small: between 0.5 F0 and F0 + 0.1.
            const glm::vec3 f0 = glm::mix(glm::vec3(0.04f), m.base, m.metallic);
            const bool inRange = glm::all(glm::greaterThan(spec, 0.5f * f0)) && glm::all(glm::lessThan(spec, f0 + 0.1f));
            const bool tinted = m.metallic == 1.0f ? spec.r > spec.b * 1.5f : std::abs(spec.r - spec.b) < 0.02f;
            ctx.check(std::string(m.name) + ": specular guide is its environment BRDF", inRange && tinted,
                      "(" + fmt(spec.r, 3) + ", " + fmt(spec.g, 3) + ", " + fmt(spec.b, 3) + "), F0 (" + fmt(f0.r, 3) + ", " +
                          fmt(f0.g, 3) + ", " + fmt(f0.b, 3) + ")");
        }

        r.settings().upscaler = ve::Upscaler::Dlss;
        r.settings().dlssRayReconstruction = true;
        m_fallbackFrame = m_frame;
    }
};
TB_TEST(RayReconstructionGuides, "render.ray_reconstruction_guides",
        "DLSS Ray Reconstruction's albedo G-buffer and diffuse / specular guides; it stays off where it can't run");

/// A pass that is removed leaves its textures' names free for the next one: photo mode's depth of field, and the passes
/// of game code that is loaded again. Each round draws a few frames with them.
class PassAddedAgain : public Test {
    /// Makes one texture in setup() and one in its first frame.
    class Maker : public ve::RenderPass {
    public:
        Maker() : RenderPass("Testbed maker", ve::RenderStage::PostProcess, 900) {}
        void setup(ve::RenderGraph& g) override { early = g.createTexture("TestbedEarly", {.scale = 0.25f}); }
        void prepare(ve::FrameData&) override
        {
            if (late == ve::kNoTexture) late = graph().createTexture("TestbedLate", {.width = 64, .height = 64});
        }
        void declare(ve::PassBuilder& b) override
        {
            b.use(early, ve::Access::ColorAttachment);
            b.use(late, ve::Access::ColorAttachment);
        }
        void execute(ve::RenderContext& ctx) override
        {
            for (ve::TextureId t : {early, late}) {
                ctx.beginRendering({{t, true}});
                ctx.endRendering();
            }
        }
        ve::TextureId early = ve::kNoTexture, late = ve::kNoTexture;
    };
    static constexpr int kFrames = 4, kRounds = 3;
    int m_frame = 0;
    ve::TextureId m_early = ve::kNoTexture, m_late = ve::kNoTexture, m_module = ve::kNoTexture;
    std::vector<const ve::RenderPass*> m_added;

    template <class T>
    void add(ve::RenderGraph& g)
    {
        if (!g.findPass<T>()) m_added.push_back(&g.addPass<T>());
    }
    static bool taken(ve::RenderGraph& g, const char* name)
    {
        try {
            g.createTexture(name, {.width = 8, .height = 8});
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    }
    void setup(Context&) override {}
    void update(Context& ctx, float) override
    {
        ve::RenderGraph& g = ve::GameObject::renderer().graph();
        const int round = m_frame / kFrames, step = m_frame % kFrames;
        ++m_frame;
        if (step == 0 && round < kRounds) {
            g.setModuleStarting(true); // (what game code does outside its passes)
            const ve::TextureId module = g.createTexture("TestbedModule", {.width = 16, .height = 16});
            g.setModuleStarting(false);
            ctx.check("a module's own texture, start " + std::to_string(round + 1), round == 0 || module == m_module);
            m_module = module;
            add<Maker>(g);
            add<vfx::ScreenSpaceGIPass>(g);
            add<vfx::ScreenSpaceReflectionsPass>(g);
            add<vfx::DepthOfFieldPass>(g);
        } else if (step == kFrames - 1) {
            const auto* maker = g.findPass<Maker>();
            ctx.check("the ids stay, round " + std::to_string(round + 1), round == 0 || (maker->early == m_early && maker->late == m_late));
            m_early = maker->early, m_late = maker->late;
            ctx.check("names in use are still refused", taken(g, "TestbedEarly") && taken(g, "TestbedLate") && taken(g, "TestbedModule") && taken(g, "SceneColor") &&
                                                            taken(g, "Backbuffer"));
            for (const ve::RenderPass* p : std::exchange(m_added, {})) g.removePass(*p);
            if (round + 1 == kRounds) ctx.pass();
        }
    }
};
TB_TEST(PassAddedAgain, "render.pass_added_again", "A render pass can be removed and added again: its textures' names are free for the next one");

/// The traces' ray pattern must bring every pixel new directions each frame: averaged for long enough, a pixel's
/// occlusion settles to its neighbours'. A pattern whose two numbers depend on each other leaves grain for ever.
/// Only traced rays (--rt) show that one well; tools/test.py runs it both ways.
class TraceNoiseConverges : public Test {
    TextureProbe* m_probe = nullptr;
    vfx::ScreenSpaceGIPass* m_gi = nullptr;
    std::string m_added;
    float m_blend = 0.0f, m_clip = 0.0f, m_ao = 0.0f;
    int m_frame = 0;
    bool m_enabled = true;

    float timeout() const override { return 240.0f; } // (a driver without a pipeline cache compiles the lighting first)
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_gi = r.graph().findPass<vfx::ScreenSpaceGIPass>();
        if (!m_gi) {
            m_gi = &r.graph().addPass<vfx::ScreenSpaceGIPass>();
            m_added = m_gi->name();
        }
        m_enabled = m_gi->enabled;
        m_blend = m_gi->temporal.blend;
        m_clip = m_gi->temporal.clipGamma;
        m_ao = m_gi->aoStrength;
        m_gi->enabled = true;
        m_gi->temporal.blend = 0.01f;      // all of the test's frames, evenly
        m_gi->temporal.clipGamma = 1000.0f; // and nothing cut away: only the rays' own convergence is measured
        m_gi->aoStrength = 1.0f;
        auto mat = r.createStandardMaterial();
        ve::GameObject& floor = ctx.spawn("Floor");
        floor.transform().setPosition({0.0f, 60.0f, 0.0f});
        floor.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube({12.0f, 0.2f, 12.0f})), mat);
        ve::GameObject& wall = ctx.spawn("Wall");
        wall.transform().setPosition({0.0f, 62.0f, -2.0f});
        wall.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube({12.0f, 4.0f, 0.2f})), mat);
        m_probe = &probe("Testbed trace noise probe", ve::RenderStage::PostProcess, 1000,
                         [](ve::Renderer&, ve::RenderGraph& g) { return g.texture("SSGIHistory0"); }, 8);
        ctx.lookAt({0.0f, 62.0f, 2.5f}, {0.0f, 60.3f, -1.6f});
    }
    ~TraceNoiseConverges() override
    {
        if (!m_gi) return;
        m_gi->enabled = m_enabled;
        m_gi->temporal.blend = m_blend;
        m_gi->temporal.clipGamma = m_clip;
        m_gi->aoStrength = m_ao;
        if (!m_added.empty()) ve::GameObject::renderer().graph().removePass(m_added);
    }
    void update(Context& ctx, float) override
    {
        if (ve::GameObject::renderer().compileStatus().busy()) return;
        if (++m_frame < 130) return;
        if (m_frame == 130) m_probe->arm();
        if (!m_probe->ready()) return;
        // Each pixel's occlusion against its 5x5 neighbourhood's mean, where the neighbourhood is one smooth surface.
        const uint32_t w = m_probe->width(), h = m_probe->height();
        double sum = 0.0;
        size_t n = 0;
        for (uint32_t y = 2; y + 2 < h; ++y)
            for (uint32_t x = 2; x + 2 < w; ++x) {
                float mean = 0.0f, lo = 1.0f, hi = 0.0f;
                for (int j = -2; j <= 2; ++j)
                    for (int i = -2; i <= 2; ++i) {
                        const float a = rgba16f(*m_probe, x + i, y + j).a;
                        mean += a / 25.0f;
                        lo = std::min(lo, a);
                        hi = std::max(hi, a);
                    }
                if (hi > 0.98f || hi - lo > 0.4f) continue; // open sky, an edge
                const float d = rgba16f(*m_probe, x, y).a - mean;
                sum += double(d) * d;
                ++n;
            }
        // (Traced rays measured 0.003, and 0.0076 with the second number made from the first.)
        const bool rays = m_gi->rayTraced();
        const float rms = n ? float(std::sqrt(sum / double(n))) : 1.0f;
        ctx.check("the occlusion settles: next to no grain after 130 frames", n > 2000 && rms < (rays ? 0.005f : 0.012f),
                  std::string(rays ? "traced rays: " : "screen space: ") + fmt(rms, 4) + " RMS over " + std::to_string(n) + " pixels");
        ctx.pass();
    }
};
TB_TEST(TraceNoiseConverges, "render.trace_noise_converges", "SSGI's rays average out over frames instead of leaving a fixed grain");

} // namespace
