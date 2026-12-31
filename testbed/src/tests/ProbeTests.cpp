// Reflection probe tests (docs/24-reflection-probes.md), on frames of
// SceneColor. A red room, open at the front, with a chrome ball, a mirror on
// the floor and a glowing green panel on the back wall: without its
// ReflectionProbe and with it. And a chrome ball beside a red wall in the
// open: without the camera probe and with it. And what lights a cube: a sealed
// room with lamps, copper, and a shaft of sun.

#include "Probe.hpp"
#include "TestUtil.hpp"

#include <ve/render/Material.hpp>
#include <ve/render/Primitives.hpp>
#include <ve/render/ReflectionProbes.hpp>
#include <ve/world/Terrain.hpp>
#include <vfx/ScreenSpaceReflections.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>
#include <ve/core/Engine.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/world/ProbeCook.hpp>
#include <ve/world/ProbePlacement.hpp>

#include <glm/gtc/packing.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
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
        if (m_pass) m_pass->setStore({}); // (every test captures its own cubes)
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

/// ScreenSpaceReflectionsPass by the material that mirrors: a floor of gold, in front of a glowing white wall, mirrors it
/// as gold does (nearly all of it, coloured). And with ray tracing, by the material that is hit: a chrome wall mirrors a
/// sheet of gold and textured ground, both behind the camera, in their own colours.
class ReflectedMaterials : public ProbeTest {
    static constexpr float kGround = 60.0f; ///< (above the testbed's own ground)
    static constexpr glm::vec3 kGold{1.0f, 0.78f, 0.34f};
    static constexpr float kPlate = kGround + 0.1f; ///< the gold floor's top
    static constexpr float kMirror = -1.95f;        ///< the chrome wall's face (z)
    std::filesystem::path m_file = std::filesystem::temp_directory_path() / "ve_testbed_orange.tga";
    vfx::ScreenSpaceReflectionsPass* m_ssr = nullptr;
    std::string m_added;
    bool m_enabled = true;

    /// Where the camera sees `target` in the chrome wall.
    glm::vec3 inMirror(const glm::vec3& target) const
    {
        const glm::vec3 image(target.x, target.y, 2.0f * kMirror - target.z);
        return m_eye + (image - m_eye) * ((m_eye.z - kMirror) / (m_eye.z - image.z));
    }
    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        begin("Testbed reflected materials");
        m_ssr = r.graph().findPass<vfx::ScreenSpaceReflectionsPass>();
        if (!m_ssr) {
            m_ssr = &r.graph().addPass<vfx::ScreenSpaceReflectionsPass>();
            m_added = m_ssr->name();
        }
        m_enabled = std::exchange(m_ssr->enabled, true);

        // The ground: green by its biome, orange by its texture (a 2 x 2 TGA: 18 bytes of header, then BGR).
        std::vector<uint8_t> tga{0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 24, 0};
        for (int i = 0; i < 4; ++i) tga.insert(tga.end(), {20, 110, 230});
        std::ofstream(m_file, std::ios::binary).write(reinterpret_cast<const char*>(tga.data()), std::streamsize(tga.size()));
        ve::Terrain& terrain = ctx.spawn<ve::Terrain>();
        terrain.setName("Terrain");
        terrain.size = 128.0f;
        terrain.baseHeight = kGround;
        terrain.noiseAmplitude = 0.0f;
        terrain.waves = glm::vec3(0.0f);
        terrain.borderHeight = 0.0f;
        terrain.borderNoise = 0.0f;
        terrain.biomes[0].color = terrain.biomes[0].color2 = {0.05f, 0.6f, 0.05f};
        terrain.biomes[0].material.albedo = m_file.string();

