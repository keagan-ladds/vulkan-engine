// Reflection probe tests (docs/24-reflection-probes.md), on frames of
// SceneColor. A red room, open at the front, with a chrome ball, a mirror on
// the floor and a glowing green panel on the back wall: without its
// ReflectionProbe and with it. And a chrome ball beside a red wall in the
// open: without the camera probe and with it.

#include "Probe.hpp"
#include "TestUtil.hpp"

#include <ve/render/Material.hpp>
#include <ve/render/Primitives.hpp>
#include <ve/render/ReflectionProbes.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace tb;

/// Steps that pose the scene, wait, and look at a frame of SceneColor.
class ProbeTest : public Test {
protected:
    struct Picture {
        uint32_t width = 0, height = 0;
        std::vector<glm::vec3> px;
        /// Mean colour of the square of `half` pixels each way around a world point (as the camera of that frame saw it).
        glm::vec3 around(const glm::mat4& viewProj, const glm::vec3& world, int half = 3) const
        {
            const glm::vec4 clip = viewProj * glm::vec4(world, 1.0f);
            const int cx = int((clip.x / clip.w * 0.5f + 0.5f) * float(width)), cy = int((clip.y / clip.w * 0.5f + 0.5f) * float(height));
            glm::vec3 sum(0.0f);
            int n = 0;
            for (int y = cy - half; y <= cy + half; ++y)
                for (int x = cx - half; x <= cx + half; ++x)
                    if (x >= 0 && y >= 0 && x < int(width) && y < int(height)) {
                        sum += px[size_t(y) * width + size_t(x)];
                        ++n;
                    }
            return n ? sum / float(n) : glm::vec3(0.0f);
        }
        /// The least and the most of `value` over the pixels of that square.
        std::pair<float, float> range(const glm::mat4& viewProj, const glm::vec3& world, int half, const std::function<float(const glm::vec3&)>& value) const
        {
            const glm::vec4 clip = viewProj * glm::vec4(world, 1.0f);
            const int cx = int((clip.x / clip.w * 0.5f + 0.5f) * float(width)), cy = int((clip.y / clip.w * 0.5f + 0.5f) * float(height));
            float low = 1e9f, high = -1e9f;
            for (int y = std::max(cy - half, 0); y <= std::min(cy + half, int(height) - 1); ++y)
                for (int x = std::max(cx - half, 0); x <= std::min(cx + half, int(width) - 1); ++x) {
                    const float v = value(px[size_t(y) * width + size_t(x)]);
                    low = std::min(low, v);
                    high = std::max(high, v);
                }
            return {low, high};
        }
    };
    struct Step {
        const char* name;
        std::function<void(Context&)> pose;                                   ///< set the scene up
        std::function<bool()> settled;                                         ///< wait for this (after `frames`)
        std::function<void(Context&, const Picture&, const glm::mat4&)> done; ///< look at the frame (and the camera's matrix)
        int frames = 8;
    };

    TextureProbe* m_probe = nullptr;
    ve::ReflectionProbePass* m_pass = nullptr;
    ve::ReflectionProbeSettings m_savedSettings;
    bool m_savedTaa = false;
    std::vector<Step> m_steps;
    size_t m_step = 0;
    int m_wait = 0;
    bool m_armed = false, m_started = false;
    glm::mat4 m_viewProj{1.0f};
    glm::vec3 m_eye{0.0f};

    static bool reddish(const glm::vec3& c) { return c.r > 1.6f * c.g && c.r > 1.6f * c.b && c.r > 0.01f; }
    static bool greenish(const glm::vec3& c) { return c.g > 1.5f * c.r && c.g > 1.5f * c.b && c.g > 0.01f; }
    static float luminance(const glm::vec3& c) { return glm::dot(c, glm::vec3(0.2126f, 0.7152f, 0.0722f)); }
    /// The point of a ball that mirrors `target` towards `eye`.
    static glm::vec3 mirrorOnBall(const glm::vec3& ball, float radius, const glm::vec3& eye, const glm::vec3& target)
    {
        return ball + glm::normalize(glm::normalize(eye - ball) + glm::normalize(target - ball)) * radius;
    }

