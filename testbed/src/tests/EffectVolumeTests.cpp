// The smoke and fire of effect files (the Volume layer, docs/31-effect-files.md):
// simulated, recorded and played back, and what it does to the sunlight.

#include "Probe.hpp"
#include "TestUtil.hpp"

#include <ve/core/Env.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/render/RenderGraph.hpp>
#include <ve/assets/DataAsset.hpp>
#include <vfx/EffectLayers.hpp>
#include <vfx/EffectPlayer.hpp>
#include <vfx/EffectVolumes.hpp>
#include <vfx/Vfx.hpp>

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>

namespace {

using namespace tb;

/// What a probe of the volume's own picture (light, share of the scene that shows through) says.
struct Look {
    float cover = 0.0f;  ///< share of the picture the smoke and fire hide
    float height = 0.0f; ///< of their middle, from the bottom of the picture (0..1)
    float fire = 0.0f;   ///< brightest red there is
    bool finite = true;  ///< no NaN or infinity anywhere
};
Look lookOf(const TextureProbe& probe)
{
    Look l;
    const auto* px = static_cast<const uint16_t*>(probe.data());
    double cover = 0.0, height = 0.0;
    for (uint32_t y = 0; y < probe.height(); ++y)
        for (uint32_t x = 0; x < probe.width(); ++x, px += 4) {
            const glm::vec2 rg = glm::unpackHalf2x16(uint32_t(px[0]) | uint32_t(px[1]) << 16);
            const float a = glm::unpackHalf2x16(uint32_t(px[3])).x;
            if (!std::isfinite(rg.x) || !std::isfinite(a)) {
                l.finite = false;
                continue;
            }
            cover += 1.0 - a;
            height += (1.0 - a) * (1.0 - (y + 0.5) / probe.height());
            l.fire = std::max(l.fire, rg.x);
        }
    l.height = cover > 0.0 ? float(height / cover) : 0.0f;
    l.cover = float(cover / (double(probe.width()) * probe.height()));
    return l;
}

/// The volumes' pass, added if the run has no effects (--fx).
vfx::EffectVolumePass& volumes()
{
    vfx::registerTypes();
    ve::RenderGraph& g = ve::GameObject::renderer().graph();
    if (!g.findPass<vfx::EffectSpritePass>()) g.addPass<vfx::EffectSpritePass>();
    if (auto* p = g.findPass<vfx::EffectVolumePass>()) return *p;
    return g.addPass<vfx::EffectVolumePass>();
}

/// Gives the tests an effect "file" of one volume.
std::string volume(const std::string& name, float duration, bool loop, float length, ve::Json fields)
{
    const std::string path = "effects/made_by_test_volume_" + name + ".effect";
    ve::DataAssets::set(path, {{"duration", duration}, {"loop", loop},
                               {"layers", ve::Json::array({{{"type", "Volume"}, {"name", "Volume"}, {"start", 0.0f}, {"length", length}, {"fields", std::move(fields)}}})}});
    return path;
}
ve::Json fireball()
{
    return {{"sourceSize", {3.4, 3.4, 3.4}}, {"offset", {0, 1.2, 0}}, {"width", 16}, {"height", 16}, {"lasts", 3.4}, {"outwards", 20}, {"swell", 5}};
}
TextureProbe& picture(Context&)
{
    return probe("Testbed volume probe", ve::RenderStage::Transparent, 900, [](ve::Renderer&, ve::RenderGraph& g) { return g.texture("EffectVolumeSettledA"); }, 8u);
}

/// A bang: once simulated for itself, or recorded and then played back twice.
class Bang : public Test {
protected:
    static constexpr float kTimes[] = {0.1f, 0.3f, 0.6f, 1.0f, 1.6f, 2.8f};
    TextureProbe* m_probe = nullptr;
    std::string m_file;
    ve::ComponentRef<vfx::EffectPlayer> m_player;
    std::array<Look, std::size(kTimes)> m_looks{};
    size_t m_next = 0, m_read = 0;
    float m_start = 0.0f;
    bool m_played = false;

