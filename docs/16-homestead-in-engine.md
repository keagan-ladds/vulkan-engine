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

## How the assets are made

Everything is a script in `tools/blender/homestead/`; they need `bpy` 5.x,
`numpy` and `Pillow`.

| Script | What it writes |
|---|---|
| `game_export.py --part walls\|structure\|roof\|openings\|props\|plants` | One model of the house per part: `models/homestead/<part>.gltf` with `_LOD0/1/2` and a `_COL` collision mesh, its texture atlases in `models/homestead/tex/` and a material file per atlas in `materials/homestead/` |
| `game_export.py --part hills` | The hill ridge 800 m out as one backdrop model |
| `game_trees.py` | The look-dev's thorn trees, `models/homestead/thorn_*.gltf`: the two of the yard and three small ones for the plain, each with three levels and a collider round the trunk; bark and nest photos and the leaf atlas in `textures/homestead/` |
| `game_cover.py` | The look-dev's ground cover: its scanned grass tufts, weeds, twigs, rocks and pebbles as models with three levels (`models/homestead/<set>.gltf`, a scan per variant), a tuft each for the plain's grass layers (`veld_tuft_*.gltf`), their textures, and `models/homestead/cover.json`: where the look-dev scattered them near the house |
| `game_ground.py` | The yard's ground as terrain maps in `textures/homestead/`: `yard_dust` (a CC0 Poly Haven scan as it comes) and `yard_soil` (composed from two scans, see [The ground](#the-ground)) |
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
joined game mesh against the rest of the house. See-through materials (glass,
cloth, paper) go into a separate `<part>_alpha` atlas saved as PNG.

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
ground came out flat and smooth. Three things were behind that:

- **A terrain node blends three ground layers.** `TerrainLod` keeps each
  node's three heaviest textured layers and folds the rest into the vertex
  colour as flat colour. With plain, stony plain, earth, dust and path meeting
  in the yard, two fifths of the ground in front of the house were flat colour.
  So the yard now has two soils and the plain makes three: `game_ground.py`
  composes earth and stony ground into one seamless 6 m tile (`yard_soil`,
  4096 px, the mix the look-dev's material makes), the paths are painted with
  dust at half strength, and the showcase's stony plain is left out of this
  scene.
- **The software rasteriser blurs the ground more than a graphics card
  does.** The terrain shader samples its layers with explicit gradients
  (`textureGrad`), and lavapipe filters those without anisotropy: on bare
  ground at the hero camera's angle the fine detail measured a third lower
  than the same lookup with implicit gradients. Meshes are not affected (the
  standard material samples implicitly). The frames on this page therefore
  show the yard smoother than a graphics card will.
- **Relief.** The look-dev's grain is mostly real displacement, with every
  grain and pebble casting a shadow. The terrain has parallax occlusion within
  18 m of the camera, but parallax moves the texture, it does not shade it:
  switching it off, or extending it to the hero camera's zoomed view, left the
  frame's fine detail the same to two decimals. What is missing is the small
  shadows (see [Not there yet](#not-there-yet)).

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

With them the sunlit roof, the deck and the veld of the hero frame are within
6 % of the look-dev's, the sunlit yard within 7 % in front of the steps and
15 to 20 % darker by the tank, and the shaded wall within 40 %.

## Capturing a frame

```bash
cd build/bin
SAVANNA_SCENE=scenes/homestead_hero.json SAVANNA_POSE=-10.80,8.40,-17.04,-147.6,1.5 SAVANNA_FOV=22.9 \
VE_RAY_TRACING=0 VE_HEADLESS=1 VE_CAPTURE=hero.png VE_CAPTURE_FRAME=24 SAVANNA_HUD=0 ./savanna
```

`game_scene.py` prints the pose and field of view of each look-dev camera.
On the software rasteriser keep `VE_RAY_TRACING=0`: with ray tracing on the
sandbox crashes now and then inside the rasteriser's compiled shader code (also
in the showcase scene; the cause is not known). Colours settle within six
frames, so `VE_UPSCALER=temporal VE_RENDER_SCALE=0.5 VE_CAPTURE_FRAME=6` is
enough to judge a colour change in a third of the time; grass blades are too
thin for half size, so judge the cover at full size (24 minutes a frame on four
cores).

## Not there yet

- Small shadows. Pebbles, tufts and the deck's piers do not ground themselves:
  the shadow maps skip casters under two texels and there are no contact
  shadows without ray tracing. The look-dev's yard gets most of its grain from
  them.
- The tufts are thinner than the look-dev's: blades under a pixel wide average
  away where the path tracer adds them up.
- Tones: the walls are darker and more saturated than the look-dev's, the sky
  paler, the hills and the tree crowns lighter.
- Only the hero camera has been compared; the other four look-dev cameras, the
  room and the glass have not.
- Foliage layers do not sway: the tufts by the house stand still while the
  veld moves.
- The assets, a `SAVANNA_AUTOTEST` check and the scene are not in
  `sandbox/assets` yet. The composed soil alone is 30 MB of JPEG.