    float timeout() const override { return 600.0f; }

    void look(Context& ctx, const glm::vec3& eye, const glm::vec3& at = {0.0f, 1.0f, 0.0f})
    {
        m_eye = eye;
        ctx.lookAt(eye, at);
    }

    /// Call first in setup(): the frame reader, and the settings a test changes (put back when it ends).
    void begin(const std::string& probeName)
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_pass = r.graph().findPass<ve::ReflectionProbePass>();
        m_savedSettings = r.settings().reflectionProbes;
        m_savedTaa = r.settings().temporalAA;
        r.settings().temporalAA = false;
        r.settings().reflectionProbes = {};
        r.settings().reflectionProbes.cameraProbe = false;
        m_probe = &probe(probeName, ve::RenderStage::AfterOpaque, 1000, [](ve::Renderer& rr, ve::RenderGraph&) { return rr.sceneColor(); }, 8);
    }

    ~ProbeTest() override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        r.settings().reflectionProbes = m_savedSettings;
        r.settings().temporalAA = m_savedTaa;
    }

    void update(Context& ctx, float) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        if (!m_pass) {
            ctx.fail("the renderer has no ReflectionProbePass");
            return;
        }
        if (!m_started) {
            if (ctx.frame() < 8 || r.compileStatus().busy()) return;
            m_started = true;
            m_steps[0].pose(ctx);
        }
        Step& step = m_steps[m_step];
        if (!m_armed) {
            if (++m_wait < step.frames || r.compileStatus().busy() || !step.settled()) return;
            m_probe->arm();
            m_viewProj = r.frameData().camera.viewProjNoJitter; // (of the frame the probe copies: the pose is older than a frame)
            ctx.screenshot(step.name);
            m_armed = true;
            return;
        }
        if (!m_probe->ready()) return;
        Picture p;
        p.width = m_probe->width();
        p.height = m_probe->height();
        p.px.reserve(size_t(p.width) * p.height);
        const auto* data = static_cast<const uint16_t*>(m_probe->data());
        for (size_t i = 0; i < size_t(p.width) * p.height; ++i)
            p.px.emplace_back(glm::unpackHalf1x16(data[i * 4]), glm::unpackHalf1x16(data[i * 4 + 1]), glm::unpackHalf1x16(data[i * 4 + 2]));
        step.done(ctx, p, m_viewProj);
        m_armed = false;
        m_wait = 0;
        if (++m_step >= m_steps.size()) {
            ctx.pass();
            return;
        }
        m_steps[m_step].pose(ctx);
    }
};

class ReflectionProbeRoom : public ProbeTest {
    static constexpr glm::vec3 kBall{-1.0f, 0.9f, 0.5f};
    static constexpr float kBallRadius = 0.6f;
    static constexpr glm::vec3 kPanel{1.5f, 1.0f, -2.9f}; ///< the green panel's face
    static constexpr float kMirrorTop = 0.115f;

    ve::ReflectionProbe* m_reflection = nullptr;
    ve::DirectionalLight* m_sun = nullptr;
    float m_savedSun = 1.0f;
    glm::vec3 m_ballOff{0.0f}, m_ballOn{0.0f};
    uint32_t m_relightsBefore = 0;

    /// Where on the floor mirror the camera at `eye` sees the green panel.
    static glm::vec3 mirrorPoint(const glm::vec3& eye)
    {
        const glm::vec3 image(kPanel.x, 2.0f * kMirrorTop - kPanel.y, kPanel.z);
        const float t = (eye.y - kMirrorTop) / (eye.y - image.y);
        return eye + (image - eye) * t;
    }
    /// The point of the ball that mirrors, towards `eye`, the middle of the left wall's upper half.
    static glm::vec3 ballSide(const glm::vec3& eye) { return mirrorOnBall(kBall, kBallRadius, eye, {-3.0f, 2.2f, 0.0f}); }

    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        begin("Testbed reflection probe");
        ctx.root().scene().forEach<ve::DirectionalLight>([this](ve::DirectionalLight& l) { m_sun = &l; });
        if (m_sun) m_savedSun = m_sun->intensity;