        const auto block = [&](const char* name, const glm::vec3& at, const glm::vec3& size, std::shared_ptr<ve::Material> mat) {
            ve::GameObject& o = ctx.spawn(name);
            o.transform().setPosition(at);
            o.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(size)), std::move(mat));
        };
        auto gold = r.createStandardMaterial(), chrome = r.createStandardMaterial(), glow = r.createStandardMaterial();
        gold->setBaseColor(glm::vec4(kGold, 1.0f)).setMetallic(1.0f).setRoughness(0.05f);
        chrome->setBaseColor({0.95f, 0.95f, 0.95f, 1.0f}).setMetallic(1.0f).setRoughness(0.04f);
        glow->setBaseColor({0.0f, 0.0f, 0.0f, 1.0f}).setRoughness(1.0f).setEmissive({1.0f, 1.0f, 1.0f}, 1.0f);
        block("Gold floor", {0.0f, kPlate - 0.05f, 0.0f}, {4.0f, 0.1f, 4.0f}, gold);
        block("Glowing wall", {0.0f, kGround + 1.5f, -2.1f}, {4.0f, 3.0f, 0.2f}, glow);
        block("Chrome wall", {20.0f, kGround + 1.5f, kMirror - 0.1f}, {8.0f, 3.0f, 0.2f}, chrome);
        block("Gold sheet", {18.0f, kGround + 1.5f, 10.0f}, {2.5f, 2.5f, 0.1f}, gold);

        m_steps.push_back({"gold_floor", [this](Context& c) { look(c, {0.0f, kGround + 2.2f, 5.0f}, {0.0f, kGround + 0.7f, -1.0f}); }, [] { return true; },
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               const glm::vec3 target(0.0f, kGround + 1.2f, -2.0f), image(0.0f, 2.0f * kPlate - target.y, target.z);
                               const glm::vec3 at = m_eye + (image - m_eye) * ((m_eye.y - kPlate) / (m_eye.y - image.y));
                               const glm::vec3 seen = p.around(vp, at), share = seen / glm::max(p.around(vp, target), glm::vec3(1e-3f));
                               c.check("gold mirrors nearly all of the light, in its colour", std::abs(share.r - kGold.r) < 0.2f && std::abs(share.g - kGold.g) < 0.2f &&
                                       std::abs(share.b - kGold.b) < 0.2f, fmt(share) + " of the wall's, gold is " + fmt(kGold));
                           }, 60});
        m_steps.push_back({"behind_the_camera", [this](Context& c) { look(c, {20.0f, kGround + 1.8f, 4.0f}, {20.0f, kGround + 1.0f, -2.0f}); }, [] { return true; },
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               if (!m_ssr->rayTraced()) return; // (the depth buffer has nothing from behind the camera)
                               const glm::vec3 ground = p.around(vp, {21.0f, kGround, 0.5f}), mirrored = p.around(vp, inMirror({22.0f, kGround, 9.0f}));
                               const auto redness = [](const glm::vec3& v) { return v.r / std::max(v.g, 1e-4f); };
                               c.check("the ground in the mirror has its texture's colour, not its biome's",
                                       redness(ground) > 1.5f && redness(mirrored) > 0.7f * redness(ground) && luminance(mirrored) > 0.5f * luminance(ground) &&
                                       luminance(mirrored) < 1.6f * luminance(ground), "mirrored " + fmt(mirrored) + ", seen " + fmt(ground));
                               const glm::vec3 sheet = p.around(vp, inMirror({18.0f, kGround + 1.5f, 9.95f}));
                               c.check("the gold sheet in the mirror shines golden", sheet.r > 1.1f * sheet.g && sheet.g > 1.3f * sheet.b && luminance(sheet) > 0.05f, fmt(sheet));
                           }, 60});
    }
    ~ReflectedMaterials() override
    {
        if (m_ssr) m_ssr->enabled = m_enabled;
        if (!m_added.empty()) ve::GameObject::renderer().graph().removePass(m_added);
        std::error_code ec;
        std::filesystem::remove(m_file, ec);
    }
};
TB_TEST(ReflectedMaterials, "render.reflected_materials", "Reflections by material: a gold floor mirrors in its colour; with ray tracing gold and textured ground are mirrored in theirs");

/// What lights a probe's cube: a sealed grey room with lamps only (in view, behind the camera, behind a screen),
/// a sheet of copper on its wall, then one shaft of sun through its roof.
class ProbeLighting : public ProbeTest {
    static constexpr glm::vec3 kBall{0.0f, 1.0f, -1.0f};
    static constexpr float kBallRadius = 0.6f;
    static constexpr glm::vec3 kNear{-4.0f, 1.3f, -2.0f};   ///< on the left wall, in view: the first lamp's light on it
    static constexpr glm::vec3 kCopper{-3.95f, 1.3f, 0.2f}; ///< on the copper sheet's face
    static constexpr glm::vec3 kFar{-4.0f, 1.2f, 6.5f};     ///< on the left wall behind the camera
    static constexpr glm::vec3 kPatch{-2.2f, 0.1f, 1.0f};   ///< on the floor, where the sun comes in
    static constexpr glm::vec3 kSunTravels{-0.45f, -1.0f, 0.0f};

    ve::ReflectionProbe* m_reflection = nullptr;
    ve::DirectionalLight* m_sun = nullptr;
    float m_savedSun = 1.0f;
    glm::quat m_savedTurn{1.0f, 0.0f, 0.0f, 0.0f};
    ve::PointLight *m_lamp = nullptr, *m_behind = nullptr;
    ve::GameObject *m_screen = nullptr, *m_plug = nullptr, *m_shade = nullptr;
    glm::vec3 m_dark{0.0f}, m_red{0.0f}, m_shaft{0.0f};
    uint32_t m_capturesBefore = 0, m_relightsBefore = 0;

    glm::vec3 inBall(const glm::vec3& target) const { return mirrorOnBall(kBall, kBallRadius, m_eye, target); }
    /// Notes the counters: settled() is true once the cube was lit again since (and captured again, if asked to).
    void change(bool recapture)
    {
        if (recapture) m_pass->invalidate();
        m_capturesBefore = m_pass->captures() + (recapture ? 6 : 0);
        m_relightsBefore = m_pass->relights();
    }
    bool settled() const
    {
        return m_pass->ready(m_reflection) && m_pass->captures() >= m_capturesBefore && m_pass->relights() >= m_relightsBefore + 24;
    }

    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        begin("Testbed probe lighting");
        ctx.root().scene().forEach<ve::DirectionalLight>([this](ve::DirectionalLight& l) { m_sun = &l; });
        if (m_sun) {
            m_savedSun = m_sun->intensity;
            m_savedTurn = m_sun->transform().rotation();
            m_sun->intensity = 0.0f;
        }
        // The room: x -4..4, y 0.1..3.1, z -3..9 inside, dark enough that what bounces around in it is
        // little (the walls themselves show the lamps only, the cube the bounce too). Its roof has a hole (1.2 m, plugged at first).
        const glm::vec4 grey(0.25f, 0.25f, 0.25f, 1.0f);
        const auto wall = [&](const glm::vec3& at, const glm::vec3& half) { box(ctx, "Wall", at, half, grey, ve::BodyType::Static, false); };
        wall({-4.1f, 1.6f, 3.0f}, {0.1f, 1.7f, 6.2f});
        wall({4.1f, 1.6f, 3.0f}, {0.1f, 1.7f, 6.2f});
        wall({0.0f, 1.6f, -3.1f}, {4.2f, 1.7f, 0.1f});
        wall({0.0f, 1.6f, 9.1f}, {4.2f, 1.7f, 0.1f});
        wall({0.0f, 0.05f, 3.0f}, {4.2f, 0.05f, 6.2f});
        const glm::vec3 hole = kPatch - kSunTravels * 3.1f; // (the middle of the roof's thickness, 0.2 m)
        wall({0.0f, 3.2f, 0.5f * (-3.2f + hole.z - 0.6f)}, {4.2f, 0.1f, 0.5f * (hole.z - 0.6f + 3.2f)});
        wall({0.0f, 3.2f, 0.5f * (9.2f + hole.z + 0.6f)}, {4.2f, 0.1f, 0.5f * (9.2f - hole.z - 0.6f)});
        wall({0.5f * (-4.2f + hole.x - 0.6f), 3.2f, hole.z}, {0.5f * (hole.x - 0.6f + 4.2f), 0.1f, 0.6f});
        wall({0.5f * (4.2f + hole.x + 0.6f), 3.2f, hole.z}, {0.5f * (4.2f - hole.x - 0.6f), 0.1f, 0.6f});
        m_plug = &box(ctx, "Plug", hole, {0.6f, 0.1f, 0.6f}, grey, ve::BodyType::Static, false);
        // High above the roof, in the sun's way to the hole: no ray from the probe's point through the hole meets it.
        m_shade = &box(ctx, "Shade", kPatch - kSunTravels * 8.0f, {1.5f, 0.1f, 1.5f}, grey, ve::BodyType::Static, false);
        m_shade->setActive(false);
        // Between the second lamp and the wall it lights, away from the line to the probe and to the ball.
        m_screen = &box(ctx, "Screen", {-3.0f, 1.9f, 6.5f}, {0.05f, 0.5f, 0.8f}, grey, ve::BodyType::Static, false);
        m_screen->setActive(false);

