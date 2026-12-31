// Water tests: the tessellated surface of rivers and lakes and the view from
// under water (docs/11-rivers.md sections 14 and 15). Both build a small
// lake on a flat terrain and compare frames of SceneColor taken after the
// transparent pass.

#include "Probe.hpp"
#include "TestUtil.hpp"

#include <ve/core/Engine.hpp>
#include <ve/core/Time.hpp>
#include <ve/render/Material.hpp>
#include <ve/render/ReflectionProbes.hpp>
#include <ve/render/passes/BuiltinPasses.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/scene/Spline.hpp>
#include <ve/world/Terrain.hpp>
#include <ve/world/WaterBody.hpp>
#include <ve/world/WaterSurface.hpp>

#include <vfx/Atmosphere.hpp>
#include <vfx/RiverWater.hpp>
#include <vfx/Underwater.hpp>
#include <vfx/Vfx.hpp>
#include <vfx/WaterSim.hpp>

#include <glm/gtc/packing.hpp>

#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace {

using namespace tb;

/// A captured frame: linear scene colour, row by row from the top.
struct Image {
    uint32_t width = 0, height = 0;
    std::vector<glm::vec3> px;
    const glm::vec3& at(uint32_t x, uint32_t y) const { return px[size_t(y) * width + x]; }
    /// Mean colour of the rows [y0, y1) between columns [x0, x1).
    glm::vec3 mean(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) const
    {
        glm::dvec3 sum(0.0);
        size_t n = 0;
        for (uint32_t y = y0; y < y1 && y < height; ++y)
            for (uint32_t x = x0; x < x1 && x < width; ++x, ++n) sum += glm::dvec3(at(x, y));
        return n ? glm::vec3(sum / double(n)) : glm::vec3(0.0f);
    }
};

float luminance(const glm::vec3& c)
{
    return glm::dot(c, glm::vec3(0.2126f, 0.7152f, 0.0722f));
}

/// The largest difference of any channel between two frames in rows [y0, y1).
float maxDifference(const Image& a, const Image& b, uint32_t y0, uint32_t y1)
{
    float most = 0.0f;
    for (uint32_t y = y0; y < y1 && y < a.height; ++y)
        for (uint32_t x = 0; x < a.width; ++x) {
            const glm::vec3 d = glm::abs(a.at(x, y) - b.at(x, y));
            most = std::max({most, d.r, d.g, d.b});
        }
    return most;
}

/// The mean difference (all channels) between two frames in rows [y0, y1).
float meanDifference(const Image& a, const Image& b, uint32_t y0, uint32_t y1)
{
    double sum = 0.0;
    size_t n = 0;
    for (uint32_t y = y0; y < y1 && y < a.height; ++y)
        for (uint32_t x = 0; x < a.width; ++x, ++n) {
            const glm::vec3 d = glm::abs(a.at(x, y) - b.at(x, y));
            sum += double(d.r + d.g + d.b) / 3.0;
        }
    return n ? float(sum / double(n)) : 0.0f;
}

/// A lake on a flat terrain, the passes that draw it, and a list of steps
/// (pose the scene, let it settle, capture a frame, look at it).
class WaterScene : public Test {
protected:
    static constexpr float kGround = 12.0f; ///< the terrain's height (the testbed's own ground is at 0)
    static constexpr float kLevel = 11.0f;  ///< the lake's surface
    static constexpr float kDepth = 4.0f;   ///< its deepest water

    ve::Lake* m_lake = nullptr;
    ve::Terrain* m_terrain = nullptr;
    TextureProbe* m_probe = nullptr;
    vfx::AtmospherePass* m_sky = nullptr;
    vfx::WaterSimPass* m_sim = nullptr;
    vfx::UnderwaterPass* m_under = nullptr;

    struct Step {
        const char* name;
        std::function<void(Context&)> pose;              ///< set the scene up
        std::function<void(Context&, const Image&)> done; ///< look at the frame
        int settle = 6;                                  ///< frames to wait before the capture
    };
    std::vector<Step> m_steps;

    float timeout() const override { return 900.0f; }

    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        vfx::registerTypes(); // (the water's material factory)
        ve::RenderGraph& g = r.graph();
        // The effects' passes the water needs: the testbed runs without them unless --fx. One the test adds
        // stays in the graph afterwards, switched off (a pass's graph textures can't be created twice).
        auto need = [&]<typename T>(T*& pass) {
            pass = g.findPass<T>();
            const bool added = !pass;
            if (added) pass = &g.addPass<T>();
            m_passes.push_back({pass, !added && pass->enabled});
            pass->enabled = true;
        };
        vfx::WaterRefractionPass* refraction = nullptr;
        need(m_sky);
        need(m_sim);
        need(refraction);
        need(m_under);
        m_saved = {m_sky->clouds, m_sky->driveAmbient, r.settings().temporalAA, r.settings().waterTessellation};
        m_sky->clouds = false;
        m_sky->driveAmbient = false;
        r.settings().temporalAA = false; // (every frame is the same picture)
        m_savedSim = {m_sim->waveSpeed, m_sim->damping};
        m_savedUnder = *m_under;
        m_probe = &probe("Testbed water probe", ve::RenderStage::Transparent, 900,
                         [](ve::Renderer& rr, ve::RenderGraph&) { return rr.sceneColor(); }, 8);

