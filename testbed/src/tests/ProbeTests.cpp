// Reflection probe test (docs/24-reflection-probes.md): a red room, open at
// the front, with a chrome ball, a mirror on the floor and a glowing green
// panel on the back wall. Frames of SceneColor without the probe and with it.

#include "Probe.hpp"
#include "TestUtil.hpp"

#include <ve/render/Material.hpp>
#include <ve/render/Primitives.hpp>
#include <ve/render/ReflectionProbes.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>

#include <glm/gtc/packing.hpp>

#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace {

using namespace tb;

class ReflectionProbeRoom : public Test {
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
    };
    struct Step {
        const char* name;
        std::function<void(Context&)> pose;                                   ///< set the scene up
        std::function<bool()> settled;                                         ///< wait for this (after `frames`)
        std::function<void(Context&, const Picture&, const glm::mat4&)> done; ///< look at the frame (and the camera's matrix)
        int frames = 8;
    };

    static constexpr glm::vec3 kBall{-1.0f, 0.9f, 0.5f};
    static constexpr float kBallRadius = 0.6f;
    static constexpr glm::vec3 kPanel{1.5f, 1.0f, -2.9f}; ///< the green panel's face
    static constexpr float kMirrorTop = 0.115f;

    TextureProbe* m_probe = nullptr;
    ve::ReflectionProbePass* m_pass = nullptr;
    ve::ReflectionProbe* m_reflection = nullptr;
    ve::DirectionalLight* m_sun = nullptr;
    ve::ReflectionProbeSettings m_savedSettings;
    bool m_savedTaa = false;
    float m_savedSun = 1.0f;
    std::vector<Step> m_steps;
    size_t m_step = 0;
    int m_wait = 0;
    bool m_armed = false, m_started = false;
    glm::mat4 m_viewProj{1.0f};
    glm::vec3 m_eye{0.0f};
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
    static glm::vec3 ballSide(const glm::vec3& eye)
    {
        const glm::vec3 wall(-3.0f, 2.2f, 0.0f);
        return kBall + glm::normalize(glm::normalize(eye - kBall) + glm::normalize(wall - kBall)) * kBallRadius;
    }
    static bool reddish(const glm::vec3& c) { return c.r > 1.6f * c.g && c.r > 1.6f * c.b && c.r > 0.01f; }
    static bool greenish(const glm::vec3& c) { return c.g > 1.5f * c.r && c.g > 1.5f * c.b && c.g > 0.01f; }
    static float luminance(const glm::vec3& c) { return glm::dot(c, glm::vec3(0.2126f, 0.7152f, 0.0722f)); }

    float timeout() const override { return 600.0f; }

    void look(Context& ctx, const glm::vec3& eye)
    {
        m_eye = eye;
        ctx.lookAt(eye, {0.0f, 1.0f, 0.0f});
    }

    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        m_pass = r.graph().findPass<ve::ReflectionProbePass>();
        m_savedSettings = r.settings().reflectionProbes;
        m_savedTaa = r.settings().temporalAA;
        r.settings().temporalAA = false;
        r.settings().reflectionProbes = {};
        m_probe = &probe("Testbed reflection probe", ve::RenderStage::AfterOpaque, 1000,
                         [](ve::Renderer& rr, ve::RenderGraph&) { return rr.sceneColor(); }, 8);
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
        ve::Renderer& r = ve::GameObject::renderer();
        r.settings().reflectionProbes = m_savedSettings;
        r.settings().temporalAA = m_savedTaa;
        if (m_sun) m_sun->intensity = m_savedSun;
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
TB_TEST(ReflectionProbeRoom, "render.reflection_probe",
        "Reflection probes: a room's chrome ball and floor mirror reflect the room (box-projected), and the cube follows the sun");

} // namespace