        // The room: 6 x 3 x 6 m inside, red walls, open towards +Z.
        const glm::vec4 red(0.75f, 0.05f, 0.04f, 1.0f), grey(0.5f, 0.5f, 0.5f, 1.0f);
        box(ctx, "Left wall", {-3.1f, 1.6f, 0.0f}, {0.1f, 1.5f, 3.0f}, red, ve::BodyType::Static, false);
        box(ctx, "Right wall", {3.1f, 1.6f, 0.0f}, {0.1f, 1.5f, 3.0f}, red, ve::BodyType::Static, false);
        box(ctx, "Back wall", {0.0f, 1.6f, -3.1f}, {3.2f, 1.5f, 0.1f}, red, ve::BodyType::Static, false);
        box(ctx, "Ceiling", {0.0f, 3.2f, 0.0f}, {3.2f, 0.1f, 3.2f}, grey, ve::BodyType::Static, false);
        box(ctx, "Floor", {0.0f, 0.05f, 0.0f}, {3.2f, 0.05f, 3.2f}, grey, ve::BodyType::Static, false);
        // A glowing green panel on the back wall, a mirror on the floor, a chrome ball.
        auto glow = r.createStandardMaterial();
        glow->setBaseColor({0.05f, 0.6f, 0.08f, 1.0f}).setEmissive({0.05f, 1.0f, 0.1f}, 2.0f);
        ve::GameObject& panel = ctx.spawn("Panel");
        panel.transform().setPosition(kPanel - glm::vec3(0.0f, 0.0f, 0.05f));
        panel.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube({1.0f, 1.0f, 0.1f})), glow);
        auto chrome = r.createStandardMaterial();
        chrome->setBaseColor({0.95f, 0.95f, 0.95f, 1.0f}).setMetallic(1.0f).setRoughness(0.04f);
        ve::GameObject& mirror = ctx.spawn("Mirror");
        mirror.transform().setPosition({1.0f, kMirrorTop - 0.005f, 0.0f});
        mirror.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube({2.0f, 0.01f, 2.0f})), chrome);
        ve::GameObject& ball = ctx.spawn("Ball");
        ball.transform().setPosition(kBall);
        ball.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::sphere(kBallRadius, 48, 32)), chrome);

        ve::GameObject& room = ctx.spawn("Room probe");
        room.transform().setPosition({0.0f, 1.6f, 0.0f});
        m_reflection = &room.addComponent<ve::ReflectionProbe>();
        m_reflection->size = {6.0f, 3.0f, 6.0f};
        r.settings().reflectionProbes.enabled = false;

        const glm::vec3 first(0.3f, 1.7f, 5.5f), second(2.0f, 2.2f, 5.0f);
        auto lit = [this] { return m_pass && m_reflection && m_pass->ready(m_reflection); };
        m_steps.push_back({"off", [=, this](Context& c) { look(c, first); }, [] { return true; },
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               m_ballOff = p.around(vp, ballSide(m_eye));
                               const glm::vec3 floor = p.around(vp, mirrorPoint(m_eye));
                               c.check("without a probe the ball and the mirror reflect the sky, not the room", !reddish(m_ballOff) && !greenish(floor),
                                       "ball " + fmt(m_ballOff) + ", mirror " + fmt(floor));
                           }});
        m_steps.push_back({"on",
                           [](Context&) { ve::GameObject::renderer().settings().reflectionProbes.enabled = true; },
                           lit,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               m_ballOn = p.around(vp, ballSide(m_eye));
                               const glm::vec3 floor = p.around(vp, mirrorPoint(m_eye));
                               c.check("the probe was captured face by face and lit", m_pass->captures() >= 6 && m_pass->relights() >= 6,
                                       std::to_string(m_pass->captures()) + " faces captured, " + std::to_string(m_pass->relights()) + " lit");
                               c.check("with the probe the ball's side mirrors the red wall", reddish(m_ballOn), "ball " + fmt(m_ballOn) + " (was " + fmt(m_ballOff) + ")");
                               c.check("the floor mirror shows the green panel where a mirror would", greenish(floor), "mirror " + fmt(floor));
                           },
                           60});
        m_steps.push_back({"moved", [=, this](Context& c) { look(c, second); }, lit,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               const glm::vec3 floor = p.around(vp, mirrorPoint(m_eye));
                               c.check("from another place the panel's reflection has moved with the view (box projection)", greenish(floor), "mirror " + fmt(floor));
                           }});
        m_steps.push_back({"dusk",
                           [=, this](Context& c) {
                               look(c, first);
                               if (m_sun) m_sun->intensity = m_savedSun * 0.05f;
                               m_relightsBefore = m_pass->relights();
                           },
                           [this] { return m_pass->relights() >= m_relightsBefore + 24; }, // (the round has lit the cube again, bounce and all)
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               const glm::vec3 side = p.around(vp, ballSide(m_eye));
                               c.check("with the sun nearly gone the reflected wall is darker: the cube is lit again, not captured lit",
                                       luminance(side) < 0.7f * luminance(m_ballOn), "ball " + fmt(side) + " (was " + fmt(m_ballOn) + ")");
                           },
                           60});
    }

    ~ReflectionProbeRoom() override
    {
        if (m_sun) m_sun->intensity = m_savedSun;
    }
};
TB_TEST(ReflectionProbeRoom, "render.reflection_probe",
        "Reflection probes: a room's chrome ball and floor mirror reflect the room (box-projected), and the cube follows the sun");

