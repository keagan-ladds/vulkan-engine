# Conventions & Recipes

## Code conventions

- **C++20**, namespaces `ve` (engine), `vfx` (effects), `savanna` (sandbox).
- Files: `PascalCase.hpp/.cpp`, one main class per file. Headers start with a
  comment block explaining *what* and *why*, and short usage examples.
- Members `m_camelCase`, constants `kPascalCase`, public settings plain
  `camelCase` fields (no getters/setters for simple tunables).
- Includes: engine headers use `"ve/..."` inside the engine and `<ve/...>` from
  effects/games.
- Errors: throw `std::runtime_error` for unrecoverable setup errors. `VK_CHECK`
  wraps every Vulkan call that returns `VkResult`. Log with `ve::log::info/warn/error`.
- No warnings: targets use `-Wall -Wextra -Wpedantic` (`ve_set_warnings`).
  Keep the build warning-free.
- GPU objects are **never destroyed directly while frames may be in flight**.
  Use `device.deferDestroy(...)`, `renderer.destroyPipeline(...)`, or let the
  owning class (Mesh/Texture/Material/Shader) do it in its destructor.
- Comments explain intent and Vulkan "why". This codebase doubles as a
  learning resource.

### Code documentation

Every public declaration in a header (`engine/src`, `effects/src`) has a doc
comment: what IntelliSense / clangd shows on hover, and what the API reference
(`cmake --build build --target docs` -> `build/docs/html/index.html`) is made of.

- `///` above a declaration, `///<` after a member or enum value on the same
  line. Plain `//` is for implementation notes and section separators; tools
  don't attach it to anything.
- The first sentence is the summary (shown first in tooltips): say what it
  does or is, in the caller's terms. Then units (s, m, degrees, 0..1), ranges,
  defaults' meaning, ownership / lifetime, threading ("main thread only"),
  and what null / empty / negative means.
- Name every parameter whose meaning isn't obvious from its name and type with
  `@param` (e.g. `@param duck music volume (0..1) while the stinger plays`),
  and `@return` when the result isn't obvious. Don't restate the obvious
  (`@param name the name`).
- Keep the file's top comment block (what the file is for, why, short usage
  example); write it as `//` - it is the file's overview, not a declaration's.
- Private members and internals: document them when the code relies on an
  invariant; they don't count towards the check.

**Check before you commit:** `python3 tools/check_docs.py --changed` lists the
undocumented declarations in headers your branch touched and fails if there
are any (CI runs it too). `python3 tools/check_docs.py` shows the whole
codebase's state; `--list <header>` every gap in one header. Needs Doxygen
(`apt install doxygen`, `winget install DimitriVanHeesch.Doxygen`, `brew install doxygen`).

## Coordinate & rendering conventions

| Thing | Convention |
|---|---|
| World | Right-handed, **+Y up**, meters. Objects face **-Z** (`Transform::forward()`) |
| Angles | Radians in code (`GLM_FORCE_RADIANS`); `*Degrees` suffix where degrees are used |
| Main camera depth | **Reversed-Z**: near = 1, far = 0, compare `GREATER_OR_EQUAL`, clear 0 |
| Shadow depth | Standard: near = 0, far = 1, compare `LESS_OR_EQUAL`, clear 1 |
| Clip space | Vulkan (Y down): projection has `proj[1][1] *= -1` |
| Screen UV | (0,0) top-left |
| Front faces | Counter-clockwise (glTF convention) |
| Colour | Linear HDR in `SceneColor`. Textures that hold colour are `*_SRGB`; data textures (normal, roughness) are `*_UNORM` |
| Light units | Arbitrary but consistent: sun intensity ≈ 3, exposure 1 |

## Recipes

### Start a new game (without touching the engine)

Step by step, on a prebuilt engine package: [10-getting-started.md](10-getting-started.md).

Copy `templates/game` out of the repo and build it with
`-DVE_ENGINE_DIR=/path/to/vulkan-engine` (details in `templates/game/README.md`).
Its CMakeLists is just:

```cmake
add_subdirectory(${VE_ENGINE_DIR} vulkan-engine)
add_executable(mygame ${GAME_SOURCES})
ve_setup_game(mygame ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets SHADERS ${GAME_SHADERS})  # [NO_EFFECTS]
```

Prefix your shader file names (e.g. `mygame_toon.frag`). Shaders are looked
up by file name and must not clash with the engine's.

### Write gameplay: a GameObject with behaviour

```cpp
class Crate : public ve::GameObject {
public:
    explicit Crate(std::shared_ptr<ve::Mesh> mesh, std::shared_ptr<ve::Material> mat) : GameObject("Crate") {
        addComponent<ve::MeshRenderer>(mesh, mat);      // components can be added in the constructor
    }
    void start() override { m_spawn = transform().position(); }
    void update(float dt) override { transform().rotate({0, 1, 0}, dt); }
    void fixedUpdate(float dt) override { /* physics-like logic at 50 Hz */ }
    void onGui() override { /* ImGui HUD bits */ }
private:
    glm::vec3 m_spawn{};
};
auto& crate = engine.scene().spawn<Crate>(mesh, mat);
crate.transform().setPosition({0, 1, 0});
```

Read one-shot inputs (`keyPressed`, `actionPressed`) in `update()`. If physics
in `fixedUpdate()` needs them, pass them over as a flag (see `Player`).

### Input: actions, axes, gamepads, rebinding

Gameplay reads named actions and axes, never keys, so players can rebind and a
gamepad works without extra code:

```cpp
ve::Input& in = input();
in.bindAction("Jump", ve::Key::Space);
in.bindAction("Jump", ve::GamepadButton::A);
in.bindAction("Throw", ve::GamepadAxis::RightTrigger);   // trigger past triggerThreshold
in.bindAxis("MoveY", ve::Key::S, ve::Key::W);            // -1 .. +1
in.bindAxis("MoveY", ve::GamepadAxis::LeftY, -1.0f);     // stick up = forward
float fwd = in.axisValue("MoveY");                       // strongest source wins
```

- Sticks have a radial dead zone (`stickDeadZone`); the first connected
  controller is used (`gamepadConnected()`, `gamepadName()`).
- Rebinding UI: list `in.actions()` with `in.bindingNames(action)`, call
  `in.startRebind(action)`; the next key, mouse button or pad button/trigger
  replaces that device's bindings (Escape cancels, `rebinding()` tells you it
  is waiting). Persist with `saveBindings()` / `loadBindings(json)`. The
  savanna's F10 window does this and keeps it with
  `ve::save::writeConfig("controls", ...)` (`<save folder>/config/controls.json`,
  so settings files never show up as save slots); `in.bindingText(action)` gives
  the names joined for display.
- Tests: `attachVirtualGamepad()` + `setVirtualGamepadAxis/Button` drive an SDL
  virtual controller (works headless).

### Offer video options (resolution, fullscreen, quality)

`ve/app/VideoSettings.hpp` and `ve::Window` have what an options menu needs; the
menu itself is the game's:

```cpp
ve::Window& window = engine.window();
window.desktopResolution();                      // the default to offer
window.resolutions();                            // the display's others, smallest first
window.setDisplay({ve::WindowMode::Fullscreen, 2560, 1440}); // now; 0 x 0 = the desktop's
ve::RendererSettings s = engine.renderer().settings();
s.vsync = false;
ve::applyRendererSettings(engine.renderer(), s); // now
ve::saveVideoSettings(engine);                   // for the next start
```

- `ve::videoSettings()` lists the renderer's options with label, range and tooltip.
- Borderless always has the desktop's resolution. For fewer pixels there, lower
  `renderScale` or use an upscaler: the UI stays sharp.
- `ve::runGame` (every game project) loads what was saved. With your own `main()`,
  call `ve::loadVideoSettings(config)` before making the Engine.
- Only options that differ from the game's own are saved, so a later version can
  change its defaults.

### Profile CPU time

Wrap a scope in `VE_PROFILE("Name")` (main thread; nested scopes become child
rows). The F1 overlay's "CPU zones" table and `VE_BENCH` output show the
average and the worst frame of the last second. The engine already times the
frame phases (fixed update, update, GUI, audio, render and its sub-steps) and
the terrain, foliage and grass systems; GPU time per pass is in "Render passes".

### Write a reusable Component

```cpp
class Spin : public ve::Component {
public:
    float speed = 1.0f;
    void update(float dt) override { transform().rotate({0, 1, 0}, speed * dt); }
};
go.addComponent<Spin>().speed = 3.0f;
```

### Find things near a point

`ve::Scene` finds objects of a type (a component type or a GameObject class)
by distance from their world positions. Inactive and destroyed objects are
skipped:

```cpp
auto* gen = scene().findNearest<Generator>(pos, 30.0f);              // nearest within 30 m, or null
auto* fueled = scene().findNearest<Generator>(pos, 30.0f, [](Generator& g) { return g.fuel > 0; },
                                              /*horizontal*/ true);  // + a filter, ignoring height
scene().forEachWithin<Lamp>(pos, 20.0f, [](Lamp& l, float distance) { l.flicker(distance); });
GameObject* well = scene().findNearestWithTag("water", pos, 50.0f);
```

They scan that type's objects, which is fine for hundreds or a few thousand.
Many thousands of simple things belong in a `ProxySet` (its `query` /
`nearest` use a grid). Rules about what may be near what stay in the game:
the sandbox's `Generator::covering` asks for the nearest generator whose own
`powerRadius` reaches a point (a filter on findNearest), and the build tool
blocks a lamp post without one.

### Custom material with its own shader