        m_terrain = &ctx.spawn<ve::Terrain>();
        m_terrain->setName("Terrain");
        m_terrain->size = 192.0f;
        m_terrain->cellSize = 2.0f;
        m_terrain->baseHeight = kGround;
        m_terrain->noiseAmplitude = 0.0f;
        m_terrain->borderHeight = 0.0f;

        m_lake = &ctx.spawn<ve::Lake>();
        m_lake->setName("Lake");
        m_lake->transform().setPosition({0.0f, kLevel, 0.0f});
        m_lake->depth = kDepth;
        m_lake->shelf = 6.0f;
        m_lake->edgeNoise = 0.0f;
        m_lake->deepColor = {0.02f, 0.10f, 0.12f, 1.0f};
        m_lake->shallowColor = {0.20f, 0.45f, 0.42f, 1.0f};
        m_lake->absorption = 0.35f;
        m_lake->waveHeight = 0.0f;
        auto& spline = m_lake->addComponent<ve::Spline>();
        std::vector<ve::SplinePoint> shore;
        for (int i = 0; i < 10; ++i) {
            const float a = float(i) / 10.0f * 6.2831853f;
            shore.push_back({glm::vec3(std::cos(a) * 36.0f, 0.0f, std::sin(a) * 36.0f)});
        }
        spline.setPoints(shore);
        spline.setClosed(true);
        ctx.lookAt({0.0f, kLevel + 1.5f, 0.0f}, {0.0f, kLevel, -6.0f});
    }

    ~WaterScene() override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        ve::GameObject::engine().time().timeScale = 1.0f;
        r.settings().temporalAA = m_saved.taa;
        r.settings().waterTessellation = m_saved.tessellation;
        if (m_sky) {
            m_sky->clouds = m_saved.clouds;
            m_sky->driveAmbient = m_saved.ambient;
        }
        if (m_sim) {
            m_sim->waveSpeed = m_savedSim.x;
            m_sim->damping = m_savedSim.y;
        }
        if (m_under) {
            m_under->enabled = m_savedUnder.enabled;
            m_under->fog = m_savedUnder.fog;
            m_under->caustics = m_savedUnder.caustics;
            m_under->godRays = m_savedUnder.godRays;
            m_under->chromaticAberration = m_savedUnder.chromaticAberration;
            m_under->meniscusStrength = m_savedUnder.meniscusStrength;
            m_under->meniscusWidth = m_savedUnder.meniscusWidth;
            m_under->distortion = m_savedUnder.distortion;
        }
        for (const auto& [pass, enabled] : m_passes) pass->enabled = enabled;
    }

    /// Whether the lake's surface is built and drawn.
    bool waterReady(Context& ctx) const
    {
        const auto* surface = ctx.root().scene().findFirst<ve::WaterSurface>();
        if (!surface || surface->building() || surface->builds() == 0) return false;
        for (const auto& c : surface->chunks())
            if (c.level == ve::WaterSurface::Near) return true;
        return false;
    }

    void update(Context& ctx, float) override
    {
        if (!m_started) {
            if (settling(ctx, 8) || !waterReady(ctx)) return;
            m_started = true;
            m_wait = 0;
            if (m_steps.empty()) {
                ctx.pass();
                return;
            }
            m_steps[0].pose(ctx);
        }
        if (m_step >= m_steps.size()) return;
        Step& step = m_steps[m_step];
        if (!m_armed) {
            if (++m_wait < step.settle || ve::GameObject::renderer().compileStatus().busy()) return;
            m_probe->arm();
            ctx.screenshot(step.name);
            m_armed = true;
            return;
        }
        if (!m_probe->ready()) return;
        Image img;
        img.width = m_probe->width();
        img.height = m_probe->height();
        img.px.reserve(size_t(img.width) * img.height);
        const auto* data = static_cast<const uint16_t*>(m_probe->data());
        for (size_t i = 0; i < size_t(img.width) * img.height; ++i)
            img.px.emplace_back(glm::unpackHalf1x16(data[i * 4]), glm::unpackHalf1x16(data[i * 4 + 1]), glm::unpackHalf1x16(data[i * 4 + 2]));
        step.done(ctx, img);
        m_armed = false;
        m_wait = 0;
        if (++m_step >= m_steps.size()) {
            ctx.pass();
            return;
        }
        m_steps[m_step].pose(ctx);
    }

    static bool settling(const Context& ctx, int frames)
    {
        return ctx.frame() < frames || ve::GameObject::renderer().compileStatus().busy();
    }
    /// Rows either side of the still water line that the line and its meniscus can be in: the band's own
    /// width, and how far the water clings up and down the lens (a fiftieth of the picture's height).
    uint32_t lineBand(uint32_t height) const { return uint32_t(std::ceil(m_under->meniscusWidth * float(height) / 1080.0f)) + height / 50 + 3; }
    static void freeze(bool on) { ve::GameObject::engine().time().timeScale = on ? 0.0f : 1.0f; }