        auto copper = r.createStandardMaterial();
        copper->setBaseColor({0.95f, 0.45f, 0.25f, 1.0f}).setMetallic(1.0f).setRoughness(0.5f);
        ve::GameObject& sheet = ctx.spawn("Copper sheet");
        sheet.transform().setPosition(kCopper - glm::vec3(0.025f, 0.0f, 0.0f));
        sheet.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube({0.05f, 1.8f, 1.8f})), copper);
        auto chrome = r.createStandardMaterial();
        chrome->setBaseColor({0.95f, 0.95f, 0.95f, 1.0f}).setMetallic(1.0f).setRoughness(0.04f);
        ve::GameObject& ball = ctx.spawn("Ball");
        ball.transform().setPosition(kBall);
        ball.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::sphere(kBallRadius, 64, 48)), chrome);

        const auto lamp = [&](const char* name, const glm::vec3& at, const glm::vec3& colour, float intensity, float range) {
            ve::GameObject& o = ctx.spawn(name);
            o.transform().setPosition(at);
            auto& l = o.addComponent<ve::PointLight>();
            l.color = colour;
            l.intensity = intensity;
            l.range = range;
            l.castShadows = true;
            return &l;
        };
        m_lamp = lamp("Lamp", {-2.0f, 2.4f, -1.2f}, {1.0f, 1.0f, 1.0f}, 18.0f, 9.0f);
        m_behind = lamp("Lamp behind", {-2.0f, 2.6f, 6.5f}, {1.0f, 0.05f, 0.03f}, 18.0f, 3.4f); // (reaches z 3.1: the camera is at 2.5 and looks away)
        m_behind->enabled = false;

        // Nothing but the lamps: no sky light on the walls.
        ve::GameObject& room = ctx.spawn("Room");
        room.transform().setPosition({0.0f, 1.6f, 3.0f});
        room.addComponent<ve::AmbientProbe>().size = {8.4f, 3.4f, 12.4f};
        room.getComponent<ve::AmbientProbe>()->intensity = 0.0f;
        m_reflection = &room.addComponent<ve::ReflectionProbe>();
        m_reflection->size = {8.0f, 3.0f, 12.0f};
        m_reflection->captureOffset = {0.0f, 0.0f, -2.0f};

        const auto wait = [this] { return settled(); };
        m_steps.push_back({"lamp", [this](Context& c) { look(c, {0.0f, 1.5f, 2.5f}, {-0.8f, 1.1f, -1.0f}); change(false); }, wait,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               const glm::vec3 seen = p.around(vp, inBall(kNear), 1), real = p.around(vp, kNear + glm::vec3(0.02f, 0.0f, 0.0f));
                               const float ratio = luminance(seen) / std::max(luminance(real), 1e-4f);
                               c.check("a wall lit by a lamp alone is reflected as bright as it is", luminance(real) > 0.02f && ratio > 0.7f && ratio < 1.3f,
                                       fmt(ratio) + " of the wall's " + fmt(real));
                               const glm::vec3 sheen = p.around(vp, inBall(kCopper), 1);
                               c.check("a sheet of copper beside it is reflected as copper", sheen.r > 1.4f * sheen.g && sheen.g > 1.2f * sheen.b && luminance(sheen) > 0.01f,
                                       "copper " + fmt(sheen) + ", wall " + fmt(seen));
                           },
                           40});
        m_steps.push_back({"dark", [this](Context&) { m_lamp->enabled = false; change(false); }, wait,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               m_dark = p.around(vp, inBall(kFar), 1);
                               c.check("with the lamp off the reflected room is dark: nothing of its light was captured", luminance(m_dark) < 0.005f, "ball " + fmt(m_dark));
                           }});
        m_steps.push_back({"behind", [this](Context&) { m_behind->enabled = true; change(false); }, wait,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               m_red = p.around(vp, inBall(kFar), 1);
                               const ve::FrameData& f = ve::GameObject::renderer().frameData();
                               c.check("a lamp behind the camera, reaching nothing in view, lights what the ball reflects", reddish(m_red), "ball " + fmt(m_red));
                               c.check("and is lit for the probes only: the view's own lights don't count it", f.probeLights == 1 && f.globals.lightCounts.y == 0,
                                       std::to_string(f.globals.lightCounts.y) + " in view, " + std::to_string(f.probeLights) + " with the probes'");
                           }});
        m_steps.push_back({"screen", [this](Context&) { m_screen->setActive(true); change(true); }, wait,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               const glm::vec3 shaded = p.around(vp, inBall(kFar), 1);
                               c.check("a screen before that lamp shades the reflected wall", luminance(shaded) < 0.35f * luminance(m_red),
                                       "ball " + fmt(shaded) + " (was " + fmt(m_red) + ")");
                           }});
        m_steps.push_back({"sun",
                           [this](Context&) {
                               m_behind->enabled = false;
                               m_plug->setActive(false);
                               if (m_sun) {
                                   m_sun->intensity = 8.0f;
                                   m_sun->transform().setRotation(glm::quatLookAt(glm::normalize(kSunTravels), glm::vec3(0.0f, 0.0f, 1.0f)));
                               }
                               change(true);
                           },
                           wait,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               m_shaft = p.around(vp, inBall(kPatch), 1);
                               const glm::vec3 beside = p.around(vp, inBall({2.2f, 0.1f, 1.0f}), 1);
                               c.check("the sun through a hole in the roof lies on the reflected floor, there only", luminance(m_shaft) > 0.15f && luminance(m_shaft) > 4.0f * luminance(beside),
                                       "patch " + fmt(m_shaft) + ", beside it " + fmt(beside));
                           }});
        m_steps.push_back({"shade", [this](Context&) { m_shade->setActive(true); change(true); }, wait,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               const glm::vec3 patch = p.around(vp, inBall(kPatch), 1);
                               c.check("something the probe can't see, high over the roof, takes it away: the sun's own shadow maps are asked", luminance(patch) < 0.25f * luminance(m_shaft),
                                       "patch " + fmt(patch) + " (was " + fmt(m_shaft) + ")");
                           }});
    }

    ~ProbeLighting() override
    {
        if (!m_sun) return;
        m_sun->intensity = m_savedSun;
        m_sun->transform().setRotation(m_savedTurn);
    }
};
TB_TEST(ProbeLighting, "render.probe_lighting",
        "What lights a reflection probe: lamps (also behind the camera, with shadows), metals as metal, the sun with the shadow maps' own shadows");