1. Write `mything.vert` and `mything.frag` in your game's `shaders/` folder.
   Copy `engine/shaders/standard.vert` as a starting point. Fragment shaders
   that want lighting `#include "ve_lighting.glsl"`, build a `VeSurface`
   (start from `veDefaultSurface(position, normal, albedo)`: it sets every
   member, also ones added later) and call `veEvaluateLighting(s)`. Read parameters from `veMaterial().params[i]`
   and textures with `veSample(veMaterial().textures[i], uv)` (normal maps:
   `veUnpackNormal(veSample(...))`, which rebuilds Z for cooked BC5 maps).
   **Opaque shaders also write the thin G-buffer** (used by SSGI/SSR):
   `layout(location = 1) out vec4 outGBuffer;` … `outGBuffer = veGBuffer(N, roughness);`,
   and the albedo target (DLSS Ray Reconstruction's guides):
   `layout(location = 2) out vec4 outAlbedo;` … `outAlbedo = veGBufferAlbedo(albedo, metallic);`
   (after decals; `vec3(1.0)` for unlit colour).
   (A reader of that roughness takes `abs(w)`: it is negative for surfaces that keep SSGI off themselves.)
   If you leave them out, the shader still works, but SSGI/SSR (normals) or
   Ray Reconstruction (albedo) see garbage for those pixels.
   **Decals** (bullet holes, puddles...) land on your shader if it calls
   `veApplyDecals(s, geometricNormal, dFdx(P), dFdy(P), VE_DECAL_LAYERS_ALL)`
   on its `VeSurface` before `veEvaluateLighting(s)` (take the derivatives
   before any `discard`; see `ve_decals.glsl` and `standard.frag`).
   Shaders with their own lighting loop should only visit the point lights of
   the pixel's cluster: `VeLightList list = veLightList(P);` then
   `lights.point[veLightAt(list, k)]` for `k < list.count` (see the template's
   `mygame_toon.frag`), multiplying each light by `veSpotFactor(L, l)` (`l`:
   unit direction towards the light) so spot lights keep their cone and
   cookie, or by `veSpotColor(L, l)` (a `vec3`) to also keep the cookie's
   colour and the chromatic aberration fringes.
2. Document the parameter layout at the top of the shader.
3. In C++:
   ```cpp
   ve::ShaderDesc d;
   d.name = "MyThing"; d.vertex = "mything.vert"; d.fragment = "mything.frag";
   d.cull = ve::CullMode::None;                // optional state
   auto mat = renderer.createMaterial(renderer.createShader(d));
   mat->setVector(0, {1, 0.5f, 0.2f, 1});
   mat->setTexture(0, assets.loadTexture("textures/foo.png"));
   go.addComponent<ve::MeshRenderer>(mesh, mat);
   ```
4. If the vertex shader moves vertices (wind etc.), also write a shadow vertex
   shader following the contract in `engine/shaders/shadow.vert` and set
   `d.shadowVertex`. Otherwise set `d.castShadows = false`.
5. Transparent? Set `d.blend = AlphaBlend; d.queue = RenderQueue::Transparent; d.depthWrite = false;`.
   Transparent shaders may sample scene depth via `frame.builtinTextures.x` (see `water.frag`).
6. Finer geometry near the camera? Set `d.tessControl` / `d.tessEvaluation`
   (`.tesc` / `.tese`; `river.tesc` and `river.tese` are the example). The
   vertex shader passes world-space values on and still writes `gl_Position`,
   because devices without tessellation shaders draw the plain mesh. Give an
   edge a level from its own two endpoints only, or neighbouring triangles
   crack. Shadow and depth passes don't tessellate: keep displacements small
   or fade them out.

The CMake glob picks up new shader files automatically. Re-run CMake when you
add a file (`cmake -B build`); the VS Code build task does this every time.

**Hot-reload.** While the app runs, saving a shader (or anything it
`#include`s) recompiles it with the build's own glslc command and rebuilds the
pipelines that use it, within about half a second. Compile errors go to the log
and the old version keeps running. This covers `ShaderDesc` shaders and pipelines
made with `createFullscreenPipeline` / `createComputePipeline`. Keep those as
`ve::PipelineHandle` members, which always give the current `VkPipeline`. New
shader files still need a rebuild. `VE_SHADER_HOT_RELOAD=0` turns it off.

**"Compiling shaders" in your UI.** A shader's pipelines compile in the
background (from when it's created); until they're done, objects using it
aren't drawn. To show that:

```cpp
const ve::CompileStatus c = renderer().compileStatus(); // each frame: pipelinesPending, shadersPending, busy()
m_sub = renderer().compileEvents().subscribe([this](const ve::CompileEvent& e) {
    if (e.type == ve::CompileEvent::Type::Started) m_compiling = e.name; // also Finished / Failed (+ ms)
});
m_loadSub = engine().loadEvents().subscribe([](const ve::LoadEvent& e) { /* Began, StepStarted, ... Ended */ });
```

Keep the `ve::Subscription` as a member: it unsubscribes when destroyed. The
sandbox HUD's corner note (`Hud::drawCompiling`) is an example; loading
screens already show "Compiling shaders" through `loadStatus()`. Create
shaders early (while loading) so they're ready by the time they're drawn.

### Share textures and materials between models

Export from Blender as **glTF Separate** (.gltf + .bin + images) with every
model writing into one folder tree, e.g. `assets/models/buildings/*.gltf` and
a shared `assets/models/buildings/textures/`. Image files are cached by path,
so all models that reference `concrete_albedo.png` share one GPU texture
(`.glb` files embed their images: one copy per model).

To share one *material* (and tune it in one place), add a material file named
after the Blender material, `assets/materials/Concrete.material`:

```json
{
  "version": 1,
  "albedo": "models/buildings/textures/concrete_albedo.png",
  "normal": "models/buildings/textures/concrete_normal.png",
  "metallicRoughness": "models/buildings/textures/concrete_orm.png",
  "occlusion": "models/buildings/textures/concrete_orm.png",
  "roughness": 1.0, "metallic": 1.0, "uvScale": [1, 1]
}
```

Bake an occlusion map **without a ground plane** under the model, and with a
short reach (the homestead's parts: 0.9 m). The engine's ambient light takes
what lies below the horizon as the sunlit ground's bounce, and darkens what
stands on the ground with the screen-space occlusion. A map that counts the
ground as a black wall leaves the foot of every wall and prop with half its
fill light. Under a roof a map below about 0.7 also takes the ground's bounce
away altogether (the engine reads it as "indoors" there), so keep the
occlusion of a porch's or a veranda's walls for what really shuts them in.

Every glTF material called `Concrete` (or `Concrete.001`...) now uses this one
material instead of its own. Or name the file explicitly with a custom
property `material` = `materials/concrete.material` on the Blender material
(export with Include > Custom Properties). From code:
`assets().loadMaterial("materials/concrete.material")`. Edit it live in the
editor (Assets > Materials) or in a text editor; Save writes the file.

Custom shaders keep StandardMaterial's layout and add inputs:
`"fragmentShader": "mygame_painted.frag"`,
`"textures": [{"slot": 5, "path": "textures/grunge.png"}]` (slots 5-12; 13 is the retro-reflection mask, 14 the parallax height map),
`"params": [{"slot": 4, "value": [0.5, 1, 0, 0]}]` (slots 4-10; see `MaterialAsset.hpp`).
Enum fields take their names or numbers: `"mode": "Cutout"` or `"mode": 1`.

**Iridescence (fish scales, beetle shells, oil):** `"iridescence": 0.35` (0..1)
gives a metal's reflection the colours of a thin film, which change with the
angle; `"iridescenceThickness"` (nm, 250 by default) says which. It needs
`metallic` and shows best over a scale normal map
([26-wildlife.md](26-wildlife.md)). From code: `StandardMaterial::setIridescence`.

**Translucency (leaves, paper, cloth, lampshades):** light reaching the back
of a thin surface comes through it, spread evenly (Blender's Translucent
BSDF). `"translucency": 0.4` (0..1) splits the diffuse light: the front
reflects albedo x (1 - t), the back lets albedo x `"translucencyColor"` x t
through; `"translucencyTexture"` (R, linear: name it `*_mask`) says where
(thin leaf 1, veins 0). Use it with `"mode": "Cutout"` (double sided) for
leaf cards. From code: `StandardMaterial::setTranslucency(amount, color)`.
It lives in the standard layout (params[11], textures[15]), so
`standard_painted.frag` has it too; a custom shader copies standard.frag's
three lines (`veStandardTranslucency`, `veTranslucentLighting`). It costs
nothing on materials without it; on those with it, the lights behind the
surface (which the front skips) are shadow-tested once each. Cutout leaves
also let that share of the sun through their shadows (luminance only: shadow
maps aren't coloured; two leaves on top of each other pass about the product;
ray-traced shadows stay solid). Savanna:
`SAVANNA_LEAFTEST=1` (a plain and a translucent card with a lamp behind them).

**Glass (window panes, bottles, a lamp's chimney):** `"mode": "Transparent"`
with `"glass": true` (`StandardMaterial::setGlass`). Alpha is then how opaque
the sheet's body is (0 = perfectly clear; dust and tint more), and the pane
mirrors the sky, the sun and the lamps at full strength whatever its alpha,
more so at a grazing angle. Without it a transparent material fades as a
whole, reflection included: right for a ghost or a fading object, wrong for a
window, which then reads as a hole. Model a pane as one face or a thin closed
box (the reflection counts both of the sheet's faces). The testbed's
`render.sky_light` measures both.

**Grass tufts, bushes and crowns with a dark inside:** bake how open each
vertex is into the vertex colours' alpha (1 = in the open, 0 = shut in by the
plant's own blades or leaves; rays from every vertex against the plant's
mesh do it, as `tools/blender/homestead/game_cover.py` does for the
homestead's tufts) and set `"vertexOcclusion": 1` on the material
(`StandardMaterial::setVertexOcclusion`). Alpha then dims the fill light at
the vertex (sky, ground bounce, probes, and that light coming through a
translucent leaf) and nothing else: the sun is left to the shadow maps, and
alpha is no longer opacity (the vertex colours' rgb still tints, by
`"vertexColorWeight"`). The screen-space and ray-traced bounce and occlusion
(`ScreenSpaceGIPass`) leave such a surface alone, so give it the option only
together with baked values: with alpha 1 everywhere it would only lose that
pass. `standard.frag` only. A custom shader that wants the same passes
`true` as the third argument of `veGBuffer`.

**Vertex-painted dirt, wear and wetness:** `"fragmentShader":
"standard_painted.frag"` (engine shader) reads the vertex colour as paint
masks (R dirt, G wear, B wet; fill the colour attribute with black first;
A = baked ambient occlusion, 1 = open, so rooms and corners are dark without
ray tracing: the outpost kit bakes it, docs/12-outpost-kit.md)
with optional dirt / grunge / wear textures in slots 5-7 and settings in
params 4-8 (documented at the top of the shader). It's a starting point:
copy it into your game as `mygame_painted.frag` to change it. A **baked
normal** (texture slot 8, settings params slot 9: strength, UV scale) adds a
per-asset normal map on the mesh's own UVs (damage baked in Blender) on top of
the material's tiled normal map; export the glTF with tangents
(Data > Mesh > Tangents) so the engine uses the tangent space it was baked in. Savanna's
`SAVANNA_PAINTTEST=1` shows a test wall (`materials/painted_test.material`).

**Buildings from shared textures:** `"fragmentShader":
"standard_building.frag"` is for a village of different houses that share a
few tiling materials and a trim sheet, where a baked atlas for each would cost
hundreds of MB. Its surface (plaster, planks: the usual albedo, normal and
metallicRoughness) comes off where vertex paint G and a mask texture say, and
shows a whole second surface (brick: slots 5-7, own UV scale). With
`parallaxDepth` the second one lies behind the first one's thickness, with its
own relief (`height`), so the broken edge hides and shades it. Vertex paint R
is dirt, B wetness, A baked occlusion, as in `standard_painted.frag`; a slow
world-space variation (params slot 8) hides the tiling. The values are listed
at the top of the shader. Cost: every texture is read once, by the mesh's UVs
(`standard_painted.frag`'s overlays are triplanar); a pixel with no wear
painted reads the surface alone, a worn one marches 8-24 steps of up to two
reads, plus 6 steps for the self-shadow, and like all parallax that stops
where the relief is under a pixel deep. Lay the UVs out in metres, give the
mesh a vertex every 10-20 cm where wear should vary, and leave one-off damage
(cracks, stains, posters) to decals. It has no Blender preview yet. The kit
that uses it: [25-village-kit.md](25-village-kit.md). Testbed:
`render.building_shader`.

**In Blender:** run `tools/blender/ve_painted_node_group.py` once (Scripting
workspace, Run Script). It makes a **"VE Standard"** node group (standard.frag:
the material file's fields as inputs, translucency included; the preview
uses the engine's maths) and a "VE Painted" node group with the same maths
and inputs named like the material file's values, plus an example material
showing the wiring, so vertex / texture painting looks like the engine while
you paint. VE Painted's optional **Paint Mask** input (a vector: x dirt,
y wear, z wetness) replaces the vertex colours while connected, for painting
details from textures or procedural masks that you then bake onto the mesh
(the engine itself still reads vertex colours). Mark it as an asset (the
script does) to reuse it in every project. `tools/blender/test_ve_painted.py` / `test_ve_standard.py` check the
groups against the shaders and the export (`blender -b --factory-startup
--python <test>`). **Imported models** (glTF, FBX, Poly Haven): Material tab >
VE Engine > **Convert to VE Standard** (or "Convert selected objects") rewires
their Principled BSDF (+ Translucent BSDF) into a VE Standard node with the
same images and values, and says what didn't carry over (a roughness map that
isn't an ORM's G channel, subsurface...). The panel's **Mode** (Auto / Opaque /
Cutout / Transparent) and **Cutoff** go into the file; Auto = Cutout when the
Alpha input is used. Alpha must be in the albedo image for the engine: an
alpha wired from another image (Poly Haven's `*_alpha` maps) is merged into
`<albedo>_rgba.png` on export. **Getting it into the engine:** the glTF
exporter can't describe the group, so the engine uses a material file named
after the Blender material instead (`assets/materials/<name>.material`, from
the node's values and images). With the script installed as an add-on
(Preferences > Add-ons > Install from Disk), **File > Export > glTF 2.0 writes
them by itself**: one file per VE Standard / VE Painted material in the export, into the
`assets` folder the .gltf is saved under ("Write with glTF export" in the
panel turns it off; the panel shows what the last export wrote, the console
lists warnings). By hand: Material tab > VE Engine > **Export VE material**
(this one) or **Export all VE materials** (every one in the .blend). Export the
model as glTF Separate with Data > Mesh > Vertex Color = **Active** (the paint
lives in the vertex colours). The example material samples the grunge / dirt /
wear images **world-space triplanar** like the shader (helper groups "VE
Triplanar Coords" / "VE Triplanar Blend"; pick the image in the first of the
three image nodes), so the preview matches the game on rotated and joined
objects; materials wired with a Box-projected image node get a **Convert
overlays to triplanar** button in the panel. Damage brush alphas for painting wear
and concrete damage (edge chips, flakes, scratches, spalls, pitting, cracks,
crumble) are in `tools/blender/brushes/` (made by
`tools/blender/make_damage_brushes.py`; its header says how to set them up).

### Splines: paths through the world
`ve::Spline` (scene/Spline.hpp) is a smooth curve through control points (in
the object's local space; the curve passes through every point). Lay them in
the editor (Create > Spline, docs/05-editor.md "Splines") or from code:

```cpp
auto& s = obj.addComponent<ve::Spline>();
s.setPoints({{{0, 0, 0}}, {{20, 0, 5}, 2.0f}, {{40, 0, 0}}});  // position, width factor
auto path = s.path();                        // world space, cached; shared_ptr: safe to keep on another thread
for (float d = 0; d < path->length(); d += 5.0f) {
    auto p = path->at(d);                    // position, tangent (unit), width, distance
    spawnPost(p.position, p.tangent);
}
auto c = path->closest(pos, 10.0f);          // nearest within 10 m (horizontal); c.separation = inf if none
if (c.separation < 3.0f && c.side > 0.0f) { /* within 3 m, on the right-hand side */ }
```

Something that follows a spline polls `spline.version()` and rebuilds when it
changes (points edited, the object moved). `closest()` uses a grid of the
path's segments, so querying many points (terrain samples) stays cheap.

### Decals: bullet holes, puddles, cracks

A decal is a box that projects along its -Z (forward) onto every surface
inside it; its scale is its size (x width, y height, z depth). It can change
albedo, normal, roughness and metallic, each with its own opacity, all times
its alpha (colour alpha x albedo texture alpha x mask alpha x fades).

```cpp
// Placed in the world (also: editor Create > Decal, scene files, prefabs).
auto& go = scene.spawn("Puddle");
go.transform().setPosition({4, 0, 2});
go.transform().setLocalEuler({-90, 0, 0});          // project straight down
go.transform().setLocalScale({3, 2, 0.6f});
auto& p = go.addComponent<ve::DecalProjector>();
p.mask = "textures/decals/puddle_mask.png";         // A = shape, G = roughness
p.color = {0.45f, 0.43f, 0.4f, 1}; p.blend = ve::DecalBlend::Multiply; // wet = darker
p.roughness = 1; p.roughnessOpacity = 1; p.flatten = 1;               // glassy, flat water

// Fire and forget (no GameObject): replaced oldest-first when the pool is full.
ve::Decal hole;
hole.albedoTexture = assets.loadTexture("textures/decals/bullet_hole_albedo.png");
hole.normalTexture = assets.loadTexture("textures/decals/bullet_hole_normal.png"); // *_normal: a normal map
if (auto hit = physics().raycast(eye, dir, 100.0f))
    renderer().decals().spawn(hole, ve::DecalSystem::onSurface(hit->point, hit->normal, {0.2f, 0.2f}), 60.0f /* s */);
```

- `sortOrder`: higher draws on top (bullet holes over puddles).
- `layers` / `StandardMaterial::setDecalLayers(receive)`: keep world decals
  off characters, e.g. `setDecalLayers(~ve::kDecalLayerWorld)`.
- Decals on moving objects: a projector parented to the object follows it;
  spawned ones can be moved with `decals().setTransform(handle, world)`.
- Normal and mask textures must load as Normal / Data: name them `*_normal` /
  `*_mask` or give them a `.texture` file (see "Import assets").
- **A mesh as the decal** (a road marking, a stain with an outline, a crack modelled by hand): give the
  mesh a material in Ground mode (`"mode": "Ground"`, `StandardMaterial::Mode::Ground`). It blends over
  what it lies on and casts no shadow, and a depth bias keeps it from flickering, so it may lie exactly in the
  surface. A shader of your own gets the same with `ShaderDesc::depthBias`. Test: `render.mesh_decal`.

### Fake depth: parallax occlusion (materials and decals)

A height map plus a depth in metres makes a flat surface look carved in:
cobbles, cracks, potholes, bricks. The surface steps aside where its near
rim hides what is behind, and the rim can shade the hollow from the sun.
Height is the map's red channel: 1 is the surface, 0 is `depth` below it.
The shader knows nothing else. Water, rubble and ruts all come from the
textures:

```cpp
// Standard material (code). In a .material file: "height", "parallaxDepth", "parallaxShadow".
mat->setHeightTexture(assets.loadTexture("textures/cobbles_height.png"));
mat->setParallax(0.04f /* m */, 1.0f /* self-shadow strength, 0..1 */);

// Decal: a pothole with a puddle in it.
auto& p = go.addComponent<ve::DecalProjector>();
p.albedo = "textures/decals/pothole_albedo.png";  // mud, gravel; the water darker
p.mask   = "textures/decals/pothole_mask.png";    // A = shape, G = roughness (low on the water)
p.height = "textures/decals/pothole_height.png";  // a flat plateau at the waterline = the puddle
p.parallaxDepth = 0.14f; p.parallaxShadow = 1;
p.roughnessOpacity = 1; p.normalOpacity = 1;
```

- Without a normal map, the normal comes from the height map, so a flat
  stretch of the height map shades as flat water. If you give a normal map,
  keep it consistent with the height map.
- Keep `parallaxDepth` near the real depth. Steep views of deep maps smear,
  and silhouettes stay flat: it's a shading trick, not geometry.
- Cost: 8-32 texture reads per pixel in a hollow, plus 8 for the self-shadow
  (sun 0 only); one where the map is white. A material's relief fades out
  where it is less than 2.5 pixels deep on screen and costs nothing under one
  (30 mm at 1080p: about 30 m). Use it on hero surfaces and decals, not on
  every material.
- `tools/blender/militia/game_decals.py` generates the pothole set, as an
  example of building the height, albedo and mask together.
- Iterate on decal textures in the testbed, not in a full scene: a test that
  puts the decal on a patch of the real surface and screenshots it renders in
  seconds where the outpost takes most of an hour on a software GPU.
  `render.parallax` is the pattern:
  `VE_HEADLESS=1 ./testbed --test render.parallax --shots shots` (in
  `build/testbed`).

### Road signs: retro-reflection

Retro-reflective sheeting sends light straight back towards where it came
from. A sign blazes in a torch's or headlights' beam seen from beside the
lamp, and with the sun behind the viewer; from anywhere else it is an
ordinary sign. Every light counts, its shadow and fall-off included, and the
light comes back in the albedo's colour:

```cpp
mat->setRetroReflection(300.0f /* gain: x a white matte surface */,
                        1.0f   /* lobe width, degrees */,
                        0.6f   /* rainbow in the halo, 0..1 */);
mat->setRetroReflectionMask(assets.loadTexture("textures/prism_hex_mask.png"), 80.0f /* repeats */);
// .material: "retroReflection": 300, "retroSpread": 1, "retroRainbow": 0.6,
//            "retroMask": "textures/prism_hex_mask.png", "retroMaskTiling": 80
```

- **Gain**: 50-150 for engineering-grade sheeting, 300-1000 for prismatic.
  Lower it for a stylised look; it is HDR, so bloom picks it up.
- **Lobe width**: the angle between the lamp and the eye, seen from the sign,
  where the response is down to 1/e. At 1 degree, a torch held at the eye
  lights a sign 4 m away fully, and headlights 1 m from the driver's eye light
  it from about 60 m. With the sun behind you, a near sign shows a bright spot
  where your head's shadow would fall; a far one glows whole.
- **Rainbow**: prismatic sheeting splits colour at the lobe's edge; the core
  stays white. The hue turns with the angles and with the mask's G.
- **Mask**: R = strength (prism cells 1, the seams between them 0), G = a hue
  offset per cell. It repeats `tiling` times across the UV 0..1. Real cells
  are millimetres across, so the pattern shows only close up, as on a real
  sign. Name it `*_mask` so it loads as data. The testbed test
  `render.retro_reflection` builds a hexagonal one in code (`hexMask()`).
- Every light counts as it lights anything else: its shadow, fall-off, a spot
  light's cone and its cookie (`SpotLight::cookie`), colour fringes included.
  A torch's dark middle or smudges show in the sign's glare as they do on a
  wall.
- Cost: a few instructions per light, inside the light loop that already runs.
  Other materials pay nothing.

### Add a full-screen post-process effect

```cpp
struct TintPush { uint32_t src; float strength; };
class TintPass : public ve::FullscreenPass {
public:
    TintPass() : FullscreenPass("Tint", ve::RenderStage::PostProcess, 10,
                  {.fragment = "tint.frag", .output = "TintOut", .inputs = {"SceneColor"}}) {}
    void setup(ve::RenderGraph& g) override {
        g.createTexture("TintOut", {.format = VK_FORMAT_R16G16B16A16_SFLOAT}); // screen-sized, auto-resized
        FullscreenPass::setup(g);
    }
    void prepare(ve::FrameData&) override { setPush(TintPush{inputIndex(0), strength}); }
    void onGui() override { ImGui::SliderFloat("Strength", &strength, 0, 1); }
    float strength = 0.5f;
};
renderer.graph().addPass<TintPass>();
```

`tint.frag` starts with `#define VE_CUSTOM_PUSH_CONSTANTS`, includes `ve.glsl`,
declares a matching `layout(push_constant)` block and reads the input with
`veSample(pc.src, inUV)`. You cannot read and write the same texture in one
pass. Either write a new texture and have later passes use it, or blend onto
the target (`Desc::blend`) as `VolumetricFogPass` does.

### Optional screen-space effects (contact shadows, SSGI, SSR, depth of field)

They're opt-in passes in `ve_effects`. Add the ones you want after `addDefaultEffects`:
```cpp
#include <vfx/ContactShadows.hpp>           // the sun's small shadows: pebbles, grass, posts at the ground
#include <vfx/ScreenSpaceGI.hpp>            // bounce light + AO
#include <vfx/ScreenSpaceReflections.hpp>   // wet ground, polished surfaces
#include <vfx/DepthOfField.hpp>
renderer.graph().addPass<vfx::ContactShadowsPass>();
renderer.graph().addPass<vfx::ScreenSpaceGIPass>().intensity = 1.0f;
renderer.graph().addPass<vfx::ScreenSpaceReflectionsPass>();
auto& dof = renderer.graph().addPass<vfx::DepthOfFieldPass>();
dof.enabled = false;              // e.g. turn on while aiming / in menus
dof.autoFocus = false; dof.focusDistance = 2.0f; dof.aperture = 4.0f;
```
Each one is listed in the F1 overlay with a checkbox and its sliders. Contact
shadows, SSGI and SSR need opaque shaders to write the thin G-buffer (see the
custom-material recipe): a pixel without it gets none of them.
SSR reflects only smooth surfaces (`maxRoughness`), so lower a material's
roughness (e.g. wet terrain) to make it reflective.
SSGI takes whatever its rays pass behind to be `thickness` (0.5 m) thick: a
ray deeper behind a surface than that goes on, so railings, posts and grass
do not shade a wall well behind them. Raise it (up to `radius`) if rays slip
through solid things and light leaks onto what stands behind them; lower it
for a scene of thin things.

On GPUs with hardware ray tracing both trace rays against the whole scene
(off-screen things reflect and occlude too); `pass.rayTracing = false` keeps
the screen-space version.

### Ray tracing (GPUs that have it)

Nothing to do for the common case: StandardMaterial shaders, terrain and
instance groups are in the ray tracing scene, sun shadows are traced and
SSGI / SSR trace rays. `RendererSettings::rayTracing` (all of it) and
`rayTracedShadows` switch it at runtime (F1 > Ray tracing has both, plus
stats); `Renderer::rayTracing().supported()` says whether the GPU can.

- **Custom shaders in reflection probes:** a `ReflectionProbe` captures only
  shaders that opt in (`desc.probeCapture = true`, opaque). The contract:
  the vertex program uses `veViewProj()` for `gl_Position` (the camera's
  matrix, or the probe face's), and the fragment program, when
  `veIsCapture()`, writes `veCaptureColor(emissive, worldPosition)` to
  location 0 and its G-buffer outputs as always (the probe is lit later from
  those). `veEvaluateLighting` already returns only the emitted light in a
  capture, so a shader that calls it needs just the two lines. Geometry
  that turns to the viewer (billboards) turns to `frame.probeCapture.xyz`
  in a capture. A shader with its own reflection (water) adds the camera
  probe as `env = sky * (1.0 - c.a) + c.rgb` with `c = veCameraProbe(R, roughness)`
  ([24-reflection-probes.md](24-reflection-probes.md) section 10).
- **Custom shaders:** say how rays see the material, in its `ShaderDesc`:
  ```cpp
  desc.rayTracing = ve::RayTracedSurface::Standard; // StandardMaterial params/texture layout (default)
  desc.rayTracing = ve::RayTracedSurface::Terrain;  // the terrain's splat layers (its own layout; the engine's use)
  desc.rayTracing = ve::RayTracedSurface::Constant; // a flat colour:
  desc.rayTracingAlbedo = {0.3f, 0.25f, 0.17f};
  desc.rayTracing = ve::RayTracedSurface::None;     // invisible to rays (it keeps shadow-map shadows)
  ```
  A surface whose shape doesn't come from its mesh (vertex-shader wind, GPU
  grass) should be `None`: rays would see the undeformed mesh.
- **Receiving ray-traced shadows:** a fragment shader that calls
  `veDirectionalShadow` / `vePointShadow` (directly or via
  `veShadeStandard` / `veEvaluateLighting`) or `vfxSunShadow` gets them if
  its source contains the marker `@ve-ray-tracing` in a comment (the build
  then also makes `name.rt.spv`). Without it, on ray tracing GPUs, sun
  shadows miss what rays see and shadowed point lights cast none. Re-run
  CMake after adding the marker.
- **Materials and passes that light surfaces:** the marker
  `@ve-light-visibility` in a comment also builds `name.lv.spv`, which reads
  the shadows and the sky visibility LightVisibilityPass stored for the pixel.
  A material shader needs `ShaderDesc::depthFragment` as well: a program that
  drops exactly the pixels the material drops and writes the geometric normal
  (`depth_prepass.frag` for the standard layout), and
  `invariant gl_Position` in its vertex program. A `.material` file's
  `fragmentShader` and a grass's own `fragment` get theirs by themselves when
  they have the marker: with it you say the program drops what the standard (or
  built-in grass) program drops, nothing else. Give every opaque shader that
  covers much of the screen the marker: without it each hidden layer is lit in
  full. Re-run CMake after adding it. A pass that lights pixels
  again (FullscreenPass: `lightVisibility`) is drawn with both programs and
  discards where `veVisibilityAt(uv, depth)` is false: surfaces without a
  pre-pass (a game's own shaders) have nothing stored.
- **Call `veEvaluateLighting` once per program.** Everything is inlined, and
  each call brings 22 ray queries into the `.rt` variant; a driver's compile
  time grows faster than the size, and loading waits for it (four calls in
  `river.frag` took NVIDIA's minutes). To light several surfaces, loop over
  them with `[[dont_unroll]]`; the same rough surface in several colours is
  one `veEvaluateMatte` (lit black and white; mix by albedo). `vfx_river.glsl`
  does both. Test: `render.shader_size`.
- **Expensive transparent surfaces** (tessellated, or many small triangles):
  give the shader `ShaderDesc::surfaceFragment` and `surfaceShade`, and it is
  lit once per pixel (docs/01-architecture.md 5.6a;
  `engine/shaders/include/ve_surface.glsl`). Example: `river_surface.frag`,
  `river_shade.frag`.
- **Soft fire and lamp shadows:** set `PointLight::sourceRadius` to the size
  of the glowing thing (campfire 0.3 m, torch 0.07 m); 0 is a hard point.
- **Tracing rays yourself:** in a shader built for ray tracing GPUs only (like
  `rt_gi.frag`), `#include "ve_raytracing.glsl"`: `veRtVisible(origin, dir,
  tMax)` for shadow rays (`veRtVisibleCoarse` ignores alpha: cheaper, for
  soft terms where leaves can count as solid), `veRtTrace(origin, dir, tMax, VE_RT_MASK_VISIBLE,
  hit)` for the closest hit (position, normal, albedo, emissive),
  `veRtShadeHit(hit)` for its light. Create such a pipeline only when
  `supported()`.

### Add a custom (non-full-screen) render pass

Derive from `ve::RenderPass`. In `declare()` list every texture you touch with
its `Access`. In `execute()` use `ctx.beginRendering(...)`, bind pipelines
built with `ve::PipelineBuilder` (always `.layout(renderer.pipelineLayout())`),
push constants, and draw. You can reuse `renderer.drawItems(ctx, indices, PassKind::Forward)`
to draw scene meshes. If you need to switch a texture from writing to
sampling inside one pass, call `graph().transition(ctx.cmd, tex, Access::Sampled)`.

Multi-step full-screen passes (downsample chains, trace + apply) don't need
`FullscreenPass`: create pipelines with `renderer.createFullscreenPipeline(...)`
and record each step as one call, with `graph().sampled(tex)` giving the
bindless index a shader samples:
```cpp
ctx.fullscreen({{m_half}}, m_trace, TracePush{graph().sampled(r.sceneDepth())});
graph().transition(ctx.cmd, m_half, ve::Access::Sampled);
ctx.fullscreen({{r.sceneColor()}}, m_apply, ApplyPush{graph().sampled(m_half)});
```

### Global shader parameters

`renderer.setGlobalParam(i, vec4)` appears as `frame.globalParams[i]` in every
shader. There are 16. Slots 0–9 are used by `ve_effects` (wind, weather, sun, ripples, wakes;
see `vfx.glsl`). Games should use 10–15.

### A kind of asset of your own: items, weapons, recipes

Data that several objects or scenes share is a file, not fields of a component. Register a plain
struct with an extension, in the engine or in a game's `code/`:

```cpp
struct Weapon { float damage = 10.0f; std::string model; };

VE_REGISTER_TYPE(Weapon, "Weapon")
{
    t.category("Gameplay").asset({.extension = ".weapon", .title = "Weapon"});
    t.field("damage", &Weapon::damage).range(0.0f, 500.0f);
    t.field("model", &Weapon::model).assets(".gltf .glb");
}
```

The editor then has Assets > New > Gameplay > Weapon, shows the files in the Assets panel and edits
them in the Asset panel. A component names one by its path and reads it where it uses it:

```cpp
t.field("weapon", &Archer::weapon).assets(".weapon");              // std::string weapon;
const float damage = ve::assetData<Weapon>(weapon)->damage;        // never null; follows the file
```

What people see of a field is set in the same line; the stored value and its name in files never change:

```cpp
t.field("mass", &Crate::mass).unit("kg").zero("Automatic");         // 0 is shown as "Automatic"
t.field("lean", &Crate::lean).radians();                            // shown in degrees; .asSlope(), .asSize()
t.field("fuse", &Crate::fuse).unit("s").usableIf<Crate>([](const Crate& c) { return c.explodes; }); // else greyed out
```

Also: `.alongGround()` (a vec2 whose numbers are X and Z), `.structure("TerrainMaterial")` (a JSON property shown as that
struct's fields) and `.notSaved()` (a handier view of what another, `.hidden()` field saves, such as a terrain's wave lengths).

How to word labels, units and tooltips: docs/32-editor-text.md. Test: `scene.fields_shown`.

`.mood` and `.ambience` (docs/07-audio.md) are made this way. Tests: `assets.data_types`, `code` in
`tools/test_editor.py`.

### Import assets

Put files under `<game>/assets/` (copied next to the exe on build), then
`assets().loadTexture("textures/x.png")`, `loadModel("models/x.gltf")`
followed by `scene.instantiate(*model)`, or `loadAudio("audio/x.wav")`.

**How an image loads is decided by the image, once** (`TextureSettings.hpp`),
never by the code loading it. Its file name's last word picks the type:
`*_normal` / `*_n` / `*_nrm` -> Normal map; `*_rough`, `*_ao`, `*_orm`,
`*_mask`, `*_height`, `*_detail`... -> Data (linear); anything else -> Color
(sRGB). A size (`_2k`) or `_gl` at the end is skipped (`wall_nor_gl_2k.jpg` is a
normal map). For anything else, put a settings file next to it,
`rock_bump.png.texture`:

```json
{ "type": "Normal", "maxSize": 1024 }
```

(also `mipmaps`, `compress`, `filter`: Linear / Nearest, `wrap`: Repeat /
Clamp, `alphaCutoff`). A glTF that uses an image as a normal / data map while its settings
say otherwise gets a warning naming the fix.

**Cut-out foliage keeps its coverage in the mips.** A leaf or grass texture
whose blades are a few texels wide would lose them in its smaller mip levels:
the averaged alpha drifts to the image's mean, and from afar the plant turns
into solid cards or disappears. Colour images whose alpha looks cut out get
coverage-preserving mips by themselves (cutoff 0.5); when the material tests
at another cutoff, or the detection misses (soft edges), give the albedo a
settings file, `leaves_albedo.png.texture`:

```json
{ "alphaCutoff": 0.5 }
```

and every mip level keeps the share of texels that pass that alpha test, so a
crown or a tuft stays as open as it is close up (`0` turns it off).

**Cooking.** Textures you load are cooked into GPU-ready files (BC7 colour,
BC5 normal maps, BC4 greyscale data, with mips: KTX2) in `build/bin/cooked/`:
the first run loads the PNG and cooks it on a worker thread, later runs load
the cooked copy (no decoding, no mip generation, 4-8x less GPU memory). A
changed image, settings file or cooker version cooks again by itself.
`build/bin/vecook` cooks everything at once (before a release, or in CI;
`--check` lists what's stale, `--clean` removes leftovers). `VE_COOK=0` runs
on the source images, `VE_COOK=sync` cooks before loading.
Normal-map shaders must rebuild Z: use `veUnpackNormal(texel)` (cooked
normal maps only store X and Y).

**Alpha-tested images keep their coverage in the mips.** Averaging a leaf
card's alpha makes thin parts (twigs, needles, leaf tips) fall below the
cutout's 0.5 a few mips down, so trees thin out and go see-through at a
distance. Colour images whose alpha is cut out (mostly 0 or 1) are detected
and each mip's alpha is scaled so the same share of texels stays at or above
0.5, both when cooked and when loaded from the source image (those mips are
then built on the CPU). `"alphaCutoff"` in the `.texture` file overrides it:
the material's cutoff if it isn't 0.5, `0` for plain averaging (soft
transparency the detection mistook for a cutout). Testbed:
`render.alpha_coverage_mips`.

**Sounds cook too:** WAV and FLAC files become Ogg Vorbis in the same cache
(the sandbox's 92 MB of WAV: 7 MB), sample-exact in length so loops stay
seamless. Author in WAV / FLAC; to tune one, put `<sound>.audio` next to it:

```json
{ "quality": 0.2, "mono": true, "sampleRate": 22050 }
```

(`quality` -0.1..1, default 0.4 ~ 128 kbit/s stereo; `mono` for positional
sounds; `"compress": false` keeps the source file). MP3 / Ogg files are used
as they are.

**Models cook too:** a `.gltf` / `.glb` becomes `<model>.vemodel` in the cache
(parsed, normals and tangents computed: loading is reading arrays). Put
`<model>.model` next to a model to make cooking do more:

```json
{
  "autoLods": 2,              // simplified levels for variants with one level (0..3); authored _LOD1.. levels are kept as they are
  "lodRatio": 0.35,           // triangles kept per level
  "lodMaxError": 0.08,        // allowed deviation (relative to the size), doubles per level
  "lodFaceted": false,        // low-poly flat-shaded art: keep it faceted
  "impostor": true,           // an octahedral impostor of LOD0 as the last level (foliage)
  "lodSwitches": [0.10, 0.035, 0.012], // LOD0 until this size, LOD1 until, LOD2 until: shares of half the screen's height its bounding radius covers
  "meshLevels": 3,            // with an impostor: mesh levels before it (1 = LOD0, then the impostor)
  "impostorFrames": 12, "impostorResolution": 128, "impostorAlphaCutoff": 0.45,
  "impostorBackground": [0.3, 0.3, 0.3],   // colour of empty atlas texels: near the model's average
  "materials": { "Bark": "materials/acacia_bark.material" }   // slot (Blender material name) -> material file
}
```

(No comments in the real file.) `impostorFrames` (2-32, default 12) and
`impostorResolution` (16-512, default 256) set the atlas size, `frames` x
`resolution` texels a side: 12 x 256 is 25 MB of video memory a model, 12 x 128
6 MB. These settings are the only place for levels and impostors: plants, grass and
things along splines all follow their model's, and are made anew when it is saved
(`lodSwitches` and `meshLevels` need no cooking). The editor's Preview window shows
where each level takes over (docs/05-editor.md). A material slot's file is, in order: the
`.model` remap, the material's `material` custom property,
`materials/<name>.material`, else the glTF's own values. Material files stay
live (the cooked model references them); impostors are rendered with them,
so a material change recooks the model. LODs and impostors are rendered by the
engine, so `vecook` starts a headless renderer for those models (on a Linux
server without a display: `xvfb-run -a build/bin/vecook`); a game run cooks
them on the first load of a stale model instead. Code-built meshes
(`Mesh::fromData`) aren't cooked, but `buildLodChain` keeps their impostors
in the impostor cache (`cooked/generated/impostors/`, BC7): the first run
bakes them and compresses them in the background; later runs load them. Fill
it ahead of time with `vecook --world <scene>` (`<game> --cook --world ...`).

**Packaging a release:** `build/bin/vecook --package <dir>` (cooks what's
stale first) writes the game executable, its runtime libraries and one
`data.vepak` archive: assets (images, sounds and glTF models only as their
cooked copies; a glTF's `.bin` buffers stay out), cooked files (with
`cooked/generated/`, engine data that `--cook` computed or the game made on its first run
(`ve::registerGeneratedData`: the clouds' noise and storm map), and
`cooked/world/`, terrain sectors: cook them with `--world <scene>`) and shaders.
`.texture` / `.audio` / `.model` files, hidden files and
`*.blend` stay out; list more in `assets/.vepackignore` (globs: `*`, `?`,
`**`, `folder/`). `--loose` writes folders instead of the archive (to look
inside), `--level N` sets the zstd level. Read files through `ve::vfs`
(`vfs::read`, `vfs::open`, `vfs::exists`), not `std::ifstream` /
`std::filesystem::exists`, or a packaged game won't find them; for an image's
pixels use `assets().loadPixels(path)`.

### Interaction ("press E to ...")

```cpp
// The thing (a component; subclass it or set the callbacks):
auto& use = chest.addComponent<ve::Interactable>();
use.prompt = "Open chest";                       // or use.promptFn = [&] { return ...; } ("" = can't now)
use.onUse = [&](ve::GameObject& user) { chest.open(); };
use.focusOffset = {0, 0.5f, 0};                  // aim point for objects without a collider

// The player: finds the focus each frame (main camera view) and uses it on the action.
auto& who = player.addComponent<ve::Interactor>();
who.action = "Use";                              // an Input action (in.bindAction("Use", Key::E))
// HUD: if (auto p = who.prompt(); !p.empty()) draw("[E] " + p);
```

Focus is what the eye ray hits (an Interactable on that object or a
parent), else the best Interactable in a `coneDegrees` view cone within
reach that nothing blocks. The engine never draws prompts: the game decides
how (Savanna's HUD shows "[E] <prompt>").

### Save games

```cpp
// Anything with state worth keeping: implement ve::Saveable (GameObject or Component).
class Chest : public ve::GameObject, public ve::Saveable {
    void saveState(ve::Json& out) const override { out["open"] = m_open; }
    void loadState(const ve::Json& in) override { m_open = in.value("open", false); }
};

ve::save::saveGame(scene, "slot1", {{"gold", gold}});          // + the game's own data
// Loading: rebuild the level first (pickups collected after the save come
// back), then apply. Savanna does it behind the loading screen (World.hpp):
engine.beginLoading(makeLoadingScene());
engine.addLoadStep("Leaving", [&] { engine.scene().clear(); });
engine.addLoadStep("Loading", [&] { buildLevel(engine); });
engine.addLoadStep("Restoring", [&, save] { ve::save::apply(engine.scene(), save); /* + game data */ });
```

A save records moved physics objects of the level (their simulated pose,
velocity, spin and whether they were asleep, so a thrown crate keeps flying
and a settled pile stays settled; spawned prefab roots likewise), level
objects that are gone, and every Saveable's state, keyed by persistent id (level objects) or
name (code-spawned ones, so give those unique names). The engine's Foliage
(chopped / picked instances), Terrain (edits) and DayNightCycle (time) are
Saveable. Slots: `ve::save::folder()` (per-user data folder, or
`EngineConfig::saveFolder`, or `VE_SAVE_DIR`), written atomically.

### Loading screens

```cpp
ve::Engine engine(config);
engine.beginLoading(makeLoadingScene(), 0.5f);            // your own small scene (UI in onGui)
engine.addSceneLoad("Loading the level", "scenes/level1.json",   // parsed on the job pool, objects
    [&](const std::vector<ve::GameObject*>& roots) { setUpLevel(engine); }); // created over frames
engine.addLoadStep("Spawning the player", [&] { spawnPlayer(engine); }); // main thread, one step per frame
engine.run();
```

`addSceneLoad`'s objects don't start until the whole file is in; `then` runs
first, so it can look them up and adjust them. Steps after it wait for it
(`addLoadStepOverFrames` makes your own multi-frame steps).

The loading scene's objects read `engine().loadProgress()` (0..1) and
`engine().loadStatus()` (the current step / task name). Systems that fill
the world over several frames register a task:
`engine().addLoadTask("Placing vegetation", [] { return progress; })`
(Foliage does, instead of its synchronous preload). The world updates in
editor-paused mode meanwhile, so only `runInEditor` objects run. The
backbuffer is sRGB: convert display colours to linear for ImGui (see the
sandbox's `LoadingScreen.cpp`).

Wait for what the player needs to start, not the whole world: a task's
progress should reach 1 when the area around the viewer is ready and keep
streaming the rest afterwards (foliage: `FoliageSettings::readyDistance`).
When the editor is open the same calls show no loading scene: the editor
draws a progress panel over the world as it fills in. So a game that can
start in the editor should ask for Edit mode before `beginLoading`.

Keep each step short (a frame is held until it returns; the screen freezes
meanwhile): split big work into several steps, or do it on the job pool and
report it with a load task. Objects spawned while loading start a few per
frame (a time budget), so a heavy `start()` delays only itself.

### Effects: sparks, splashes, hits

```cpp
#include <vfx/EffectPlayer.hpp>
vfx::play("effects/bullet_hit.effect", hit->point, {.direction = hit->normal});
```

The files are made in the editor; layers and modules of your own are classes you register:
[31-effect-files.md](31-effect-files.md).

### Fire (campfires, torches)

```cpp
auto& fire = flames.addComponent<vfx::Fire>();   // at the fuel, flames go up
fire.height = 1.4f; fire.radius = 0.5f; fire.intensity = 4.0f;
fire.coals = 0.0f;                               // torches / candles: no ember bed
// update(): the light follows the flames
light->intensity = base * fire.flicker();
light->transform().setLocalPosition(lightPos + fire.lightJitter());
```

Smoke and sparks are `ParticleEmitter`s on top (see the sandbox's
`Campfire`). An emitter can also stand in a scene file as a component: every
number of `ParticleSettings` is a field, `"sprite": "Smoke"` draws noisy puffs,
and `"prewarm": 30` starts it as if it had been running for 30 s, so smoke
already stands over a chimney when the level begins. `temperature` < 1 gives a
lazier, redder fire; more `layers` gives a fuller one. `haze` (0 = off) sets the
heat shimmer above the flames; the sandbox uses 1 for the campfire and 0.6 for
torches. Everything is editable in the editor's inspector. For more than that,
**Convert to effect file** there and go on in the effect editor.

### Animated characters (skinned glTF)

```cpp
auto model = assets().loadModel("models/villager.gltf"); // skin + clips (Idle, Walk)
ve::GameObject& v = scene.instantiate(*model, this);    // under this object
auto* anim = v.getComponent<ve::Animator>();
anim->play("Walk", 0.3f);                               // crossfade 0.3 s
anim->play("Idle", 0.3f);                               // and back
ve::GameObject* hand = scene.find("LowerArm.R");        // joints are objects: parent props to them
```

In a scene file: a `ModelInstance` with `path` and `animation` (the clip to
loop). Models face +Z (glTF). See the sandbox's `Villager` (wanders around
the camp, walks and idles) and `tools/generate_assets.py` (`villager()`
writes a rigged model with keyframed clips).

### Levels of detail and collision meshes of placed models

A model placed in the world (a `ModelInstance`, `Scene::instantiate`) can
bring its own coarser versions and collision shape, as sibling nodes named
after it (Blender: objects next to each other; `.001` suffixes are ignored):

| Node name | Becomes |
|-----------|---------|
| `Hut_LOD0` (or `LOD0`) | the object that is drawn |
| `Hut_LOD1`, `Hut_LOD2`, `Hut_LOD3` | its coarser levels (`MeshRenderer::lods`), not objects of their own |
| `Hut_COL` / `UCX_Hut` (or `COL` next to `LOD0`) | its collision mesh when placed with `staticColliders`, instead of the drawn triangles. Also works next to a plain `Hut` |

- Levels switch by size on screen, crossfaded by dithering, on the GPU: only
  **static** renderers use them (a `ModelInstance` with `staticColliders`,
  or `isStatic`), since they are the ones batched into instance groups.
  Anything else draws `_LOD0`.
- A level hands over to the next when the mesh's bounding radius covers less
  than 0.2, 0.06, 0.02 of half the screen height (about 3x further away each
  time). Override per level with a custom property `lodScreenSize` on its
  node (small props: 0.11 on `_LOD0`, 0.035 on `_LOD1`).
  `RendererSettings::lodBias` scales all of it.
- Coarser levels are drawn with `_LOD0`'s transform: model them in place, and
  give them the same material names so they share the batch's materials.
- The collision mesh is a triangle mesh like any static collider: a few
  boxes, with door openings left open, are enough.
- Scattered things (`FoliageType`, `GrassLayer`, `SplineInstancer`) read the
  same names their own way (docs/06-world.md, "Authoring LOD chains in
  Blender"), and can also have levels generated (`<model>.model`).
- From code: `Model::nodeRoles` says which nodes pair up; give your own
  static `MeshRenderer` a shared `ve::MeshLodChain` (`lods`), then `refresh()`.

The sandbox's outpost kit (docs/12-outpost-kit.md) is modelled this way.

### Prefabs

```cpp
ve::prefab::save(object, "prefabs/hut.prefab");                       // or Edit > Save as prefab
ve::GameObject* hut = ve::prefab::instantiate(scene(), "prefabs/hut.prefab", pos, rot);
```

A prefab stores the object's registered type, fields, persistent components
and children. Code that builds meshes from fields in `start()` (like
`BuildPiece`) makes tiny prefabs: just the type and its fields. Instances
spawned while playing are kept by save games automatically.

Instances stay linked to the file. A scene stores an instance as the prefab
path, its transform and its **overrides** (what it changes: fields, names,
child transforms, components or children added and removed), and loading
builds it from the prefab as it is now. So edit the prefab (or select an
instance, change it and press **Apply** in the inspector) and every instance
in every scene follows, except where it overrides that thing. **Revert**
drops an instance's overrides; **Unpack** makes it a plain copy. Instances
show in blue in the hierarchy; the inspector counts their overrides.
In code: `prefab::overridesOf(root)`, `applyToPrefab`, `revert`, `unpack`.
A prefab file changed on disk (by a tool, or git) is picked up by the editor
within a second, each instance keeping its overrides. A tool that writes
prefabs puts `"generated": true` beside `"object"`: Apply and `save` then
refuse the file, so nobody's edits end up where the tool overwrites them.
Each object in a prefab has a part id (`"pid"` in the file): don't edit or
reuse them by hand, they're how instances match their parts.

### Building: snap points, previews, placing

Engine mechanics, game rules. A piece is a prefab with `SnapPoint`s
(and optionally `PlacementBox`es if its bounds are a poor fit, e.g. sloped
roofs); the game's build tool runs:

```cpp
preview.show(scene(), piecePath);  preview.update();               // ghost (late update)
glm::quat rot = glm::angleAxis(ve::placement::snapAngle(yaw, glm::radians(45.0f)), up);
glm::vec3 pos = aim;
if (auto s = ve::placement::findSnap(scene(), preview.snapPoints(), rot, aim, 0.9f, preview.object())) pos = s->position;
preview.setPose(pos, rot);
preview.setValid(ve::placement::fits(physics(), preview.volume(), pos, rot, 0.1f, allowTerrain));
if (placePressed && preview.valid()) ve::prefab::instantiate(scene(), piecePath, pos, rot);
```

- Snap points are positions; the piece keeps the player's rotation. Lay
  them out on one lattice (Savanna: tile corners / edge midpoints every
  1 m, wall tops at 2.5 m, foundation tops at 0.5 m) and any pair lines up.
- Fittings (doors, windows) go into openings:
  - **Matching types:** the wall has a point typed `door-opening` (accepting
    nothing), and the door a point typed `door` accepting `door-opening`.
    Nothing else snaps there.
  - **Rotation:** the door's point sets `alignRotation`, so the door also
    turns to match the opening's facing (either way round, whichever is
    nearer the player's rotation, so R still flips the swing).
  - **Aiming:** `findSnap` also counts a target the player aims straight at,
    so aiming into the hole works even though the door's origin is at its
    bottom.
  - **The build tool (game):** lets the fitting's volume touch its host (the
    snap target's piece) in `fits`, only accepts fittings that snapped, and
    removes fittings whose points sit on a removed piece's openings.
- Saveable components on prefab pieces (a door's open state) must exist when
  the instance is created. Declare them in the prefab, not in `start()`, or
  a loaded game has nothing to restore them into.
- Pieces that create colliders in `start()` skip them on ghosts
  (`PlacementGhost::is(*this)`).
- Optionally clear the vegetation under a piece: add a `FoliageExclusion`
  (box, a little bigger than the footprint) to its prefab. Placing / removing
  it re-places only the nearby foliage and re-bakes grass in the background
  (Savanna: the stone foundation and the stairs).
- Rebuild the navmesh around placed / removed pieces (`NavMeshSurface::rebuild`).
- Roofs: eaves (low edge) on wall tops; a roof whose slope cuts through a
  side wall is (correctly) blocked.
- Game rules on top of the fit (Savanna's power pieces, sandbox/src/Power.hpp):
  a lamp post is only valid where a generator's `powerRadius` reaches
  (`Builder::updatePreview` asks `Generator::covering`, which uses
  `Scene::findNearest`; the panel says "needs a generator nearby"); a fuel
  barrel placed within 4 m of a generator pours its 20 litres in and is gone
  (done when placed, not in `start()`, so loading a save doesn't pour twice).

### Seeing what's going on: debug drawing

```cpp
if (ve::debug::enabled("AI targets")) {          // a channel: F1 > Debug draw (off until ticked)
    ve::debug::path(corners, ve::debug::kMagenta);
    ve::debug::text(head, "Hunting", ve::debug::kYellow);
}
ve::debug::sphere(hit.point, 0.2f, ve::debug::kRed, {.duration = 3.0f}); // stays 3 s
```

- Draw every frame (duration 0) for live state; give one-off events
  (an impact, a spawn) a duration.
- Put game drawing behind a channel so it costs nothing until switched on.
- Turn on "Physics colliders" / "Navmesh" / "Nav agents" in F1 before
  guessing why something collides or won't walk there (`SAVANNA_DRAW=...`
  in screenshots).

### Collision layers and surfaces

- Name layers by what things *are* ("Debris", "Projectile", "Enemy"), add
  them once at startup, then write the rules as pairs that don't collide
  (`setCollision(debris, characters, false)`). Use masks for queries that
  should look past something (Savanna: the Use ray ignores "Debris").
- Give everything you can stand on or hit a surface: footsteps, impact
  sounds and particles key off `groundSurface()` / `RaycastHit::surface` /
  `Collision::otherSurface`. Terrain says "Terrain": ask the terrain's
  biome at the point for grass / sand / mud.

### Joints: hinged, welded, roped

- Doors, gates, lids: a dynamic body on a `HingeJoint` with limits, opened by
  a Position motor (set `motorTarget`), so players and debris can push them
  (Savanna's doors).
- Things that should snap (supports, planks, bridges): `FixedJoint` with a
  `breakForce`, react in `onBreak`.
- Ropes: a chain of light bodies on `DistanceJoint`s (`minDistance = 0`) -
  a single long distance joint is a stick, not a rope.
- Give jointed debris a layer the character ignores if it shouldn't trip
  the player.

### Vehicles

- A dynamic `Rigidbody` chassis (a box or hull, `mass` ~1000-2000 kg) with
  `centerOfMassOffset` pulled down ~0.3-0.5 m, plus a `Vehicle`. The
  default layout is a 4WD car facing -Z; put the wheel meshes on children
  named `WheelFL` / `WheelFR` / `WheelRL` / `WheelRR` (axle = their local X).
- Feed `throttle` / `steering` / `brake` / `handBrake` from input every
  frame; the gearbox is automatic (`gear()`, `engineRpm()` for HUD / sound).
- Rear-drive only (`frontDrive = false`) with a strong engine spins its
  tyres: lower `maxEngineTorque` or keep 4WD.
- The wheels collide with whatever the chassis' layer collides with.
- A driver: take its `CharacterController` out of the world
  (`setCollision(false)`), `teleport` it along with the vehicle while it
  drives (its camera is the chase camera), and `setCollision(true)` after
  teleporting it out beside the vehicle. The sandbox's `DriveSeat` /
  `Player::enterVehicle` do this.
- Wheel models: one model centred on its axle (x), outer face +x, as a
  child of each `Wheel..` object; turn it 180 degrees about y on the left.

### Ragdolls

- Add a `Ragdoll` to the model's root and list its `bones`: the hips (the
  root bone, it needs no limits), spine, chest, head and the upper / lower
  arm and leg joints, each with its `end` joint (the next one down the limb)
  or a `length` for the head. Hands and feet just follow their parents.
  `testbed/src/tests/RagdollTests.cpp` has a humanoid set to copy.
- Limits are per bone: `swing` (cone, degrees) and `twist` (either way).
  Knees and elbows want a big swing and almost no twist; the spine small
  ones. They are cones, so a knee can bend sideways a little.
- To go limp: turn off the Animator / IK (`enabled = false`) and the
  character's CharacterController, then `activate(velocity)` with its
  current velocity. Hits: `addImpulse(boneIndex(name), impulse)`;
  explosions: `addVelocity`.
- Rays and contacts report the limb's joint object, so a hit's
  `gameObject->name()` says where it landed.
- Powered (staggering, hit reactions that keep their posture): set
  `motorTorque` (~50-200 N m) and leave the Animator on; its pose is the
  motors' target each frame and `poseError()` says how far off the body is.
  The hips aren't driven, so a powered ragdoll still falls; it doesn't balance.
- Getting up: when `atRest()`, `deactivate(true)` (the object moves under
  the hips, joints stay put), enable the Animator, `blendFromCurrentPose(0.5)`
  and play the get-up clip: it eases from the lying pose instead of snapping.

### Animation on top of clips

- Upper-body actions (wave, swing, carry) on a masked layer
  (`addLayer("Arms", "Spine")`), faded with `setLayerWeight`; the legs keep
  walking underneath.
- Timing from the clip, not from timers: `addEvent("Walk", 0.25f, "step")`.
- `LookAtIK` for heads that follow something (a speaker, the player, a
  threat), `AimIK` for arms / weapons / tools pointing at a target: set and
  clear the target, the blend does the easing.
- `FootIK` on anything that walks on uneven ground; `TwoBoneIK` for hands
  that must reach something (a door handle, a ladder rung). Models need end
  joints (Foot / Hand) for the IK to aim with.
- Walk / run cycles authored moving forwards: set `rootMotionNode` (the
  hips or the skeleton's root) and drive the character with
  `rootMotionVelocity()` instead of a hand-tuned speed, so feet don't slide.
  Clips authored in place need nothing.

### Multiplayer-ready gameplay

Write gameplay as if a host were always there (offline *is* a host with
nobody connected), and multiplayer mostly works. The engine gives
mechanisms (who's who, requests and answers, replication, bandwidth); every
rule (what a request means, who may do it, what a player is) is the game's.

```cpp
// Anything that changes the shared world: ask the authority, optionally
// predicting the result and undoing it if the host says no.
void Chest::onUse() {
    ve::net::Writer w; w.write(id());
    m_open = true;                                    // predicted
    net().toServer("chest.open", w, [this](bool ok, const std::string& why) {
        if (!ok) m_open = false;                      // refused: undo
    });                                               // offline / host: answered right away
}
// Registered once (constructor), runs on the host only (From::Clients):
net().on("chest.open", [this](ve::net::PeerId from, ve::net::Reader& r) {
    auto id = r.read<uint64_t>();  if (r.failed()) return;   // check what clients send
    if (!net().withinReach(from, transform().position(), 3.0f)) return net().reject("too far");
    m_open = true;  netObject->markDirty();                  // replicate (NetReplicated)
}, ve::net::From::Clients);
```

- **Who changes what:** the host changes the world; a player's machine
  changes only what it owns (its character). Clients never call
  `spawn` / `despawn` / `destroy()` on shared objects: they ask.
- **Who may send what:** `on(name, fn, From::Clients)` for requests,
  `From::Host` for host -> client messages (a client can't make the host run
  those). Each client has a request budget (`Config::maxRequestsPerSecond`).
- **New things in the world:** `net().spawn(prefab, ...)` instead of
  `prefab::instantiate`; removing: `net().despawn(obj)` instead of
  `destroy()`. Both work offline.
- **State others must see:**
  - `NetReplicated` + `markDirty()` (a door's open flag, an avatar's name);
  - moving things: `NetworkTransform` (a dynamic body on a machine that
    doesn't own it turns kinematic and follows);
  - animation: `NetworkAnimator` (the owner plays clips, everyone sees them);
  - anything already `Saveable` (Foliage's chopped trees, Terrain edits,
    your own): `NetworkObject::replicateSaveState`, and the host's changes
    go out as JSON patches. Give it a `saveRevision()` so it's only looked
    at when it changes.
  Ordinary per-machine visuals (particles, sounds, UI) stay local; trigger
  them from the replicated state or a `toClients` event.
- **Players:** `PeerId` is per session; `PeerInfo::playerId` is the same
  every time a player joins (`Network::playerId`, or a random one remembered
  in the save folder). Keep a player's character by it:
  `save::writePlayer(slot, playerId, json)` / `readPlayer`. The host can set
  each peer's player object (`setPlayerObject`): `withinReach` validates
  against it, and interest management uses it when a client reports no camera.
- **Player-specific vs world:** the world snapshot is a save capture, so
  per-player things (the local Player, inventory) must be left out of it
  (Savanna's `worldSnapshot` drops the "name:Player" state).
- **Big worlds:** `relevanceRadius` on a NetworkObject (or
  `Config::relevanceRadius` for all) sends its movement and state only to
  players whose camera is that close; they catch up when they come near.
  Movement is delta-encoded per client against what it acknowledged.
- **Hit tests with lag:** on the host, `net().rewind(shooter, [&] { ... })`
  puts every NetworkTransform where that player saw it, for the hit test
  (transforms only; physics bodies stay put); `poseAt(time)` for one object.
- **Handlers:** register in the constructor of an object that exists before
  messages can arrive (messages waiting for a loading screen are handled at
  the top of the next frame, before `start()`); `off()` them in
  `onDestroy()`. `onPeersChanged` (every machine) for player lists.
- **Testing:** the testbed's `net.session` runs a host and a client on one
  machine; `VE_NET_SIM="latency=80,jitter=20,loss=0.05"` (in any run) puts them on
  a bad network. `VE_SERVER=1` / `EngineConfig::server` makes a host a dedicated
  server, on the null GPU. F1 > Network shows peers, round trips and bytes per second.
- **Behind NAT:** set `config.rendezvous` (or VE_RENDEZVOUS) to a running
  `ve_rendezvous`; host() then advertises `sessionCode()` (show it to the
  player) and friends `joinCode()` it. Sandbox: `SAVANNA_NET=code:<code>`.
  The in-process check is the testbed's `net.nat_traversal`.
- **Servers:** a dedicated server needs no GPU or display (the null GPU);
  server code must not read pixels back (they're undefined there) and
  should check `Engine::isServer()` rather than skip rendering itself.

### Game UI: HUD, menus, inventories

Engine elements, game look. Keep a small theme of the game's own (Savanna:
`GameUi.hpp`, fonts + colours + `window` / `menuButton` builders) and build
screens from it:

```cpp
ui::loadFont("heading", "assets/fonts/Cinzel_600SemiBold.ttf", {24, 48});
auto& canvas = addComponent<ui::Canvas>();       // on a GameObject
canvas.modal = true;  canvas.onBack = [this] { close(); };
auto& bar = canvas.root().add<ui::ProgressBar>("health");
bar.anchor({0, 1}).pivot({0, 1}).at({40, -60}).size({300, 14});
bar.bind = [this] { return player.health / player.maxHealth; };
auto& b = canvas.root().add<ui::Button>("Resume");
b.onClick = [this] { resume(); };
```

- Work in reference units (1920x1080); anchors keep things at edges /
  centres at any aspect ratio.
- HUDs are non-modal canvases (gameplay keeps the input); inventories,
  build menus and menus are modal (gameplay goes quiet, the cursor shows,
  arrows / pad navigate). Toggle keys that should also *close* a modal
  screen go in its `shortcuts` (the modal canvas swallows the action).
- Text: `ui::TextInput` (focus it to type; `accept` to filter, `onSubmit` for
  Enter); long lists: put rows in a `ui::ScrollView`'s `content()` rather
  than a bare Stack, so they scroll and follow keyboard focus.
- Give elements names ("slot3", "piece:Mud brick wall"): tests find them
  with `root().find(name)` and `click()` them like a player would.
- Live values: `Label::bind` / `ProgressBar::bind` instead of updating
  every frame by hand.
- Item / piece pictures of prefabs: `ui::prefabIcon("prefabs/x.prefab")`
  (ui/PrefabIcon.hpp). It uses a hand-made `x.prefab.png` if there is one,
  else the cooked icon, else renders the prefab now (its meshes with their
  materials and textures, in a private scene) and caches it in the cook cache
  for the next run. `vecook` renders them ahead of time for prefabs with an
  `"icon"` section, which also sets the view:
  `"icon": {"size": 192, "yaw": 35, "pitch": 22, "padding": 0.06, "key": "v2"}`.
  Change `key` when code that builds the prefab's meshes changes; edits to the
  prefab, its model, textures or material files re-render it by themselves.
  Prefabs made of the game's own types (Savanna's `BuildPiece`) can only be
  rendered by the game: cook them with `build/bin/<game> --cook` (the same
  options as vecook: `--check`, `--package`...; the game template's `main`
  passes it to `ve::cookToolMain`). Plain `vecook` lists them as "left to the
  game", and the game renders and caches them when they're first shown.
  Pictures of plain mesh data (no prefab): `ui::bakeIcon(renderer, meshData)`
  (vertex colours only).
- A title screen over a scene of its own (docs/27-menu-scene.md) or over the
  real world: spawn a high-priority camera, hold
  the time of day, hide the HUD, and drop the camera when play starts
  (Savanna's `MainMenu`).

#### Pieces from a modelled glTF: marker nodes

Instead of adding `SnapPoint`s etc. by hand, put named empties in the model.
A `ModelInstance` turns them into components when it builds the model
(turn off with its `markers` field):

| Node name | Becomes |
|-----------|---------|
| `SNAP` / `SNAP_<type>` / `SNAP_<type>_<accepts>` (+ `_align`) | `SnapPoint` at the node. `accepts` is `+`-separated (`fence+grid`), `any` = `*`, `none` = nothing; it defaults to the type, no type = `grid`. `_align` sets `alignRotation`; facing is the node's +Z (Blender: -Y). Types use `-`, not `_` (`door-opening`) |
| `BOX` / `BOX_<anything>` | `PlacementBox` |
| `EXCL` / `EXCL_circle` | `FoliageExclusion` (box, or circle) |
| `PROBE` | `AmbientProbe` filling the box: the room's ambient light ("Rooms: interior ambient light") |

- Size: a cube empty's (-1..1, scaled by the empty), or, on a mesh node, the
  mesh's bounds; the mesh isn't drawn or solid.
- Blender's duplicate suffixes (`SNAP.001`) are ignored. Prefixes are
  upper case, so a mesh called `Box` stays a mesh.
- glTF extras (Blender custom properties, exported with "Include > Custom
  Properties") override fields: `type`, `accepts`, `align` on snap points;
  `radius`, `falloff`, `grass`, `foliage` on exclusions; `intensity`, `fade`,
  `tint` (`[r, g, b]`), `roofDrop` (`[a, b]`, metres), `roofRidge`,
  `roofAcrossX` on probes.
- The components are on the model's (non-persistent) node objects, so they
  aren't saved in the prefab: re-exporting the model updates every piece.
  A prefab is then just the object with its `ModelInstance` (Create > Model,
  Edit > Save as prefab), and it snaps in the editor and in the game's
  build tool.
- Nodes named `<name>_LOD1`... and `<name>_COL` aren't markers but belong to
  their sibling `<name>_LOD0` (next section).
- More kinds: `ve::registerModelMarker("KIND", handler)` (at startup) hands
  nodes named `KIND` / `KIND_<args>` to `handler` with the node's object,
  args, bounds and extras. The engine's own PROBE (scene), SNAP / BOX
  (gameplay) and EXCL (world) are registered that way, so scene code doesn't depend on them.

### Walking AI: navmesh + agents

```cpp
// The level: a NavMeshSurface over the area (scene file or code).
auto& nav = scene.spawn("Navigation").addComponent<ve::NavMeshSurface>();
nav.size = {192.0f, 400.0f, 192.0f};        // box around the object
nav.settings.agentRadius = 0.35f;

// A character: the engine walks, the game decides where.
auto& agent = addComponent<ve::NavAgent>();
agent.speed = 1.3f;
if (agent.arrived())
    if (auto p = ve::NavMeshSurface::find(scene())->randomPointNear(home, 8.0f)) agent.setDestination(*p);
```

- Agents join once the navmesh under them is built (a few frames; behind a
  loading screen it's done before play starts). Move them with `warp()`,
  not the Transform. Following something that moves: call `setDestination`
  a few times a second (see `Villager`).
- Static Rigidbodies, the terrain and foliage colliders block; kinematic and
  dynamic bodies don't (agents avoid each other, not crates). After moving
  static geometry call `rebuild(area)`; chopped trees rebuild by themselves.
- Big worlds: `streamRadius` keeps only tiles around the camera (or `focus`).

### Things that never move: static renderers

```cpp
building.setStatic(true);                        // every MeshRenderer below it
mr.isStatic = true;                              // or one renderer (also "static" in the editor)
mr.materials[0] = burntMaterial; mr.refresh();   // changed a static renderer's fields from code
```

Static renderers become GPU instances (culled on the GPU, one draw per
mesh / material batch) instead of being gathered every frame. Moving,
hiding, enabling or destroying them is tracked automatically; only direct
field changes (mesh, materials, visible, castShadows, enabled) need
`refresh()`. Not for skinned meshes or transparent materials (they stay on
the normal path).

### Thousands of props: instancing

```cpp
ve::InstanceGroupDesc desc;
desc.name = "acacia";
desc.lods = {{acaciaMesh, {barkLeavesMaterial}}};   // up to 4 LODs: {mesh, materials, maxDistance}
desc.shadowDistance = 150.0f;                       // small props: keep short
auto trees = renderer.createInstanceGroup(desc, 20000);
auto handle = trees->add(transform, glm::vec4(tint, 1.0f)); // w > 0: tint (standard shader)
trees->remove(handle);
```

LOD chains (meshoptimizer):

```cpp
ve::MeshData lod1 = tree.simplified({.ratio = 0.35f, .maxError = 0.08f, .faceted = true});
ve::MeshData lod2 = tree.simplified({.ratio = 0.10f, .maxError = 0.3f, .sloppy = true, .faceted = true});
desc.lods = {{mesh0, {mat}, /*screenSize*/ 0.10f},   // full detail while radius covers >= 10% of half-screen
             {mesh1, {mat}, 0.035f},
             {mesh2, {mat}}};                         // last LOD: threshold ignored
```

Far LOD as an impostor (StandardMaterial meshes: base colour and albedo,
normal and metallic-roughness maps, translucency are baked, so distant trees
shade, glow when backlit and let light through their shadows as the meshes do):

```cpp
auto imp = ve::Impostor::bake(renderer, *mesh0, {material});   // load time, a few ms
desc.lods.push_back(imp->lod());                                // last LOD
```

Or let `ve::buildLodChain` (`ve/world/LodModel.hpp`) do the simplify / optimize /
upload / impostor steps (FoliageType, Savanna's props and the template use it):

```cpp
ve::LodChainDesc chain;
chain.name = "tree";
chain.levels = {{tree, {}, {mat}}};                          // MeshData, submeshes (none: one), materials
chain.simplify = {{.ratio = 0.35f, .faceted = true}, {.ratio = 0.10f, .sloppy = true, .faceted = true}};
chain.switches = {{.screenSize = 0.10f}, {.screenSize = 0.035f}}; // per level; others keep defaults
chain.impostor = true;                                        // last level
desc.lods = ve::buildLodChain(renderer, std::move(chain));
```

For a variant of a loaded model, `ve::lodChainOf(renderer, variant, name)` fills
that in from the model's `.model` settings.

Custom material shaders: forward `veInstanceLodFade()` in a `flat` varying and
call `veLodDither(fade)` at the start of the fragment shader to get crossfades
(see `standard.vert/frag`).

Keep the `shared_ptr<InstanceGroup>` alive somewhere that dies with the scene
(e.g. a GameObject member, like `savanna::PropField`). Solid props use
`physics().createStaticBody(collider, pos, rot, scale, userValue)`; the
`userValue` comes back in `RaycastHit::userValue`. Custom vertex shaders must
use `veModelMatrix()` (not `draw.model`) to work with instancing.

### Forests, rocks, bushes: foliage layers

For anything scattered by rules rather than placed by hand, use
`ve::FoliageSystem` (it streams, so world size doesn't matter):
```cpp
ve::FoliageWorld world;
world.boundsMin = {-2000, -2000}; world.boundsMax = {2000, 2000};
auto td = terrain.data(); // an immutable snapshot the jobs can keep alive
world.height = [td](glm::vec2 p) { return td->height(p.x, p.y); }; // runs on pool jobs, several at once
auto& foliage = scene.spawn<ve::FoliageSystem>(world);
foliage.addExclusion(campCentre, 25.0f);

ve::FoliageLayer trees;
trees.name = "acacia";
trees.variants = {lodChainA, lodChainB};       // vector<InstanceLod> per mesh variant
trees.colliders = {trunkCapsule};
trees.colliderUserValue = kAcacia;             // comes back in RaycastHit::userValue
trees.spacing = 8.0f;  trees.probability = 0.8f;
trees.clusterFrequency = 0.01f;                // groves
trees.density = [&](const ve::FoliageSample& s) { return biome.savannah(s.position); };
trees.viewDistance = 1500.0f;
const uint32_t treeLayer = foliage.addLayer(trees);

ve::FoliageLayer bushes = /* ... */;
bushes.avoid = {{treeLayer, 2.5f}};            // keep clear of trunks
foliage.addLayer(bushes);
foliage.setColliderFocus(&player);
foliage.preload(player.transform().position());
```
Rules are deterministic, so the same world appears every run without saving
anything.

### Thousands of pickups: proxy sets

Loose stones, sticks, loot, resource nodes: things there are many of, that sit
still until the player touches them. Don't make each one a GameObject; keep
them as entries in a `ve::ProxySet` (drawn instanced, saved as one block) and
let the set turn the ones near the player into real objects:

```cpp
auto& pickups = scene.spawn<ve::ProxySet>("Pickups");
ve::ProxyType stone;
stone.name = "stone";
stone.lods = {{stoneMesh, {material}}};          // or ve::buildLodChain(...)
stone.promoteDistance = 6.0f;                    // a GameObject within 6 m of the focus
stone.promote = [](ve::Scene& s, const ve::ProxyEntry& e) {
    auto& o = s.spawn("Stone");                  // (or set `prefab` instead)
    o.addComponent<ve::Interactable>().prompt = "Pick up stone";
    return &o;                                   // the set positions it and adds a ProxyLink
};
const uint32_t type = pickups.addType(stone);
pickups.add(type, position, rotation);           // thousands of these
pickups.focus = &player;                         // default: the main camera
```

- Picked up: destroy the promoted object; its entry goes away (and stays gone
  in save games).
- State on the promoted object (its `ve::Saveable`s, or `ProxyLink::setState`
  / `setData`) survives demotion and promotion.
- Add entries before the set's `start()` for level content (stable ids, saves
  store only what changed); `add()` later for runtime spawns (a dropped item).
- Savanna's `Pickups.cpp` is a complete example.

### Interactive foliage: chop trees, pick fruit

The engine keeps per-instance state; what it means is up to the game (the
stumps below are the demo game's). A state's model has levels and an impostor
by its own settings (`<model>.model`), as any model.
```cpp
// Scene file (FoliageType): an extra look, and promotion near the player.
//   "states": "Stump = acacia stump",        // MeshLibrary name or glTF path(s)
//   "promoteDistance": 8, "promoteType": "ChoppableTree"
// Code (FoliageLayer): layer.states = {{"Stump", stumpChains, stumpColliders}};
//                      layer.promoteDistance = 8; layer.promote = [](Scene& s, auto&) { return &s.spawn<ChoppableTree>(); };

class ChoppableTree : public ve::GameObject {          // VE_REGISTER_TYPE(ChoppableTree, "ChoppableTree")
    void chopped() { getComponent<ve::FoliageLink>()->setState("Stump"); } // a stump for good
};

auto info = foliage.nearest(layer, playerXZ, 5.0f);   // or raycast the promoted object
foliage.setState(info->id, foliage.stateIndex(layer, "Stump"));
foliage.remove(info->id);                               // gone (no mesh, no collider)
auto save = foliage.overrides();                        // [(id, state)]: store in your save game
foliage.setOverrides(save);                             // ...and give it back after loading
```
- An id (`FoliageInstanceId`: layer + placement square) is the same every run,
  as long as the layer order and rules don't change.
- A changed instance shows its state's mesh and collider now and whenever its
  cell streams in again: walk away and back and the stump is still there.
- Within `promoteDistance` of `colliderFocus` (the player) each instance is
  replaced by a GameObject (`promote`, or a plain one) carrying a
  `FoliageLink` (its id, transform, state and `setState`). Unless the object
  has its own, the system gives it the instance's mesh and a static collider,
  so the swap is invisible; it goes back to being an instance further away
  (+25 %). The object is the system's: keep game state that must last (a
  regrowth timer, chop progress you want to keep) in your game, keyed by the id.
- Savanna's `Harvest.hpp`: `ChoppableTree` (3 chops, then a stump), `BerryBush`
  (picked look, regrows via the game's `Regrowth` timer).

### Grass

```cpp
ve::GrassDesc g;
g.boundsMin = {-320, -320}; g.boundsMax = {320, 320};
g.resolution = 321;                                    // match your heightfield samples for an exact fit
g.height = [&](glm::vec2 p) { return terrain.height(p.x, p.y); };
g.mask = [&](glm::vec2 p) { return glm::vec4(density, colourMix, heightScale, 0.0f); };
g.colorA = {...}; g.colorB = {...};
renderer.graph().addPass<ve::GrassPass>(g);            // one pass per grass type (e.g. grass + reeds)
```
Tweak live via `pass.desc()` or F1. `height` and `mask` are sampled once into
textures when the pass is set up and then released (so whatever they capture,
e.g. a terrain snapshot, is freed); to change the ground, add a new pass. For a custom look, set `g.fragmentShader`
to a shader with `grass_field.frag`'s inputs (the savanna's `grass.frag` adds
wetness). Every clump gets a random yaw plus a tilt up to `g.maxTilt` radians. Grass
casts sun shadows within `g.shadowDistance` (default 30 m; `g.castShadows = false`
turns them off). Beyond that distance a field stands in full sun from foot to
tip and looks flat and bright next to the shadowed grass near the camera:
`g.selfShade` (`GrassLayer::selfShade` in a scene; 0 = off, about 1 for
knee-high tufts) shades it there without drawing it into the shadow map. The
field is lit as if it faced the sky, so a sun near the horizon leaves it dark:
`g.backlight` (1 = a faint sheen; 6 to 10 for dry grass at sunset) is how
strongly the blades glow when you look towards the sun, and `g.bladeLight = 1`
lights the whole field as upright blades: a low sun strikes them square, bounces
off one side and shines through the other. Tufts of thousands of triangles
(`models/savanna/blades_*.gltf`) should cast their shadows from a simpler level,
`g.shadowLod = 1`: a low sun draws each into several cascades. A
custom fragment shader gets the same by declaring
`layout(location = 4) in float inShade;` and setting
`s.microShadow = veGrassSelfShade(veMaterial(), inShade, inTip, inWorldPos);`
(`ve_grass_light.glsl`) before it lights the surface.

Alpha-clipped **grass cards** (Valheim-style) instead of procedural blades:
```cpp
g.cardMesh = ve::GrassDesc::cardMeshCrossed(3, 1.0f);  // or your own: root at origin, height 1
g.cardTexture = assets.loadTexture("textures/grass_card.png", true); // alpha = blade coverage
g.alphaCutoff = 0.5f;
g.colorA = g.colorB = glm::vec3(1.0f);                  // tints multiply the texture
```
The fragment shader defaults to `grass_card.frag`. Its alpha test is sharpened
with `fwidth`, so thin blades survive mipmapping.

LOD chain: fill `GrassDesc::lods` nearest first (each a mesh, or empty for
procedural blades, a texture and `maxDistance`). Each clump picks its LOD by
its own jittered distance, dithered over `lodBlend` m. In a scene, a
`ve::GrassLayer` builds this from a glTF file with `*_LOD0`, `*_LOD1`... nodes
(see docs/06-world.md).

### Audio: 3D sounds, buses, indoor muffling, occlusion

```cpp
auto& fire = go.addComponent<ve::AudioSource>(assets.loadAudio("audio/fire_loop.wav"));
fire.loop = true; fire.playOnStart = true; fire.maxDistance = 28.0f; // 3D: pans + fades
fire.occlusion = true;                     // muffled when walls/terrain block it
rain.spatial = false; rain.bus = "Weather"; // 2D bed on the Weather bus

auto& zone = hut.addComponent<ve::AudioZone>();            // "indoors"
zone.shape = ve::AudioZone::Shape::Cylinder; zone.radius = 2.4f; zone.height = 4.0f;
zone.effects = {{"Weather", 0.3f, 450.0f}, {"Ambient", 0.45f, 900.0f}}; // bus, volume, low-pass Hz

audio().setBusVolume("Music", 0.5f);       // options menu
```
Set `bus` and `occlusion` before the sound first plays.

### Colour grading / tonemapping

```cpp
#include <vfx/ColorGrading.hpp>
auto& grade = renderer.graph().addPass<vfx::ColorGradingPass>();
grade.settings.exposureEV = 0.3f; grade.settings.saturation = 1.05f;   // the Gran Turismo 7 tonemapper is the default
grade.settings.temperature = -3.0f;                                    // or a preset: ...::sunBleached()
grade.settings.lut = assets.loadTexture("textures/my_lut.png"); // optional strip LUT; give it a my_lut.png.texture
// with {"type": "Data", "mipmaps": false, "compress": false, "wrap": "Clamp"} (exact values)
```
Tweak everything live in F1 > Render passes > Color grading. Night brightness
in Savanna: `DayNightCycle::nightExposure`, `moonIntensity`, and the
atmosphere's `nightAmbient` (all in F1 > Day / night).

**Which tonemapper.** `GranTurismo7`, the standard: it is the default of
`ColorGradingSettings` and of a sandbox scene's `SceneLook`, and every scene
uses it, with contrast 1, saturation 1.05, temperature -3 and an exposure of
its own. Materials keep their colour, bright light (sunsets, fire, neon, brake
lights) keeps its hue. The others are there to compare with: `AgX` is softer and pales bright colours
early; `AcesFitted` has the most contrast and bends hues the most. A
`ViewLut` matches another program. In a sandbox scene: `SceneLook.tonemapper`
(8 = Gran Turismo 7, with `viewLut` empty). Compare them on one frame with
`SAVANNA_TONEMAPPERS`; `SAVANNA_GRADE=0` starts a scene without a `SceneLook`
on the composite pass's plain ACES (docs/16-homestead-in-engine.md, "The sunset").

**Where the sun sets.** `DayNightCycle::sunPathYaw` turns the path of the sun
and the moon round the scene, so a view gets its light from the side it wants
at any hour. The disc in the sky is `AtmospherePass::sunDiskSize` and
`sunDiskBrightness` (`SceneLook` has both); they change nothing else.

**The same colours as Blender.** An asset made in Blender is judged under
Blender's display transform (AgX with a look), and the engine's AgX is a
short fit of it: mid grey comes out ten levels brighter and dark saturated
colours paler. A view LUT is Blender's own transform as a table, in place of
the tone curve:

```cpp
grade.settings.viewLut = assets.loadTexture("textures/view_agx_mhc.png");   // AgX, "Medium High Contrast"
grade.settings.tonemapper = vfx::ColorGradingSettings::Tonemapper::ViewLut;
grade.settings.contrast = 1.0f;     // the look's contrast is in the table; exposure stays a setting
```

A scene-linear colour then shows as it does in Blender's viewport and
renders (99 % of colours within one level of 255). In a sandbox scene:
`SceneLook.viewLut`. Another view, look or white balance:

```bash
python3 tools/blender/view_lut.py --view AgX --look "AgX - Punchy" --white-balance 5600 --out textures/my_view.png
```

(needs the `bpy` module; it writes the `.texture` file too). A script can
fold a scene-linear grade of its own into the table with
`view_lut.write(path, grade=...)`: `tools/blender/homestead/game_view.py`
does so with the look-dev's compositor grade, so that scene's grade in the
engine is neutral. To compare a frame with a Blender render light for light,
show both without a curve: `Tonemapper::None` (`SceneLook.tonemapper` 6)
writes the scene-linear value, clipped at 1, so lower `exposureEV` first.

### Physics

```cpp
// Static scenery (shared shape, scaled by the object's Transform):
static const ve::Collider trunk = ve::Collider::capsule(1.5f, 0.3f).offset({0, 1.5f, 0});
tree.addComponent<ve::Rigidbody>(trunk, ve::BodyType::Static);

// Dynamic prop:
auto& rb = crate.addComponent<ve::Rigidbody>(ve::Collider::box({0.4f, 0.4f, 0.4f}));  // Dynamic
rb.mass = 15.0f;
rb.setLinearVelocity({0, 5, 0});          // fine before start(): applied on creation

// Moving platform: kinematic, just move its Transform in update().
platform.addComponent<ve::Rigidbody>(ve::Collider::box({2, 0.2f, 2}), ve::BodyType::Kinematic);

// Character: add in the constructor, drive it from fixedUpdate().
m_cc = &addComponent<ve::CharacterController>();
void fixedUpdate(float dt) override { if (jumpPressed) m_cc->jump(5.5f); m_cc->move(wishVelocity, dt); }
if (crouchPressed) m_cc->setHeight(1.0f); else if (!m_cc->setHeight(1.8f)) { /* still under something: stay crouched */ }
m_cc->onLand = [this](float speed) { if (speed > 8.0f) takeDamage((speed - 8.0f) * 10.0f); };  // fall damage

// Queries:
if (auto hit = physics().raycast(eye, forward, 30.0f)) { /* hit->gameObject, hit->point, hit->normal */ }
auto hit = physics().sphereCast(eye, 0.3f, forward, 3.0f);         // a fat ray (melee reach, camera collision)
auto box = physics().boxCast(center, half, rotation, dir, 5.0f);
for (const ve::RaycastHit& h : physics().overlapSphere(swordTip, 0.4f, {.ignore = myBody})) { /* h.gameObject */ }
ve::QueryFilter f{.statics = false, .characters = true};           // only moving bodies and characters
auto near = physics().overlapBox(center, half, rotation, f);       // also: shapeCast / overlap with any Collider

// Trigger volume (pickup, damage zone, door sensor): no collision response.
auto& zone = pickup.addComponent<ve::Rigidbody>(ve::Collider::sphere(1.0f), ve::BodyType::Static);
zone.isTrigger = true;

// Events: override in any Component (or GameObject subclass) on either object.
class Pickup : public ve::Component {
    void onTriggerEnter(ve::GameObject& other) override { if (other.tag == "player") gameObject().destroy(); }
};
class Breakable : public ve::Component {
    void onCollisionEnter(const ve::Collision& c) override { if (c.impactSpeed > 8.0f) shatter(c.point); }
};
```

Rules:
- Bodies are created in `start()` from the Transform at that moment. After
  that, move dynamic bodies with `teleport()`/forces (not the Transform), and
  static ones with `syncFromTransform()`.
- `Collider::mesh` and `heightfield` are static-only. Use `convexHull` for moving things.
- The world finds physics components through the typed registry, which also
  matches subclasses (`class Door : public ve::Rigidbody` works).
- Events are sent after each physics step on the main thread, to every
  component of both objects (`Collision::normal` points from the other object
  towards you; `impactSpeed` is the closing speed when the contact began).
  `onCollisionStay` runs every step while touching. Exit also fires when two
  bodies fall asleep against each other, and Enter fires again when they wake.
  Triggers only send Enter/Exit.
- Characters enter triggers but don't get collision events (their movement is
  a sweep, not a contact). Triggers need a convex shape to see characters.
- Queries skip characters and triggers unless the `QueryFilter` asks for them;
  `raycast(origin, dir, dist, ignore, hitCharacters)` still works.

### Photo mode (promotional screenshots)

```cpp
scene.spawn<vfx::PhotoMode>();   // F12 in game
```

F12 pauses the game and freezes time, including wind, water and particles. A
free camera takes over:
- right mouse: look; WASD: move; Q/E: down/up; Shift/Ctrl: speed
- Enter: take photo; F12 or Esc: leave

The panel has FOV, exposure (EV), time of day, depth of field (autofocus,
"focus on what's in the centre", aperture) and capture settings.

**Take photo** raises every effect to maximum quality: 4096 shadow maps,
`lodBias` 4, 128-step clouds, 96-step fog, more SSR/SSGI steps and DOF taps.
`Renderer::beginPhotoCapture` then renders offscreen at the chosen resolution
(window, ×2, 1080p, 1440p or 4K). It averages 16–256 frames, each with the
camera shifted by a fraction of a pixel. Edges come out anti-aliased and fog,
clouds and GI come out noise-free.

A 64-sample 3200×1800 shot takes about 2 s in Release. The window doesn't
update meanwhile. The PNG goes to `screenshots/photo_<date>_<time>.png`
next to the executable.

Games hide their HUD while `vfx::PhotoMode::anyActive()`; captures never
include UI. Scripted shots: `enter()`, `setView(pos, yaw, pitch)`,
`takePhoto()`, wait for `lastPhoto()`. In the sandbox,
`SAVANNA_PHOTO=64,1,4` does this headless (samples, resolution, DOF aperture):
the camp, or with `SAVANNA_POSE` (and `SAVANNA_FOV`) that view.

### Shadows configuration

```cpp
config.renderer.maxShadowedDirectionalLights = 2; // e.g. sun + moon
config.renderer.cascadeCount = 4;
config.renderer.maxShadowedPointLights = 4;
config.renderer.maxShadowDistance = 180.0f;
// at runtime: renderer.settings().cascadeCount = 3; renderer.applySettings();
```
Set `castShadows = true` on the `DirectionalLight` / `PointLight` / `SpotLight` components.

### Rooms: interior ambient light

Ambient light comes from the sky: `AtmospherePass` keeps a blurred sky
environment map that every lit shader reads through `veAmbient` (diffuse by
the normal, reflections by the mirror direction and roughness; in a custom
shader: `veSkyEnvironment(dir, roughness)`), with the ground's colour below
the horizon. That is right outdoors and wrong under a roof, where it paints
walls sky blue and puts the sky in every reflection. Give each room an
**`AmbientProbe`** (Create > Light > Ambient probe):

```cpp
auto& probe = room.addComponent<ve::AmbientProbe>();
probe.size = {3.2f, 2.75f, 3.6f};   // the inside of the walls, floor to the roof's highest point
probe.offset = {0.0f, 1.375f, 0.0f};
probe.intensity = 0.4f;             // of the outdoor ambient: fewer / smaller openings = lower
probe.roofDrop = {0.4f, 0.0f};      // lean-to roof: 0.4 m lower at the -Z wall...
probe.roofRidge = 1.0f;             // ...than at the +Z wall (0 = a gable's ridge in the middle)
```

- Inside the box, the ambient light and reflections are `tint` x `intensity`
  x the average of the outdoor sky and ground ambient: it dims at dusk and
  greys under cloud with no baking. It does not know the room's actual
  openings or colours: it is one colour per box, not a captured probe.
  Occlusion (baked in vertex alpha for `standard_painted.frag`, an occlusion
  map, SSAO / ray-traced AO), sunlight through doors, lamps and SSGI /
  ray-traced GI give the room its shape on top.
- Fit the box to the **inside faces**: a surface counts by the point half a
  `fade` (default 0.2 m) along its normal, so a thin wall's inner face is in
  and its outer face out. Don't let the box reach above the roof (`roofDrop`),
  or the roof's top goes dark.
- In a model: a cube empty named `PROBE` scaled to the room (custom
  properties as in the marker table); the outpost kit's buildings do this.
- 16 boxes apply at once (the nearest the camera; `Renderer::stats().ambientProbes`).
  Every lit pixel tests them all, so use them for rooms, not for every crate.

### Spot lights (torches, headlights, street lamps)

A `ve::SpotLight` shines a cone along its object's forward (-Z) from its
position: put it on a child placed and turned where the lamp is.

```cpp
auto& lamp = scene().spawn("Headlight L");
lamp.setParent(&car, false);
lamp.transform().setLocalPosition({-0.7f, 0.6f, -2.1f}); // at the lamp, facing the car's forward
auto& beam = lamp.addComponent<ve::SpotLight>();
beam.range = 40.0f;       // m
beam.outerAngle = 28.0f;  // degrees from the axis to the edge of the cone
beam.innerAngle = 18.0f;  // fully bright inside this
beam.intensity = 60.0f;
beam.castShadows = true;  // a cube shadow map, only the faces the cone reaches
```

It is a `PointLight` underneath (colour, intensity, range, shadows, the point
light limits and clusters), so `forEach<PointLight>` sees spots too. Beams
show in volumetric fog. Editor: Create > Light > Spot light (the gizmo draws
the cone). The sandbox's player has a torch on T / pad d-pad down.

**An imperfect beam** (an old torch, a cheap lens): a *cookie* is a mask
projected across the cone. Its RGB multiplies the light, the image's centre
is the beam's axis, its inscribed circle reaches `outerAngle`, and image up is
the light's up (+Y). `chromaticAberration` (0..0.3) scales each channel's
pattern about the axis, red wider and blue narrower, so the cone's edge and
the cookie's rings get a red outer and a blue inner fringe.

```cpp
beam.cookie = "textures/torch_cookie_mask.png"; // *_mask: loaded as linear data
beam.innerAngle = 26.0f; beam.outerAngle = 32.0f; // the cookie shapes the beam; the cone is only its edge
beam.chromaticAberration = 0.03f;
```

Keep cookies small (256 px, black at the border): they are sampled at mip 0
inside the lighting loop. Set `cookieTexture` from code instead of a path if
you build one at runtime; after changing `cookie` from code call `reload()`
(the editor does). The sandbox's torch uses `tools/generate_assets.py
torch_cookie` (dim bulb hole, hot ring, dented-reflector ripples, a wide
dim spill); `SAVANNA_TORCH_COOKIE=0` gives the plain cone for comparison.

`DirectionalLight` is for infinitely distant light (sun, moon): it lights
everything from one direction and has no position or range.