/// The camera probe: a chrome ball beside a tall red wall in the open, and no ReflectionProbe anywhere.
class CameraProbeWall : public ProbeTest {
    static constexpr glm::vec3 kBall{0.0f, 1.0f, 0.0f};
    static constexpr float kBallRadius = 0.7f;
    static constexpr glm::vec3 kWall{-8.0f, 3.0f, 0.0f}; ///< the wall's middle

    // (a texel of the cube is about 28 cm across there: each holds a pole, none is filled by one)
    static constexpr int kPoles = 66;
    static constexpr float kPoleSpacing = 0.24f, kPoleWidth = 0.08f; ///< a third of the fence is pole

    glm::vec3 m_off{0.0f}, m_on{0.0f};
    uint32_t m_capturesBefore = 0;
    ve::GameObject* m_wall = nullptr;
    std::vector<ve::GameObject*> m_fence;

    glm::vec3 side() const { return mirrorOnBall(kBall, kBallRadius, m_eye, kWall); }

    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        begin("Testbed camera probe");
        m_wall = &box(ctx, "Wall", kWall, {0.3f, 3.0f, 8.0f}, {0.75f, 0.05f, 0.04f, 1.0f}, ve::BodyType::Static, false);
        // The wall's place taken by thin poles, each narrower than a texel of the cube from there.
        for (int i = 0; i < kPoles; ++i) {
            const glm::vec3 at = kWall + glm::vec3(0.0f, 0.0f, (float(i) - 0.5f * float(kPoles - 1)) * kPoleSpacing);
            m_fence.push_back(&box(ctx, "Pole", at, {0.5f * kPoleWidth, 3.0f, 0.5f * kPoleWidth}, {0.75f, 0.05f, 0.04f, 1.0f}, ve::BodyType::Static, false));
            m_fence.back()->setActive(false);
        }
        auto chrome = r.createStandardMaterial();
        chrome->setBaseColor({0.95f, 0.95f, 0.95f, 1.0f}).setMetallic(1.0f).setRoughness(0.04f);
        ve::GameObject& sphere = ctx.spawn("Ball");
        sphere.transform().setPosition(kBall);
        sphere.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::sphere(kBallRadius, 48, 32)), chrome);

        auto shown = [this] { return m_pass->cameraProbeReady(); };
        m_steps.push_back({"off", [this](Context& c) { look(c, {0.0f, 1.5f, 6.0f}, kBall); }, [] { return true; },
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               m_off = p.around(vp, side());
                               c.check("without the camera probe the ball reflects sky and ground, not the wall beside it", !reddish(m_off), "ball " + fmt(m_off));
                           }});
        m_steps.push_back({"on", [](Context&) { ve::GameObject::renderer().settings().reflectionProbes.cameraProbe = true; }, shown,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               const glm::vec3 ball = m_on = p.around(vp, side());
                               c.check("with it the ball's side reflects the red wall", reddish(ball), "ball " + fmt(ball) + " (was " + fmt(m_off) + ")");
                               const glm::vec3 wall = p.around(vp, kWall + glm::vec3(0.3f, -1.0f, -4.0f));
                               const float ratio = luminance(ball) / std::max(luminance(wall), 1e-4f);
                               c.check("as bright as the wall is itself: the cube is lit as the scene is", ratio > 0.7f && ratio < 1.3f,
                                       fmt(ratio) + " of the wall's " + fmt(wall));
                               const glm::vec3 top = p.around(vp, kBall + glm::normalize(glm::vec3(0.0f, 1.0f, 0.35f)) * kBallRadius);
                               c.check("and its top still reflects the sky", !reddish(top) && top.b > 0.02f, "top " + fmt(top));
                           },
                           40});
        m_steps.push_back({"short_range", [](Context&) { ve::GameObject::renderer().settings().reflectionProbes.cameraProbeRange = 3.0f; }, shown,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               const glm::vec3 ball = p.around(vp, side());
                               c.check("a ball beyond the probe's range reflects the sky again", !reddish(ball), "ball " + fmt(ball));
                           }});
        m_steps.push_back({"moved",
                           [this](Context& c) {
                               ve::GameObject::renderer().settings().reflectionProbes.cameraProbeRange = 40.0f;
                               m_capturesBefore = m_pass->captures();
                               look(c, {5.0f, 1.5f, 5.0f}, kBall);
                           },
                           [this] { return m_pass->captures() >= m_capturesBefore + 6 && m_pass->cameraProbeReady(); },
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               const glm::vec3 ball = p.around(vp, side());
                               c.check("the probe followed the camera: captured again from the new place, and the wall is still in the ball",
                                       m_pass->captures() >= m_capturesBefore + 6 && reddish(ball),
                                       std::to_string(m_pass->captures() - m_capturesBefore) + " faces captured, ball " + fmt(ball));
                           },
                           40});
        m_steps.push_back({"fence",
                           [this](Context& c) {
                               m_wall->setActive(false);
                               for (ve::GameObject* pole : m_fence) pole->setActive(true);
                               m_capturesBefore = m_pass->captures();
                               look(c, {0.0f, 1.5f, 6.0f}, kBall); // (as in the first two steps: the same sky is mirrored)
                           },
                           // (12: one whole cube captured after the change, whatever was under way)
                           [this] { return m_pass->captures() >= m_capturesBefore + 12 && m_pass->cameraProbeReady(); },
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               // How far each pixel is from the sky (0) to the wall (1), by its blue.
                               const auto [low, high] = p.range(vp, side(), std::max(1, int(p.width) / 320), [this](const glm::vec3& px) { return (m_off.b - px.b) / (m_off.b - m_on.b); });
                               c.check("a fence of thin poles covers its share of the reflection: no texel all pole, none all sky", low > 0.03f && high < 0.75f,
                                       "cover " + fmt(low) + " to " + fmt(high) + " (poles are " + fmt(kPoleWidth / kPoleSpacing) + " of the fence)");
                           },
                           40});
    }
};
TB_TEST(CameraProbeWall, "render.camera_probe",
        "The camera probe: outside any probe box, a chrome ball near the camera reflects the wall beside it; it has a range and follows the camera");

} // namespace