private:
    struct Saved {
        bool clouds, ambient, taa;
        ve::WaterTessellationSettings tessellation;
    } m_saved{};
    glm::vec2 m_savedSim{0.0f};
    struct {
        bool enabled;
        float fog, caustics, godRays, meniscusStrength, meniscusWidth, distortion, chromaticAberration;
        void operator=(const vfx::UnderwaterPass& p)
        {
            enabled = p.enabled;
            fog = p.fog;
            caustics = p.caustics;
            godRays = p.godRays;
            chromaticAberration = p.chromaticAberration;
            meniscusStrength = p.meniscusStrength;
            meniscusWidth = p.meniscusWidth;
            distortion = p.distortion;
        }
    } m_savedUnder{};
    std::vector<std::pair<ve::RenderPass*, bool>> m_passes; ///< the passes the scene needs, and their `enabled` before it
    bool m_started = false, m_armed = false;
    size_t m_step = 0;
    int m_wait = 0;
};

// -----------------------------------------------------------------------------

class WaterTessellation : public WaterScene {
    Image m_flat, m_dent;
    std::shared_ptr<ve::Material> m_material;

    void setup(Context& ctx) override
    {
        WaterScene::setup(ctx);
        ve::Renderer& r = ve::GameObject::renderer();
        // Murky water, so a thing under the surface and the same thing out of it differ plainly.
        m_lake->absorption = 3.0f;
        m_lake->caustics = 0.0f;
        m_lake->rippleScale = 3.0f; // (waves a metre and less long: the plate below always spans crests and troughs)
        // A red block whose top is 25 cm under the still surface, 2.5 m ahead.
        const glm::vec3 block(0.0f, kLevel - 0.25f - 0.2f, -2.5f);
        box(ctx, "Block", block, {0.2f, 0.2f, 0.2f}, {0.9f, 0.08f, 0.05f, 1.0f}, ve::BodyType::Static, false);
        // A post under it, so the block isn't a speck in mid-water for the eye.
        box(ctx, "Post", block - glm::vec3(0.0f, 2.0f, 0.0f), {0.05f, 1.8f, 0.05f}, {0.3f, 0.3f, 0.3f, 1.0f}, ve::BodyType::Static, false);
        // A white plate lying at the still surface, to the right: waves rise and fall against it.
        box(ctx, "Plate", {1.5f, kLevel + 0.005f, -2.5f}, {0.6f, 0.005f, 0.6f}, {0.9f, 0.9f, 0.9f, 1.0f}, ve::BodyType::Static, false);
        ctx.lookAt({0.0f, kLevel + 1.6f, -0.6f}, block + glm::vec3(0.0f, 0.2f, 0.0f));

        if (!r.device().features().tessellation) {
            ctx.check("this device has no tessellation shaders: the water draws its plain mesh", true);
            return;
        }
        // The material the surface draws with (the same shared shader).
        vfx::riverWaterMaterial(r, *m_lake, ve::WaterMaterialKind{false, 1500.0f, r.settings().waterTessellation}, m_material);
        const ve::ShaderDesc& desc = m_material->shader().desc();
        ctx.check("the full water shader has tessellation stages, the far one none", desc.tessControl == "river.tesc" && desc.tessEvaluation == "river.tese");

        auto frozenSim = [this] {
            // (a dent that stays: no waves, all motion damped at once)
            m_sim->waveSpeed = 0.0f;
            m_sim->damping = 1.0e4f;
        };
        m_steps.push_back({"flat",
                           [=](Context& c) {
                               frozenSim();
                               freeze(true);
                               c.root().scene().findFirst<ve::WaterSurface>()->splash(block + glm::vec3(0.0f, 0.2f, 0.0f), 0.7f, 0.4f);
                               ve::GameObject::renderer().settings().waterTessellation.enabled = false;
                           },
                           [this](Context&, const Image& img) { m_flat = img; }, 10});
        m_steps.push_back({"dent",
                           [](Context&) { ve::GameObject::renderer().settings().waterTessellation.enabled = true; },
                           [this](Context& c, const Image& img) {
                               m_dent = img;
                               c.check("its pipeline was built with the tessellation stages",
                                       m_material->shader().pipeline(ve::PassKind::Forward) != VK_NULL_HANDLE);
                               // The block's top, at the picture's centre.
                               const uint32_t cx = img.width / 2, cy = img.height / 2, q = img.height / 40;
                               const glm::vec3 under = m_flat.mean(cx - q, cy - q, cx + q, cy + q), out = img.mean(cx - q, cy - q, cx + q, cy + q);
                               // (through the flat surface it is under the splash's foam: white, so red no more than green)
                               c.check("a splash's dent is a real hollow: the block under the still surface stands clear of the water in it",
                                       out.r - out.g > 0.3f && out.r - out.g > 2.0f * (under.r - under.g),
                                       "red over green " + fmt(under.r - under.g, 3) + " through the flat surface, " + fmt(out.r - out.g, 3) + " in the dent");
                               // Away from the dent the still water is as flat as the plain mesh.
                               const float far = meanDifference(m_flat, img, 0, img.height / 6);
                               c.check("away from it the surface is where the plain mesh is", far < 0.01f, "mean difference in the far rows " + fmt(far, 4));
                           },
                           10});
        m_steps.push_back({"waves",
                           [this](Context&) {
                               m_lake->waveHeight = 0.5f;
                               freeze(false);
                           },
                           [this](Context& c, const Image& img) {
                               // Around the plate (white in the flat frame, right of the block): the water's edge
                               // against it moves with the waves, and did not with the surface still.
                               uint32_t x0 = img.width, y0 = img.height, x1 = 0, y1 = 0;
                               for (uint32_t y = 0; y < img.height; ++y)
                                   for (uint32_t x = img.width * 6 / 10; x < img.width; ++x) {
                                       const glm::vec3 p = m_flat.at(x, y);
                                       if (std::min({p.r, p.g, p.b}) < 0.5f) continue;
                                       x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
                                   }
                               const uint32_t m = img.height / 30;
                               auto around = [&](const Image& a) {
                                   double sum = 0.0;
                                   size_t n = 0;
                                   for (uint32_t y = y0 > m ? y0 - m : 0; y < std::min(y1 + m, img.height); ++y)
                                       for (uint32_t x = x0 > m ? x0 - m : 0; x < std::min(x1 + m, img.width); ++x, ++n) {
                                           const glm::vec3 d = glm::abs(a.at(x, y) - m_flat.at(x, y));
                                           sum += double(d.r + d.g + d.b) / 3.0;
                                       }
                                   return n ? float(sum / double(n)) : 0.0f;
                               };
                               const float still = x1 > x0 ? around(m_dent) : 0.0f, waves = x1 > x0 ? around(img) : 0.0f;
                               c.check("the wind's waves are real height (WaterLook::waveHeight): the water's edge moves on a plate lying at the still surface",
                                       x1 > x0 && waves > 0.001f && waves > 5.0f * still,
                                       "mean difference around the plate " + fmt(waves, 4) + " with waves, " + fmt(still, 4) + " without");
                           },
                           12});
    }
};
TB_TEST(WaterTessellation, "render.water_tessellation",
        "Rivers and lakes tessellated near the camera: the pipeline's stages, a splash's dent as real geometry, wind waves");

