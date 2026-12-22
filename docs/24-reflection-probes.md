# Reflection probes

**Status:** phase 1 is built (section 10 says what there is and how to use
it); phases 2 to 6 of section 8 are design. This says what the engine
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
| `relightFaces` | 1 | cube faces lit again per frame (0 = lit once, at capture) | yes |
| `resolution` | 64 | cube face size of the lit probes (32 / 64 / 128) | fixed at 64 until phase 3 |
| `cameraProbe` | true | the live probe of section 5 | phase 4 |
| `cameraProbeResolution` | 64 | its face size | phase 4 |

Editor: the box and capture point as a gizmo, a "show probes" debug view
(a mirror ball at each capture point), a bake button, a warning for a probe
whose capture point is inside geometry. F1 shows active probes and the
relight cost.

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
2. **The rest of the relight**: lamps (point and spot lights in range), the
   sun's shadow by ray on GPUs with ray tracing and from the cascades where a
   texel is inside them, metals in the cube (they are lit as if rough today).
3. **Cook and streaming**: bake in `vecook`, load with sectors, editor bake
   and gizmos.
4. **Camera probe** for the open world; water and glass shaders switch to
   `veReflectionEnvironment`.
5. **Diffuse**: `AmbientProbe` takes its light from a probe; ray-traced hit
   shading uses probes for its ambient.
6. **HDRI override** for look-dev.

Phases 1 and 2 give interiors that reflect themselves at any hour; 4 is what
changes the outdoor picture.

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
   object, or a marker node in a building's model) and automatically (a grid
   in dense areas: part of phase 3, with the cook).

## 10. What is built (phase 1)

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
| Capture | once per probe, one cube face per frame (six frames) | the scene drawn from the capture point with its own shaders (`PassKind::Capture`), unlit: `ProbeAlbedo` (base colour, metallic), `ProbeNormal` (normal, roughness), `ProbeEmissive` (emitted light, distance in alpha). A face waits while a pipeline it needs is still compiling |
| Light | all six faces after the capture, then `relightFaces` per frame going round the probes | `probe_relight.frag` into `ProbeLit`: sun x a shadow marched through the probe's distances + sky x the share of it the texel sees (five marches) + the cube's most blurred copy from the round before as bounce + emitted light. Texels that saw nothing are the sky environment |
| Blur | after a probe's sixth face | `probe_blur.frag`: `ProbeBlur1..4` (16² faces) for roughness 0.25, 0.5, 0.75, 1, each from the one before |
| Reflect | every lit pixel | `veReflectionProbes` in `ve_lighting.glsl`, called by `veAmbient`: box-projected lookup, blur by roughness, faded over `fade` metres at the box's faces, averaged where boxes overlap. It replaces the sky / `AmbientProbe` reflection; ray-traced and screen-space reflections still come first |

All cubes are 64² cube arrays with 16 slots (about 12 MB), kept whether or
not the scene has probes. The 16 probes nearest the camera have a slot; one
that falls out of the nearest loses its cube and is captured again when it
comes back (six frames). `FrameGlobals::reflectionProbes` holds the lit ones.

**A shader is captured** if its `ShaderDesc::probeCapture` is set and it is
opaque: the standard shaders and the terrain are. A custom shader opts in by
taking its matrix from `veViewProj()` in the vertex program and writing
`veCaptureColor(emissive, worldPosition)` to location 0 when `veIsCapture()`
(`veEvaluateLighting` returns the emitted light alone there, decals are
skipped). Not captured: foliage with its own vertex programs, grass, water,
glass, particles, impostors, skinned and moving things (a probe is of the
room, not of who is in it).

**Limits of phase 1.**
- The sun's shadow inside a cube comes from the cube's own 64² distances: its
  edge is blocky in a mirror, and what the capture point cannot see casts no
  shadow. Lamps do not light the cube yet (phase 2).
- The cube's light includes the room's bounce; the room itself, without
  ray-traced or screen-space GI, does not. A grey floor in a red room is
  warmer in a reflection than on screen until phase 5 gives the room the same
  light.
- Metal seen in a reflection is lit as a rough surface of its colour.
- 64² faces: a perfect mirror shows texels. Polished surfaces that matter up
  close want screen-space or ray-traced reflections on top, as before.
- Instances (static batches, foliage layers) are culled for a face with the
  shadow rules: one that casts no shadow is not in the cube.