/// A closed room whose walls glow: what a probe's cube sheds on the floor is
/// compared with the same integral worked out here.
class ProbeDiffuse : public ProbeTest {
    static constexpr glm::vec3 kHalf{4.0f, 1.5f, 3.0f}, kMiddle{0.0f, 1.6f, 0.0f};
    static constexpr glm::vec3 kBall{1.2f, 1.2f, -1.2f};
    static constexpr float kGlow = 1.0f, kAllGlow = 0.3f, kAlbedo = 0.5f;

    ve::ReflectionProbe* m_reflection = nullptr;
    ve::AmbientProbe* m_ambient = nullptr;
    ve::DirectionalLight* m_sun = nullptr;
    float m_savedSun = 1.0f;
    ve::GameObject* m_ceiling = nullptr;
    std::shared_ptr<ve::StandardMaterial> m_walls[6]; ///< -X, +X, floor, ceiling, -Z, +Z
    glm::vec3 m_byHand{0.0f};
    uint32_t m_capturesBefore = 0, m_relightsBefore = 0;

    static glm::vec3 floorAt(float x, float z = 0.6f) { return {x, kMiddle.y - kHalf.y, z}; }
    /// What the left wall alone, glowing with radiance 1, sheds on the floor there (a white surface's radiance).
    static float fromLeftWall(const glm::vec3& at)
    {
        int hits = 0;
        const int n = 20000;
        for (int i = 0; i < n; ++i) {
            const float u = (float(i) + 0.5f) / float(n), a = float(i) * 2.39996323f, r = std::sqrt(u);
            const glm::vec3 d(r * std::cos(a), std::sqrt(1.0f - u), r * std::sin(a)); // (cosine-weighted about +Y)
            if (d.x >= 0.0f) continue;
            const glm::vec3 hit = at + d * ((-kHalf.x - at.x) / d.x);
            if (hit.y < kMiddle.y + kHalf.y && std::abs(hit.z) < kHalf.z) ++hits;
        }
        return float(hits) / float(n);
    }
    void change()
    {
        m_pass->invalidate();
        m_capturesBefore = m_pass->captures() + 6;
        m_relightsBefore = m_pass->relights();
    }
    bool settled() const
    {
        return m_pass->ready(m_reflection) && m_pass->captures() >= m_capturesBefore && m_pass->relights() >= m_relightsBefore + 24;
    }

