// Lighting checks measured as light: each poses a few blocks, reads SceneColor back (linear, before any exposure or
// tone curve) with one thing on and off, and compares patches of it: contact shadows, screen-space occlusion and
// bounce, occlusion in vertex colours, the sky's light under a roof, glass; and two on the picture itself: a view LUT
// and the levels of detail of a mesh.

#include "Probe.hpp"

#include <ve/render/Instancing.hpp>
#include <ve/render/Material.hpp>
#include <ve/render/Mesh.hpp>
#include <ve/render/Primitives.hpp>
#include <ve/render/Texture.hpp>
#include <ve/render/passes/BuiltinPasses.hpp>
#include <ve/scene/Components.hpp>

#include <vfx/ColorGrading.hpp>
#include <vfx/ContactShadows.hpp>
#include <vfx/ScreenSpaceGI.hpp>

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <functional>

namespace {

using namespace tb;

/// Blocks 60 m up (away from the testbed's ground), an even fill light, no sun unless asked for, and a list of
/// pictures: pose something, let it settle, look at the light.
class LightTest : public Test {
protected:
    static constexpr float kY = 60.0f;

    struct Step {
        const char* name;
        std::function<void()> pose;
        std::function<void(Context&)> look; ///< light() and patch() read the picture
        int settle = 40;                    ///< frames before it is taken (SSGI gathers over frames)
    };
    std::vector<Step> m_steps;

    virtual void build(Context& ctx) = 0;
    /// The texture looked at: the scene's light, before post-processing.
    virtual TextureProbe& picture()
    {
        return probe("Testbed light probe", ve::RenderStage::Transparent, 900, [](ve::Renderer& r, ve::RenderGraph&) { return r.sceneColor(); }, 8);
    }

    float timeout() const override { return 240.0f; }
    void setup(Context& ctx) final
    {
        ve::Renderer& r = ve::GameObject::renderer();
        if (ve::GameObject* sun = ctx.root().scene().find("Sun")) m_sun = sun->getComponent<ve::DirectionalLight>();
        m_sunBefore = m_sun ? m_sun->intensity : 0.0f;
        m_envBefore = r.environment();
        m_settingsBefore = r.settings();
        r.settings().temporalAA = false; // (every frame is the same picture)
        setSun(0.0f);
        r.environment().ambientSky = r.environment().ambientGround = glm::vec3(0.4f);
        build(ctx);
        m_probe = &picture();
    }
    ~LightTest() override
    {
        if (!m_probe) return;
        ve::Renderer& r = ve::GameObject::renderer();
        r.settings() = m_settingsBefore;
        r.environment() = m_envBefore;
        setSun(m_sunBefore);
        for (auto& undo : m_undo) undo();
    }
    void update(Context& ctx, float) final
    {
        if (ctx.frame() < 8 || ve::GameObject::renderer().compileStatus().busy()) return;
        Step& s = m_steps[m_step];
        if (m_wait == 0) s.pose();
        if (++m_wait < s.settle) return;
        if (m_wait == s.settle) {
            m_probe->arm();
            ctx.screenshot(s.name);
        }
        if (!m_probe->ready()) return;
        s.look(ctx);
        m_wait = 0;
        if (++m_step == m_steps.size()) ctx.pass();
    }

    void setSun(float intensity)
    {
        if (m_sun) m_sun->intensity = intensity;
    }
    /// The way the sun's light travels.
    glm::vec3 sunDirection() const { return m_sun->transform().rotation() * glm::vec3(0.0f, 0.0f, -1.0f); }

    /// The pass, added if the graph has none; as it was again after the test.
    template <class T> T& pass()
    {
        ve::RenderGraph& g = ve::GameObject::renderer().graph();
        T* p = g.findPass<T>();
        if (p) {
            m_undo.push_back([p, was = p->enabled] { p->enabled = was; });
        } else {
            p = &g.addPass<T>();
            m_undo.push_back([name = p->name()] { ve::GameObject::renderer().graph().removePass(name); });
        }
        p->enabled = true;
        return *p;
    }

