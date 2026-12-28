#pragma once

// =============================================================================
// testbed: a lightweight app for checking engine features one at a time, made
// for headless CI-style runs on a software GPU (lavapipe) as well as for
// looking at things interactively.
//
//   testbed                       interactive: pick a test in the panel (F3)
//   testbed --test                run every test, exit code = failures
//   testbed --test physics.*      run the tests whose names match (glob)
//   testbed --list                print the test names
//
// A test is a class with setup() and update(); it spawns everything under
// ctx.root() (destroyed when the test ends), checks things with ctx.check()
// and ends with ctx.pass() / ctx.fail() (or a timeout fails it):
//
//   class FallingBox : public tb::Test {
//       void setup(tb::Context& ctx) override { box = &ctx.spawn("Box"); ... }
//       void update(tb::Context& ctx, float) override {
//           if (ctx.time() > 2.0f) ctx.finish(ctx.check("rests on the ground", y < 0.6f, fmt(y)));
//       }
//   };
//   TB_TEST(FallingBox, "physics.falling_box", "A box dropped on the ground comes to rest");
//
// Ray tracing is off by default (lavapipe's ray queries crash in this engine;
// see docs/04-agent-handoff.md): --rt or VE_RAY_TRACING=1 turns it on.
// =============================================================================

#include <ve/scene/GameObject.hpp>
#include <ve/scene/Scene.hpp>

#include <glm/glm.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tb {

class Context;

/// One test: a scenario plus its checks.
class Test {
public:
    virtual ~Test() = default;
    /// Builds the scenario (under ctx.root()).
    virtual void setup(Context& ctx) = 0;
    /// Every frame until the test finishes.
    /// @param dt frame time in seconds (fixed in --test runs).
    virtual void update(Context& ctx, float dt) = 0;
    /// Every physics step (fixed timestep) while the test runs.
    virtual void fixedUpdate(Context&, float) {}
    /// Seconds of game time after which the test fails.
    virtual float timeout() const { return 20.0f; }
};

/// A registered test.
struct TestInfo {
    std::string name;        ///< "area.what" (e.g. "physics.vehicle")
    std::string description; ///< one line: what it shows
    std::function<std::unique_ptr<Test>()> make; ///< creates a fresh instance
};

/// Every test (TB_TEST adds to it at static-initialisation time).
std::vector<TestInfo>& registry();

/// Registers a test class (use TB_TEST).
struct Registrar {
    /// Adds `info` to registry().
    explicit Registrar(TestInfo info) { registry().push_back(std::move(info)); }
};

/// What a running test sees: its root object, time, checks, the camera.
class Context {
public:
    /// The object every test object hangs under (destroyed when the test ends).
    ve::GameObject& root() { return *m_root; }
    /// Spawns a named object under root().
    ve::GameObject& spawn(const std::string& name);
    /// Spawns a GameObject subclass under root().
    template <class T, class... Args>
    T& spawn(Args&&... args)
    {
        T& o = m_root->scene().spawn<T>(std::forward<Args>(args)...);
        o.setParent(m_root, false);
        return o;
    }

    float time() const { return m_time; }      ///< seconds since the test started
    int frame() const { return m_frame; }      ///< frames since the test started
    int fixedSteps() const { return m_steps; } ///< physics steps since the test started

    /// Records a named check and logs it. Returns `ok` (handy in conditions).
    /// @param detail measured values, printed after the verdict
    bool check(const std::string& what, bool ok, const std::string& detail = {});
    void pass() { m_done = true; }               ///< ends the test (passes unless a check failed)
    void fail(const std::string& why);           ///< ends the test as failed
    /// Ends the test: passes when `ok` and no earlier check failed.
    void finish(bool ok) { ok ? pass() : fail("final check"); }
    /// Places the camera at `eye` looking at `target` (default view of a test).
    void lookAt(const glm::vec3& eye, const glm::vec3& target);
    /// Writes this frame's image to `<shot dir>/<test>_<name>.png` (--shots only, headless only).
    void screenshot(const std::string& name);

    // --- Runner side ------------------------------------------------------------------
    bool done() const { return m_done; }                 ///< pass() / fail() was called
    bool failed() const { return m_failed; }             ///< a check failed, or fail()
    const std::string& testName() const { return m_name; } ///< the running test's name

private:
    friend class Runner;
    ve::GameObject* m_root = nullptr;
    ve::GameObject* m_camera = nullptr;
    std::string m_name, m_shotDir;
    float m_time = 0.0f;
    int m_frame = 0, m_steps = 0;
    bool m_done = false, m_failed = false;
    int m_shotFrame = -1; ///< frame of the last screenshot() (the runner waits for it)
};

/// Runs tests one after another (or one picked in the panel) and reports.
class Runner : public ve::GameObject {
public:
    /// @param names tests to run (registry order); empty = interactive
    /// @param camera the shared camera (lookAt moves it)
    Runner(std::vector<const TestInfo*> names, ve::GameObject& camera, std::string shotDir);

    void update(float dt) override;
    void fixedUpdate(float dt) override;
    void onGui() override;

    int failures() const { return m_failures; } ///< tests that failed so far
    bool interactive() const { return m_interactive; } ///< no list given: the panel picks

private:
    void begin(const TestInfo& t);
    void end();
    std::vector<const TestInfo*> m_queue;
    size_t m_next = 0;
    const TestInfo* m_current = nullptr;
    uint32_t m_validationErrors = 0; ///< ve::Device::validationErrors() when the last test ended
    std::unique_ptr<Test> m_test;
    Context m_ctx;
    ve::GameObject* m_camera;
    std::string m_shotDir;
    bool m_interactive;
    int m_failures = 0, m_passes = 0;
    int m_settle = 0; ///< frames to wait after a test's root is destroyed
    std::vector<std::string> m_report;
};

/// "%.3f"-style formatting for check details.
std::string fmt(float v, int decimals = 3);
/// "(x, y, z)".
std::string fmt(const glm::vec3& v, int decimals = 2);

} // namespace tb

/// Registers `Class` (a tb::Test) as test `name`: TB_TEST(MyTest, "area.name", "what it shows").
#define TB_TEST(Class, name, description)                                                                              \
    static const tb::Registrar tb_registrar_##Class{                                                                   \
        tb::TestInfo{name, description, [] { return std::unique_ptr<tb::Test>(new Class()); }}}