    void setup(Context& ctx) override
    {
        ve::Renderer& r = ve::GameObject::renderer();
        begin("Testbed probe diffuse");
        r.settings().reflectionProbes.relightFaces = 6;
        ctx.root().scene().forEach<ve::DirectionalLight>([this](ve::DirectionalLight& l) { m_sun = &l; });
        if (m_sun) {
            m_savedSun = m_sun->intensity;
            m_sun->intensity = 0.0f;
        }
        for (int i = 0; i < 6; ++i) {
            const int axis = i / 2;
            glm::vec3 half = kHalf + 0.2f, at = kMiddle;
            half[axis] = 0.1f;
            at[axis] += (i % 2 ? 1.0f : -1.0f) * (kHalf[axis] + 0.1f);
            m_walls[i] = r.createStandardMaterial();
            m_walls[i]->setBaseColor(i == 2 ? glm::vec4(kAlbedo, kAlbedo, kAlbedo, 1.0f) : glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)).setRoughness(1.0f);
            m_walls[i]->setEmissive({1.0f, 1.0f, 1.0f}, i == 0 ? kGlow : 0.0f);
            ve::GameObject& wall = ctx.spawn("Wall");
            wall.transform().setPosition(at);
            wall.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube(half * 2.0f)), m_walls[i]);
            if (i == 3) m_ceiling = &wall;
        }
        auto grey = r.createStandardMaterial();
        grey->setBaseColor({kAlbedo, kAlbedo, kAlbedo, 1.0f}).setRoughness(1.0f);
        ve::GameObject& ball = ctx.spawn("Ball");
        ball.transform().setPosition(kBall);
        ball.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::sphere(0.25f, 32, 24)), grey);

        ve::GameObject& room = ctx.spawn("Room");
        room.transform().setPosition(kMiddle);
        m_ambient = &room.addComponent<ve::AmbientProbe>();
        m_ambient->size = kHalf * 2.0f + 0.2f;
        m_ambient->intensity = 0.0f;
        m_reflection = &room.addComponent<ve::ReflectionProbe>();
        m_reflection->size = kHalf * 2.0f;

        r.settings().reflectionProbes.diffuse = false;
        const auto wait = [this] { return settled(); };
        const glm::vec3 eye(0.0f, 2.8f, 2.8f), at(0.0f, 0.3f, -0.4f);
        m_steps.push_back({"off", [=, this](Context& c) { look(c, eye, at); }, wait,
                           [](Context& c, const Picture& p, const glm::mat4& vp) {
                               const float floor = luminance(p.around(vp, floorAt(0.0f)));
                               c.check("without the probe's light a room with a glowing wall is dark (its AmbientProbe is black)", floor < 0.03f, "floor " + fmt(floor));
                           }});
        m_steps.push_back({"on", [](Context&) { ve::GameObject::renderer().settings().reflectionProbes.diffuse = true; }, wait,
                           [](Context& c, const Picture& p, const glm::mat4& vp) {
                               float seen[3], due[3];
                               std::string all;
                               bool near = true;
                               for (int i = 0; i < 3; ++i) {
                                   const glm::vec3 spot = floorAt(-1.8f + 1.8f * float(i));
                                   seen[i] = luminance(p.around(vp, spot));
                                   due[i] = kAlbedo * kGlow * fromLeftWall(spot);
                                   if (i < 2) near = near && std::abs(seen[i] - due[i]) < 0.25f * due[i];
                                   all += (i ? ", " : "") + fmt(seen[i]) + " (due " + fmt(due[i]) + ")";
                               }
                               c.check("with it the glowing wall lights the floor by about what it should, up to the middle of the room", near, all);
                               // (One cube for the room: far from the capture point, what comes in at a low angle from the far wall is lost.
                               // A known limit, docs/24-reflection-probes.md; what is lost is little beside the light near that wall.)
                               c.check("and what is missing at the far end is little", std::abs(seen[2] - due[2]) < 0.2f * due[0], fmt(due[2] - seen[2]) + " missing");
                               c.check("and lights it more nearby than across the room", seen[0] > 1.7f * seen[2], fmt(seen[0] / std::max(seen[2], 1e-4f)) + " times");
                           }});
        m_steps.push_back({"furnace",
                           [this](Context&) {
                               for (auto& w : m_walls) w->setBaseColor({0.0f, 0.0f, 0.0f, 1.0f}).setEmissive({1.0f, 1.0f, 1.0f}, kAllGlow);
                               change();
                           },
                           wait,
                           [](Context& c, const Picture& p, const glm::mat4& vp) {
                               const float sent = luminance(p.around(vp, kBall, 1)), wall = luminance(p.around(vp, {-1.0f, 1.6f, -3.0f}));
                               const float share = sent / std::max(wall, 1e-4f);
                               c.check("where every wall glows alike, a ball sends back its albedo's share", share > 0.9f * kAlbedo && share < 1.15f * kAlbedo,
                                       fmt(share) + " of the walls' " + fmt(wall) + " (albedo " + fmt(kAlbedo) + ")");
                           }});
        m_steps.push_back({"roofless",
                           [this](Context&) {
                               for (auto& w : m_walls) w->setBaseColor({kAlbedo, kAlbedo, kAlbedo, 1.0f}).setEmissive({1.0f, 1.0f, 1.0f}, 0.0f);
                               m_ceiling->setActive(false);
                               change();
                           },
                           wait,
                           [](Context& c, const Picture& p, const glm::mat4& vp) {
                               const float floor = luminance(p.around(vp, floorAt(0.0f)));
                               const float open = kAlbedo * luminance(glm::vec3(ve::GameObject::renderer().frameData().globals.ambientSky));
                               c.check("without its roof the sky lights the floor, less than open ground", floor > 0.2f * open && floor < 1.05f * open,
                                       "floor " + fmt(floor) + ", open ground " + fmt(open));
                           }});
        m_steps.push_back({"roofed", [this](Context&) { m_ceiling->setActive(true); change(); }, wait,
                           [](Context& c, const Picture& p, const glm::mat4& vp) {
                               const float floor = luminance(p.around(vp, floorAt(0.0f)));
                               c.check("under the roof, nothing glowing, it is dark", floor < 0.005f, "floor " + fmt(floor));
                           }});
        m_steps.push_back({"by_hand",
                           [this](Context&) {
                               m_ambient->intensity = 1.0f;
                               m_reflection->diffuse = 0.0f;
                               change();
                           },
                           wait,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               m_byHand = p.around(vp, floorAt(0.0f));
                               c.check("a probe with `diffuse` 0 leaves the room to its AmbientProbe", luminance(m_byHand) > 0.02f, "floor " + fmt(m_byHand));
                           }});
    }

    ~ProbeDiffuse() override
    {
        if (m_sun) m_sun->intensity = m_savedSun;
    }
};
TB_TEST(ProbeDiffuse, "render.probe_diffuse",
        "Reflection probes light their rooms: a glowing wall on the floor by the integral, a white furnace, the sky through a missing roof, diffuse 0 for an AmbientProbe by hand");

