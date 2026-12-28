# Reflection probes

**Status:** phases 1 and 4 are built: probe boxes and the probe that follows
the camera (section 10 says what there is and how to use it). Phases 2, 3, 5
and 6 of section 8 are design. This says what the engine
reflects today, what was missing for the game's interiors, forests and water,
and what to build, in phases.

## 1. What reflects today

A surface's reflection is put together in this order (the first that has an
answer wins, each fades into the next):

| Source | Sees | Misses |
|---|---|---|
| Ray-traced reflections (`rt_reflections.frag`, GPUs with ray tracing) | the whole scene, shaded simply at the hit | rough surfaces get few rays; GPUs without ray tracing get nothing |
| Screen-space reflections (`vfx::ScreenSpaceReflectionsPass`, opt-in) | what is on screen | everything off screen, behind the camera or hidden; transparent things |
| Sky environment (`Environment::skyEnvironmentTexture`, rendered every frame by `vfx::AtmospherePass`, blurred by roughness) | the sky at the current time and weather | the scene: no ground detail, no trees, no walls |
| `AmbientProbe` (interiors) | a flat colour: the outdoor ambient times a tint | everything: it is a stand-in, nothing is captured |

So where a ray or the screen has no answer, a surface reflects sky (dimmed by
`veSkyVisibility` where something is overhead) or, in a room, one colour.
What that costs the picture:

- **Interiors**: metal, glass, wet floors and polished wood reflect a flat
  tint. Nothing in a room mirrors the window, the lamp or the far wall.
- **Under trees and next to buildings**: a jeep's paint or a rifle reflects
  dimmed sky, not the green around it. Sky visibility darkens the reflection
  but cannot colour it.
- **Water**: a lake reflects the tree line only while the trees are on screen
  (screen-space) and loses it when the camera tilts down.
- **Rough surfaces**: screen-space reflections stop at `maxRoughness`, so most
  materials in the game only ever get the sky.

An authored HDRI would not fix any of these. It is one picture of one sky at
one time of day; the game has a moving sun and weather, and the sky
environment map already does that job outdoors, in step with the lighting. A
panorama is only useful for an asset viewer or a look-dev scene (section 7).

What fixes them is the standard third layer between screen-space and sky:
**local reflection probes**, cube maps of the scene around a point.

## 2. What a probe is here