    float timeout() const override { return 30.0f; }
    void play(Context& ctx)
    {
        m_player = vfx::play(m_file, glm::vec3(0.0f), {.seed = 3});
        m_start = ctx.time();
        m_next = m_read = 0;
        m_played = true;
    }
    /// True once it is over and every look was taken.
    bool watch(Context& ctx)
    {
        const float age = ctx.time() - m_start;
        if (m_read < m_next && m_probe->ready()) m_looks[m_read++] = lookOf(*m_probe);
        if (m_next < std::size(kTimes) && m_read == m_next && age >= kTimes[m_next]) {
            m_probe->arm();
            ctx.screenshot("t" + fmt(kTimes[m_next++], 1));
        }
        return m_read == std::size(kTimes) && !m_player.get() && volumes().pool()->simulated() == 0;
    }
    void check(Context& ctx, const std::string& which)
    {
        bool finite = true;
        std::string covers;
        for (const Look& l : m_looks) {
            finite &= l.finite;
            covers += fmt(l.cover * 100.0f, 1) + " ";
        }
        ctx.check(which + "nothing blew up", finite);
        ctx.check(which + "it swells", m_looks[2].cover > m_looks[0].cover * 1.5f && m_looks[2].cover > 0.02f, "covers " + covers + "% of the picture");
        ctx.check(which + "it rises", m_looks[4].height > m_looks[0].height + 0.08f, fmt(m_looks[0].height) + " to " + fmt(m_looks[4].height));
        ctx.check(which + "it starts as fire", m_looks[1].fire > 2.0f, "brightest " + fmt(m_looks[1].fire, 1));
        ctx.check(which + "it ends as smoke", m_looks[5].fire < m_looks[1].fire * 0.35f, "brightest " + fmt(m_looks[5].fire, 1));
    }
    void begin(Context& ctx)
    {
        volumes();
        m_probe = &picture(ctx);
        ctx.lookAt({3.0f, 2.0f, 15.0f}, {0.0f, 4.6f, 0.0f});
        box(ctx, "Floor", {0.0f, -0.03f, 0.0f}, {30.0f, 0.03f, 30.0f}, {0.3f, 0.3f, 0.3f, 1.0f}, ve::BodyType::Static);
    }
};

class Live : public Bang {
    uint32_t m_simulated = 0;
    void setup(Context& ctx) override
    {
        begin(ctx);
        ve::Json f = fireball();
        f["reacts"] = true;
        f["wind"] = 0.0;
        m_file = volume("live", 1.0f, false, 0.06f, f);
    }
    void update(Context& ctx, float) override
    {
        if (!m_played) return play(ctx);
        m_simulated = std::max(m_simulated, volumes().pool()->simulated());
        if (!watch(ctx)) return;
        check(ctx, "");
        ctx.check("it was simulated, and nothing is any more", m_simulated == 1 && volumes().pool()->simulated() == 0 && volumes().pool()->shown() == 0);
        ctx.pass();
    }
};
TB_TEST(Live, "effects.volume", "Simulated smoke and fire: a fireball swells, rises, cools into smoke and is gone");

class Recorded : public Bang {
    int m_round = 0;
    uint32_t m_before = 0, m_simulated = 0;
    std::array<Look, std::size(kTimes)> m_first{};
    void setup(Context& ctx) override
    {
        begin(ctx);
        m_before = volumes().pool()->recordings();
        ve::Json f = fireball();
        f["burnRate"] = 5.1; // (no other test's)
        m_file = volume("recorded", 1.0f, false, 0.06f, f);
    }
    void update(Context& ctx, float) override
    {
        if (!m_played) return play(ctx);
        m_simulated = std::max(m_simulated, volumes().pool()->simulated());
        if (!watch(ctx)) return;
        if (m_round++ == 0) {
            check(ctx, "first time: ");
            ctx.check("it was simulated once, and is kept", m_simulated == 1 && volumes().pool()->recordings() == m_before + 1);
            m_first = m_looks;
            m_simulated = 0;
            return play(ctx);
        }
        check(ctx, "from the recording: ");
        ctx.check("nothing was simulated again", m_simulated == 0 && volumes().pool()->recordings() == m_before + 1);
        float apart = 0.0f;
        for (size_t i = 1; i < m_looks.size(); ++i) apart = std::max(apart, std::abs(m_looks[i].cover - m_first[i].cover) / std::max(m_first[i].cover, 0.01f));
        ctx.check("it looks like the first", apart < 0.35f, "covers up to " + fmt(apart * 100.0f, 0) + "% more or less");
        ctx.pass();
    }
};
TB_TEST(Recorded, "effects.volume_recorded", "A volume is simulated the first time it plays and played back after that");

/// A fire that goes on, several at once, until it is stopped.
class Burning : public Test {
    std::vector<ve::ComponentRef<vfx::EffectPlayer>> m_fires;
    TextureProbe* m_probe = nullptr;
    std::vector<Look> m_looks;
    float m_next = 3.2f, m_stopped = -1.0f;
    bool m_armed = false;
    uint32_t m_shown = 0;
    float timeout() const override { return 30.0f; }
    void setup(Context& ctx) override
    {
        volumes();
        m_probe = &picture(ctx);
        ctx.lookAt({0.0f, 1.6f, 6.0f}, {0.0f, 1.0f, 0.0f});
        const std::string file = volume("fire", 2.0f, true, 2.0f,
                                        {{"shape", "Disc"}, {"sourceSize", {0.8, 0.3, 0.8}}, {"offset", {0, 0.15, 0}}, {"width", 2.5}, {"height", 2.5}, {"outwards", 0.2}, {"upwards", 1.0}, {"swell", 0.5}, {"lasts", 1.0}});
        for (int i = 0; i < 3; ++i) m_fires.emplace_back(vfx::play(file, {-2.2f + 2.2f * float(i), 0.0f, 0.0f}));
    }
    void update(Context& ctx, float) override
    {
        m_shown = std::max(m_shown, volumes().pool()->shown());
        if (m_stopped >= 0.0f) {
            if (ctx.time() < m_stopped + 3.0f) return;
            bool gone = true;
            for (const auto& f : m_fires) gone &= f.get() == nullptr;
            ctx.check("stopped: they fade and are gone", gone && volumes().pool()->shown() == 0);
            ctx.pass();
            return;
        }
        if (m_armed && m_probe->ready()) {
            m_looks.push_back(lookOf(*m_probe));
            m_armed = false;
        }
        if (!m_armed && ctx.time() >= m_next && m_looks.size() < 8) {
            m_probe->arm();
            m_armed = true;
            ctx.screenshot("t" + fmt(m_next, 1));
            m_next += 0.6f; // (past the seam of the recording)
        }
        if (m_looks.size() < 8) return;
        float lo = 1e9f, hi = 0.0f, fire = 1e9f;
        bool finite = true;
        for (const Look& l : m_looks) {
            lo = std::min(lo, l.cover);
            hi = std::max(hi, l.cover);
            fire = std::min(fire, l.fire);
            finite &= l.finite;
        }
        ctx.check("all three show", m_shown == 3);
        ctx.check("they burn on", finite && lo > 0.01f && fire > 1.0f && hi < lo * 2.0f, "cover " + fmt(lo * 100.0f, 1) + " to " + fmt(hi * 100.0f, 1) + "%, flames at least " + fmt(fire, 1));
        ctx.check("one simulation served them, and is over", volumes().pool()->simulated() == 0);
        for (const auto& f : m_fires)
            if (auto* p = f.get()) p->stop();
        m_stopped = ctx.time();
    }
};
TB_TEST(Burning, "effects.volume_loop", "Fires that go on share one recording, without a visible seam, until they are stopped");

/// Smoke between the sun and the floor, and the wind that takes it along.
class Shade : public Test {
    TextureProbe* m_probe = nullptr;
    float m_before = 0.0f;
    int m_phase = 0;
    void setup(Context& ctx) override
    {
        volumes();
        box(ctx, "Floor", {0.0f, -0.05f, 0.0f}, {30.0f, 0.05f, 30.0f}, {0.5f, 0.5f, 0.5f, 1.0f}, ve::BodyType::Static);
        ctx.lookAt({0.0f, 14.0f, 0.1f}, {0.0f, 0.0f, 0.0f});
        m_probe = &probe("Testbed sun probe", ve::RenderStage::AfterOpaque, 900, [](ve::Renderer&, ve::RenderGraph& g) { return g.texture("SceneColor"); }, 8u);
    }
    float darkest() const
    {
        const auto* px = static_cast<const uint16_t*>(m_probe->data());
        std::vector<float> all;
        for (uint32_t i = 0; i < m_probe->width() * m_probe->height(); ++i) all.push_back(glm::unpackHalf2x16(px[i * 4 + 1]).x);
        std::nth_element(all.begin(), all.begin() + std::ptrdiff_t(all.size() / 50), all.end());
        return all[all.size() / 50];
    }
    void update(Context& ctx, float) override
    {
        if (m_phase == 0 && ctx.time() > 0.5f) {
            m_probe->arm();
            m_phase = 1;
        } else if (m_phase == 1 && m_probe->ready()) {
            m_before = darkest();
            auto* p = vfx::play(volume("shade", 6.0f, false, 2.0f,
                                       {{"fuel", 0}, {"heat", 0}, {"smoke", 1.5}, {"sourceSize", {4, 2, 4}}, {"offset", {0, 4, 0}}, {"width", 8}, {"height", 8}, {"reacts", true}, {"wind", 0}, {"rise", 0}, {"smokeWeight", 0}, {"outwards", 0.5}}),
                                {0.0f, 0.0f, 0.0f});
            p->gameObject().setParent(&ctx.root());
            m_phase = 2;
        } else if (m_phase == 2 && ctx.time() > 2.3f) {
            m_probe->arm();
            ctx.screenshot("smoke");
            m_phase = 3;
        } else if (m_phase == 3 && m_probe->ready()) {
            const float after = darkest();
            ctx.check("smoke dims the sunlight behind it", after < m_before * 0.75f, fmt(m_before) + " to " + fmt(after));
            ctx.pass();
        }
    }
};
TB_TEST(Shade, "effects.volume_shadow", "Smoke throws a shadow on the ground");

/// The same smoke with a red lamp in it: untouched by it, lit by it, and thick enough to keep the light in.
class Lamps : public Test {
    struct Red {
        float near = 0.0f, far = 0.0f; ///< red over blue, in the smoke round the lamp and high above it
    };
    static constexpr const char* kNames[] = {"off", "on", "thick"};
    TextureProbe* m_probe = nullptr;
    vfx::EffectPlayer* m_player = nullptr;
    std::array<Red, 3> m_red{};
    size_t m_case = 0;
    float m_start = 0.0f;
    bool m_armed = false;

