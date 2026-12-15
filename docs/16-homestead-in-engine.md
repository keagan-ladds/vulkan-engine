# The homestead in the engine

**In progress.** The look-dev homestead ([15-homestead-lookdev.md](15-homestead-lookdev.md))
is being turned into game assets and a sandbox scene, with the Blender frame as
the target. This page records how far it is, how the assets are made and what
is still missing. The baked models and textures are not committed yet: they are
rebuilt by the scripts below until the port is settled.

Each pair below is the look-dev frame (path traced in Blender) above the
sandbox's frame from the same camera. The sandbox frames are rendered by the
software rasteriser (lavapipe) with ray tracing off.

| Stage | Frame |
|---|---|
| **1** First pass: the baked house parts in the showcase's world | ![](screenshots/homestead_engine/01_first_pass.jpg) |
| **2** Light and ground: sun against shade as outdoors, the yard's soils | ![](screenshots/homestead_engine/02_light_and_ground.jpg) |
| **3** Ground cover, veld and trees: the look-dev's own tufts, weeds, stones and thorn trees where it has them, its soil as one terrain layer, the parts baked again facing outwards | ![](screenshots/homestead_engine/03_cover_and_veld.jpg) |
| **4** Small shadows without ray tracing: contact shadows from the sun, ground that shades its own pits, the dust thinned to the look-dev's cover, the ground filtered at a low angle as a graphics card filters it. The ground's bounce lights each thing by its own colour (the drums no longer glow orange) | ![](screenshots/homestead_engine/04_small_shadows.jpg) |

## How the assets are made

Everything is a script in `tools/blender/homestead/`; they need `bpy` 5.x,
`numpy` and `Pillow`.