    static std::shared_ptr<ve::StandardMaterial> paint(float albedo)
    {
        auto m = ve::GameObject::renderer().createStandardMaterial();
        m->setBaseColor(glm::vec4(glm::vec3(albedo), 1.0f)).setRoughness(0.95f);
        return m;
    }
    /// A block `size` across at `at` (m, kY added to its height).
    static ve::GameObject& block(Context& ctx, glm::vec3 at, glm::vec3 size, std::shared_ptr<ve::Material> material, float vertexAlpha = 1.0f)
    {
        ve::MeshData data = ve::primitives::cube(size);
        for (ve::Vertex& v : data.vertices) v.color.a = vertexAlpha;
        ve::GameObject& o = ctx.spawn("Block");
        o.transform().setPosition(at + glm::vec3(0.0f, kY, 0.0f));
        o.addComponent<ve::MeshRenderer>(ve::Mesh::create(ve::GameObject::renderer(), data), std::move(material));
        return o;
    }
    static void view(Context& ctx, glm::vec3 eye, glm::vec3 target)
    {
        ctx.lookAt(eye + glm::vec3(0.0f, kY, 0.0f), target + glm::vec3(0.0f, kY, 0.0f));
    }
    /// The mean colour of a few pixels where the point `at` (kY added) is seen.
    glm::vec3 patch(glm::vec3 at) const
    {
        const glm::vec4 clip = ve::GameObject::renderer().frameData().camera.viewProj * glm::vec4(at + glm::vec3(0.0f, kY, 0.0f), 1.0f);
        const int cx = int((clip.x / clip.w * 0.5f + 0.5f) * float(m_probe->width())), cy = int((clip.y / clip.w * 0.5f + 0.5f) * float(m_probe->height()));
        const auto* px = static_cast<const uint16_t*>(m_probe->data());
        glm::vec3 sum(0.0f);
        int n = 0;
        for (int y = cy - 3; y <= cy + 3; ++y)
            for (int x = cx - 3; x <= cx + 3; ++x) {
                if (x < 0 || y < 0 || x >= int(m_probe->width()) || y >= int(m_probe->height())) continue;
                const uint16_t* p = px + (size_t(y) * m_probe->width() + size_t(x)) * 4;
                sum += glm::vec3(glm::unpackHalf1x16(p[0]), glm::unpackHalf1x16(p[1]), glm::unpackHalf1x16(p[2]));
                ++n;
            }
        return n ? sum / float(n) : glm::vec3(0.0f);
    }
    float light(glm::vec3 at) const { return glm::dot(patch(at), glm::vec3(1.0f / 3.0f)); }