// -----------------------------------------------------------------------------

class Underwater : public WaterScene {
    Image m_plain, m_line, m_noBand, m_clear, m_fogged, m_noRays, m_noCaustics;

    void setup(Context& ctx) override
    {
        WaterScene::setup(ctx);
        // A white post standing in the water 5 m ahead, from the bed to 2 m over the surface, and a pale slab
        // on the bed for the caustics to fall on.
        box(ctx, "Post", {0.0f, kLevel - 1.0f, -5.0f}, {0.2f, 3.0f, 0.2f}, {0.9f, 0.9f, 0.9f, 1.0f}, ve::BodyType::Static, false);
        box(ctx, "Slab", {0.0f, kLevel - 2.6f, -4.0f}, {3.0f, 0.1f, 3.0f}, {0.8f, 0.78f, 0.7f, 1.0f}, ve::BodyType::Static, false);
        m_under->distortion = 0.0f; // (frames are compared pixel by pixel)

        const glm::vec3 above(0.0f, kLevel + 1.5f, 0.0f), level(0.0f, kLevel, 0.0f), deep(0.0f, kLevel - 1.4f, 0.0f);
        m_steps.push_back({"above",
                           [=](Context& c) {
                               freeze(true);
                               c.lookAt(above, {0.0f, kLevel, -6.0f});
                           },
                           [this](Context& c, const Image&) {
                               const auto& s = m_under->state();
                               c.check("out of the water the pass does nothing", !s.inWater && !s.eyeUnder, "depth " + fmt(s.depth, 2) + " m");
                           }});
        // Half under: the eye at the still surface, looking level.
        m_steps.push_back({"half_plain",
                           [=, this](Context& c) {
                               c.lookAt(level, level + glm::vec3(0.0f, 0.0f, -6.0f));
                               m_under->enabled = false;
                           },
                           [this](Context&, const Image& img) { m_plain = img; }});
        m_steps.push_back({"half",
                           [this](Context&) {
                               m_under->enabled = true;
                               m_under->godRays = 0.0f; // (their dither changes every frame)
                           },
                           [this](Context& c, const Image& img) {
                               m_line = img;
                               const auto& s = m_under->state();
                               c.check("half under: the pass finds the lake and the line across the middle of the picture",
                                       s.inWater && s.body == m_lake->id() && std::abs(s.covered - 0.5f) < 0.05f && std::abs(s.surface - kLevel) < 0.02f,
                                       fmt(s.covered * 100.0f, 0) + " % under, surface " + fmt(s.surface, 2) + " m");
                               const uint32_t h = img.height, band = lineBand(h);
                               const float over = maxDifference(m_plain, img, 0, h / 2 - band);
                               const float under = meanDifference(m_plain, img, h / 2 + band, h);
                               c.check("above the line the picture is untouched", over < 1e-4f, "largest difference " + fmt(over, 5));
                               c.check("below it the picture is under water", under > 0.01f, "mean difference " + fmt(under, 4));
                           }});
        m_steps.push_back({"half_no_meniscus",
                           [this](Context&) { m_under->meniscusStrength = 0.0f; },
                           [this](Context& c, const Image& img) {
                               m_noBand = img;
                               const uint32_t h = img.height, band = lineBand(h);
                               const float at = meanDifference(m_line, img, h / 2 - band, h / 2 + band);
                               // (shadow filtering puts a few thousandths of noise on lit surfaces from frame to frame)
                               const float off = std::max(meanDifference(m_line, img, 0, h / 2 - band), meanDifference(m_line, img, h / 2 + band, h));
                               // The darkest pixel of the band in each column (the line wanders from
                               // row to row along its length), with the meniscus and without.
                               float dark = 0.0f, plain = 0.0f;
                               for (uint32_t x = 0; x < img.width; ++x) {
                                   float a = 1e9f, b = 1e9f;
                                   for (uint32_t y = h / 2 - band; y < h / 2 + band; ++y) {
                                       a = std::min(a, luminance(m_line.at(x, y)));
                                       b = std::min(b, luminance(img.at(x, y)));
                                   }
                                   dark += a / float(img.width);
                                   plain += b / float(img.width);
                               }
                               c.check("the meniscus is a band at the line and nowhere else", at > 0.003f && off < 0.001f,
                                       "mean difference in the band " + fmt(at, 4) + ", outside " + fmt(off, 5));
                               c.check("its core is a dark line, darker than anything there without it", dark < plain * 0.7f,
                                       "luminance " + fmt(dark, 3) + " against " + fmt(plain, 3));
                               m_under->meniscusStrength = 1.0f;
                           }});
        // Fully under, looking level along the bed at the post.
        m_steps.push_back({"under_clear",
                           [=, this](Context& c) {
                               c.lookAt(deep, deep + glm::vec3(0.0f, -0.25f, -6.0f));
                               m_under->enabled = false;
                           },
                           [this](Context&, const Image& img) { m_clear = img; }});
        m_steps.push_back({"under_no_rays",
                           [this](Context&) {
                               m_under->enabled = true;
                               m_under->godRays = 0.0f;
                           },
                           [this](Context& c, const Image& img) {
                               m_noRays = img;
                               const auto& s = m_under->state();
                               c.check("under: the eye is below the surface and the whole picture is covered", s.eyeUnder && s.covered > 0.99f && std::abs(s.depth - 1.4f) < 0.02f,
                                       "depth " + fmt(s.depth, 2) + " m");
                               // The post (white, 5 m off) at the picture's centre column, upper half: red is absorbed most.
                               const uint32_t cx = img.width / 2, y0 = img.height / 8, y1 = img.height * 3 / 8;
                               const glm::vec3 before = m_clear.mean(cx - 2, y0, cx + 3, y1), after = img.mean(cx - 2, y0, cx + 3, y1);
                               c.check("the water takes the colours apart with distance: red goes first",
                                       after.r / std::max(before.r, 1e-4f) < 0.8f * after.g / std::max(before.g, 1e-4f),
                                       "the post keeps " + fmt(after.r / std::max(before.r, 1e-4f) * 100.0f, 0) + " % of its red, " +
                                           fmt(after.g / std::max(before.g, 1e-4f) * 100.0f, 0) + " % of its green");
                           }});
        m_steps.push_back({"under_no_fringe",
                           [this](Context&) { m_under->chromaticAberration = 0.0f; },
                           [this](Context& c, const Image& img) {
                               // Against the same picture with the fringes (under_no_rays): the slab's bright
                               // caustic lines in the bottom corners, and the middle of the picture.
                               auto difference = [&](uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
                                   double sum = 0.0;
                                   for (uint32_t y = y0; y < y1; ++y)
                                       for (uint32_t x = x0; x < x1; ++x) {
                                           const glm::vec3 d = glm::abs(img.at(x, y) - m_noRays.at(x, y));
                                           sum += double(d.r + d.b) * 0.5;
                                       }
                                   return float(sum / double(std::max<uint32_t>((x1 - x0) * (y1 - y0), 1)));
                               };
                               const uint32_t w = img.width, h = img.height;
                               const float corners = 0.5f * (difference(0, h * 3 / 4, w / 6, h) + difference(w * 5 / 6, h * 3 / 4, w, h));
                               const float middle = difference(w * 2 / 5, h * 2 / 5, w * 3 / 5, h * 3 / 5);
                               c.check("chromatic aberration pulls red and blue apart towards the corners of the view, not at its centre",
                                       corners > 0.003f && corners > 4.0f * middle,
                                       "mean difference of red and blue " + fmt(corners, 4) + " in the bottom corners, " + fmt(middle, 4) + " in the middle");
                               m_under->chromaticAberration = 1.0f;
                           }});
        m_steps.push_back({"under_no_caustics",
                           [this](Context&) { m_under->caustics = 0.0f; },
                           [this](Context& c, const Image& img) {
                               m_noCaustics = img;
                               // The slab fills the lower part of the picture.
                               const float diff = meanDifference(m_noRays, img, img.height * 2 / 3, img.height);
                               const float sky = maxDifference(m_noRays, img, 0, img.height / 10);
                               c.check("caustics light what lies under the surface", diff > 0.004f, "mean difference on the slab " + fmt(diff, 4));
                               c.check("and nothing above it", sky < 0.01f, "largest difference in the top rows " + fmt(sky, 5));
                               m_under->caustics = 1.0f;
                           }});
        m_steps.push_back({"under",
                           [this](Context&) { m_under->godRays = 1.0f; },
                           [this](Context& c, const Image& img) {
                               double more = 0.0;
                               for (size_t i = 0; i < img.px.size(); ++i) more += double(luminance(img.px[i]) - luminance(m_noRays.px[i]));
                               more /= double(img.px.size());
                               c.check("god rays add light to the water", more > 0.002, "mean luminance added " + fmt(float(more), 4));
                           }});
        // Looking straight up from below: the window to the sky, the mirror around it.
        m_steps.push_back({"under_up",
                           [=, this](Context& c) {
                               c.lookAt(deep, deep + glm::vec3(0.0f, 6.0f, -0.01f));
                               m_under->enabled = false; // (the surface's own look, without the water in between)
                           },
                           [](Context& c, const Image& img) {
                               // Straight up the sky (blue: more blue than green); in the corners, past 49 degrees, the
                               // water's own colour mirrored (this lake: much less blue for its green, and darker).
                               const uint32_t w = img.width, h = img.height, r = h / 16;
                               const glm::vec3 centre = img.mean(w / 2 - r, h / 2 - r, w / 2 + r, h / 2 + r);
                               const glm::vec3 corner = 0.5f * (img.mean(0, h - 2 * r, 2 * r, h) + img.mean(w - 2 * r, h - 2 * r, w, h));
                               c.check("from below the surface is a window to the sky straight up and a mirror of the water around it",
                                       centre.b / centre.g > 1.4f * corner.b / corner.g && luminance(corner) < luminance(centre),
                                       "straight up " + fmt(centre, 3) + ", in the corners " + fmt(corner, 3));
                           }});
    }
};
TB_TEST(Underwater, "render.underwater",
        "Under water: the pass finds the water at the camera; the water line and its meniscus; fog by colour, caustics, god rays; the surface from below");