/// A probe's cube kept in files: captured once, then loaded; captured again
/// when what stands around it changed; at 32, 64 and 128 texels a face.
class ProbeFiles : public ProbeTest {
    static constexpr glm::vec3 kBall{0.0f, 1.3f, 0.5f};
    static constexpr float kBallRadius = 0.7f;
    static constexpr glm::vec3 kWall{-3.0f, 1.8f, 0.0f}; ///< the coloured wall's middle
    static constexpr glm::vec3 kMirror{0.0f, 0.12f, 0.0f}; ///< on the floor: shows the back wall and its thin glowing bars

    std::filesystem::path m_dir;
    ve::ReflectionProbe* m_reflection = nullptr;
    ve::GameObject* m_wall = nullptr;
    glm::vec3 m_captured{0.0f};
    uint32_t m_captures = 0, m_loads = 0;
    float m_contrast64 = 0.0f;
    int m_idle = 0;
    bool m_editing = false;

    ve::AssetManager::CookOptions options(bool write) const
    {
        ve::AssetManager::CookOptions o;
        o.cacheDir = m_dir;
        o.cookOnDemand = write;
        return o;
    }
    /// As a new run of the program would: nothing in memory, only the files.
    void restart(bool write)
    {
        m_idle = 0;
        m_captures = m_pass->captures();
        m_loads = m_pass->loads();
        m_pass->setStore(ve::probe_cook::store(options(write)));
    }
    /// The cube is there, kept, and its light has gone round a few times (the bounce adds up).
    bool idle()
    {
        m_idle = m_pass->ready(m_reflection) && !m_pass->busy() ? m_idle + 1 : 0;
        return m_idle > 15;
    }
    std::string counts() const
    {
        return std::to_string(m_pass->captures() - m_captures) + " faces captured, " + std::to_string(m_pass->loads() - m_loads) + " cubes loaded";
    }
    bool did(uint32_t faces, uint32_t cubes) const { return m_pass->captures() - m_captures == faces && m_pass->loads() - m_loads == cubes; }
    glm::vec3 seen(const Picture& p, const glm::mat4& vp, const glm::vec3& what) const { return p.around(vp, mirrorOnBall(kBall, kBallRadius, m_eye, what), 1); }
    /// How much the glowing bars stand out from the wall between them, in the mirror.
    float contrast(const Picture& p, const glm::mat4& vp) const
    {
        const auto [low, high] = p.range(vp, kMirror, 6, [](const glm::vec3& c) { return c.g; });
        return (high - low) / std::max(high + low, 1e-4f);
    }
    ve::GameObject& still(Context& ctx, const std::string& name, const glm::vec3& at, const glm::vec3& half, const glm::vec4& colour)
    {
        ve::GameObject& o = box(ctx, name, at, half, colour, ve::BodyType::Static, false);
        o.setStatic(true);
        return o;
    }
    static void paint(ve::GameObject& o, const glm::vec4& colour)
    {
        auto* mr = o.getComponent<ve::MeshRenderer>();
        static_cast<ve::StandardMaterial&>(*mr->materials[0]).setBaseColor(colour);
        mr->refresh();
    }