    std::vector<std::function<void()>> m_undo;

private:
    ve::DirectionalLight* m_sun = nullptr;
    float m_sunBefore = 0.0f;
    ve::Environment m_envBefore;
    ve::RendererSettings m_settingsBefore;
    TextureProbe* m_probe = nullptr;
    size_t m_step = 0;
    int m_wait = 0;
};

std::string percent(float v) { return fmt(v * 100.0f, 0) + " %"; }

/// A block that casts no shadow into the shadow maps: what darkens the floor beside it is the pass.
class ContactShadows : public LightTest {
    glm::vec3 m_shade{0.0f}, m_lit{0.0f};
    float m_shadeWith = 0.0f, m_litWith = 0.0f;
    void build(Context& ctx) override
    {
        auto& contact = pass<vfx::ContactShadowsPass>();
        setSun(3.0f);
        block(ctx, {0.0f, -0.1f, 0.0f}, {8.0f, 0.2f, 8.0f}, paint(0.6f));
        ve::GameObject& stone = block(ctx, {0.0f, 0.075f, 0.0f}, glm::vec3(0.15f), paint(0.6f));
        stone.getComponent<ve::MeshRenderer>()->castShadows = false;
        const glm::vec3 d = sunDirection();
        const glm::vec3 along = glm::normalize(glm::vec3(d.x, 0.0f, d.z));
        m_shade = along * 0.13f;
        m_lit = -along * 0.3f;
        const glm::vec3 side(-along.z, 0.0f, along.x);
        view(ctx, along * 0.8f + side * 0.8f + glm::vec3(0.0f, 0.9f, 0.0f), glm::vec3(0.0f));
        m_steps = {{"with", [] {}, [this](Context&) { m_shadeWith = light(m_shade), m_litWith = light(m_lit); }, 8},
                   {"without", [&contact] { contact.strength = 0.0f; },
                    [this, &contact](Context& c) {
                        contact.strength = 1.0f;
                        c.check("the floor behind a small block is in its shade", m_shadeWith < light(m_shade) * 0.6f, percent(m_shadeWith / light(m_shade)) + " of its light");
                        c.check("the floor on the sunny side is not", m_litWith > light(m_lit) * 0.98f, percent(m_litWith / light(m_lit)));
                    }, 8}};
    }
};
TB_TEST(ContactShadows, "render.contact_shadows", "ContactShadowsPass: a small block's shade on the floor beside it, and none on the sunny side");

/// Two niches alike, one with a lamp in front: occlusion (from the screen, then from vertex colours) takes the fill
/// light, not the lamp's.
class OcclusionFillOnly : public LightTest {
    static constexpr float kLamp = -0.8f, kFill = 0.8f;
    std::vector<std::shared_ptr<ve::StandardMaterial>> m_walls;
    float m_lamp = 0.0f, m_fill = 0.0f;
    static glm::vec3 face(float x) { return {x, 0.0f, 0.0f}; }
    void build(Context& ctx) override
    {
        auto& gi = pass<vfx::ScreenSpaceGIPass>();
        const float strength = gi.aoStrength, bounce = gi.intensity;
        gi.intensity = 0.0f;
        m_undo.push_back([&gi, strength, bounce] { gi.aoStrength = strength, gi.intensity = bounce; });
        for (const float x : {kLamp, kFill}) {
            auto wall = paint(0.7f);
            wall->setVertexColorWeight(0.0f);
            m_walls.push_back(wall);
            block(ctx, {x, 0.0f, -0.25f}, glm::vec3(0.5f), wall, 0.25f);
            for (const float s : {-0.28f, 0.28f}) block(ctx, {x + s, 0.0f, 0.25f}, {0.06f, 0.5f, 0.5f}, paint(0.7f));
            block(ctx, {x, 0.28f, 0.25f}, {0.62f, 0.06f, 0.5f}, paint(0.7f));
        }
        ve::GameObject& lamp = ctx.spawn("Lamp");
        lamp.transform().setPosition({kLamp, kY, 0.6f});
        auto& l = lamp.addComponent<ve::PointLight>();
        l.color = glm::vec3(1.0f);
        l.intensity = 12.0f;
        l.range = 1.4f;
        view(ctx, {0.0f, 0.0f, 3.0f}, {0.0f, 0.0f, 0.0f});
        m_steps = {{"without", [&gi] { gi.aoStrength = 0.0f; }, [this](Context&) { m_lamp = light(face(kLamp)), m_fill = light(face(kFill)); }},
                   {"screen", [&gi] { gi.aoStrength = 1.0f; },
                    [this](Context& c) {
                        const float lampKept = light(face(kLamp)) / m_lamp, fillKept = light(face(kFill)) / m_fill;
                        c.check("a niche's wall loses fill light to its sides", fillKept < 0.9f, percent(fillKept) + " kept");
                        c.check("a lamp's light stays", (1.0f - lampKept) < (1.0f - fillKept) * 0.6f, percent(lampKept) + " kept");
                    }},
                   {"vertex",
                    [this, &gi] {
                        gi.aoStrength = 0.0f;
                        for (auto& m : m_walls) m->setVertexOcclusion(1.0f);
                    },
                    [this](Context& c) {
                        const float lampKept = light(face(kLamp)) / m_lamp, fillKept = light(face(kFill)) / m_fill;
                        c.check("vertex colours with an alpha of 0.25 leave a quarter of the fill light", std::abs(fillKept - 0.25f) < 0.08f, percent(fillKept));
                        c.check("and the lamp's light", lampKept > fillKept + 0.3f, percent(lampKept));
                    }}};
    }
};
TB_TEST(OcclusionFillOnly, "render.occlusion_fill_only", "Occlusion, from the screen (ScreenSpaceGIPass) and from vertex colours, takes the fill light and leaves a lamp's");

/// SSGI's bounce: by the albedo of what it falls on, and only onto what the glowing side faces.
class BounceLight : public LightTest {
    static constexpr glm::vec3 kDark{-0.35f, 0.15f, 0.0f}, kWhite{0.35f, 0.15f, 0.0f}, kFront{3.0f, -0.25f, 0.45f}, kBehind{3.0f, -0.25f, -1.0f};
    float m_dark = 0.0f, m_white = 0.0f, m_front = 0.0f, m_behind = 0.0f;
    void build(Context& ctx) override
    {
        auto& gi = pass<vfx::ScreenSpaceGIPass>();
        const float strength = gi.aoStrength, bounce = gi.intensity;
        gi.aoStrength = 0.0f;
        m_undo.push_back([&gi, strength, bounce] { gi.aoStrength = strength, gi.intensity = bounce; });
        auto glow = paint(0.0f);
        glow->setEmissive(glm::vec3(1.0f), 4.0f);
        // A dark and a white block behind a glowing slab.
        block(ctx, {-0.35f, 0.1f, -0.3f}, glm::vec3(0.6f), paint(0.1f));
        block(ctx, {0.35f, 0.1f, -0.3f}, glm::vec3(0.6f), paint(0.7f));
        block(ctx, {0.0f, -0.3f, 0.6f}, {1.6f, 0.1f, 1.0f}, glow);
        // A board that glows on one side, standing on a floor.
        block(ctx, {3.0f, -0.3f, 0.0f}, {2.0f, 0.1f, 4.0f}, paint(0.6f));
        block(ctx, {3.0f, 0.0f, 0.02f}, {1.2f, 0.5f, 0.02f}, glow);
        block(ctx, {3.0f, 0.0f, 0.0f}, {1.2f, 0.5f, 0.02f}, paint(0.0f));
        view(ctx, {1.5f, 2.4f, 3.2f}, {1.5f, 0.0f, 0.0f});
        m_steps = {{"without", [&gi] { gi.intensity = 0.0f; },
                    [this](Context&) { m_dark = light(kDark), m_white = light(kWhite), m_front = light(kFront), m_behind = light(kBehind); }},
                   {"with", [&gi] { gi.intensity = 1.0f; },
                    [this](Context& c) {
                        const float dark = light(kDark) - m_dark, white = light(kWhite) - m_white, front = light(kFront) - m_front, behind = light(kBehind) - m_behind;
                        c.check("a glowing slab lights the blocks beside it", white > 0.05f * m_white, "+" + percent(white / m_white));
                        c.check("a white one much more than a dark one", dark > 0.0f && white > 3.0f * dark, fmt(white) + " and " + fmt(dark));
                        c.check("a board lights the floor its glowing side faces", front > 0.05f * m_front, "+" + percent(front / m_front));
                        c.check("not the floor behind it", behind < 0.15f * front, "+" + percent(behind / m_behind));
                    }}};
    }
};
TB_TEST(BounceLight, "render.bounce_light", "ScreenSpaceGIPass: light off a glowing surface, by the albedo it falls on, and only on the side that glows");

/// The sky's light fades under a roof, and a pane of glass keeps its reflection however clear it is.
class SkyLight : public LightTest {
    static constexpr glm::vec3 kWall{0.0f, 0.0f, 0.0f}, kPane{1.2f, 0.0f, 0.0f}, kBack{1.7f, 0.0f, -0.3f};
    ve::GameObject* m_roof = nullptr;
    std::shared_ptr<ve::StandardMaterial> m_pane;
    float m_open = 0.0f, m_mirror = 0.0f, m_faded = 0.0f;
    void clear(float alpha, bool glass) { m_pane->setBaseColor(glm::vec4(0.0f, 0.0f, 0.0f, alpha)).setGlass(glass); }
    float mirrored() const { return light(kPane) - light(kBack); }
    void build(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        r.settings().skyVisibility = true;
        r.environment().ambientGround = glm::vec3(0.0f); // (the sky alone)
        const float reach = r.settings().skyVisibilityRadius + 0.3f;
        block(ctx, {0.0f, 0.0f, -0.25f}, glm::vec3(0.5f), paint(0.7f));
        m_roof = &block(ctx, {0.0f, 0.6f, 0.0f}, {2.0f * reach, 0.06f, 2.0f * reach}, paint(0.7f));
        auto black = paint(0.0f);
        black->setMetallic(1.0f);
        block(ctx, {1.2f, 0.0f, -0.35f}, {1.6f, 1.0f, 0.1f}, black);
        m_pane = r.createStandardMaterial(ve::StandardMaterial::Mode::Transparent);
        m_pane->setRoughness(0.1f);
        block(ctx, {1.2f, 0.0f, -0.01f}, {0.5f, 0.5f, 0.02f}, m_pane);
        view(ctx, {0.6f, -0.2f, 2.6f}, {0.6f, 0.0f, 0.0f});
        m_steps = {{"open",
                    [this] {
                        m_roof->setActive(false);
                        clear(1.0f, false);
                    },
                    [this](Context&) { m_open = light(kWall), m_mirror = mirrored(); }, 8},
                   {"faded", [this] { clear(0.1f, false); }, [this](Context&) { m_faded = mirrored() / m_mirror; }, 8},
                   {"glass", [this] { clear(0.1f, true); },
                    [this](Context& c) {
                        const float kept = mirrored() / m_mirror;
                        c.check("a clear pane that isn't glass loses its reflection", m_mirror > 0.001f && m_faded < 0.3f, percent(m_faded) + " of an opaque one's");
                        c.check("glass keeps it", kept > 0.8f, percent(kept));
                    }, 8},
                   {"roof", [this] { m_roof->setActive(true); },
                    [this, strength = r.settings().skyVisibilityStrength](Context& c) {
                        const float kept = light(kWall) / m_open;
                        c.check("a wall under a wide roof loses the sky's light", kept < 0.5f && kept > 1.0f - strength - 0.05f, percent(kept) + " kept");
                    }, 8}};
    }
};
TB_TEST(SkyLight, "render.sky_light", "RendererSettings::skyVisibility under a roof; StandardMaterial::setGlass keeps the reflection of a clear pane");

/// A view LUT that hands the channels on by one: red to green, green to blue, blue to red.
class ViewLut : public LightTest {
    static constexpr glm::vec3 kColours[] = {{0.6f, 0.1f, 0.03f}, {0.05f, 0.4f, 0.1f}, {0.1f, 0.2f, 0.7f}, {0.3f, 0.3f, 0.3f}};
    glm::vec3 m_plain[std::size(kColours)]{};
    static glm::vec3 place(size_t i) { return {float(i) * 0.5f - 0.75f, 0.0f, 0.0f}; }
    TextureProbe& picture() override
    {
        return probe("Testbed graded probe", ve::RenderStage::PostProcess, 101, [](ve::Renderer&, ve::RenderGraph& g) { return g.texture("GradedColor"); }, 8);
    }
    static std::shared_ptr<ve::Texture> table()
    {
        using Grade = vfx::ColorGradingSettings;
        const uint32_t n = 32;
        std::vector<uint8_t> strip(size_t(n) * n * n * 4, 255);
        const auto shown = [&](uint32_t i) {
            const double linear = std::min(std::exp2(Grade::kViewLutMinStop + (Grade::kViewLutMaxStop - Grade::kViewLutMinStop) * double(i) / double(n - 1)), 1.0);
            return uint8_t(std::lround((linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055) * 255.0)); // sRGB
        };
        for (uint32_t b = 0; b < n; ++b)
            for (uint32_t g = 0; g < n; ++g)
                for (uint32_t red = 0; red < n; ++red) {
                    uint8_t* texel = &strip[(size_t(g) * n * n + size_t(b) * n + red) * 4];
                    texel[0] = shown(b), texel[1] = shown(red), texel[2] = shown(g);
                }
        return ve::Texture::create2D(ve::GameObject::renderer(), n * n, n, VK_FORMAT_R8G8B8A8_UNORM, strip.data(), strip.size(), false, ve::SamplerType::LinearClamp, "Testbed view LUT");
    }
    void build(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        auto& grade = pass<vfx::ColorGradingPass>();
        m_undo.push_back([&grade, was = grade.settings] { grade.settings = was; });
        grade.settings = vfx::ColorGradingSettings::neutral();
        grade.settings.tonemapper = vfx::ColorGradingSettings::Tonemapper::None;
        if (const auto* composite = r.graph().findPass<ve::CompositePass>()) grade.settings.exposureEV = -std::log2(composite->effectiveExposure());
        for (size_t i = 0; i < std::size(kColours); ++i) {
            auto m = r.createMaterial(r.builtinShader(ve::BuiltinShader::Unlit));
            m->setVector(0, glm::vec4(kColours[i], 1.0f));
            m->setVector(3, {1.0f, 1.0f, 0.0f, 0.0f});
            block(ctx, place(i), {0.5f, 1.0f, 0.1f}, m);
        }
        view(ctx, {0.0f, 0.0f, 3.0f}, glm::vec3(0.0f));
        m_steps = {{"plain", [] {}, [this](Context&) { for (size_t i = 0; i < std::size(kColours); ++i) m_plain[i] = patch(place(i)); }, 4},
                   {"table",
                    [&grade] {
                        grade.settings.viewLut = table();
                        grade.settings.tonemapper = vfx::ColorGradingSettings::Tonemapper::ViewLut;
                    },
                    [this](Context& c) {
                        float worst = 0.0f;
                        for (size_t i = 0; i < std::size(kColours); ++i) {
                            const glm::vec3 d = glm::abs(patch(place(i)) - glm::vec3(m_plain[i].b, m_plain[i].r, m_plain[i].g));
                            worst = std::max({worst, d.r, d.g, d.b});
                        }
                        c.check("without the table: the colours as they are", glm::distance(m_plain[0], kColours[0]) < 0.02f, fmt(m_plain[0]));
                        c.check("every colour comes out as the table has it", worst < 0.03f, "furthest off by " + fmt(worst));
                    }, 4}};
    }
};
TB_TEST(ViewLut, "render.view_lut", "ColorGradingPass: a view LUT is read along the right axes");

/// MeshRenderer::lods of a static renderer: its own mesh (red) near by, the coarser one (green) far off.
class MeshLods : public LightTest {
    static std::shared_ptr<ve::Mesh> cube(glm::vec3 colour)
    {
        ve::MeshData data = ve::primitives::cube(glm::vec3(1.0f));
        for (ve::Vertex& v : data.vertices) v.color = glm::vec4(colour, 1.0f);
        return ve::Mesh::create(ve::GameObject::renderer(), data);
    }
    void build(Context& ctx) override
    {
        auto white = paint(0.8f);
        white->setVertexColorWeight(1.0f);
        auto chain = std::make_shared<ve::MeshLodChain>();
        chain->screenSize = 0.2f;
        chain->coarser.push_back({.mesh = cube({0.0f, 1.0f, 0.0f}), .materials = {white}});
        ve::GameObject& o = ctx.spawn("Levels");
        o.transform().setPosition({0.0f, kY, 0.0f});
        auto& r = o.addComponent<ve::MeshRenderer>(cube({1.0f, 0.0f, 0.0f}), white);
        r.isStatic = true;
        r.lods = chain;
        r.refresh();
        m_steps = {{"near", [&ctx] { view(ctx, {0.0f, 0.0f, 3.0f}, glm::vec3(0.0f)); },
                    [this](Context& c) {
                        const glm::vec3 p = patch(glm::vec3(0.0f));
                        c.check("near by its own mesh", p.r > 0.05f && p.g < 0.02f, fmt(p));
                    }, 20},
                   {"far", [&ctx] { view(ctx, {0.0f, 0.0f, 16.0f}, glm::vec3(0.0f)); },
                    [this](Context& c) {
                        const glm::vec3 p = patch(glm::vec3(0.0f));
                        c.check("small on screen the coarser one", p.g > 0.05f && p.r < 0.02f, fmt(p));
                    }, 20}};
    }
};
TB_TEST(MeshLods, "render.mesh_lods", "MeshRenderer::lods: a static renderer draws a coarser mesh when it is small on screen");

} // namespace