/// Foam: a splash is froth first, then thin foam of bubbles that goes; shore foam is the body's to set.
class WaterFoam : public WaterScene {
    Image m_clean, m_impact, m_shore;
    /// How much of the box around the picture's centre (`half` of its height each way) is foam: far whiter than the clean water there.
    float foamShare(const Image& img, const Image& clean, float half) const
    {
        const uint32_t cx = img.width / 2, cy = img.height / 2, r = uint32_t(float(img.height) * half);
        size_t n = 0, foam = 0;
        for (uint32_t y = cy - r; y < cy + r; ++y)
            for (uint32_t x = cx - r; x < cx + r; ++x, ++n) {
                const glm::vec3 a = img.at(x, y), b = clean.at(x, y);
                foam += std::min({a.r, a.g, a.b}) > 2.0f * std::min({b.r, b.g, b.b}) + 0.08f;
            }
        return float(foam) / float(std::max<size_t>(n, 1));
    }

    void setup(Context& ctx) override
    {
        WaterScene::setup(ctx);
        m_lake->caustics = 0.0f;
        m_lake->shoreFoam = 0.0f;
        const glm::vec3 eye(0.0f, kLevel + 2.4f, 0.0f), at(0.0f, kLevel, -3.0f);
        m_steps.push_back({"clean", [=](Context& c) { c.lookAt(eye, at); }, [this](Context&, const Image& img) { m_clean = img; }, 10});
        m_steps.push_back({"impact",
                           [=](Context& c) { c.root().scene().findFirst<ve::WaterSurface>()->splash(at, 0.5f, 0.25f); },
                           [this](Context& c, const Image& img) {
                               m_impact = img;
                               const float share = foamShare(img, m_clean, 0.12f);
                               c.check("a splash starts as froth: a white patch where it hit", share > 0.12f,
                                       fmt(share * 100.0f, 0) + " % of the middle of the picture is foam");
                           },
                           5});
        m_steps.push_back({"lace",
                           [](Context&) {},
                           [this](Context& c, const Image& img) {
                               const float core = foamShare(img, m_clean, 0.1f), around = foamShare(img, m_clean, 0.3f),
                                           before = foamShare(m_impact, m_clean, 0.3f);
                               c.check("a second and a half later it is thin foam: bubbles with open water between them, spread wider than the froth was",
                                       core > 0.05f && core < 0.85f && around > 0.02f && around < 0.5f,
                                       fmt(core * 100.0f, 0) + " % foam in the middle, " + fmt(around * 100.0f, 0) + " % around it (" +
                                           fmt(before * 100.0f, 0) + " % at the impact)");
                           },
                           40});
        m_steps.push_back({"gone",
                           [](Context&) {},
                           [this](Context& c, const Image& img) {
                               const float left = foamShare(img, m_clean, 0.22f);
                               c.check("fresh water's foam doesn't last: ten seconds on the water is clean", left < 0.01f, fmt(left * 100.0f, 1) + " % foam left");
                           },
                           300});
        // The shore: this body's shoreFoam decides.
        const glm::vec3 bank(0.0f, kLevel, -36.0f);
        m_steps.push_back({"shore_clean", [=](Context& c) { c.lookAt(bank + glm::vec3(0.0f, 1.3f, 3.5f), bank); },
                           [this](Context&, const Image& img) { m_shore = img; }, 12});
        m_steps.push_back({"shore_foam", [this](Context&) { m_lake->shoreFoam = 1.5f; },
                           [this](Context& c, const Image& img) {
                               const float foam = foamShare(img, m_shore, 0.2f);
                               c.check("shore foam is the water body's to set: none at 0, a line of it at the bank when turned up", foam > 0.002f && foam < 0.5f,
                                       fmt(foam * 100.0f, 1) + " % of the view of the bank is foam with it, none without");
                           },
                           12});
    }
};
TB_TEST(WaterFoam, "render.water_foam", "Foam: a splash is froth, then thin foam of bubbles that is gone in seconds; shore foam is per body");