| Script | What it writes |
|---|---|
| `game_export.py --part walls\|structure\|roof\|openings\|props\|plants` | One model of the house per part: `models/homestead/<part>.gltf` with `_LOD0/1/2` and a `_COL` collision mesh, its texture atlases in `models/homestead/tex/` and a material file per atlas in `materials/homestead/` |
| `game_export.py --part hills` | The hill ridge 800 m out as one backdrop model |
| `game_trees.py` | The look-dev's thorn trees, `models/homestead/thorn_*.gltf`: the two of the yard and three small ones for the plain, each with three levels and a collider round the trunk; bark and nest photos and the leaf atlas in `textures/homestead/` |
| `game_cover.py` | The look-dev's ground cover: its scanned grass tufts, weeds, twigs, rocks and pebbles as models with three levels (`models/homestead/<set>.gltf`, a scan per variant), a tuft each for the plain's grass layers (`veld_tuft_*.gltf`), their textures, and `models/homestead/cover.json`: where the look-dev scattered them near the house |
| `game_ground.py` | The yard's ground as terrain maps in `textures/homestead/`: `yard_dust` (a CC0 Poly Haven scan) and `yard_soil` (composed from two scans, see [The ground](#the-ground)), both with an occlusion map that is dark only in the ground's own pits (see [Small shadows](#small-shadows)) |
| `game_scene.py` | `scenes/homestead_hero.json`, and the `SAVANNA_POSE` / `SAVANNA_FOV` of every look-dev camera |

All take `--assets DIR` to write into another assets folder than
`sandbox/assets`. `game_scene.py` comes last: it reads what the others report
(`trees.json`, `cover.json`, `ground.json`).

**Baking** (`game_export.py`). The look-dev materials are procedural and have
no UV maps. A part's objects each get a UV map (Smart UV Project), with texels
handed out by area and by how much of a surface can be seen (rays against the
whole house: buried faces get few). Each object is baked alone in the scene
into an image the size of its own rectangle, which is then pasted onto the
part's atlas: Cycles prepares everything the scene holds for every bake and
spends time on every texel of the image it writes to, so baking a thousand
objects straight into a 4096 px atlas takes hours and this takes minutes. Base
colour, roughness, metallic, opacity and the tangent-space normal are baked
(true displacement as bump); ambient occlusion is baked afterwards on the
joined game mesh against the rest of the house, with the ground hidden (see
[Bounce and occlusion](#bounce-and-occlusion)). See-through materials (glass,
cloth, paper) go into a separate `<part>_alpha` atlas saved as PNG.
`--occlusion-only` bakes just the occlusion again, on the part's exported
model, and writes it into the maps that are there: three minutes a part
instead of the whole bake.

Two things the path tracer never minded and the engine does:

- **Which way a face looks.** Cycles shades both sides of a face alike. The
  engine lights the side the normal is on, culls the back of an opaque surface
  and the occlusion is baked on the normal's side, so a poster with its back to
  the room came out black. `orient()` turns every loose sheet to face the open
  side and every closed piece inside out when its volume is negative; the hill
  ridge is turned to look up.
- **Collision.** The part's blockout boxes are joined into its `_COL` mesh:
  the player walks on the deck and through the door, not into the detail.

**The scene** (`game_scene.py`) is the showcase scene's world (terrain, grass,
foliage, sky) without its waystation, with the models turned so that the
engine's afternoon sun falls on the house as the look-dev's sun does. The yard
is laid out from the look-dev's blueprint (`layout.py`): two soil biomes, the
yard's earth and the dust of the swept apron and the paths, terrain stamps and
splines that paint them, boxes that keep grass out of the house's footprint.
`--set FIELD=VALUE` tries a value of the scene's look, day cycle or terrain
without editing the script.

## Trees, ground cover and veld

The look-dev scatters scans and builds its trees by script, so the port runs
the same code with the same seeds and keeps the result as game models. Nothing
is placed by eye.

**Thorn trees** (`game_trees.py`). The tree builder's limbs become tubes with
UVs along and round them, for a bark photo that repeats (a baked atlas would
give a 10 m tree a few texels to the centimetre). Every leaf spray the look-dev
scatters becomes one card with that spray's picture from a 2 x 2 atlas, where
the look-dev draws 150 quads a spray, twelve thousand sprays a tree. The
second and third levels keep fewer, larger cards and the thicker wood.

**Ground cover near the house** (`game_cover.py`, `game_scene.py`). The
look-dev's scatter is rebuilt without rendering it and every instance within
22 m of the house is written to `cover.json`: 3 865 tufts, 240 weeds, 67 green
plants, 554 rocks and pebbles, 180 twigs. In the scene they are foliage layers
whose rule places nothing, filled through `FoliageEdits.added`, so a tuft
stands where it stands in the look-dev: along the deck's edge, round the drums
and the piers, in the drip trenches. A tuft's three levels are the scan, the
scan thinned to under half its blades and those widened, and two crossed cards
with its picture, rendered here from two sides into a 4 x 4 atlas.

**The veld** beyond those 22 m is the showcase's three grass layers, each
growing one scanned tuft (`GrassLayer::mesh`) half a metre apart, in patches
as the look-dev's field has them, at 1.4 to 3 times the scan's size. Grass
layers sway, thin out with distance and have no instance limit; as a foliage
layer the field ran over the layer's instance capacity.

What the path tracer gave these plants for free is carried by the assets:

| What | Where it is |
|---|---|
| A tuft's blades shade each other towards its foot | Vertex colours of the tuft models, and the cards' pictures (`TUFT_FOOT_SHADE`) |
| Blades are lit by each other and by the sunlit ground under them: half again as bright as the scan under the sun alone | The plant materials' base colour (`PLANT_GAIN`, measured on the hero frame) |
| A stone stands in its own shade where it meets the ground | Vertex colours of the stones (`STONE_BASE_SHADE`) |
| Blades and leaflets thinner than a texel still add up to a tuft or a crown | The new `alphaCoverage` texture setting on the cut-out atlases |

## The ground

The look-dev's yard is two scans mixed by a noise along their relief
(compacted red earth, stony ground breaking through it), dust over the swept
apron, litter out on the veld and a paler strip along each path, all truly
displaced. The first try gave each a terrain biome, and near the house the
ground came out flat and smooth: orange sand where the look-dev has red earth
with grit. Four things were behind that, besides the small shadows of the
next section:

- **A terrain node blends three ground layers.** `TerrainLod` keeps each
  node's three heaviest textured layers and folds the rest into the vertex
  colour as flat colour. With plain, stony plain, earth, dust and path meeting
  in the yard, two fifths of the ground in front of the house were flat colour.
  So the yard now has two soils and the plain makes three: `game_ground.py`
  composes earth and stony ground into one seamless 6 m tile (`yard_soil`,
  4096 px, the mix the look-dev's material makes), the paths are painted with
  dust at half strength, and the showcase's stony plain is left out of this
  scene.
- **The software rasteriser blurred the ground.** The terrain shader samples
  its layers with explicit gradients (`textureGrad`), and lavapipe filters
  those without anisotropy: at the 8 degrees from which the hero camera sees
  the yard, a texture was read up to three mip levels coarser than a graphics
  card reads it. Up to stage 3 the frames on this page showed the yard
  smoother than a graphics card would have. `veSampleGrad` now filters along
  the longer gradient itself on a software rasteriser
  (`RendererSettings::softwareAnisotropy`, up to 8 taps): on bare ground from
  the hero camera that gave 1.5 to 1.75 times the fine detail at the same
  mean colour. Graphics cards were never affected.
- **Too much dust.** The look-dev's dust has holes in it: over the swept
  apron it covers three tenths of the ground on average and nowhere more than
  two thirds. The port painted it at 0.8, which buried the earth and its
  stones under the paler, smoother scan. The apron's stamps are now 0.35 and
  the two at the sides 0.3 (`DUST` in `game_scene.py`).
- **Relief is not shade.** The look-dev's grain is real displacement, and
  what the eye reads of it is the shadow every grain casts. The terrain has
  parallax occlusion, and since stage 4 its range follows the lens (18 m at a
  field of view of 60 degrees or wider, 51 m at the hero camera's 23). But
  parallax moves the texture, it does not shade it: reaching the yard it
  changed 5 to 9 % of the bare ground's pixels by more than 8 levels and left
  the fine detail where it was.

## Small shadows

Most of the grain of the look-dev's yard is shadow: every tuft, stone and
grain of the displaced ground casts one, and the shadow maps draw none of
them. The cascades skip casters under two shadow texels, and their bias
leaves a lit gap where a thing meets the ground. Two engine features added
for this port stand in without ray tracing:

- **Contact shadows** (`vfx::ContactShadowsPass`, on in every sandbox scene).
  Each sunlit pixel is marched 0.35 m towards the sun through the depth
  buffer, and where something is in the way the sun's share of the light is
  taken out of the pixel. Tufts, stones, the steps and the drums now stand in
  their own shade. `thickness`, how deep a thing in the depth buffer is taken
  to be, decides the look: at 0.06 m a tuft had next to no shade at its foot,
  at 0.25 m it cast a solid lump. The default is 0.12 m.
- **Ground that shades its own pits** (`TerrainMaterial::microShadow`, 0.6 on
  the yard's soil: `SOIL_MICRO_SHADOW`). A layer's occlusion map then dims the
  sun as well as the ambient light, the more the lower the sun stands, at no
  further texture lookup. A scan's occlusion map as it comes will not do: the
  stony scan's has a dark base level (its median is 0.48) and stained whole
  patches of the yard. `game_ground.py` therefore divides every texel of both
  soils' occlusion by the brightest value within 4 cm of it, which leaves
  open ground white and only the pits dark.

Measured on the hero frame in display values (0 to 255), on bare yard:

| | Look-dev | Stage 3 | Stage 4 |
|---|---|---|---|
| Fine grain (spread of the difference from a 5 px blur), bottom right of the frame | 22.5 | 12.8 | 16.6 |
| The same, bottom centre | 25.6 | 14.8 | 18.0 |
| Brightness along the bottom strip, 5th to 95th percentile | 43 to 158 | 73 to 142 | 52 to 152 |

The yard went from 57 % of the look-dev's fine grain to 72 %. What still
separates them is under [Not there yet](#not-there-yet).

## Bounce and occlusion

Up to stage 3 everything standing on the yard glowed orange towards its foot:
the grey drums, the bucket, the stones. Three things were behind it, two in
the engine and one in the bake.

- **The screen-space bounce knew no albedo.** `vfx::ScreenSpaceGIPass` adds
  the light that sunlit ground throws onto what stands on it, and the thin
  G-buffer holds no albedo to light that surface by. The pass took every
  surface for one 60 % bright, in the pixel's own hue. The drums' steel
  reflects 6 to 13 %, so they took five to nine times too much of the red
  earth's light. The pass now reads the albedo off the pixel: its lit colour
  over what a white surface in its place would show (`veLitReflectance`).
- **The occlusion maps counted the ground.** `game_export.py` baked ambient
  occlusion with a ground plane under the house, so every wall and prop was
  dark towards its foot (the props' sides below 0.3 m: 0.39 on average). The
  engine's ambient light treats what lies below the horizon as a source of
  light, the sunlit ground's bounce, and darkens what stands on the ground
  with the screen-space occlusion: the map did that a second time. The parts
  were baked again with the ground hidden (those sides: 0.66; above 0.9 m
  nothing changed).
- **Occlusion shut the ground's bounce out.** The ambient light gave a
  surface none of the sunlit ground's bounce once its occlusion fell below
  0.7, and a third of it at 0.8: a guard for interiors. A ribbed drum beside
  another has 0.7 to 0.9 over most of its side. The guard now applies only
  where something is overhead (`veOpenAbove` reads the top-down depth map of
  the sky visibility).

Until the first of these was fixed it hid the other two: the bounce it
overdid stood in for the light they took away.

Mean colours of the two grey drums and the bucket in the hero frame (display
values):

| | Look-dev | Stage 3 | Stage 4 |
|---|---|---|---|
| Left drum, sunlit side | 154, 136, 109 | 138, 112, 88 | 130, 109, 89 |
| Left drum, shaded side | 59, 39, 22 | 71, 44, 29 | 55, 35, 26 |
| Right drum, sunlit side | 151, 133, 108 | 132, 104, 81 | 119, 101, 83 |
| Right drum, shaded side | 52, 37, 24 | 68, 53, 41 | 36, 24, 17 |
| Bucket | 37, 22, 14 | 90, 40, 18 | 52, 21, 10 |
| Red over blue, sunlit sides | 1.41, 1.40 | 1.57, 1.63 | 1.46, 1.43 |

The hue is the look-dev's now. The drums are darker than its drums, a fifth
on the sunlit sides: see [Not there yet](#not-there-yet).

## The light

The first frame was flat: the shade under the veranda was three to six times
brighter than in the look-dev while the sunlit side was half as bright. The
cause is the balance of the engine's default lights, not the assets: the sun
light has intensity 3.2 (`DayNightCycle::sunIntensity`) while the sky and the
ground's bounce are scaled by `AtmospherePass::sunIlluminance` (9), and the
bounce had a further factor of pi. That is a soft, airy look and every existing
scene is tuned to it, so the defaults stay.

This scene sets the balance a sunlit yard has, through three settings
(`LOOK` and `DAY` in `game_scene.py`):

| Setting | Value | Meaning |
|---|---|---|
| `DayNightCycle.sunIntensity` | 9 | The sun light as bright as the sky's own sun |
| `SceneLook.groundBounce` | 1 | `AtmospherePass::groundBounce`: what a matte ground reflects of that sun (the default is pi) |
| `SceneLook.ambient` | 0.55 | `AtmospherePass::ambientScale`: trims the fill light from sky and ground |

With them, and with the soils' tints set against the look-dev at stage 4
(`SOIL` in `game_scene.py`), the hero frame's median colours compare like
this (display values, engine over look-dev, per channel):

| Region | Look-dev | Engine | Red, green, blue |
|---|---|---|---|
| Sunlit yard, bottom strip | 171, 116, 65 | 166, 112, 64 | 0.97, 0.97, 0.98 |
| Sunlit yard by the tank | 168, 121, 76 | 146, 103, 59 | 0.87, 0.85, 0.78 |
| Veld, left edge | 162, 123, 78 | 158, 121, 78 | 0.98, 0.98, 1.00 |
| Roof | 151, 116, 84 | 150, 114, 89 | 0.99, 0.98, 1.06 |
| Deck's front edge | 184, 160, 131 | 176, 151, 121 | 0.96, 0.94, 0.92 |
| Sunlit foot of the wall | 190, 142, 93 | 166, 116, 64 | 0.87, 0.82, 0.69 |
| Shaded wall | 67, 31, 1 | 69, 39, 15 | 1.03, 1.26, – |
| Hills | 114, 104, 100 | 134, 125, 121 | 1.18, 1.20, 1.21 |
| Sky | 111, 138, 175 | 161, 168, 176 | 1.45, 1.22, 1.01 |

The engine's tone curve is flat where these values lie: an albedo 16 %
brighter came out 4 % brighter on screen, so a tint has to move a long way
to close a small gap.

## Capturing a frame

```bash
cd build/bin
SAVANNA_SCENE=scenes/homestead_hero.json SAVANNA_POSE=-10.80,8.40,-17.04,-147.6,1.5 SAVANNA_FOV=22.9 \
VE_RAY_TRACING=0 VE_HEADLESS=1 VE_CAPTURE=hero.png VE_CAPTURE_FRAME=24 SAVANNA_HUD=0 ./savanna
```

`game_scene.py` prints the pose and field of view of each look-dev camera.
On the software rasteriser keep `VE_RAY_TRACING=0`: with ray tracing on the
sandbox crashes now and then inside the rasteriser's compiled shader code (also
in the showcase scene; the cause is not known). The frame above takes 11
minutes on four cores (20 s a rendered frame, as at stage 3: the stage 4
passes do not show in the total). Colours settle within six frames, so
`VE_UPSCALER=temporal VE_RENDER_SCALE=0.5` with a lower `VE_CAPTURE_FRAME` is
enough to judge a colour change (15 s a rendered frame); grass blades are too
thin for half size, so judge the cover at full size. Do not edit a shader
while a capture runs: the sandbox reloads changed shader sources and the
frame comes out half one version, half the other.

## Not there yet

- The yard's finest grain. The look-dev's displaced ground is speckled with
  gravel a few millimetres across, every grain with its shadow. Seen at 8
  degrees a flat texture is foreshortened seven to one and cannot show that,
  and neither the parallax steps nor the micro shadows are that fine: the
  yard has two thirds of the look-dev's fine grain. More and smaller
  scattered pebbles are the next thing to try.
- Long shadows of small things. With the sun at 28 degrees the look-dev's
  tufts lay shadows nearly twice their height across the yard. Here the
  cascades give a tuft next to none (the stage 3 frame) and a contact shadow
  reaches 0.35 m.
- The tufts are thinner and paler than the look-dev's: blades under a pixel
  wide average away where the path tracer adds them up.
- The stones are paler, smoother and rounder than the look-dev's.
- Tones: the walls are darker and more saturated than the look-dev's, the
  yard by the tank darker, the sky paler, the hills and the tree crowns
  lighter (the table under [The light](#the-light)).
- The grey drums are a fifth darker than the look-dev's on their sunlit
  sides, and the right one a third darker in its shade (the table under
  [Bounce and occlusion](#bounce-and-occlusion)). Not looked into yet; half
  of their surface is bare metal, which shows its surroundings more than
  the light on it.
- Under a roof the occlusion guard still takes the ground's bounce away, so
  the walls under the veranda and the eaves get none of it where their
  occlusion map is below 0.7, and `veLitReflectance` reads such a surface
  darker than it is, so the screen-space bounce adds little there either.
  A test of whether a roof lies between a surface and its bounce probe
  would do without the guard.
- The contact shadows are dithered: at the fringe of a tuft's shadow the
  dither shows as stipple until temporal anti-aliasing has settled.
- The stage 4 features have run on the software rasteriser only: their cost
  on a graphics card is not measured, and with ray tracing on (which this
  rasteriser cannot run) their shaders have been compiled but not seen.
- Only the hero camera has been compared; the other four look-dev cameras, the
  room and the glass have not.
- Foliage layers do not sway: the tufts by the house stand still while the
  veld moves.
- The assets, a `SAVANNA_AUTOTEST` check and the scene are not in
  `sandbox/assets` yet. The composed soil alone is 30 MB of JPEG.