    void setup(Context& ctx) override
    {
        begin("Testbed probe files");
        ve::Renderer& r = ve::GameObject::renderer();
        m_dir = std::filesystem::temp_directory_path() / "ve_testbed_probe_files";
        std::filesystem::remove_all(m_dir);

        const glm::vec4 grey(0.5f, 0.5f, 0.5f, 1.0f), red(0.75f, 0.05f, 0.04f, 1.0f), blue(0.05f, 0.08f, 0.75f, 1.0f);
        m_wall = &still(ctx, "Wall", {-3.1f, 1.6f, 0.0f}, {0.1f, 1.5f, 3.0f}, red);
        still(ctx, "Right wall", {3.1f, 1.6f, 0.0f}, {0.1f, 1.5f, 3.0f}, grey);
        still(ctx, "Back wall", {0.0f, 1.6f, -3.1f}, {3.2f, 1.5f, 0.1f}, grey);
        still(ctx, "Ceiling", {0.0f, 3.2f, 0.0f}, {3.2f, 0.1f, 3.2f}, grey);
        still(ctx, "Floor", {0.0f, 0.05f, 0.0f}, {3.2f, 0.05f, 3.2f}, grey);
        auto glow = r.createStandardMaterial();
        glow->setBaseColor({0.05f, 0.6f, 0.08f, 1.0f}).setEmissive({0.05f, 1.0f, 0.1f}, 2.0f);
        auto bar = ve::Mesh::create(r, ve::primitives::cube({0.06f, 3.0f, 0.02f}));
        for (int i = -12; i <= 12; ++i) {
            ve::GameObject& o = ctx.spawn("Bar");
            o.transform().setPosition({float(i) * 0.12f, 1.6f, -2.99f});
            o.addComponent<ve::MeshRenderer>(bar, glow);
            o.setStatic(true);
        }
        auto chrome = r.createStandardMaterial();
        chrome->setBaseColor({0.95f, 0.95f, 0.95f, 1.0f}).setMetallic(1.0f).setRoughness(0.02f);
        ve::GameObject& ball = ctx.spawn("Ball");
        ball.transform().setPosition(kBall);
        ball.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::sphere(kBallRadius, 96, 64)), chrome);
        ve::GameObject& mirror = ctx.spawn("Mirror");
        mirror.transform().setPosition(kMirror - glm::vec3(0.0f, 0.005f, 0.0f));
        mirror.addComponent<ve::MeshRenderer>(ve::Mesh::create(r, ve::primitives::cube({1.0f, 0.01f, 1.5f})), chrome);
        ve::GameObject& room = ctx.spawn("Room probe");
        room.transform().setPosition({0.0f, 1.6f, 0.0f});
        m_reflection = &room.addComponent<ve::ReflectionProbe>();
        m_reflection->size = {6.0f, 3.0f, 6.0f};
        m_reflection->captureOffset = {0.0f, 0.9f, -0.5f};
        r.settings().reflectionProbes.relightFaces = 6;
        restart(true);

        const auto wait = [this] { return idle(); };
        m_steps.push_back({"captured", [this](Context& c) { look(c, {0.0f, 1.6f, 3.6f}, kBall); }, wait,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               m_captured = seen(p, vp, kWall);
                               size_t files = 0;
                               uintmax_t bytes = 0;
                               for (const auto& e : std::filesystem::recursive_directory_iterator(m_dir))
                                   if (e.is_regular_file()) {
                                       ++files;
                                       bytes += e.file_size();
                                   }
                               c.check("without a file a probe is captured, and its cube written", did(6, 0) && files == 1 && reddish(m_captured),
                                       counts() + ", " + std::to_string(files) + " file(s) of " + std::to_string(bytes / 1024) + " KB, ball " + fmt(m_captured));
                               c.check("...in under 200 KB", bytes > 0 && bytes < 200 * 1024);
                           }});
        m_steps.push_back({"loaded", [this](Context&) { restart(true); }, wait,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               const glm::vec3 now = seen(p, vp, kWall);
                               m_contrast64 = contrast(p, vp);
                               c.check("the next run loads it and captures nothing", did(0, 1), counts());
                               c.check("and reflects the same", glm::distance(now, m_captured) < 0.03f * glm::length(m_captured), fmt(now) + " (was " + fmt(m_captured) + ")");
                           }});
        m_steps.push_back({"repainted", [this, blue](Context&) { paint(*m_wall, blue); restart(true); }, wait,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               const glm::vec3 now = seen(p, vp, kWall);
                               c.check("a wall painted since then makes the file out of date: captured again", did(6, 0) && now.b > 2.0f * now.r, counts() + ", ball " + fmt(now));
                           }});
        m_steps.push_back({"packaged", [this, red](Context&) { paint(*m_wall, red); restart(false); }, wait,
                           [this, blue](Context& c, const Picture& p, const glm::mat4& vp) {
                               const glm::vec3 now = seen(p, vp, kWall);
                               c.check("where files are only read (a packaged game) it is used as it is", did(0, 1) && now.b > 2.0f * now.r, counts() + ", ball " + fmt(now));
                               m_captured = now;
                               paint(*m_wall, blue); // (as the file has it)
                           }});
        m_steps.push_back({"sharper",
                           [this](Context&) {
                               restart(true);
                               ve::GameObject::renderer().settings().reflectionProbes.resolution = 128;
                           },
                           wait,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               const float sharp = contrast(p, vp);
                               c.check("at 128 texels a face the smaller file won't do: captured again", did(6, 0) && m_pass->faceSize() == 128, counts());
                               c.check("and 6 cm bars on the far wall stand out more in a mirror", sharp > 1.15f * m_contrast64, fmt(sharp) + " (64: " + fmt(m_contrast64) + ")");
                           }});
        m_steps.push_back({"coarser",
                           [this](Context&) {
                               restart(true);
                               ve::GameObject::renderer().settings().reflectionProbes.resolution = 32;
                           },
                           wait,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               const glm::vec3 now = seen(p, vp, kWall);
                               c.check("at 32 the larger file is averaged down, not captured", did(0, 1) && m_pass->faceSize() == 32, counts());
                               c.check("and the wall looks as before", glm::distance(now, m_captured) < 0.25f * glm::length(m_captured),
                                       fmt(now) + " (was " + fmt(m_captured) + ")");
                           }});
        m_steps.push_back({"edited",
                           [this](Context& c) {
                               ve::GameObject::renderer().settings().reflectionProbes.resolution = 64;
                               restart(true);
                               if (ve::Editor* editor = ve::Editor::of(c.root().engine())) {
                                   editor->setMode(ve::Editor::Mode::Edit);
                                   editor->showReflectionProbes(true);
                                   editor->select(&m_reflection->gameObject());
                                   m_editing = true;
                               }
                           },
                           // (Loaded first; then the wall changes under it.)
                           [this, red] {
                               if (!idle()) return false;
                               if (m_pass->captures() == m_captures) {
                                   paint(*m_wall, red);
                                   return false;
                               }
                               return true;
                           },
                           [this](Context& c, const Picture&, const glm::mat4&) {
                               c.check("in the editor a wall painted beside a probe has it captured again by itself", m_editing && did(6, 1), counts());
                               const ve::GameObject* mark = c.root().scene().find("Probe ball");
                               const glm::vec3 at = m_reflection->transform().position() + m_reflection->captureOffset;
                               c.check("and \"Show reflection probes\" puts a mirror ball at its capture point", mark && glm::distance(mark->transform().position(), at) < 0.01f);
                           }});
        m_steps.push_back({"refreshed",
                           [this, blue](Context& c) {
                               if (m_editing) ve::Editor::of(c.root().engine())->setMode(ve::Editor::Mode::Off);
                               m_editing = false;
                               paint(*m_wall, blue);
                               restart(false);
                               m_reflection->refresh();
                           },
                           wait,
                           [this](Context& c, const Picture& p, const glm::mat4& vp) {
                               const glm::vec3 now = seen(p, vp, kWall);
                               c.check("files only read: refresh() still captures what changed in the game", did(6, 0) && now.b > 2.0f * now.r, counts() + ", ball " + fmt(now));
                           }});
    }

    ~ProbeFiles() override
    {
        ve::Engine& engine = ve::Engine::get();
        if (ve::Editor::of(engine)) ve::Editor::of(engine)->showReflectionProbes(false);
        if (m_editing) ve::Editor::of(engine)->setMode(ve::Editor::Mode::Off);
        if (m_pass) m_pass->setStore({});
        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
    }
};
TB_TEST(ProbeFiles, "render.probe_files", "A reflection probe's cube in the cook cache: captured once, loaded after, captured again when its surroundings change; 32, 64 and 128 texels");

