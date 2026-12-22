# Reflection probes

**Status:** design, nothing built. This says what the engine reflects today,
what is missing for the game's interiors, forests and water, and what to
build, in phases, with the decisions that are the game's to make.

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

| Setting | Default | Meaning |
|---|---|---|
| `enabled` | true | off: sky and `AmbientProbe` as today |
| `resolution` | 64 | cube face size of the lit probes (32 / 64 / 128) |
| `maxActive` | 32 | probes lit and sampled at once (nearest first) |
| `facesPerFrame` | 1 | relight budget |
| `cameraProbe` | true | the live probe of section 5 |
| `cameraProbeResolution` | 64 | its face size |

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

1. **Shader side with a static capture** (the proof): `ReflectionProbe`
   component, the capture view, a lit capture at load (approach A), cube array
   and blur, `veReflectionEnvironment` with box projection and blending in
   `veAmbient`. Testbed: a chrome ball in a red room reflects red, not sky;
   moving the camera moves the reflected window correctly. *Largest step: the
   capture view is new renderer work.*
2. **Relight** (approach C): the baked base colour / normal / distance cubes,
   the relight pass, sun shadow by ray, cascade or cube march; round-robin
   budget. Testbed: the same room at noon and at dusk.
3. **Cook and streaming**: bake in `vecook`, load with sectors, editor bake
   and gizmos.
4. **Camera probe** for the open world; water and glass shaders switch to
   `veReflectionEnvironment`.
5. **Diffuse**: `AmbientProbe` takes its light from a probe; ray-traced hit
   shading uses probes for its ambient.
6. **HDRI override** for look-dev.

Phases 1 and 2 give interiors that reflect themselves at any hour; 4 is what
changes the outdoor picture.

## 9. Decisions for the game

1. **Relight (C) or bake-and-scale (A)?** A is perhaps a third of the work
   and fine if interiors are mostly lamp-lit with little daylight; C is right
   for rooms with windows and for anything outdoors.
2. **Does the game need the camera probe?** It is the part that helps
   vehicles, weapons and water outdoors, and the only part with a per-frame
   capture cost.
3. **Minimum GPU**: if ray tracing is required to play, the capture and the
   sun shadow can both be done with rays and the capture view is not needed
   at all (much less work). If the game must run without ray tracing, the
   raster path above is needed.
4. **Who places probes**: by hand per room (a marker node in the building
   kit's models gives every homestead and outpost building one for free), or
   also an automatic grid in dense areas.
