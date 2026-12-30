# Agent Handoff: how to continue this project

This file is for whoever (human or AI agent) picks up the roadmap next. Read
it fully before changing code.

## 1. Orientation (10 minutes)

1. Read [00-vision.md](00-vision.md) (goals and non-goals) and
   [01-architecture.md](01-architecture.md) (how the pieces fit).
2. Read the **Status snapshot** and **Known issues** in [02-roadmap.md](02-roadmap.md).
3. Skim [03-conventions.md](03-conventions.md); the recipes show the intended extension points.
4. Read [decisions.md](decisions.md) before changing anything architectural.
   Don't undo a decision without adding a new entry explaining why.

## 2. Build & run

Requirements (Ubuntu): `sudo apt install build-essential cmake ninja-build libvulkan-dev glslc vulkan-validationlayers libsdl2-dev libglm-dev python3-pil`.
Third-party libraries are downloaded automatically by CMake on the first configure.

```bash
cmake -S . -B build -G Ninja                 # Debug + validation layers
cmake --build build
./build/bin/savanna

cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

**Windows:** the Vulkan SDK + Visual Studio 2022 (or Build Tools) + CMake 3.26;
`cmake --preset vs2022 && cmake --build --preset vs2022-debug` (see the
README). SDL2 is built from source when no SDL2 package is found. MinGW-w64
also builds the engine (cross-compiling from Linux works: that is how the
Windows build is checked without a Windows machine; the executable links its
C++ runtime statically).

Assets are generated (they are committed, but you can regenerate them):
`python3 tools/generate_assets.py`.

## 3. The work loop

For each roadmap item:

1. **Plan:** note which modules it touches. Prefer adding a generic extension
   point in the engine and putting content in `effects/` or `sandbox/`
   (dependency rule: the engine never includes effects or sandbox code).
2. **Implement** with comments explaining the why (this is a learning codebase).
   **Document every public declaration you add or change** in headers
   (`///` above it, `///<` after a member): what it does in the caller's
   terms, units, ranges, what null / 0 / negative mean, and `@param` for any
   parameter whose name doesn't say it all (docs/03-conventions.md, "Code
   documentation"). `python3 tools/check_docs.py --changed` must report 0.
3. **Build warning-free**: `cmake --build build 2>&1 | grep -E "warning|error"` must print nothing
   (GCC and Clang, Debug and Release), and `python3 tools/check_layering.py` must pass.
4. **Verify**: `python3 tools/test.py` (§4, "Testing": the tests your change
   touches, in minutes), and the §4 tools for what it doesn't cover.
   Validation output must stay empty.
5. **Exercise it in the sandbox**: every engine feature should be used by the
   test scene, ideally reachable by a test hook or the `AutoTest`.
6. **Update docs**: tick the roadmap box, update the architecture if anything
   structural changed, and add a decision entry for non-obvious choices.

## 4. Verification toolkit

### Testing: tiers, so a change waits minutes, not hours

`python3 tools/test.py` builds, runs the static checks, then the tests the changed
paths touch (uncommitted work, else the last commit; `--base origin/main` for the
whole branch) and exits 1 if anything failed. Logs go to `build/test-logs/`.

**The standalone editor** has its own checks on real project folders, headless:
`python3 tools/test_editor.py [--build-dir build-vs] [--shots <dir>] [edit hub code faults play package]`
(three side by side, about two minutes; the last four need an MSVC build).
`tools/test.py` runs it when the change touches `veditor/` or `ve/app/Game*`.

| Tier | What runs | Time |
|---|---|---|
| 0 `--tier 0` | build (savanna, testbed), `check_layering.py`, `check_docs.py --changed` | about a minute |
| 1 (default) | tier 0 + the testbed tests and the GPU-free autotest suites the change touches (`--all`: all of them; `--gpu`: the GPU suites it touches too) | 1-3 minutes |
| 2 `--tier 2` | tier 0 + the whole testbed + every suite, `render` too | about an hour on a software GPU |