    float timeout() const override { return 30.0f; }
    void setup(Context& ctx) override
    {
        volumes();
        m_probe = &picture(ctx);
        ctx.lookAt({0.0f, 3.0f, 9.0f}, {0.0f, 3.0f, 0.0f});
    }
    void play(Context& ctx)
    {
        const float lit = m_case == 0 ? 0.0f : 1.0f, thick = m_case == 2 ? 6.0f : 0.5f;
        const std::string path = volume(std::string("lamps_") + kNames[m_case], 6.0f, false, 6.0f,
                                        {{"fuel", 0}, {"heat", 0}, {"smoke", 1.0}, {"shape", "Box"}, {"sourceSize", {3, 5, 3}}, {"offset", {0, 3, 0}}, {"width", 6}, {"height", 6}, {"rise", 0}, {"smokeWeight", 0},
                                         {"outwards", 0}, {"swirl", 0}, {"reacts", true}, {"wind", 0}, {"detail", 0}, {"color", {0.7, 0.7, 0.7}}, {"thickness", thick}, {"lampLight", lit}});
        ve::Json file = *ve::DataAssets::get(path);
        file["layers"].push_back({{"type", "Light"}, {"name", "Lamp"}, {"start", 0.0f}, {"length", 6.0f},
                                  {"fields", {{"color", {1, 0, 0, 1}}, {"brightness", 60}, {"brightnessOverTime", 1.0}, {"range", 12}, {"offset", {0, 1.2, 0}}}}});
        ve::DataAssets::set(path, file);
        m_player = vfx::play(path, glm::vec3(0.0f), {.seed = 3});
        m_player->gameObject().setParent(&ctx.root());
        m_start = ctx.time();
        m_armed = false;
    }
    Red look() const
    {
        const auto* px = static_cast<const uint16_t*>(m_probe->data());
        const auto mean = [&](float from, float to) { // a band of the picture's middle, from its top (0..1)
            const uint32_t w = m_probe->width(), h = m_probe->height();
            double sum = 0.0;
            uint32_t n = 0;
            for (uint32_t y = uint32_t(from * float(h)); y < uint32_t(to * float(h)); ++y)
                for (uint32_t x = w * 47 / 100; x < w * 53 / 100; ++x, ++n) {
                    const uint16_t* p = px + size_t(y * w + x) * 4;
                    sum += glm::unpackHalf2x16(p[0]).x - glm::unpackHalf2x16(p[2]).x;
                }
            return float(sum / std::max(n, 1u));
        };
        return {mean(0.60f, 0.72f), mean(0.22f, 0.34f)};
    }
    void update(Context& ctx, float) override
    {
        if (!m_player) return play(ctx);
        if (!m_armed) {
            if (ctx.time() - m_start < 1.5f) return;
            m_probe->arm();
            ctx.screenshot(kNames[m_case]);
            m_armed = true;
            return;
        }
        if (!m_probe->ready()) return;
        m_red[m_case] = look();
        m_player->gameObject().destroy();
        m_player = nullptr;
        if (++m_case < m_red.size()) return;
        const Red &off = m_red[0], &on = m_red[1], &thick = m_red[2];
        const auto say = [](const Red& r) { return fmt(r.near, 3) + " near, " + fmt(r.far, 3) + " far"; };
        ctx.check("a lamp leaves smoke alone that isn't told to take its light", std::abs(off.near) < 0.15f * on.near, say(off));
        ctx.check("smoke that takes it is red, most round the lamp", on.near > 0.05f && on.near > on.far * 1.5f && on.far > 0.0f, say(on));
        ctx.check("thick smoke keeps the light in: far from the lamp it is darker, though there is more to light", thick.far < on.far * 0.5f, say(thick));
        ctx.pass();
    }
};
TB_TEST(Lamps, "effects.volume_lamps", "An effect's own lamp lights its smoke, if the smoke is told to take its light");

} // namespace