/// The far shore in the water: the camera probe (docs/24-reflection-probes.md section 10).
class WaterShore : public WaterScene {
    ve::ReflectionProbePass* m_pass = nullptr;
    ve::ReflectionProbeSettings m_savedProbes;
    bool m_tookProbes = false;
    float m_off = 0.0f, m_on = 0.0f;
    bool m_rays = false;

    /// How red the water below the far shore is: red less blue, averaged (the sky's reflection is blue).
    static float redness(const Image& img)
    {
        const glm::vec3 c = img.mean(img.width * 2 / 5, img.height * 16 / 100, img.width * 3 / 5, img.height * 28 / 100);
        return c.r - c.b;
    }

    void setup(Context& ctx) override
    {
        WaterScene::setup(ctx);
        ve::Renderer& r = ve::GameObject::renderer();
        m_pass = r.graph().findPass<ve::ReflectionProbePass>();
        m_savedProbes = r.settings().reflectionProbes;
        m_tookProbes = true;
        r.settings().reflectionProbes = {};
        r.settings().reflectionProbes.cameraProbe = false;
        m_lake->rippleScale = 0.3f;
        // A tall red wall along the far shore. The camera looks down at the water: only the wall's foot is in the picture.
        box(ctx, "Wall", {0.0f, kGround + 8.0f, -42.0f}, {30.0f, 8.0f, 0.5f}, {0.8f, 0.05f, 0.04f, 1.0f}, ve::BodyType::Static, false);
        const glm::vec3 eye(0.0f, kLevel + 1.7f, 0.0f);
        m_steps.push_back({"shore_off", [=](Context& c) { c.lookAt(eye, eye + glm::vec3(0.0f, -0.55f, -1.0f)); },
                           [this](Context&, const Image& img) { m_off = redness(img); }, 10});
        m_steps.push_back({"shore_on", [](Context&) { ve::GameObject::renderer().settings().reflectionProbes.cameraProbe = true; },
                           [this](Context& c, const Image& img) {
                               const float on = redness(img);
                               // (With ray tracing the water's own rays find the wall, with and without the probe: "sky alone" is what the way back shows.)
                               m_rays = ve::GameObject::renderer().rayTracing().active();
                               m_on = on;
                               c.check("the lake reflects its far shore, though most of it is out of the picture",
                                       m_rays ? on > 0.05f : m_pass && m_pass->cameraProbeReady() && on > m_off + 0.1f,
                                       "red less blue " + fmt(on) + " (sky alone: " + fmt(m_off) + ")");
                           },
                           40});
        m_steps.push_back({"shore_behind", [=](Context& c) { c.lookAt(eye, eye + glm::vec3(0.0f, -0.55f, 1.0f)); },
                           [this](Context& c, const Image& img) {
                               const float behind = redness(img);
                               c.check("towards the shore without a wall it still reflects the sky", m_rays ? behind < m_on - 0.1f : behind < m_off + 0.05f, "red less blue " + fmt(behind));
                           },
                           20});
    }

