// testbed: a lightweight app for checking engine features (see Testbed.hpp).
//
//   testbed [--test [pattern...]] [--list] [--rt] [--fx] [--shots <dir>] [--size WxH]
//
//   --test      run tests and exit (no pattern = all; patterns are globs: physics.*)
//   --list      print every test and exit
//   --rt        enable hardware ray tracing (off by default; VE_RAY_TRACING=1 too)
//   --fx        add the effects module's default passes (sky, fog, bloom...)
//   --shots     folder for ctx.screenshot() images (headless runs: VE_HEADLESS=1)
//   --size      window size (default 640x360)
//
// --test runs use a fixed 1/30 s per frame (VE_FIXED_DT), so what a test sees
// doesn't depend on how fast the software GPU is.

#include "Testbed.hpp"

#include <ve/editor/Editor.hpp>
#include <ve/core/Engine.hpp>
#include <ve/core/Env.hpp>
#include <ve/core/Input.hpp>
#include <ve/core/Time.hpp>
#include <ve/physics/Physics.hpp>
#include <ve/render/Material.hpp>
#include <ve/render/Mesh.hpp>
#include <ve/render/Primitives.hpp>
#include <ve/render/Renderer.hpp>
#include <ve/scene/Components.hpp>
#include <ve/scene/Scene.hpp>
#include <vfx/Vfx.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

// A free camera for interactive runs: RMB look, WASD move, Space / Ctrl up / down.
class FlyCamera : public ve::GameObject {
public:
    FlyCamera() : GameObject("Camera") { addComponent<ve::Camera>(); }
    void update(float) override
    {
        ve::Input& in = input();
        if (in.keyPressed(ve::Key::Escape)) engine().quit();
        if (!in.mouseDown(ve::MouseButton::Right)) return;
        const glm::vec2 d = in.mouseDelta() * 0.0025f;
        glm::vec3 e = glm::eulerAngles(transform().rotation());
        transform().setRotation(glm::quat(glm::vec3(std::clamp(e.x - d.y, -1.5f, 1.5f), e.y - d.x, 0.0f)));
        const float dt = time().unscaledDeltaTime;
        glm::vec3 move = transform().forward() * in.axis(ve::Key::S, ve::Key::W) + transform().right() * in.axis(ve::Key::A, ve::Key::D);
        move.y += in.axis(ve::Key::LCtrl, ve::Key::Space);
        transform().translate(move * (in.keyDown(ve::Key::LShift) ? 24.0f : 6.0f) * dt);
    }
};

// '*' = any run of characters, '?' = one character.
bool glob(const char* p, const char* s)
{
    if (*p == '\0') return *s == '\0';
    if (*p == '*') return glob(p + 1, s) || (*s && glob(p, s + 1));
    return *s && (*p == '?' || *p == *s) && glob(p + 1, s + 1);
}

bool matches(const std::string& name, const std::vector<std::string>& patterns)
{
    if (patterns.empty()) return true;
    for (const std::string& p : patterns)
        if (glob(p.c_str(), name.c_str())) return true;
    return false;
}

void setDefaultEnv(const char* name, const char* value)
{
    if (std::getenv(name)) return;
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 0);
#endif
}

} // namespace

int main(int argc, char** argv)
{
    bool test = false, list = false, rt = false, fx = false;
    int width = 640, height = 360;
    std::string shots;
    std::vector<std::string> patterns;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--test") test = true;
        else if (a == "--list") list = true;
        else if (a == "--rt") rt = true;
        else if (a == "--fx") fx = true;
        else if (a == "--shots" && i + 1 < argc) shots = argv[++i];
        else if (a == "--size" && i + 1 < argc) std::sscanf(argv[++i], "%dx%d", &width, &height);
        else if (!a.empty() && a[0] != '-') patterns.push_back(a);
        else {
            std::cerr << "unknown option " << a << " (see testbed/README.md)\n";
            return 2;
        }
    }
    std::vector<const tb::TestInfo*> selected;
    for (const tb::TestInfo& t : tb::registry())
        if (matches(t.name, patterns)) selected.push_back(&t);
    std::stable_sort(selected.begin(), selected.end(), [](auto* a, auto* b) { return a->name < b->name; });
    if (list) {
        for (const tb::TestInfo* t : selected) std::printf("%-32s %s\n", t->name.c_str(), t->description.c_str());
        return 0;
    }
    if (test && selected.empty()) {
        std::cerr << "no test matches\n";
        return 2;
    }
    if (test) setDefaultEnv("VE_FIXED_DT", "0.0333333"); // deterministic per-frame time (overridable)
    if (!shots.empty()) std::filesystem::create_directories(shots);

    int failures = 0;
    try {
        ve::EngineConfig config;
        config.title = "testbed";
        config.width = width;
        config.height = height;
        config.enableAudio = false;
        config.cookOnDemand = false;            // load source assets directly: nothing to cook
        config.renderer.rayTracing = rt;        // VE_RAY_TRACING=1 overrides
        config.validation = ve::env::flag("VE_VALIDATION", config.validation);
        config.renderer.vsync = !test;
        ve::Engine engine(config);
        ve::Editor::install(engine);

        ve::Renderer& renderer = engine.renderer();
        ve::Scene& scene = engine.scene();
        if (fx) vfx::addDefaultEffects(renderer);
        // No camera probe unless a test turns it on: tests measure reflections of the sky.
        renderer.settings().reflectionProbes.cameraProbe = false;

        // The shared world: a sun, a 200 m ground slab and a camera.
        auto& sun = scene.spawn("Sun");
        sun.addComponent<ve::DirectionalLight>().intensity = 3.0f;
        sun.transform().setRotation(glm::quatLookAt(glm::normalize(glm::vec3(-0.4f, -0.8f, -0.45f)), glm::vec3(0, 1, 0)));
        auto groundMat = renderer.createStandardMaterial();
        groundMat->setBaseColor({0.42f, 0.44f, 0.40f, 1.0f}).setRoughness(0.9f);
        auto& ground = scene.spawn("Ground");
        ground.addComponent<ve::MeshRenderer>(ve::Mesh::create(renderer, ve::primitives::plane(200, 200)), groundMat);
        ground.addComponent<ve::Rigidbody>(ve::Collider::box({100.0f, 0.5f, 100.0f}).offset({0.0f, -0.5f, 0.0f}),
                                           ve::BodyType::Static).surface = "Ground";
        auto& camera = scene.spawn<FlyCamera>();

        auto& runner = scene.spawn<tb::Runner>(test ? selected : std::vector<const tb::TestInfo*>{}, camera, shots);
        engine.run();
        failures = runner.failures();
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
    return failures == 0 ? EXIT_SUCCESS : 1;
}
