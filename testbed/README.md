# testbed

A small app for checking core engine features (physics, rendering, animation)
without a game around them. It is where the engine is tested: no test looks at what a
game's own content does. It starts in a few seconds
on a software GPU (lavapipe), so it is the first thing to run in a cloud
container. **Ray tracing is off by default** (not even enabled on the device):
`--rt` or `VE_RAY_TRACING=1` turns it on.

```bash
cmake --build build --target testbed
cd build/testbed                       # its own folder: shaders, assets, the exe
xvfb-run -a ./testbed --test           # every test, exit 0 = all passed
xvfb-run -a ./testbed --test 'physics.*' anim.skinned_walk
./testbed --list
VE_HEADLESS=1 xvfb-run -a ./testbed --test --shots /tmp/shots   # screenshots
./testbed                              # interactive: pick tests in the "Testbed" window
```

Options: `--rt` (hardware ray tracing), `--fx` (the effects module's sky, fog,
bloom...), `--size WxH` (default 640x360), `--shots <dir>` (where
`ctx.screenshot()` writes). `--test` runs use a fixed 1/30 s per frame
(`VE_FIXED_DT`) so results don't depend on the GPU's speed. Each test prints
`[testbed]   ok  ` / `FAIL` per check and `PASS` / `FAIL <name>` at the end;
the process exits 1 when anything failed. Headless mode still opens an SDL
window, so it needs `xvfb-run` where there is no display.

## The shared world

A sun, a 200 m ground plane (static box, surface `"Ground"`) and a fly camera
(right mouse to look, WASD). Each test spawns its objects under its own root,
which is destroyed when the test ends.

## Writing a test

```cpp
#include "../Testbed.hpp"
#include "TestUtil.hpp"

namespace {
using namespace tb;

class FallingBox : public Test {
    ve::GameObject* m_box = nullptr;
    void setup(Context& ctx) override
    {
        m_box = &box(ctx, "Crate", {0.0f, 3.0f, 0.0f}, glm::vec3(0.5f), {0.75f, 0.55f, 0.3f, 1.0f});
        ctx.lookAt({0.0f, 2.0f, 6.0f}, {0.0f, 1.0f, 0.0f});
    }
    void update(Context& ctx, float) override
    {
        if (ctx.time() < 3.0f) return;
        const float y = m_box->transform().position().y;
        ctx.check("rests on the ground", std::abs(y - 0.5f) < 0.03f, "centre y " + fmt(y));
        ctx.pass(); // passes unless a check failed
    }
};
TB_TEST(FallingBox, "physics.falling_box", "A crate dropped from 3 m comes to rest on the ground");
} // namespace
```

Tests live in `src/tests/*.cpp` and register themselves; `fixedUpdate` runs
on the physics step, `timeout()` (default 20 s) fails a test that never
finishes. Name them `<area>.<what>` so globs pick groups.

To check what the GPU drew, `src/tests/Probe.hpp` has `tb::probe(...)`: a
render pass that copies a render-graph texture (scene colour, velocity) to a
CPU buffer when armed. See `RenderTests.cpp` for its use.