A `ReflectionProbe` component: a box in the world (like `AmbientProbe`: size,
offset, fade; a model's marker node can make one) with a capture point inside
it. The engine holds a small cube map for it, blurred into roughness levels,
and surfaces inside the box reflect it:

- **Box projection**: the reflection ray is intersected with the box and the
  cube is looked up towards that point, not along the ray's direction. In a
  room the reflected window then sits where the window is, and moves properly
  as the camera moves. Without it a cube map only looks right from its
  capture point.
- **Blending**: the nearest probes whose boxes hold the pixel are mixed by
  how deep inside each box the pixel is (`fade`), smaller boxes first. Outside
  every box the sky environment applies as today.
- **Order**: ray tracing, then screen-space, then probes, then sky. The
  screen-space and ray-traced passes already blend over "the ambient
  reflection" (`veAmbient`), so putting probes inside `veAmbient` improves
  every miss of both without touching them.
- **Diffuse too**: the cube's most blurred level is the light arriving from
  all around. An `AmbientProbe` can then take its colour from the probe of
  the same room instead of a hand-set tint (kept as an override).

In shaders it is one function, `veReflectionEnvironment(P, R, roughness)`,
used by `veAmbient`, the water shaders (instead of reading the sky LUT
directly), glass, and ray-traced hit shading.

## 3. The hard part: time of day

A cube captured at noon is wrong at dusk, and the game's time runs. Three
ways to deal with it:

| Approach | How | For | Against |
|---|---|---|---|
| A. Bake lit, scale | capture the lit scene once; at runtime multiply by (sky brightness now / at capture) | cheapest, simplest | wrong colour at sunrise and sunset, sun patches frozen where they were at capture, lamps scaled with the sky |
| B. Re-capture | render the lit scene again every so often | always right, catches moved objects | six scene renders per probe; needs a full second view through the renderer; hitches or stale probes |
| C. **Relight** | bake what does not change (base colour, normal, roughness, distance, how much sky each texel sees); at runtime light those few texels with the current sun, sky and lamps | right at every hour and in every weather; a relight is a small full-screen pass, not a scene render; bakes at cook time | more data per probe (three small cubes instead of one); the sun's shadow inside the cube has to come from somewhere (below) |

**Recommendation: C**, with a small live probe at the camera (section 5) for
the open world. It is what open-world games with a clock settle on, and it
fits this engine: the cook already has a cache for generated data
(`cooked/generated/`), and the frame already has the pieces a relight needs
(the sun, the sky environment, the clustered lights).

The relight per texel: sun (shadowed) + sky environment along the normal times
the texel's baked sky visibility + lamps in range + emissive. Sun shadows:

- with ray tracing: one shadow ray per texel (a 64² cube is 24 576 texels:
  nothing);
- without: the cascades where the texel is inside them, otherwise a short
  march through the probe's own distance cube towards the sun (the probe
  knows its surroundings' shape), otherwise the baked sky visibility.

Indoor probes also need the light that comes through openings from outside,
which a relight gets from the same sky term through the baked visibility: a
texel on the floor by the door sees sky, one in the far corner does not.

## 4. Capture and cook

(The plan. What was built, and where it differs, is in section 10, "Kept
cubes" and "Automatic placement".)

Capturing needs something the renderer does not have: drawing the scene from
a view that is not the camera, into colour targets. Today there are cull
views for the camera, the shadow cascades and the top-down sky visibility
(depth only), and the impostor baker draws single models.

- **A capture view**: one more cull view, and a pass that draws opaque
  geometry, terrain and instanced foliage from it into small targets: base
  colour, normal + roughness, distance. No lighting, no post, far LODs
  allowed (a 64² face does not need LOD 0). The outputs are the ones
  materials already write for `SceneAlbedo` / `SceneNormal`.
- **Sky visibility per texel**: from the distance cube (a texel that reached
  nothing is sky; the rest get a cosine-weighted look-up of how much sky
  their normal's hemisphere holds, computed from the same cube).
- **When**: at cook time (`vecook`, like impostors and the cloud noise: a
  packaged game never captures), in the editor when a probe or its
  surroundings change, and at load in a development run without a cache.
  One face per frame behind a load task, so nothing hitches.
- **Size on disk and in memory**, per probe at 64² faces with mips: base
  colour BC1 12 KB + normal/roughness BC5 24 KB + distance R16 48 KB, about
  0.1 MB baked; the lit cube (B10G11R11) 0.13 MB for each *active* probe.
  A few hundred probes in a world and 32 active ones cost about 30 MB on
  disk and 5 MB of GPU memory.
- **Streaming**: probes live in their sector like everything else; baked
  data loads with it. The active set is the nearest N whose boxes are near
  the view, re-lit round-robin (one cube face per frame by default; all six
  at once when a probe first becomes active or the weather jumps).

## 5. The open world: a probe at the camera

Hand-placed boxes suit rooms, courtyards and the outpost. A savanna has no
boxes. For everything outside a placed probe:

- one **live probe that follows the camera**, captured through the same
  capture view and lit by the same relight, one face per frame (a full
  refresh about every tenth of a second at 60 fps), re-centred when the
  camera has moved a few metres;
- no box projection (it is "what is around here": the tree line, the
  hillside, a building's wall), blended with the sky environment by sky
  visibility, so open ground stays as it is and a forest floor reflects
  forest;
- water uses it for the far shore: the lake keeps its tree line when the
  screen-space reflection runs out.

This one costs a scene capture every frame (a sixth of a 64² or 128² cube with
far LODs: small next to a shadow cascade). It is a quality setting.

## 6. Settings and tools

`ReflectionProbeSettings` in `RendererSettings` (changeable at runtime):

| Setting | Default | Meaning | Built |
|---|---|---|---|
| `enabled` | true | off: sky and `AmbientProbe` as before | yes |
| `maxActive` | 16 | probes kept captured, lit and sampled (nearest first; at most `kMaxReflectionProbes` = 16) | yes |
| `diffuse` | true | probes also light the rooms they stand in (section 10, "Room light"); off: reflections only | yes |
| `relightFaces` | 1 | cube faces lit again per frame (0 = lit once, at capture) | yes |
| `cameraProbe` | true | the probe that follows the camera (section 5) | yes |
| `cameraProbeRange` | 40 | metres from the camera over which surfaces reflect it (fades over the last half; water uses it at any distance) | yes |
| `cameraProbeStep` | 2 | it is captured again once the camera moved this far (m) | yes |
| `cameraProbeInterval` | 1 | ...and at least this often (s) | yes |
| `cameraProbeNear` | 1 | nothing nearer the camera than this is in it (m): the player's own cabin or held things would fill the cube | yes |
| `resolution` | 64 | texels across a cube face: 32, 64 or 128. What a mirror or a chrome fitting shows gets sharper; rougher surfaces look the same | yes |

Editor (built): the selected probe's box and capture point (red when the
point is inside something), **View > Show reflection probes** (a mirror ball at
each capture point near the camera), and in the inspector "Capture again",
"Capture all" and the warning for a capture point inside or against a
collider. A `ReflectionProbeGrid` has "Place probes" and "Remove placed"
(undo-able). **Create > Light** makes either. F1 shows the probes, what was
captured, loaded and kept, the resolution, and the pass's time.

## 7. HDRIs

Once cube textures and the blur exist, a panorama is a small addition: an
`.hdr` / `.exr` (equirectangular) loaded into the same format the sky
environment uses, set as an override on `Environment`. For the asset viewer,
look-dev scenes matched to a reference, and a fixed-time interior level. Not
for the game world.

## 8. Phases

1. **Built: capture, relight, box-projected reflection** (section 10).
   `ReflectionProbe` component and `REFLECTION` marker, the capture view, the
   base colour / normal / emitted light + distance cubes, the relight pass
   (sun with a shadow marched through the probe's own distances, sky by how
   much of it a texel sees, the room's bounce), the blurred copies, box
   projection in `veAmbient`. Testbed `render.reflection_probe`: a chrome
   ball in a red room reflects red, not sky; a floor mirror shows a panel
   where a mirror would, from two places; the reflection darkens with the
   sun. (The plan had a lit capture here and the relight as phase 2; since
   the decision was to relight, the lit capture was skipped.)
2. **Built: the rest of the relight** (section 10): lamps (point and spot
   lights that reach the probe, in view or not), the sun's shadow by ray on
   GPUs with ray tracing and from the cascades where a texel is inside them,
   metals lit as metal. Testbed `render.probe_lighting`: a sealed room lit by
   lamps alone, copper on its wall, a lamp behind the camera and one behind a
   screen, a shaft of sun taken away by something the probe can't see.
3. **Built: cook, streaming, placement, editor** (section 10): captured
   cubes kept in the cook cache and read on worker threads, `vecook --world`,
   the `resolution` setting, `ReflectionProbeGrid`, the editor's tools.
   Testbed `render.probe_files` (captured once, loaded after, captured again
   when its surroundings change, by itself in the editor; read-only as in a
   packaged game; 32, 64 and 128 texels) and `world.probe_grid`.
4. **Built: the camera probe** for the open world (section 10): two cubes
   it alternates between and fades, trees and impostors in the capture,
   `veCameraProbe` in `veAmbient` (so glass and every lit surface) and in
   the water shaders. Testbed `render.camera_probe` (a ball beside a wall:
   its colour, its brightness, thin poles, range, following the camera) and
   `render.water_shore`.
5. **Built: room light** (section 10): the cube lights the room as well
   (`veProbeLight` in `veAmbient`, for cloth lit from behind and for what rays
   hit). Testbed `render.probe_diffuse`: a glowing wall on the floor against
   the worked-out integral, a room where every wall glows alike, the sky
   through a missing roof, an `AmbientProbe` kept by hand. (The plan had
   `AmbientProbe` take a colour from the probe. Reading the cube where the
   surface is gives each wall its own light instead of one for the room.)
6. **HDRI override** for look-dev.

Phase 1 gives interiors that reflect themselves at any hour; 4 is what
changes the outdoor picture (and was built second for that reason).

## 9. Decisions (agreed 2026-12)

1. **Probes are re-lit** (approach C), not baked lit and scaled.
2. **The camera probe is optional**: a quality setting
   (`ReflectionProbeSettings::cameraProbe`), and the game runs without it.
3. **Ray tracing where the GPU has it, but not required.** The raster
   capture view and the non-ray sun shadow (cascades, then a march through
   the probe's distance cube) are built; with ray tracing the relight casts
   a shadow ray per texel instead, and ray-traced reflections stay first in
   the order of section 2.
4. **Probes are placed both ways**: by hand (a `ReflectionProbe` on an
   object, or a marker node in a building's model) and automatically
   (`ReflectionProbeGrid`, section 10).

## 10. What is built (phases 1 to 5)

**Use.** Add a `ReflectionProbe` to an object in the room (Add Component >
Rendering), or put a node named `REFLECTION...` in the building's model: its
box becomes the probe (extras `fade`, `intensity`, `capture` = `[x, y, z]`
from the box's centre). Fit `size` to the room's inner faces: surfaces look
the reflection up where the reflected ray leaves the box, so a box as large as
the room puts the reflected window where the window is, and a box that is too
large or too small slides it. Keep the capture point (`captureOffset`) in open
air. `refresh()` captures again after the room changed; moving or resizing the
probe does so by itself.

**What happens** (`ve/render/ReflectionProbes.hpp`, `ReflectionProbePass`,
Shadow stage after the shadow maps):

| Step | When | What |
|---|---|---|
| Load | when a probe comes among the nearest and its cube was kept | read and unpacked on a worker thread, copied in in one frame; nothing is captured |
| Capture | otherwise, one cube face per frame (six frames) | the scene drawn from the capture point with its own shaders (`PassKind::Capture`), unlit: `ProbeAlbedo` (base colour, cover), `ProbeNormal` (normal, roughness and metallic in one number), `ProbeEmissive` (emitted light, distance in alpha). It is drawn four times larger each way and averaged down (`probe_resolve.frag`), keeping how much of each texel was hit (its cover, in `ProbeAlbedo`'s alpha): a reed or a fence pole covers its share of a texel instead of hitting or missing it. A face waits while a pipeline it needs is still compiling |
| Light | all six faces after the capture, then `relightFaces` per frame going round the probes | `probe_relight.frag` into `ProbeLit`: sun x its shadow + up to 16 lamps x theirs + sky x the share of it the texel sees (five marches through the probe's distances) + the cube's most blurred copy from the round before as bounce, and a less blurred one as what metal and polish mirror + emitted light. Texels that saw nothing are the sky environment |
| Blur | after a probe's sixth face | `probe_blur.frag`: `ProbeBlur1..4` (16² faces) for roughness 0.25, 0.5, 0.75, 1, each from the one before |
| Reflect | every lit pixel | `veReflectionProbes` in `ve_lighting.glsl`, called by `veAmbient`: box-projected lookup, blur by roughness, faded over `fade` metres at the box's faces, averaged where boxes overlap. It replaces the sky / `AmbientProbe` reflection; ray-traced and screen-space reflections still come first |

The cubes are arrays with 18 slots (16 boxes and the camera probe's two) of
`resolution`² faces (about 13 MB at 64, 50 MB at 128), kept whether or not the
scene has probes. The 16 probes nearest the camera have a slot; one that falls
out of the nearest loses its cube, and loads it again when it comes back.
`FrameGlobals::reflectionProbes` holds the lit ones. A probe that is captured
again keeps showing its old cube until the new one is lit.

**Kept cubes** (`ve/world/ProbeCook.hpp`, `ReflectionProbeStore`). A cube
holds surfaces, not light, so it is the same in every run until what stands
around the probe changes. Each probe has a file in the cook cache,
`cooked/world/probes/<id>.veprobe`; the id is the object's, or for a probe made
by code or by a model's marker node a hash of its place. On disk that is 20
to 250 KB at 64² (232 KB for the homestead's furnished room) (zstd over the texels regrouped by byte).

| Where | What happens |
|---|---|
| A development run | A probe without a current file is captured and the file written in the background. Current means the same box and capture point, at least `resolution` texels, and the same static renderers (mesh, material, place) in and within 5 m around the box. A larger file is averaged down. The probe first waits until its surroundings have been the same for 20 frames, so that a scene still arriving is not kept half-built |
| The editor's Edit mode | The same, and a probe is also captured again by itself when those surroundings change |
| `vecook --world <scene>` | The camera visits every probe of the scene until each has a current file (`--force`: all again; `--world-only`: without cooking every asset first). It runs last, on the cooked terrain and foliage |
| A packaged game (`VE_COOK=read`) | The files are used as they are and nothing is captured. A probe with no file (made by the game's own code) or after `refresh()` (the game changed the room) is captured, and not written |

What the check does not see: terrain and foliage edits, a texture changed
under the same material name, and things that aren't static. Use "Capture
again" (or `vecook --world --force`) after those. A change to what a capture
draws (its shaders) needs `probe_cook::kVersion` bumped.

**Streaming.** A probe is a component on the building it belongs to, so it
comes and goes with the building's sector; its cube is one small file read
when the probe becomes one of the nearest, not when the sector loads. (The plan
had the cubes in the sector's data: a file each is simpler, and a sector with
forty houses does not read forty cubes to show one.)

**Automatic placement** (`ReflectionProbeGrid`, `ve/world/ProbePlacement.hpp`).
Put the component on an object, set `size` to the area (a house, a village)
and press "Place probes", or call `place()` once code has built the place. It
looks at a column every `spacing` metres, and on each floor it finds stands a
point at eye height. A point is kept if at least `enclosure` of the directions
around and above it hit something within `spacing`: rooms, alleys, porches, not
open ground or roofs, where the camera probe does better. The box is fitted to
walls, floor and ceiling with rays (the middle one of five each way, so neither
a chair nor a doorway decides). One room gets one probe, and a room with a
probe placed by hand is left alone. The result is ordinary child objects saved
with the scene, to move, fit or delete. It reads the physics colliders: what
has none is not seen, and terrain far from the camera has none.

**Room light** (`ReflectionProbe::diffuse`, `ReflectionProbeSettings::diffuse`;
`VE_PROBE_DIFFUSE=0` for A/B frames). Inside a probe's box the ambient light on
a surface is what the room sheds on it: the sun's patch on the floor, the walls
round a lamp, the sky through the window. It replaces the sky's ambient light and
an `AmbientProbe`'s one colour there, follows the hour and the lamps with the
relight, and needs nothing beyond the cubes there are.

- **How it is read** (`veProbeLight`, `ve_indoors.glsl`). Five looks into the
  blurred copies, one straight out and four around it, that together weigh the
  directions about as a matte surface does. Each is aimed at where it meets the
  room's walls, so a table by the window is lighter than one in the corner. In
  a model room, with sun patches, windows and lamps, that is off by 9 to 25 % on
  average where a single look is off by 14 to 40 %.
- **What it costs.** Five cube reads for a pixel inside a box; a test against
  each box (at most 16) for one that isn't. No pass, no memory.
- **With SSGI or ray-traced GI.** Nothing counts twice: they take away the fill
  light where they find something in the way, and add what that something sends.
  What a ray hits off screen is lit with the room's light too.
- **`AmbientProbe` stays useful**: under decks and in buildings without a probe,
  while a cube loads (a probe fades in over a quarter of a second), and for a
  building farther off than the 16 nearest probes. Keep its colour close to
  what the probe gives. `diffuse` 0 on a probe keeps the light set by hand.

**Shadows in a cube.** The sun's come from the camera's shadow cascades
wherever a texel's place lies in one (four places a texel), so what the
capture point cannot see still casts a shadow; elsewhere the ray is followed
through the cube's own distances. With ray-traced shadows on, a ray is traced
per place instead. A lamp uses its own cube shadow map or ray; one that casts
shadows but has no map this frame (they go to the lamps nearest the camera)
is followed through the distances too. That walk knows only what the capture
point sees: it finds where a ray passes from before the seen surfaces to
behind them, so a sealed room lets no sky in, but what hides behind something
nearer is open to it.

**Lamps.** The 16 brightest for the probe (intensity by apparent range) light
its cube, also when they reach nothing in view: the frame's light list holds
those after the view's own (`FrameData::probeLights`), where the clusters,
the lit pixels and the light statistics never look, so they cost the relight
only.

**The cubes hold surfaces only.** A lit cube's colour is the surfaces' light
times how much of that direction they cover (alpha; it thins out with
distance, as haze). The reader adds the live sky for the rest, so the sky in
a window or above a tree line is this frame's, clouds and all, and only the
surfaces wait for their turn in the relight.

**The camera probe** (`ReflectionProbeSettings::cameraProbe`, on by default;
`VE_CAMERA_PROBE=0` / `1` for A/B frames). One more cube, captured at the
camera: six frames into the spare of its two slots, lit (twice: the second
time with its own bounce), then faded in over the one before in a quarter of
a second. It is captured again when the camera has moved `cameraProbeStep`
metres or `cameraProbeInterval` seconds have passed, so it also follows the
light and what changed around a camera that stands still.
`ReflectionProbePass::resetCameraProbe()` drops it after a teleport or a cut
(the next one appears without the fade).

- **Who reads it.** `veAmbient` (every lit surface, glass included): outside
  the boxes and within `cameraProbeRange` of the camera, the reflection is
  the cube's surfaces along the reflected ray in front of the sky reflection
  there was before (`veCameraProbe`, `veCameraProbeWeight`). No box
  projection: it is what the camera's surroundings look like, right for what
  is far and roughly right for what is near the camera. Below the horizon it
  counts only as far as the point is in the open (`veSkyVisibility`): the lit
  ground around the camera is not what a joist under a deck or a leaf inside
  a crown has below it, so those keep the ambient ground. Beyond the range a
  surface reflects sky as before, because what stands around the camera says
  nothing about what stands around it. The water shaders (`river.frag`,
  `water.frag`, the far look) read it at any distance, since a water surface
  reflects the far shore, and hide the sun's glint behind it.
- **What it does to the picture.** A jeep under trees reflects the trees; a
  lake keeps its tree line when the camera tilts down; the ground below the
  horizon in a reflection is the lit ground, not one ambient colour.
- **What it costs.** While the camera moves, one small view of the scene per
  frame (instances are culled for it on the GPU with the other views, at
  their shadow LOD; things under half a texel from there are left out), and
  30 small full-screen passes every seventh frame. Two cube lookups per lit
  pixel near the camera (four during the fade).

**A shader is captured** if its `ShaderDesc::probeCapture` is set and it is
opaque: the standard shaders (wind and all), `standard_painted.frag`, the
terrain and impostors are. A custom shader opts in by taking its matrix from
`veViewProj()` in the vertex program and writing
`veCaptureColor(emissive, worldPosition)` to location 0 when `veIsCapture()`
(`veEvaluateLighting` returns the emitted light alone there, decals are
skipped); one that turns its geometry to the viewer turns it to
`frame.probeCapture.xyz` in a capture (`impostor.vert`). A material file
with its own programs is not captured unless they are the engine's. Not
captured: grass, water, glass, particles, skinned things (a probe is of the
place, not of who is in it).

**Limits.**
- Outside the cascades and without ray tracing, the sun's shadow inside a cube
  comes from the cube's own distances: its edge is blocky in a mirror, and
  what the capture point cannot see casts no shadow. The same goes for a lamp
  that has no shadow map.
- A highlight in a cube is at least as wide as roughness 0.25 makes it: a
  narrower one would be a spark in a single texel.
- One cube stands for a room's light, seen from one point: what stands between a
  surface and a wall doesn't shade it (screen-space or ray-traced occlusion
  does), and light that comes in at a low angle from the far end of a long room
  is lost (in a black room with one glowing wall, most of the little that
  reaches the floor six metres away). Give an L-shaped or long room two probes.
- A lamp's glowing bulb is in the cube and its `PointLight` lights the room
  too. A bulb adds a few percent; for a large glowing panel use one of them.
- A perfect mirror shows the cube's texels: at 64² one is 1.4 degrees, 7 cm on
  a wall three metres away; at 128² half that. Polished surfaces that matter up
  close want screen-space or ray-traced reflections on top, as before.
- Leaves in a cube are lit as plain surfaces (no light through them), so a
  backlit tree line is darker in a reflection than on screen.
- The camera probe has no parallax. A wall two metres from a car is
  reflected as if it were far away: placed boxes are for where that matters.
- Grass is not in the cubes: the ground in a reflection is the terrain's
  colour under it.