    ~WaterShore() override
    {
        if (m_tookProbes) ve::GameObject::renderer().settings().reflectionProbes = m_savedProbes;
    }
};
TB_TEST(WaterShore, "render.water_shore", "The camera probe in water: a lake reflects its far shore, also the part that is off screen");

/// RendererSettings::surfacePass: water lit once per pixel looks as it does lit triangle by triangle. A river flowing
/// into the lake (it fades out over the lake: two surfaces in one pixel, which take the plain way), a second lake over
/// the first at the same height (the last one drawn is seen, not a mix), things standing in the water and in front of it, a pane of glass, foam; from above and from below.
class WaterSurfacePass : public WaterScene {
    Image m_plain;
    ve::TransparentPass* m_pass = nullptr;
    bool m_before = true;

    void compare(const char* name, glm::vec3 eye, glm::vec3 at)
    {
        const std::string what = name;
        m_steps.push_back({name,
                           [=](Context& c) {
                               ve::GameObject::renderer().settings().surfacePass = false;
                               c.lookAt(eye, at);
                           },
                           [this, what](Context& c, const Image& img) {
                               m_plain = img;
                               c.check(what + ": switched off, nothing takes the surface pass", !m_pass->surfacesShaded());
                           },
                           8});
        m_steps.push_back({name,
                           [](Context&) { ve::GameObject::renderer().settings().surfacePass = true; },
                           [this, what](Context& c, const Image& img) {
                               c.check(what + ": switched on, the water does", m_pass->surfacesShaded());
                               const float mean = meanDifference(m_plain, img, 0, img.height);
                               size_t off = 0;
                               for (size_t i = 0; i < img.px.size(); ++i) {
                                   const glm::vec3 d = glm::abs(img.px[i] - m_plain.px[i]);
                                   off += std::max({d.r, d.g, d.b}) > 0.04f + 0.1f * luminance(m_plain.px[i]);
                               }
                               const float share = float(off) / float(std::max<size_t>(img.px.size(), 1));
                               c.check(what + ": the picture is the same", mean < 0.003f && share < 0.01f,
                                       "mean difference " + fmt(mean, 5) + ", " + fmt(share * 100.0f, 2) + " % of the pixels differ visibly");
                           },
                           8});
    }

