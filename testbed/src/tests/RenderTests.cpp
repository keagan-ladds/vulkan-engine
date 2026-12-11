// Rendering checks that need GPU results read back (TextureProbe):
//   - motion vectors of skinned meshes (a character animating in place still
//     moves on screen, so TAA and DLSS don't smear its limbs);
//   - wind sway (a material with setWind bends in the wind, its base still).

#include "Probe.hpp"
#include "TestUtil.hpp"

#include <ve/anim/Animation.hpp>
#include <ve/assets/AssetManager.hpp>
#include <ve/assets/Model.hpp>
#include <ve/render/passes/BuiltinPasses.hpp>
#include <ve/scene/Scene.hpp>

#include <glm/gtc/packing.hpp>

#include <cmath>
#include <optional>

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

glm::vec4 rgba16f(const TextureProbe& p, uint32_t x, uint32_t y)
{
    const auto* px = static_cast<const uint16_t*>(p.data()) + (size_t(y) * p.width() + x) * 4;
    return {glm::unpackHalf1x16(px[0]), glm::unpackHalf1x16(px[1]), glm::unpackHalf1x16(px[2]), glm::unpackHalf1x16(px[3])};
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
            if (ctx.frame() < 5) return;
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
            if (ctx.frame() < 15) return;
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
            if (ctx.frame() < 8) return; // (pipelines and the mesh upload settle)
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
            if (ctx.frame() < 20) return;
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

} // namespace