`--suite <name>` / `--testbed '<glob>'` run just those; `--list` shows the suites,
the tests and what the current change would run (and why); `--dry-run` prints the
commands. The path-to-test rules are `RULES` at the top of `tools/test.py`: add one
when you add a module or a suite.

**Autotest suites.** `SAVANNA_AUTOTEST=<suite>` runs one stretch of the autotest's
step chain from a fresh level and stops with
`[autotest] summary: N checks, F failed, K known failures` (exit 1 if a check
failed or the suite stopped short). Each `yes` / `NO` in an `[autotest]` line is a
check (`AutoTest::report`, `AutoTest::check`); known failures (`kKnownFailures` in
AutoTest.cpp, each with its reason) are counted apart. Suites that read no pixels
run without a GPU (`VE_NULL_GPU=1`) at a fixed frame time (`VE_FIXED_DT`), so they
take seconds:

| Suite | Steps | Covers | GPU | Time |
|---|---|---|---|---|
| `gameplay` | 0-46 | scene queries, triggers, throwing, streaming, audio, chopping, villagers, water, navigation, save / load, building, power | no | 12 s |
| `pickups` | 63-69 | a ProxySet's pickups: promotion, demotion, save / load | no | 5 s |
| `physics` | 70-79, 90-91 | physics layers / surfaces, animation layers / events / IK, joints, the jeep, look-at IK | no | 4 s |
| `vehicle` | 90-91 | the outpost's jeep: settle, get in, drive, steer, brake, get out | no | 3 s |
| `ai` | 92-99 | factions, NPC perception and memory; NPCs patrol, investigate, fight, search; squads; NPCs in vehicles; saved reputations; sites, alarms and reinforcements; off-screen squads: by road, taking vehicles, going home, unloaded and loaded; squad tactics: suppression, falling back, calling for help, running away; the road network, three-point turns, sites changing hands, waypoint actions (docs/19-npc-architecture.md) | no | 19 s |
| `render` | 80-88 | ray tracing, LOD chains, ambient probes, the picture checks (frame pairs), the construction kit | yes | the slow one: minutes per frame on a software GPU |
| `ui` | 47-62 | menus, settings, the new game | no | 4 s |
| `menu` | 100-101 | the title over its own scene (camera, man, smoke, birds, the camp's props and lights), a new game from it into the world. Not part of the full run | no | 20 s |

`SAVANNA_AUTOTEST=1` is still the full run (every suite in order, the tier 2 check
before a merge), and `SAVANNA_AUTOTEST=<step>` starts it at a step.

**Where a new check goes.** An engine feature: a testbed test (`testbed/src/tests/`,
a flat world with nothing else in it, so a failure points at the feature). Game
code or shipped content: a check in the matching suite (`AutoTest::check`), or a
testbed test that loads the content (`physics.jeep_prefab` loads the sandbox's
jeep prefab from `sandbox/assets`). A step that waits on streaming or other worker
threads must wait for the result, not for a time: without a GPU the frames outrun
the workers (steps 8 and 13 wait for the foliage promotion).

All of these run with Vulkan validation on in Debug builds. Any
`[vulkan] Validation Error/Warning` line is a bug. A testbed test fails if the
layers report an error while it runs (`VE_VALIDATION=1` turns them on in Release).

| Check | Command |
|---|---|
| Header documentation | `python3 tools/check_docs.py --changed` (headers this branch touched; exit 1 if anything is undocumented), `python3 tools/check_docs.py` (whole codebase), `cmake --build build --target docs` (HTML reference in `build/docs/html`). Needs `doxygen` |
| Engine features (fast, any machine) | `cmake --build build --target testbed && cd build/testbed && xvfb-run -a ./testbed --test` → `[testbed]` lines, `done: N passed, 0 failed`, exit 0. A small world (ground, sun, camera) with one test per engine feature (physics, rendering, animation); ray tracing off unless `--rt`. `--list`, globs (`--test 'physics.*'`), `VE_HEADLESS=1 ... --shots <dir>` for screenshots. See `testbed/README.md`; add a test there with each engine feature |
| Smoke test (pickup, weather, exits by itself) | `cd build/bin && SAVANNA_AUTOTEST=1 ./savanna` → `[autotest]` lines, a summary, exit code 0. `SAVANNA_AUTOTEST=<suite>` runs one suite (above), `SAVANNA_AUTOTEST=<step>` starts at that step. Headless, step 86 compares frames with a setting on and off (its picture checks; they set their own weather, time of day and view); `SAVANNA_AUTOTEST_KEEP=<folder>` keeps those frames, to see what a check measured, and `SAVANNA_AUTOTEST_PICTURE=<n>` runs only the n-th of them (0 = the first; with `SAVANNA_AUTOTEST=85` that is one check in minutes) |
| Multiplayer (host + client processes) | `tools/nettest.sh build-release/bin /tmp/net` → `[nettest host]` / `[nettest client]` lines (building, avatars, player ids, per-player saves, replies, `From`, bodies that follow, NetworkAnimator, foliage save state, interest, lag compensation, request budget, bandwidth, kick), exit 0; screenshots `net-host.png`, `net-client.png`. Also with `NETTEST_SIM="latency=80,jitter=20,loss=0.05"` (bad network) and `NETTEST_SERVER=1` (host as dedicated server) |
| Title screen | `VE_HEADLESS=1 SAVANNA_MENU=1 VE_CAPTURE=title.png VE_CAPTURE_FRAME=60 VE_BENCH=4,62 ./savanna` |
| Specific view | `SAVANNA_TIME=21.3 SAVANNA_WEATHER=3 SAVANNA_POSE=36,4,22,60,-8 SAVANNA_DEBUG=1 ./savanna` (the pose is the player's feet, eyes 1.7 m above; `SAVANNA_FOV=23` sets the lens: vertical degrees, 23 = 50 mm on a 16:9 frame) |
| Performance | `SAVANNA_DEBUG=1` → F1 overlay shows FPS, total GPU ms and **per-pass GPU ms** |
| Release package | `build/bin/vecook --package <dir>` (`--loose` for folders); run the packaged game from `<dir>` to check nothing reads sources |
| Cooked assets | `build/bin/vecook --check` (exit 1 if anything is stale), `build/bin/vecook` cooks (textures, sounds, models, prefab icons: `build/bin/savanna --cook` also cooks icons of game-type prefabs; on a Linux server with LODs / impostors / icons: `xvfb-run -a`); `VE_COOK=0` / `read` / `sync` pick source images, cooked only, or cook-before-load |
| Engine package (prebuilt) | `cmake --install build --component VulkanEngine --prefix /tmp/vepkg`, then build the template with `-DCMAKE_PREFIX_PATH=/tmp/vepkg -DVE_ENGINE_DIR=/nonexistent` (Windows CI does this for MSVC and MinGW and uploads the MSVC Release package) |
| Engine still usable by games | `cp -r templates/game /tmp/g && cmake -S /tmp/g -B /tmp/g/build -G Ninja -DVE_ENGINE_DIR=$PWD && cmake --build /tmp/g/build && /tmp/g/build/bin/mygame` |
| Windows builds (CI) | `.github/workflows/windows.yml` runs on every push to `main` / `claude/**` and on pull requests: MinGW-w64 GCC (+ the game template) and MSVC 2022 must build with zero first-party warnings. Read the run's job logs on GitHub (Actions tab) |
| Clean shutdown | send SIGTERM (`timeout 10 ./savanna`): SDL turns it into a normal quit, so the whole shutdown path runs |
| Benchmark | `VE_HEADLESS=1 VE_BENCH=120,30 SAVANNA_TIME=17.6 SAVANNA_WEATHER=0 ./savanna` (Release) → `[bench]` lines: main-thread CPU ms, frame ms, physics step, total and per-pass GPU ms, then exit |
| Screenshot | `VE_HEADLESS=1 VE_CAPTURE=shot.png VE_CAPTURE_FRAME=60 ./savanna` (any test hook works alongside). On a software rasteriser `veSampleGrad` filters anisotropically itself so the ground looks as it does on a GPU (`VE_SOFTWARE_ANISOTROPY=0`: lavapipe's own, blurred result) |
| Driving clip | `SAVANNA_SCENE=scenes/militia_outpost.json VE_HEADLESS=1 VE_FIXED_DT=0.0833333 SAVANNA_DRIVE="0.6:0:0;2.2:0.45:1;1.0:-1:0" SAVANNA_RECORD=frames ./savanna` gets in the nearest vehicle, drives the script (`seconds:throttle:steering[:handBrake]` segments), writes every frame to `frames/frame_NNNN.png`, logs the path (`[drive]` lines) and quits; then `ffmpeg -framerate 12 -i frames/frame_%04d.png clip.mp4`. `SAVANNA_DRIVE="road:<name>[:<m/s>]"` follows the `TerrainSpline` of that name from its nearer end instead and reports time, distance from its middle, lean and what it bumped into. Try a route first with `VE_NULL_GPU=1` (no rendering, same physics with the same `VE_FIXED_DT`) |
| Upscaling | add `VE_UPSCALER=temporal VE_RENDER_SCALE=0.5` (or `VE_UPSCALER=dlss|fsr|xess VE_UPSCALE_QUALITY=performance`: TAA fallback without the SDK and runtime) to any run; the autotest's stump step checks the sizes (`[autotest] upscaling:`). DLSS / FSR / XeSS code compiles only with `-DVE_DLSS_SDK_DIR` / `-DVE_FSR_SDK_DIR` / `-DVE_XESS_SDK_DIR`; `render.vendor_upscaler_fallback` checks the fallback |
| Big worlds in the editor | `SAVANNA_EDITORTEST=bigworld VE_HEADLESS=1 ./savanna` → `[editortest] big world:` lines (savanna switched to sector files in /tmp: Edit mode streams and cooks around the camera, save splits the outposts out, an edit rewrites one file, reopen far away reads none, the edit is back), then exit |
| Ray tracing A/B | ray tracing GPUs: `VE_HEADLESS=1 SAVANNA_TIME=16.5 SAVANNA_WEATHER=0 VE_CAPTURE=a.png VE_CAPTURE_FRAME=90 VE_BENCH=30,100 ./savanna`, then the same with `VE_RAY_TRACING=0` (no ray tracing at all), `SAVANNA_RT_SHADOWS=0` (cascaded sun shadows) or `SAVANNA_RT_FX=0` (screen-space GI / reflections). `SAVANNA_RT_LOD_BIAS=<n>`, `SAVANNA_SUN_SIZE=<degrees>` tune. Views worth comparing: fog shafts `SAVANNA_TIME=17.6 SAVANNA_WEATHER=1`; fire shadows `SAVANNA_TIME=21.3 SAVANNA_POSE=27,3.4,17,45,-10`; water reflections `SAVANNA_TIME=16.5 SAVANNA_POSE=-66,5,98,135,-10`. The autotest's `ray tracing:` lines check structures, skinned refits, effects and switching off / on (`not supported` elsewhere) |
| World streaming | `SAVANNA_STREAMTEST=1 VE_HEADLESS=1 ./savanna` → `[streamtest]` lines (outposts out at the start, loaded on approach, unloaded, saved + loaded while out, door state kept, destroyed stays gone), then exit |
| Big world (8 km, cooked) | `python3 tools/make_test_heightmap.py` once, build, then in `build-release/bin`: `./savanna --cook --world scenes/bigworld.json` (terrain, foliage, maps and grass sectors) and `SAVANNA_SCENE=scenes/bigworld.json SAVANNA_TOUR=/tmp/tour VE_HEADLESS=1 ./savanna` → six PNGs and `[tour]` lines (sectors cooked, tiles / cells read vs generated, ms per foliage cell, map sectors read vs computed); `SAVANNA_TOUR_MAPS=1` adds a PNG per environmental map. Without the cook step, the same tour shows live generation |
| Player start after opening a scene in the editor | `SAVANNA_EDITORTEST=start VE_HEADLESS=1 ./savanna` → `[editortest] player start:` lines, `yes` twice (F2, then Play); `SAVANNA_EDITORTEST_SCENE=<scene file>`: another scene than the outpost |
| River editing | the default editor test (`SAVANNA_EDITORTEST=1`) has `[editortest] water:` lines (snapping a river's end on / off, undo, the terrain using the join, locks in the profile view, F1 > Water stats); `SAVANNA_EDITORTEST=river SAVANNA_EDITORTEST_SHOT=shot.png VE_HEADLESS=1 ./savanna` shows the River profile window |
| A quick frame of a heavy scene on a software renderer | `VE_ASYNC_PIPELINES=0 VE_FIXED_DT=0.1 VE_CAPTURE_FRAME=13 VE_RESOLUTION=960x540 SAVANNA_SHADOW_RES=512 SAVANNA_SHADOW_CASCADES=2 SAVANNA_SHADOW_DISTANCE=60 SAVANNA_VELOCITY=0 SAVANNA_TAA=0 SAVANNA_SSFX=0` with any capture line: the homestead hero scene in about 4 minutes instead of over 20. Foliage costs its vertices once per shadow cascade and once for motion vectors whatever the resolution, so fewer cascades, fewer frames and no velocity pass help most. Not for judging shadows, bounce light or anti-aliasing |
| Reflection probe sharpness | `VE_PROBE_RESOLUTION=32` / `64` / `128`: texels across a probe's cube faces (`ReflectionProbeSettings::resolution`) |
| Room light from probes A/B | `VE_PROBE_DIFFUSE=0` / `1`: whether reflection probes light their rooms (`ReflectionProbeSettings::diffuse`) |
| Depth pre-pass A/B | `VE_DEPTH_PREPASS=0` / `1` with any capture line, plus `VE_FIXED_DT=0.016`: without a fixed step clouds and wind move with the frame rate and the two frames differ everywhere |
| Camera probe A/B | `VE_CAMERA_PROBE=0` / `1` with any capture line: the reflection probe that follows the camera off / on (docs/24-reflection-probes.md section 10). The testbed runs without it unless a test turns it on |
| A camera move (video) | `SAVANNA_POSE_PATH="0,106,8.7,-4,0,-4;3,106,8.3,-4,0,0;6,106,7.3,-4,0,8"` flies the player through keyed poses (`seconds,x,y,z,yawDeg,pitchDeg`, smoothly, holding the last). With `VE_HEADLESS=1 VE_FIXED_DT=0.0333 VE_CAPTURE=f.png VE_CAPTURE_FRAME=20 VE_CAPTURE_COUNT=180` it writes `f_0.png` ... for `ffmpeg -framerate 30 -i f_%d.png`: the example sinks the camera through the swamp scene's water line (`SAVANNA_SCENE=scenes/swamp_foliage.json`) |
| A time lapse (video) | `SAVANNA_TIME=17.82 SAVANNA_TIME_TO=18.32` with the same capture variables: the clock runs evenly between the two over the captured frames (docs/16-homestead-in-engine.md, "The sunset") |
| Water ripples and foam | `SAVANNA_WADER=x,z` walks a `WaterDisturber` in 4 m circles there (with `SAVANNA_POSE`, a picture of its wake): e.g. `SAVANNA_WADER=-353,-303 SAVANNA_POSE=-345,30,-295,45,-60`. F1 > Water: the cascades, their settings and cost |
| Rivers and lakes A/B | `SAVANNA_HIDE_RIVERS=1` keeps their surface hidden (timings: compare `Transparent` in `[bench]`); in a tour, `SAVANNA_TOUR_HIDE=water` hides them too and `SAVANNA_TOUR_WATER=near,far` sets the level distances (`0,100000` = all mid, `0,0` = all far). The 8 km world's "Big river": `SAVANNA_TOUR_AT=0.55,0.10,120,0.383,-0.102` |
| Outpost kit (placed models with LODs) | `SAVANNA_SCENE=scenes/outpost.json SAVANNA_POSE=-52,5.8,2.5,-95,0 VE_HEADLESS=1 VE_CAPTURE=shot.png VE_CAPTURE_FRAME=40 VE_BENCH=4,44 ./savanna` (docs/12-outpost-kit.md has more views); the autotest's `model LODs:` lines check a kit model's node pairing, batching and collider. Sky environment map and interior probes: the autotest's `ambient:` line (map published, a kit building's `PROBE` marker fitted and sent to the shaders); to see them, stand in the hall: `SAVANNA_POSE=19,4.1,-10,-90,3`. Regenerate the kit: `python3 tools/blender/outpost_kit/make_textures.py && python3 tools/blender/outpost_kit/make_kit.py && python3 tools/blender/outpost_kit/make_scene.py` (needs `pip install bpy numpy pillow`, or Blender for the middle one) |
| Construction kit (modular pieces, masonry shader) | `SAVANNA_SCENE=scenes/homestead.json SAVANNA_POSE=7,8.6,6,35,5 VE_HEADLESS=1 VE_CAPTURE=shot.png VE_CAPTURE_FRAME=60 VE_BENCH=4,64 ./savanna` (docs/14-construction-kit.md); the autotest's `construction kit:` line |
| Showcase scene (scans, savanna) | `SAVANNA_SCENE=scenes/showcase.json SAVANNA_POSE=-14,8.1,15,-52,3 VE_HEADLESS=1 VE_CAPTURE=shot.png VE_CAPTURE_FRAME=60 VE_BENCH=4,64 ./savanna` (docs/13-showcase.md; slow on a software renderer: several minutes a frame set) |
| Homestead hero scene (the look-dev house, baked) | `SAVANNA_SCENE=scenes/homestead_hero.json SAVANNA_POSE=-10.80,8.40,-17.04,-147.6,1.5 SAVANNA_FOV=22.9 VE_RAY_TRACING=0 VE_HEADLESS=1 VE_CAPTURE=hero.png VE_CAPTURE_FRAME=24 ./savanna` (docs/16-homestead-in-engine.md: the look-dev frame it is compared with, and `tools/blender/homestead/game_compare.py` for the comparison; a quarter of an hour on a software renderer) |
| Consecutive frames (flicker / jitter checks) | add `VE_CAPTURE_COUNT=8`: saves `shot_0.png` … `shot_7.png`; with `VE_FIXED_DT=0.016667` each frame advances 1/60 s however slow the software renderer is |

**Machines without a display or GPU** (CI, cloud containers): install
`xvfb mesa-vulkan-drivers` and prefix commands with `xvfb-run -a`. Lavapipe
renders Vulkan 1.4 on the CPU: correct images and validation, but frames take
~0.5–1 s, and its worker threads share the cores, so judge CPU changes by the
benchmark's *main thread* time and GPU changes by per-pass time. Compare two
builds by alternating runs (A, B, A, B): absolute numbers drift with load.

Mesa 25.2's lavapipe reports ray queries, so the engine turns its ray-traced
path on there (slower: `VE_RAY_TRACING=0` for quick lavapipe checks). It used
to crash the savanna right after loading: lavapipe encodes only the first
"active count" TLAS leaves, so a TLAS must list every active instance before
any inactive one, and it runs a ray query's follow-up loads for lanes without
a hit, so indices read from hit data must be clamped before they address
memory (docs/01-architecture.md §5.6b). On lavapipe a device address is a
host pointer, so a debug build can walk a TLAS on the CPU after the frame's
fence (`src/gallium/frontends/lavapipe/lvp_acceleration_structure.h` has the
node layout). Mesa's source matching the
installed driver is in the Ubuntu archive
(`http://security.ubuntu.com/ubuntu/pool/main/m/mesa/mesa_<version>.orig.tar.xz`;
lavapipe is `src/gallium/frontends/lavapipe`, the shared BVH builder
`src/vulkan/runtime/bvh`). The testbed has ray tracing off by default
(`RendererSettings::rayTracing = false` at startup leaves the extensions off
the device), so it runs on lavapipe as is.

Screenshots without a display server tool: capture the window with
`xwd -name "Savanna - vulkan-engine test scene" -silent -display :0 > shot.xwd`
and convert it with a few lines of Pillow (XWD header: 100 bytes big-endian
uint32s, then colormap entries of 12 bytes each, then BGRX pixels).

Weather values: 0 Clear, 1 Hazy, 2 Overcast, 3 Rain. Pose yaw: 0 looks
north (-Z), 90 looks west (-X).

## 5. Gotchas (learned the hard way)

- **Loading that seems to hang on "Compiling shaders"** is a GPU driver at
  work on a pipeline: after 10 s the log names it ("the GPU driver is still
  compiling it"). `VE_ASYNC_PIPELINES=0` moves the compiles to the first draw,
  which tells it apart from a stuck load task. A first run (no
  `pipeline_cache.bin`) of the savanna on a ray tracing GPU spends most of a
  minute there.
- **Ray tracing shader variants:** a shader whose source has the marker
  `@ve-ray-tracing` is built twice (`name.spv`, `name.rt.spv`), and ray
  tracing GPUs load the `.rt` one. Adding the marker needs a CMake re-run;
  testing only on a ray tracing GPU leaves the plain variant unexercised
  (`VE_RAY_TRACING=0`).
- **Shader hot-reload watches the shader sources while the sandbox runs:**
  editing a `.frag` / `.glsl` during a long headless run (a capture, the
  autotest) recompiles it into that run. Finish the run first, or the frame
  shows a half-made change.
- **Static renderers need `refresh()` after code changes their fields**
  (mesh, materials, visible, castShadows, enabled): they're GPU instances
  and nothing re-reads them per frame. Transform, `setActive` and destroy are
  tracked automatically.
- **Remember other objects with `ve::ObjectRef<T>` / `ve::ComponentRef<T>`**
  (`ve/scene/ObjectRef.hpp`), never a `GameObject*` / `Component*` member.
  The editor can delete or replace any object; a stored raw pointer then
  dangles, and even `isDestroyed()` reads freed memory. Resolve with
  `ref.get(scene())` where you use it (O(1)).
- **Includes follow the module layering**: `python3 tools/check_layering.py`
  must pass. Need something from a higher module? Add an extension point
  (a registration or callback the composition root wires up), don't include it.

- **`GpuTypes.hpp` ↔ `ve.glsl` must match byte for byte.** If you add a field,
  add it in both places, keep 16-byte alignment, and update `fillGlobals()`.
- **Push-constant structs** in C++ must match the GLSL `push_constant` block
  (std430 layout: `glm::vec2` is 8-byte aligned in GLSL, but only 4 in C++ by
  default; order fields so vec4s come first).
- **Bindless slots and frames in flight:** never free or reuse a texture slot
  immediately. `Bindless::removeTexture` already defers.
- **Every pass that samples the shadow maps must declare them**
  (`Access::Sampled` on `dirShadowMap()`/`pointShadowMap()`), or the graph won't
  transition them out of the depth-attachment layout.
- **Depth used for testing and sampling at once** → declare both
  `Access::DepthRead` and `Access::Sampled` (both map to `READ_ONLY_OPTIMAL`).
- **Shutdown order:** the scene and assets release GPU resources through deferred
  deletion. `Renderer::shutdown` clears the bindless fallback, then flushes
  deletions *before* destroying the bindless set. Keep that order.
- **Fixed vertex format:** shaders that ignore attributes are fine. The
  validation layer's `Shader-OutputNotConsumed` perf warning is filtered on purpose.
- **Mesh pipelines have 3 colour attachments** (SceneColor + SceneNormal +
  SceneAlbedo). Any pass that draws scene materials must bind all three
  (`TransparentPass` does, and leaves the G-buffer targets unwritten). Otherwise pipeline/rendering attachment
  counts mismatch. Full-screen passes are unaffected.
- **FoliageSystem and windowed-grass callbacks run as jobs on the engine pool,
  several at once.** `FoliageWorld::height`, `normal`, every
  `FoliageLayer::density` and `GrassDesc` height / mask callbacks must only
  read immutable data and own what they capture (by value or `shared_ptr`):
  a cancelled job may still be finishing after its owner is gone. Jobs
  (`ve/core/Jobs.hpp`) never touch the scene, renderer, device or audio.
  Add layers and exclusions before the first `update()`/`preload()`.
- **Don't call a base class's empty hook** (`ve::GameObject::update(dt)`,
  `ve::Component::onGui()`) from an override. The base versions mark the hook
  as "not overridden" and the Scene stops calling it for that object.
- **glm + GCC "most vexing parse":** `glm::mat3 m(glm::vec3(x[0]) / s, ...)` can
  parse as a declaration. Use brace initialisation.
- **ImGui**: `ImGui::Render()` is called inside `UiPass::execute`. If a frame
  is skipped (minimized), `UiLayer::endFrameIfNotRendered()` ends it.
- **CMake used from a parent project:** imported targets (`Vulkan::glslc`,
  ...) are only visible in the directory that created them. Anything called from
  a game's CMakeLists (`ve_compile_shaders`, `ve_setup_game`) must use cache
  variables (`Vulkan_GLSLC_EXECUTABLE`, `VE_OUTPUT_DIR`, ...) instead. Re-run the
  template check above after touching `cmake/`.
- **Jolt stays inside `ve/physics/*.cpp`** (shared through the internal
  `JoltInternal.hpp`; the layering check enforces it). Don't include Jolt headers
  anywhere else: its SIMD flags/defines are only set up for `ve_engine`, and
  keeping them private means games never depend on Jolt.
- **Physics order per fixed step:** `Scene::fixedUpdate` (characters move,
  forces applied) → `PhysicsWorld::step` → after all steps `interpolate()`. A
  `CharacterController::move()` called from `update()` would run at the wrong rate.
- **Testing aim:** a ray (or thrown rock) through the exact centre of the crate
  pyramid passes through the 2 cm gap between crates. That cost a debugging
  session; aim off-centre in tests.
- **Read files through `ve::vfs`** (`core/FileSystem.hpp`), never `std::ifstream` / `std::filesystem::exists` on game data: packaged games keep everything in `data.vepak`.
- **Normal maps: `veUnpackNormal(texel)`**, never `texel.xyz * 2 - 1`: cooked
  normal maps are BC5 and their B channel reads 0.
- **Textures load the way their file says** (`TextureSettings`: name or
  `.texture` file), never as the caller asks: a new data texture with a
  colour-sounding name needs a `.texture` file or a better name.
- **Vertex shaders must use `veModelMatrix()`**, never `draw.model`, or
  instanced draws render every instance at the origin. The helper only
  exists in `.vert` files (`VE_VERTEX_STAGE`, set by CMake; `.tesc` / `.tese`
  files get `VE_TESSELLATION_STAGE`).
- **Instancing buffers are shared across frames in flight**; ordering
  comes from the memory barriers in `InstanceSystem::recordCulling` (previous
  frame's indirect/vertex reads → this frame's transfer/compute writes).
  Keep those barriers if you change the pass order.
- **Effects need their order:** `VolumetricFogPass` needs `AtmospherePass`
  (SkyViewLUT and noise). `vfx::addDefaultEffects` adds them in the right order.

## 6. Where to start next

1. **F2 Animation**: skinned glTF characters for enemies and bosses.
2. **Physics follow-ups** (Phase 11 open items): collision/trigger callbacks
   (contact listener → `Component::onCollisionEnter`), collider debug drawing,
   shape casts for melee/building placement.
3. **Cutout shadows** (Known issue 1): quick win; needed for foliage.
4. **Temporal AA + reprojection** to clean up clouds/fog and allow fewer steps.

When an item is done, update the **Status snapshot** date and numbers in the roadmap.