    void setup(Context& ctx) override
    {
        WaterScene::setup(ctx);
        ve::Renderer& r = ve::GameObject::renderer();
        m_before = r.settings().surfacePass;
        m_pass = r.graph().findPass<ve::TransparentPass>();
        m_under->enabled = false;
        m_lake->waveHeight = 0.1f;
        m_lake->shoreFoam = 1.0f;
        ve::River& river = ctx.spawn<ve::River>();
        river.setName("River");
        river.width = 6.0f;
        river.addComponent<ve::Spline>().setPoints({{glm::vec3(4.0f, kGround, -80.0f)}, {glm::vec3(-3.0f, kGround, -58.0f)}, {glm::vec3(0.0f, kLevel, -28.0f)}});
        ve::Lake& second = ctx.spawn<ve::Lake>();
        second.setName("Second lake");
        second.transform().setPosition({-5.0f, kLevel, -21.0f});
        second.depth = kDepth;
        second.edgeNoise = 0.0f;
        second.deepColor = {0.30f, 0.05f, 0.02f, 1.0f};
        second.shallowColor = {0.50f, 0.20f, 0.10f, 1.0f};
        second.waveHeight = 0.0f; // (the first lake's waves go up and down through it)
        std::vector<ve::SplinePoint> shore;
        for (int i = 0; i < 8; ++i) {
            const float a = float(i) / 8.0f * 6.2831853f;
            shore.push_back({glm::vec3(std::cos(a) * 5.0f, 0.0f, std::sin(a) * 5.0f)});
        }
        auto& ring = second.addComponent<ve::Spline>();
        ring.setPoints(shore);
        ring.setClosed(true);
        box(ctx, "Post", {-1.5f, kLevel, -22.0f}, {0.2f, 2.0f, 0.2f}, {0.8f, 0.3f, 0.2f, 1.0f}, ve::BodyType::Static, false);
        box(ctx, "Sunk", {1.0f, kLevel - 1.0f, -20.0f}, {0.8f, 0.3f, 0.8f}, {0.9f, 0.9f, 0.8f, 1.0f}, ve::BodyType::Static, false);
        auto glass = r.createStandardMaterial(ve::StandardMaterial::Mode::Transparent);
        glass->setBaseColor({0.2f, 0.6f, 0.3f, 0.5f});
        ve::GameObject& pane = ctx.spawn("Pane");
        pane.transform().setPosition({2.5f, kLevel + 1.2f, -18.0f});
        pane.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(glm::vec3(1.2f, 1.2f, 0.05f))), glass);
        m_steps.push_back({"splash",
                           [](Context& c) {
                               c.lookAt({0.0f, kLevel + 2.5f, -13.0f}, {0.0f, kLevel, -22.0f});
                               c.root().scene().findFirst<ve::WaterSurface>()->splash({-0.5f, kLevel, -18.0f}, 0.5f, 0.25f);
                           },
                           [](Context&, const Image&) { freeze(true); }, 30});
        compare("above", {0.0f, kLevel + 2.5f, -13.0f}, {0.0f, kLevel, -22.0f});
        compare("mouth", {3.0f, kLevel + 7.0f, -22.0f}, {-0.5f, kLevel, -34.0f});
        compare("far", {0.0f, kLevel + 1.0f, 28.0f}, {0.0f, kLevel, -20.0f});
        compare("below", {0.0f, kLevel - 1.0f, -14.0f}, {0.0f, kLevel + 0.4f, -20.0f});
    }

    ~WaterSurfacePass() override { ve::GameObject::renderer().settings().surfacePass = m_before; }
};
TB_TEST(WaterSurfacePass, "render.water_surface_pass", "RendererSettings::surfacePass: water lit once per pixel is the same picture as lit triangle by triangle");

} // namespace