/// Probes placed over a house and its yard.
class ProbeGrid : public Test {
    ve::ReflectionProbeGrid* m_grid = nullptr;
    int m_wait = 0;

    void setup(Context& ctx) override
    {
        const glm::vec4 grey(0.6f, 0.6f, 0.6f, 1.0f);
        const auto wall = [&](const glm::vec3& low, const glm::vec3& high) {
            box(ctx, "Wall", (low + high) * 0.5f, (high - low) * 0.5f, grey, ve::BodyType::Static);
        };
        // Two rooms, 6 x 5 and 4 x 5 m and 2.8 m high, with a doorway between
        // them, under a flat roof, on open ground; a table in the first where a column falls.
        wall({-20.0f, -0.5f, -20.0f}, {20.0f, 0.0f, 20.0f});
        wall({-5.2f, 0.0f, -2.7f}, {-5.0f, 2.8f, 2.7f});
        wall({5.0f, 0.0f, -2.7f}, {5.2f, 2.8f, 2.7f});
        wall({-5.2f, 0.0f, -2.7f}, {5.2f, 2.8f, -2.5f});
        wall({-5.2f, 0.0f, 2.5f}, {5.2f, 2.8f, 2.7f});
        wall({1.0f, 0.0f, -2.5f}, {1.2f, 2.8f, 0.8f});
        wall({1.0f, 0.0f, 1.7f}, {1.2f, 2.8f, 2.5f});
        wall({-5.4f, 2.8f, -2.9f}, {5.4f, 3.0f, 2.9f});
        ve::GameObject& o = ctx.spawn("Grid");
        o.transform().setPosition({0.0f, 2.0f, 0.0f});
        m_grid = &o.addComponent<ve::ReflectionProbeGrid>();
        m_grid->size = {36.0f, 6.0f, 36.0f};
        m_grid->spacing = 4.0f;
    }

    static std::string list(const std::vector<ve::ReflectionProbeGrid::Placement>& probes)
    {
        std::string s = std::to_string(probes.size());
        for (const auto& p : probes) s += "; at " + fmt(p.capture) + " size " + fmt(p.size);
        return s;
    }

    void update(Context& ctx, float) override
    {
        if (++m_wait < 5) return; // (the colliders exist from the first physics step)
        const auto probes = m_grid->plan();
        ctx.check("a house on open ground gets one probe in each of its two rooms, and none on the roof or in the field", probes.size() == 2, list(probes));
        if (probes.size() == 2) {
            const bool first = probes[0].capture.x < 1.0f;
            const auto &large = probes[first ? 0 : 1], &small = probes[first ? 1 : 0];
            const auto near = [](const glm::vec3& a, const glm::vec3& b) { return glm::all(glm::lessThan(glm::abs(a - b), glm::vec3(0.35f))); };
            // (The grid stands 2 m up. Its boxes reach `spacing` at most: 4 m each way.)
            ctx.check("the small room's box is fitted to its walls, floor and ceiling", near(small.size, {3.8f, 2.8f, 5.0f}) && near(small.center, {3.1f, -0.6f, 0.0f}),
                      "centre " + fmt(small.center) + " size " + fmt(small.size));
            ctx.check("the large room's too", near(large.size, {6.0f, 2.8f, 5.0f}) && near(large.center, {-2.0f, -0.6f, 0.0f}),
                      "centre " + fmt(large.center) + " size " + fmt(large.size));
            const float height = large.capture.y + 2.0f;
            ctx.check("the capture points stand at eye height", std::abs(height - m_grid->height) < 0.05f, fmt(height) + " m");
        }

        ve::GameObject& hand = ctx.spawn("By hand");
        hand.transform().setPosition({-2.0f, 1.4f, 0.0f});
        hand.addComponent<ve::ReflectionProbe>().size = {6.0f, 2.8f, 5.0f};
        m_grid->gameObject().transform().setLocalScale({2.0f, 2.0f, 2.0f}); // (scale doesn't matter)
        const int placed = m_grid->place(), again = m_grid->place();
        int children = 0;
        glm::vec3 size(0.0f), at(0.0f);
        for (ve::Transform* t : m_grid->transform().children()) {
            if (t->gameObject().isDestroyed()) continue;
            ++children;
            size = t->gameObject().getComponent<ve::ReflectionProbe>()->size * glm::length(glm::vec3(t->worldMatrix()[0]));
            at = t->position();
        }
        ctx.check("a room with a probe placed by hand is left to it", placed == 1 && at.x > 1.0f, std::to_string(placed) + " placed, at " + fmt(at));
        ctx.check("placing again replaces what was placed", again == 1 && children == 1, std::to_string(children) + " child object(s)");
        ctx.check("the object's box is the plan's whatever the grid's scale", std::abs(size.x - 3.8f) < 0.35f && std::abs(size.y - 2.8f) < 0.35f, fmt(size));
        ctx.check("clear() removes them", m_grid->clear() == 1 && m_grid->clear() == 0);
        ctx.pass();
    }
};
TB_TEST(ProbeGrid, "world.probe_grid", "ReflectionProbeGrid finds the rooms of a house, fits a box to each and leaves the open ground and rooms done by hand alone");

} // namespace
