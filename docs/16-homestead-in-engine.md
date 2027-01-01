# The homestead in the engine

**In progress.** The look-dev homestead ([15-homestead-lookdev.md](15-homestead-lookdev.md))
is being turned into game assets and a sandbox scene, with the Blender frame as
the target. This page records how far it is, how the assets are made and what
is still missing. The baked models, textures and scene are in `sandbox/assets`
as of stage 5 (188 MB; the glass of the two see-through atlases as of stage
7, the tuft models and their materials as of stage 8, the scene as of stage
9), so the scene runs from a checkout; the scripts below write them again.
Later stages will change some of them (the texture sizes are not budgeted
yet).

```bash
cd build/bin
./veplayer ../../sandbox --scene scenes/homestead_hero.json                                   # starts at the hero camera
VE_HEADLESS=1 VE_BENCH=120,30 ./veplayer ../../sandbox --scene scenes/homestead_hero.json     # [bench] lines: CPU and GPU ms, per pass
```

On a first start the game uses the textures as they are, uncompressed (about
2.3 GB of them with their mip levels), and cooks the 93 the scene uses in the
background for the next start (0.58 GB cooked). Measure frame times and
memory from the second start on. Every frame on this
page comes from a software rasteriser without ray tracing; on a graphics card
ray tracing is on where the card has it, and `VE_RAY_TRACING=0` gives the
picture shown here.

Each pair below is the look-dev frame (path traced in Blender) above the
sandbox's frame from the same camera. The sandbox frames are rendered by the
software rasteriser (lavapipe) with ray tracing off.

| Stage | Frame |
|---|---|
| **1** First pass: the baked house parts in the showcase's world | ![](screenshots/homestead_engine/01_first_pass.jpg) |
| **2** Light and ground: sun against shade as outdoors, the yard's soils | ![](screenshots/homestead_engine/02_light_and_ground.jpg) |
| **3** Ground cover, veld and trees: the look-dev's own tufts, weeds, stones and thorn trees where it has them, its soil as one terrain layer, the parts baked again facing outwards | ![](screenshots/homestead_engine/03_cover_and_veld.jpg) |
| **4** Small shadows without ray tracing: contact shadows from the sun, ground that shades its own pits, the dust thinned to the look-dev's cover, the ground filtered at a low angle as a graphics card filters it. The ground's bounce lights each thing by its own colour (the drums no longer glow orange) | ![](screenshots/homestead_engine/04_small_shadows.jpg) |
| **5** The look-dev's colours and sky: its grade and display transform as one table the engine reads in place of its tone curve, occlusion that leaves sunlight alone, a blue sky with the haze low on the horizon, the sun's colour and the ground's bounce set from the look-dev's light | ![](screenshots/homestead_engine/05_colour_and_sky.jpg) |
| **6** Light under roofs: the sky's light no longer leaks onto the wall under the veranda, and the sunlit ground's bounce reaches that wall by where the sun falls, not by its occlusion map. The shade there is the look-dev's deep orange, no longer grey-blue | ![](screenshots/homestead_engine/06_light_under_roofs.jpg) |
| **7** Glass and shaded sides: a window pane mirrors the sky and the yard in front of it however clear it is, where it used to blend over the room like thin paint and lose its reflection with its opacity. The ground's bounce asks about the sun over the ground, so a wall above its own building's shadow no longer gets the bounce of sunlit ground | ![](screenshots/homestead_engine/07_glass_and_shaded_sides.jpg) |
| **8** Grass with body: the tufts by the house keep every blade of their scans, carry the shade of their own inside and no longer take the red soil's bounce as white surfaces would. The veld's tufts stand as tall as the look-dev's in its straw colours, over ground the colour of its litter; they cast shadows to 50 m and the field shades itself beyond | ![](screenshots/homestead_engine/08_grass_with_body.jpg) |
| **9** Deep shade under the deck: the space under the deck is dark, where the fill light took it for the veranda's floor and the screen-space bounce lit it with the glow of the deck's own sunlit edge. That bounce now reaches only what lies in front of a surface, and its rays pass behind railings and posts, so the wall under the veranda keeps the fill light the balusters took | ![](screenshots/homestead_engine/09_deep_shade.jpg) |

## How the assets are made

Everything is a script in `tools/blender/homestead/`; they need `bpy` 5.x,
`numpy` and `Pillow`.

| Script | What it writes |
|---|---|
| `game_export.py --part walls\|structure\|roof\|openings\|props\|plants` | One model of the house per part: `models/homestead/<part>.gltf` with `_LOD0/1/2` and a `_COL` collision mesh, its texture atlases in `models/homestead/tex/` and a material file per atlas in `materials/homestead/` |
| `game_export.py --part hills` | The hill ridge 800 m out as one backdrop model. Its near edge, 450 m out, is cut where some slopes are already high: `hills_skirt.py` drops a skirt from there to under the plain (it also runs alone on an exported file) |
| `game_trees.py` | The look-dev's thorn trees, `models/homestead/thorn_*.gltf`: the two of the yard and three small ones for the plain, each with three levels and a collider round the trunk; bark and nest photos and the leaf atlas in `textures/homestead/` |
| `game_cover.py` | The look-dev's ground cover: its scanned grass tufts, weeds, twigs, rocks and pebbles as models with three levels (`models/homestead/<set>.gltf`, a scan per variant), a tuft each for the plain's grass layers (`veld_tuft_*.gltf`), their textures, and `models/homestead/cover.json`: where the look-dev scattered them near the house. `--only tufts` (or another set) writes that set alone, in a minute |
| `game_ground.py` | The yard's ground as terrain maps in `textures/homestead/`: `yard_dust` (a CC0 Poly Haven scan) and `yard_soil` (composed from two scans, see [The ground](#the-ground)), both with an occlusion map that is dark only in the ground's own pits (see [Small shadows](#small-shadows)) |
| `fence_wood.py --export` | `models/homestead/fence_wood.gltf`: a post-and-rail yard fence made to follow a spline (see [The yard fence](#the-yard-fence)), four variants of one bay with three levels each, its 1024 px atlas and materials. `--render` renders a curved run of bays in Blender. A minute |
| `game_view.py` | `textures/homestead/view_lookdev.png`: the look-dev's grade, white balance and display transform as a view LUT (see [Colour and sky](#colour-and-sky)) |
| `game_scene.py` | `scenes/homestead_hero.json`, and the `SAVANNA_POSE` / `SAVANNA_FOV` of every look-dev camera |
| `game_compare.py FRAME.png` | Nothing: it prints how a sandbox frame of the hero view compares with the look-dev's frame as light, region by region (see [Colour and sky](#colour-and-sky)). Needs no Blender |

All take `--assets DIR` to write into another assets folder than
`sandbox/assets`. `game_scene.py` comes last: it reads what the others report
(`trees.json`, `cover.json`, `ground.json`).

To write everything again: Python 3.13 with `bpy` 5.3, `numpy` and `Pillow`,
and the look-dev's Poly Haven scans (`python3 fetch_assets.py --alternates`,
3.6 GB into a git-ignored cache; `game_trees.py` and `game_ground.py` fetch a
few more themselves). Then `game_export.py` once for each part, `game_trees.py`,
`game_cover.py`, `game_ground.py`, `game_view.py` and `game_scene.py`. On four
CPU cores the parts took 18 minutes (walls), 18 (structure), 31 (roof), 5
(openings), 10 (props), 2 (plants) and 15 (hills); the other scripts were not
timed. The whole chain has not been run from an empty folder in one go: the
assets were built script by script. `game_scene.py` and `game_view.py` write
the committed scene and view table again byte for byte.

**Baking** (`game_export.py`). The look-dev materials are procedural and have
no UV maps. A part's objects each get a UV map (Smart UV Project, without "correct aspect": that
squashes a wall 15 to 1 because its mask image is that much wider than high),
with texels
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
cloth, paper) go into a separate `<part>_alpha` atlas saved as PNG. Glass
gets a material with `"glass": true` and an alpha that says how dirty the
pane is, 0 where it is clean (`GLASS_OPACITY`): the engine adds the
reflection itself (see [Glass and shaded sides](#glass-and-shaded-sides)).
`--occlusion-only` bakes just the occlusion again, on the part's exported
model, and writes it into the maps that are there: three minutes a part
instead of the whole bake.

**The walls' relief.** The look-dev's outer walls are truly displaced: where
the render has fallen off, the brick lies 20 mm back and its joints 32 mm. The
game's wall is flat, so after the bake the same displacement is baked as a
height map on the exported model (`walls_ext_height.jpg`, `RELIEF` in the
script), and `homestead_walls_ext.material` turns on parallax occlusion with it
(`parallaxDepth` 0.04, self-shadow 1): the render gets an edge that hides and
shades the brick behind it. Only that material has it, the engine fades it out
with distance ([03-conventions.md](03-conventions.md)), and sound render is
white in the map and costs one lookup. The silhouette stays flat, and the
plinth's stones keep their modelled shape. `--height-only` bakes just this map
again (four minutes).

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
`--set FIELD=VALUE` tries a value of the scene's look or day cycle
(`Terrain.FIELD`, `Weather.FIELD` for those objects) without editing the
script.

## The yard fence

`models/homestead/fence_wood.gltf` is a farm fence for the engine's spline
tool: a round gum post with three rough-sawn boards nailed to one face,
reaching to where the next post stands. A `SplineInstancer` stands one bay
every `spacing` metres along its spline, so a run of bays is a fence whose
boards butt-join on every post. Its four variants (picked at random per bay)
are a sound bay, one whose bottom board has split off its far nail and lies
on the ground, one with a gum-pole rail wired on in place of the middle board,
and one with a new, pale top board and a leaning post.

```json
"type": "SplineInstancer",
"fields": {"mesh": "models/homestead/fence_wood.gltf", "spacing": 2.5, "fitEnds": false,
           "collision": true, "randomYaw": 1.5}
```

- `spacing` must be 2.5 (`fence_wood.SPACING`): the boards are that long.
  `fitEnds` stretches the spacing to land a post on the last point and opens
  gaps at the joints as wide as the stretch; leave it off and the last bay's
  boards reach past the end of an open spline instead (on a closed spline
  neither shows).
- The boards are on the left of the direction of travel (the item's -Z):
  draw the spline clockwise seen from above to have them on the outside of a
  paddock.
- Posts stand upright and the boards run level from each post, so on a slope
  a board's far end meets the next post a little high or low. `tiltWithGround`
  tilts each bay with the slope instead (the posts lean with it).
- On a curve each bay points along the path at its own post, so its boards
  miss the next post by the chord's angle: about 7 cm on a 45 m radius.
  Tighter bends want more points.
- A bay is 3,600 triangles at LOD0 (900 and 220 below).

The look-dev's curved run of twelve bays (top), and a run in front of the
house in the sandbox (a scene made for the test, not committed):

![Wooden fence, look-dev and engine](screenshots/homestead_engine/fence_wood.jpg)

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
and the piers, in the drip trenches. A tuft's three levels are the scan with
every blade (714 to 6 422 triangles; up to stage 7 the three low mounds were
thinned to 2 600), the scan thinned to under half its blades and those
widened, and two crossed cards with its picture, rendered here from two sides
into a 4 x 4 atlas.

**The veld** beyond those 22 m is the showcase's three grass layers, each
growing one scanned tuft (`GrassLayer::mesh`) half a metre apart, in patches
as the look-dev's field has them, at 1.9 to 3.3 times the scan's size (the
look-dev's range; 1.4 to 3 until stage 8). Grass layers sway, thin out with
distance and have no instance limit; as a foliage layer the field ran over
the layer's instance capacity. A field tuft's first level has at most 2 600
triangles (`FIELD_TUFT_BUDGET`): the low mound that the yard draws with 4 626
has 2 518 here. The layers cast shadows to 50 m and shade themselves beyond
(see [Grass with body](#grass-with-body)).

What the path tracer gave these plants for free is carried by the assets:

| What | Where it is |
|---|---|
| A tuft's blades shade each other towards its foot | Vertex colours of the tuft models, and the cards' pictures (`TUFT_FOOT_SHADE`) |
| Inside a tuft little of the sky's light and of the ground's bounce arrives | The alpha of the same vertex colours, from 64 rays a vertex against the tuft's own blades; the tuft materials read it as occlusion (`"vertexOcclusion"`, stage 8). The cards carry their tuft's values from foot to top. Grass layers do not read it: the veld has `GrassLayer::selfShade` |
| Blades are lit by each other and by the sunlit ground under them: half again as bright as the scan under the sun alone | The plant materials' base colour (`PLANT_GAIN`, measured on the hero frame) |
| A stone stands in its own shade where it meets the ground | Vertex colours of the stones (`STONE_BASE_SHADE`) |
| Blades and leaflets thinner than a texel still add up to a tuft or a crown | The `alphaCutoff` texture setting on the cut-out atlases (coverage-preserving mips) |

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
  4096 px, the mix the look-dev's material makes), the paths are painted
  thinly with dust (`PATH_STRENGTH`, 0.3), and the showcase's stony plain is
  left out of this scene.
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
  stones under the paler, smoother scan. The apron's stamps came down to 0.35
  at stage 4 and to 0.2 at stage 5 (`DUST` in `game_scene.py`): the smooth
  dust has no pits to shade it, so here it is brighter against the stony
  earth than in the look-dev, and at the look-dev's cover the apron stood
  out from the yard beside it.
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

| | Look-dev | Stage 3 | Stage 4 | Stage 5 |
|---|---|---|---|---|
| Fine grain (spread of the difference from a 5 px blur), bottom right of the frame | 22.5 | 12.8 | 16.6 | 18.0 |
| The same, bottom centre | 25.6 | 14.8 | 18.0 | 19.3 |
| Brightness along the bottom strip, 5th to 95th percentile | 43 to 158 | 73 to 142 | 52 to 152 | not measured |

The yard went from 57 % of the look-dev's fine grain to 72 % at stage 4, and
to 78 % at stage 5, which thinned the dust over the stones and shows the
frame through the look-dev's display transform. What still separates them
is under [Not there yet](#not-there-yet).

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

Stage 5 gave the ground's bounce the colour of this yard's red earth
(`SceneLook.groundAlbedo`, see [The light](#the-light)) and took the
occlusion off the sunlight (see [Colour and sky](#colour-and-sky)). The same
things measured again on three frames, with other boxes than above, so
compare within this table:

| | Look-dev | Stage 4 | Stage 5 |
|---|---|---|---|
| Left drum, sunlit side | 152, 137, 112 | 129, 112, 93 | 139, 118, 90 |
| Left drum, shaded side | 49, 30, 16 | 44, 30, 24 | 54, 33, 17 |
| Right drum, sunlit side | 144, 131, 107 | 113, 99, 82 | 120, 103, 78 |
| Right drum, shaded side | 63, 53, 39 | 53, 44, 36 | 65, 53, 38 |
| Bucket, its dark side | 37, 24, 17 | 56, 27, 14 | 68, 33, 5 |
| Red over blue, sunlit sides | 1.35, 1.34 | 1.38, 1.38 | 1.55, 1.53 |

The drums' shaded sides are the look-dev's to within a few levels. Their
sunlit sides have come up (9 and 17 % under the look-dev's in red, from 15
and 22 %) and turned yellower than its drums. The bucket went the wrong
way: its dark side has nearly twice the look-dev's red and a third of its
blue.

## Colour and sky

At stage 4 the frame was still a darker, greyer picture than the look-dev's:
sunlit walls and posts a stop or more under it, the sky pale, the horizon
white. Four things were behind that, one of them a fault in the engine.

- **Occlusion darkened sunlight.** `vfx::ScreenSpaceGIPass` multiplied the
  whole lit pixel by its occlusion, the sun's light included. Whatever stood
  behind a railing, beside a post or under an eave was dimmed as if it were
  in shade: the sunlit wall behind the veranda's railing showed 46 % of the
  look-dev's light, the posts 38 %. Occlusion now counts against a pixel's
  fill light only (the sky, the ground's bounce, probes); the pass works out
  that share from the lighting itself (`veLitReflectance`). On its own this
  brought the sunlit wall from 1.13 stops under the look-dev's to 0.52 under,
  a post from 1.40 to 0.29, the deck's floor from 0.76 to 0.51. It is a
  change to every scene: sunlit and lamp-lit surfaces in corners and behind
  clutter are brighter, shade is as it was (see the CHANGELOG).
- **Two display transforms.** The look-dev is shown through Blender's AgX
  with the look "Medium High Contrast", a white balance of 5600 K and a
  grade in the compositor (saturation 1.1, a warm lift in the shadows, a
  warm gain). The engine has an AgX of its own, a short fit with a contrast
  setting in place of the look: it shows mid grey 10 levels brighter than
  Blender's and dark saturated colours paler, and no setting of its grade
  closes that. The engine can now read a display transform from a table
  (`Tonemapper::ViewLut`, "The same colours as Blender" in
  [03-conventions.md](03-conventions.md)), and `game_view.py` writes the
  look-dev's whole chain into one: grade, white balance, AgX and its look
  (`view_lookdev.png`, 48 texels an axis). The scene's own grade is neutral.
  A colour now shows here as it shows in the look-dev's render, and what
  still differs between the two frames is light or material, not display.
- **A milky sky.** The sky model adds a term for light scattered more than
  once (`AtmospherePass::multipleScattering`), a rough and even one that
  about doubles the low sky this view sees. The fog thinned out slowly with
  height and veiled the sky above the hills. And the weather's clouds
  covered more of the sky than the look-dev's few cumulus. The scene now has
  `multipleScattering` 0, a thin fog that lies low and seven tenths of the
  weather's cloud cover (`Weather::coverageScale`, new). A `Weather` writes
  the atmosphere's cloud coverage, cloud density and haze every frame, so
  setting those on the pass, or `SceneLook.haze`, does nothing in a scene
  that has one.
- **The light's colours.** The sky model's sun is the sun through clean air;
  the look-dev's is yellower (0.54 of its red in blue, against 0.67). And
  the ground's bounce had the atmosphere pass's default ground, a dry yellow
  grey, in a yard of red earth. Both are settings now
  (`AtmospherePass::sunTint`, new, and `groundAlbedo`). With the sun's own
  colour right, the soils' tints lost the cast that had stood in for it:
  the yard's went from (1.82, 1.27, 0.59) to (1.9, 1.75, 1.0).

**Measuring a frame as light.** With both frames shown through one table,
undoing the table gives the scene-linear colour at its input for every pixel
of either frame: light times material, after exposure. `game_compare.py` does
that and prints the ratio for 27 regions of the hero frame (26 until stage 7
added a window pane), with a map of the difference over the whole frame if
asked. A ratio of display values is
no such thing, because the curve is flat in the highlights and steep in the
shadows: at stage 4 an albedo 16 % brighter came out 4 % brighter on screen,
and tints were moved a long way to close small gaps. Undoing the table on
the look-dev's own frame and showing it again returns the frame to within a
quarter of a level on average (7 levels at the 99th percentile; the worst
pixels are JPEG colours outside what the table can show).

## The light

The first frame was flat: the shade under the veranda was three to six times
brighter than in the look-dev while the sunlit side was half as bright. The
cause is the balance of the engine's default lights, not the assets: the sun
light has intensity 3.2 (`DayNightCycle::sunIntensity`) while the sky and the
ground's bounce are scaled by `AtmospherePass::sunIlluminance` (9), and the
bounce had a further factor of pi. That is a soft, airy look and every existing
scene is tuned to it, so the defaults stay.

This scene sets the light of a sunlit yard, and since stage 5 that of the
look-dev's own sun and sky (`LOOK`, `DAY` and `WEATHER` in `game_scene.py`):

| Setting | Value | Meaning |
|---|---|---|
| `DayNightCycle.sunIntensity` | 9 | The sun light as bright as the sky's own sun |
| `SceneLook.sunTint` | 1, 1, 0.8 | `AtmospherePass::sunTint`: the sun as yellow as the look-dev's |
| `SceneLook.exposureEV` | 0.7 | At 0.8 a white card facing the sun reads what the look-dev's does: 4.5 in red, scene-linear. The tonemapper wants a tenth less, see [The tonemapper](#the-tonemapper) |
| `SceneLook.tonemapper` | 8 | Gran Turismo 7, with `saturation` 1.05 and `temperature` -3. Until then `viewLut` was `view_lookdev.png`, the look-dev's own grade and display transform, and every comparison below was made with it |
| `SceneLook.multipleScattering` | 0 | A deep blue sky above a pale horizon |
| `SceneLook.fogDensity`, `fogHeightFalloff` | 0.0011, 0.03 | A thin fog that lies low: it hazes the hills and the horizon and leaves the sky above them clear |
| `Weather.coverageScale` | 0.7 | Fewer clouds than the weather presets have |
| `SceneLook.ambient` | 0.75 | `AtmospherePass::ambientScale`: trims the fill light from sky and ground. It was 0.55 while the sky still had its multiple scattering |
| `SceneLook.groundAlbedo` | 0.18, 0.09, 0.045 | `AtmospherePass::groundAlbedo`, the colour of the ground's bounce: what the look-dev's sunlit yard sends back of a white card's light. With the default (0.3, 0.25, 0.18) the shade got less red and nearly twice the blue from below |
| `SceneLook.groundBounce` | 1.7 | `AtmospherePass::groundBounce`: 1 is what a matte ground of that colour reflects of the sun, the default is pi |
| `SceneLook.giIntensity` | 2 | `ScreenSpaceGIPass::intensity`: the bounce of sunlit surfaces in view onto what stands by them (the showcase has 1.2) |

With them, and with the tints of the soils, the plain and the veld set again
on this measure, the hero frame compares with the look-dev's like this. The
figures are scene-linear light, frame over look-dev: per channel, and as
stops of luminance (a stop is a factor of two). The stage 4 frame is measured
in the same boxes, with its own tone curve undone.

| Region | Stage 4, stops | Stage 5: red, green, blue | Stage 5, stops |
|---|---|---|---|
| Sunlit yard, bottom strip | -0.38 | 1.09, 1.06, 0.96 | +0.09 |
| Sunlit yard, left | -0.42 | 0.91, 1.02, 1.06 | -0.03 |
| Sunlit yard, right, by the tank | -0.79 | 0.74, 0.79, 0.81 | -0.37 |
| Yard in the tree's shade | -0.20 | 1.10, 1.18, 1.16 | +0.20 |
| Veld, near | -0.43 | 0.97, 0.93, 0.91 | -0.09 |
| Veld, middle distance | -0.13 | 1.10, 1.03, 0.90 | +0.07 |
| Sunlit wall | -1.13 | 0.84, 0.83, 0.81 | -0.27 |
| Sunlit wall, right | -0.80 | 0.81, 0.81, 0.81 | -0.30 |
| Wall in the veranda's shade, top | +0.21 | 1.12, 1.50, 3.49 | +0.41 |
| Wall in the veranda's shade, low | -0.49 | 0.80, 0.81, 1.28 | -0.30 |
| Wall in the veranda's shade, left | -0.21 | 0.89, 1.02, 1.76 | -0.05 |
| Sunlit post | -1.40 | 0.95, 0.91, 0.87 | -0.12 |
| Deck floor | -0.76 | 0.95, 0.93, 0.87 | -0.10 |
| Deck's front edge | -0.49 | 1.03, 0.96, 0.89 | -0.03 |
| Roof | -0.33 | 0.92, 0.87, 0.83 | -0.18 |
| Gable in the eaves' shade | +0.44 | 1.36, 1.75, 1.70 | +0.69 |
| Dish | -0.24 | 1.01, 1.00, 1.03 | +0.01 |
| Tank | +0.33 | 1.69, 1.40, 1.41 | +0.54 |
| Sky, upper right | +0.62 | 1.27, 1.14, 0.81 | +0.17 |
| Sky, low left | +0.10 | 0.94, 1.06, 1.15 | +0.04 |
| Sky on the horizon | +1.20 | 1.56, 1.62, 1.43 | +0.67 |
| Hills | +0.08 | 0.99, 0.96, 0.83 | -0.05 |
| Near tree's crown | -0.20 | 1.06, 0.91, 0.94 | -0.09 |
| Far tree's crown | +0.82 | 1.62, 1.68, 2.57 | +0.76 |
| Papaya | -0.28 | 1.04, 1.01, 1.28 | +0.04 |
| Blue drum | -0.34 | 1.31, 0.92, 0.81 | -0.04 |

Three of the 26 regions were within 0.15 stops of the look-dev at stage 4;
fourteen are now. What is left over is under [Not there yet](#not-there-yet).

## Light under roofs

Stage 5 left the shade under the veranda grey-blue where the look-dev's is a
deep orange: 3.5 times its blue at the top of the wall. Two things in the
engine's ambient light were behind it.

- **Sky light leaked under the roof.** `veSkyVisibility` asks the top-down
  depth map whether eight points on a cone above a surface see the sky. Close
  under a roof those points lie above the roof and said yes, so a wall under
  a veranda kept four fifths of the sky's light however far the roof reached.
  A wall with cover straight above it now keeps its points level and gets a
  second estimate: where the roof ends along the wall's normal, how high its
  edge is there, and from the two how much sky shows between the edge and
  the horizon. In the self-test a wall under a roof that reaches 3.3 m to
  every side kept 83 % of its sky light before and keeps 41 % now (20 % is
  the least the setting leaves).
- **The ground's bounce went by the occlusion map.** Under a roof a surface
  lost the sunlit ground's bounce where its occlusion map fell below 0.7 (the
  guard that stage 4 kept for interiors). The front wall's map under the
  veranda is 0.99 from 2.0 to 2.7 m up, but 0.86 above that, 0.65 from 3.0 m
  and 0.11 under the roof, and 0.70 below 1.5 m and 0.38 at the foot: the
  top and the foot of the wall, the beam and the rafters had little of the
  bounce or none. `veGroundBounceVisibility` now asks where the sun falls
  below the roof instead (two heights for each of its points that is under
  cover, see [01-architecture.md](01-architecture.md) §10). A closed room
  gets none of the bounce without any occlusion map, the wall under a
  veranda all of it. The self-test: a half-occluded cube under a slab gets
  99 % of the bounce of the same cube in the open (next to none before;
  three quarters since stage 7, see
  [Glass and shaded sides](#glass-and-shaded-sides)), a plain cube in a
  closed shed none.

What lights that shade in the look-dev was measured by rendering its hero
frame twice, once with the sun lamp alone and once with the world alone
(`python3 tools/blender/homestead/light_split.py <folder>`: 640 x 360, 64
samples, 8 minutes). Scene-linear red, green, blue at the look-dev's
exposure. The engine's two columns are its frame taken apart the same way,
with half-size frames from `game_scene.py --set groundBounce=0` and
`--set giIntensity=0`: the ground's bounce with the screen-space bounce, and
what is left (the sky, mostly). Red and green only: blue cannot be read back
off a frame for a colour this saturated.

| Region | Look-dev: the sun's light, bounced | Look-dev: the world's light | Engine: the bounces | Engine: the rest |
|---|---|---|---|---|
| Wall in the shade, top | 0.053, 0.013, 0.001 | 0.016, 0.009, 0.003 | 0.053, 0.010 | 0.013, 0.012 |
| Wall in the shade, low | 0.048, 0.011, 0.001 | 0.046, 0.025, 0.011 | 0.057, 0.010 | 0.017, 0.015 |
| Wall in the shade, left | 0.056, 0.014, 0.002 | 0.030, 0.018, 0.008 | 0.051, 0.010 | 0.014, 0.013 |
| Gable under the eaves | 0.010, 0.003, 0.001 | 0.007, 0.006, 0.007 | 0.015, 0.004 | 0.013, 0.012 |

The bounce is the look-dev's on the wall. What the engine lacks low on the
wall is world light, and by its colour (warm) and its soft edge up the wall
that is the look-dev's HDRI more than its sky: the HDRI was photographed
with the sun 18 degrees up, the look-dev clamps that sun and adds a lamp at
28 degrees, and what is left of the photographed sun reaches under the eave
higher up the wall than the lamp does. The engine's sky has one sun.

The hero frame against the look-dev's, as in the table under
[The light](#the-light) (frame over look-dev per channel, and stops of
luminance); the other eighteen regions moved by 0.02 stops or less:

| Region | Stage 5 | Stage 5, stops | Stage 6 | Stage 6, stops |
|---|---|---|---|---|
| Wall in the veranda's shade, top | 1.12, 1.50, 3.49 | +0.41 | 0.95, 1.07, 1.80 | +0.03 |
| Wall in the veranda's shade, low | 0.80, 0.81, 1.28 | -0.30 | 0.78, 0.75, 1.08 | -0.38 |
| Wall in the veranda's shade, left | 0.89, 1.02, 1.76 | -0.05 | 0.75, 0.79, 1.18 | -0.37 |
| Sunlit wall | 0.84, 0.83, 0.81 | -0.27 | 0.88, 0.85, 0.84 | -0.21 |
| Sunlit wall, right | 0.81, 0.81, 0.81 | -0.30 | 0.84, 0.82, 0.83 | -0.27 |
| Sunlit post | 0.95, 0.91, 0.87 | -0.12 | 0.99, 0.93, 0.89 | -0.07 |
| Deck floor | 0.95, 0.93, 0.87 | -0.10 | 1.00, 0.95, 0.88 | -0.06 |
| Gable in the eaves' shade | 1.36, 1.75, 1.70 | +0.69 | 1.74, 1.90, 1.71 | +0.88 |

The shade has the look-dev's hue now, and the top of the wall its
brightness. As a count the frame is no closer than at stage 5: fourteen of
the 26 regions are within 0.15 stops again (the top of the wall for the
left bay), and two went the wrong way. The wall's lower part and its left
bay were near the look-dev's brightness only through the blue light that
did not belong there; without it they are 0.37 stops under, for want of the
world light above. The gable is 0.19 stops further over: its occlusion map
had kept the bounce off it, and the bounce is wrong there for another
reason (see [Not there yet](#not-there-yet)).

On the software rasteriser the two changes do not show in the frame time:
the opaque pass takes 1.29 to 1.33 times as long as the shadow pass, against
1.28 to 1.29 at stage 5, and two runs of the same build differ by more.

## The room

`tools/blender/homestead/interior.py` furnishes the one room, which the look-dev
only needed as shapes behind the windows. It holds three things:

- **Scans** (`--models`): 24 Poly Haven models (CC0) in
  `models/interior/<id>/`, as they come, at 1k (2k for the big furniture). The
  glass in them becomes the engine's (`materials/interior_glass.material`,
  through a `.gltf.model` next to each): theirs is an alpha their JPEGs don't
  hold.
- **Cloth and fittings** (`--soft`, needs `bpy`): `models/interior/soft.gltf`,
  with the mattress, a blanket and a table cloth draped by Blender's cloth
  simulation, the reed mat, the lamp's wire, its bulb and two flames.
- **The old bedding and the jacket cut out of the baked props** (`--clear`): only
  their triangles go, the atlas stays. Run it again after
  `game_export.py --part props`, which bakes them back in.

`game_scene.py` puts the pieces under the house as "Interior", each a
`ModelInstance` of its own (move them in the editor, or in `PIECES`; a scene
written again takes the positions from there), with three shadowed
`PointLight`s (bulb, hurricane lantern, oil lamp) and a `ReflectionProbe` of the
room's inner faces, which is what the mirror and the brass show
([24-reflection-probes.md](24-reflection-probes.md)).
`vecook --world-only --world scenes/homestead_interior.json` keeps its cube, and
`VE_PROBE_RESOLUTION=128` sharpens the mirror. The mirror's normal map is made
exactly flat on the glass (`interior.py`, `flatten`): JPEG's one-step blocks
would cut the reflection into squares.

It writes three scenes. `homestead_hero.json` is the house in its veld.
`homestead_interior.json` is the same house for looking at the room: it starts
indoors at 17.6 h, is exposed 0.8 stops brighter, and leaves out the grass layers
and the plants, which no view from the room needs and which take most of a
frame. `--variant interior --out FILE` writes that one to try something.
`homestead_village.json` is the hero scene with the house from the village's
shared textures ([25-village-kit.md](25-village-kit.md), "The homestead").
`homestead_sunset.json` is the house against a low sun, see
[The sunset](#the-sunset).

## The tonemapper

The scenes were matched to the look-dev through its own display transform (the
view LUT `view_lookdev.png`). They are now shown by the Gran Turismo 7
tonemapper, which keeps the colour of bright light: a lamp glows warm, not
white, and sunlit plaster stays apricot where the table paled it to salmon. The
light in the scene is the same.

The grade beside it was fitted, not guessed: the same frame of the hero view,
the Dusty Heron and the room, each through both, and the exposure, contrast,
saturation, vibrance and temperature that bring one nearest to the other
(distance in OKLab). One grade serves the hero scene and the bar, a compromise
between them: the bar alone would take less contrast. The room is lit by a lamp
and gets a warmer one (`INTERIOR_SET`). What is left of the distance is mostly
the colour GT7 keeps:

| Mean distance from the table | GT7 as it is | With the grade |
|---|---|---|
| Hero view | 0.019 | 0.013 |
| Dusty Heron | 0.022 | 0.017 |
| Room | 0.012 | 0.009 |

To compare a frame with the look-dev as light (`game_compare.py`), take it in
a scene that still has the table:

```bash
python3 tools/blender/homestead/game_scene.py --lookdev-view --out build/bin/assets/scenes/lookdev_view.json
```

## The sunset

![](screenshots/homestead_engine/sunset_tonemappers.jpg)

`homestead_sunset.json` is the hero view against a setting sun, for judging
tonemappers: a sun ten times its real size on the horizon, a glow that runs
from white through yellow to blue, warm clouds, and a house in its own shade.
What it sets (`SUNSET_SET` in `game_scene.py`):

| Field | Value | |
|---|---|---|
| `DayNightCycle.timeOfDay`, `sunPathYaw` | 17.82, 143 | The sun 2.4 degrees up, its path turned to go down left of the house instead of in the west |
| `SceneLook.sunDiskSize`, `sunDiskBrightness` | 10, 4 | A big disc, dimmer than the real one (40): at full strength its bloom covers the glow |
| `SceneLook.exposureEV`, `DayNightCycle.nightExposure` | 0.8, 2.4 | A tenth of a stop over the day's, opening by more than a stop as night falls |

One run writes the same frame through several tonemappers, time stopped
between them (7 = the scene's view LUT, 2 = AgX, 0 = ACES, 8 = Gran
Turismo 7; the view LUT needs a scene that names one, else 7 shows AgX):

```bash
SAVANNA_POSE=-10.80,8.40,-17.04,-147.6,4 SAVANNA_FOV=36 SAVANNA_HUD=0 \
VE_HEADLESS=1 VE_CAPTURE=sunset.png VE_CAPTURE_FRAME=24 VE_BENCH=2,32 SAVANNA_TONEMAPPERS=2,0,8 ./veplayer ../../sandbox --scene scenes/homestead_sunset.json   # sunset_tm2.png, ...
```

What the frame shows, all four at the same exposure: ACES turns the orange
glow lemon yellow. AgX greys it to cream and lifts the shade. The look-dev's
table turns it pink. Gran Turismo 7 keeps it orange up to the sun, with the
clouds the same warm colour; its price is that the brightest part burns out
sooner, so the thin clouds across the disc, which the others show, are gone.

`SAVANNA_TIME_TO` makes a time lapse of it: the clock goes evenly from
`SAVANNA_TIME` to there over the captured frames.

```bash
SAVANNA_POSE=-10.80,8.40,-17.04,-147.6,4 SAVANNA_FOV=36 SAVANNA_HUD=0 \
SAVANNA_TIME=17.82 SAVANNA_TIME_TO=18.32 VE_FIXED_DT=0.0416667 \
VE_HEADLESS=1 VE_CAPTURE=lapse.png VE_CAPTURE_FRAME=24 VE_CAPTURE_COUNT=240 VE_BENCH=2,264 ./veplayer ../../sandbox --scene scenes/homestead_sunset.json   # lapse_0.png ... lapse_239.png
```

## Glass and shaded sides

![](screenshots/homestead_engine/07_windows.jpg)

**Glass.** The panes were dark at stage 6: the one measured (left of the
door, seen 42 degrees off its normal) had 0.49, 0.33, 0.32 of the look-dev's
light. They are a Transparent material, and the engine blended everything a
transparent surface shows by its alpha: `colour * alpha + behind * (1 -
alpha)`. That is right for paint, smoke or a decal. It is wrong for glass,
whose reflection does not fade as the glass gets clearer: a clean pane baked
at alpha 0.18 kept 18 % of its reflection of the sky and the yard.

A material can now say that it is glass (`"glass": true` in a `.material`
file, `StandardMaterial::setGlass`; [01-architecture.md](01-architecture.md)
§10, and the recipe in [03-conventions.md](03-conventions.md)). Its alpha is
then how much the body of the glass stops (dirt, a tint) and weighs only the
pane's own colour. The reflection is added whole: 4 % of what a clear pane
faces when seen straight on, rising to all of it at a grazing angle, for
both faces of the sheet, and what shows through is dimmed by that much. The
exporter writes clean glass with alpha 0 and the look-dev's dirt on top (it
wrote 0.18 for clean glass, to have something to show), and the two atlases
in the repository were converted to that, not baked again.

Two more things stood in the pane's way, in how any surface mirrors the sky:

- **A mirror under a roof was dimmed with the wall it is in.** The
  reflection took the surface's sky visibility, and the wall under the
  veranda sees little sky since stage 6. But what a pane there mirrors
  towards the camera lies out in the yard, below the roof's edge.
  `veSkyVisibility` now follows the mirrored direction to that edge and says
  whether it passes below it; a rough surface, which mirrors half the sky at
  once, still goes by the wide estimate.
- **The horizon in a mirror was a wide blur.** The mirrored sky gives way to
  ground over a band around the horizon, and the band was 0.13 wide (as the
  sine of the elevation: 7 degrees either way) for glass of roughness 0.1. A
  pane that mirrors a direction 0.7 degrees over the horizon, as this one
  does, showed half ground. The band is now twice the roughness squared:
  0.02 for that glass, and what it was at roughness 0.5. (These panes are
  dirty, 0.17 on average: 0.19 before, 0.06 now.)

The pane has 0.67, 0.66, 0.72 of the look-dev's light now, from 1.44 stops
under to 0.59 under, and its hue is the look-dev's. A clear
pane (alpha 0.1) measured against itself made opaque (the testbed's
`render.sky_light`): 6 % of its
reflection while it fades like any transparent surface, 170 % as glass (two
faces), and 93 % of that under a roof whose edge the mirrored sky passes
below.

What is still missing is the scene in the mirror. A frame taken along the
mirrored direction shows what a true mirror would: sky two to three times as
bright as the reflection's low over the horizon, the far veld, the sunlit
yard. The engine's reflection is its sky model in that direction, scaled by
the scene's ambient intensity (0.75), and one colour for all ground. Screen-
space reflections do not run on transparent surfaces, and the engine has no
reflection probes.

**Shaded sides.** Stage 6 put the gable's excess down to the ground's bounce:
it asked about the sun 1.5 m above a surface point, which for a point 4 m up
a wall is above the building's own shadow, so the wall got the full bounce
of ground that lies in shade. Asking over the ground needed the ground's
height, which the top-down depth map of the sky visibility holds but could
only be compared against. The map is now bound a second time as plain depths
(`veDirShadowDepth`, set 0 binding 17; `veTopHeight` in `ve_lighting.glsl`
gives the height of the highest surface in a column), and each of the
bounce's four places in the open is 1.5 m over the ground wherever the
ground lies below the surface point. A lowered place can sit in the shadow
that something thin lays across mid-air (a roof's edge, a branch) while the
ground under it is in the sun, so a place in shade is asked a second time,
0.8 m over the ground.

The self-test has a case for it: a cube in the open, and a wall's shadow on
the ground in front of it that ends below the cube's top. By the old rule
most of the cube's face asked above that shadow and kept the bounce (not
measured: the test is newer than the rule); now it gets none. The slab case
of stage 6 pays for it: its cube gets three quarters of the open cube's
bounce (74 and 75 % in two runs), not 99 %. The sun is 9 degrees up in that
test, and the shadows of the test's other cubes cross one of the four
lowered places; the frame's veranda (sun at 28 degrees) did not move.

In the frame the change is small, because the diagnosis was wrong for this
view: the sun rakes past the house's corner, and most of the ground in front
of the part of the gable that the camera sees is sunlit. The bounce belongs
there. What is too much on the gable is the sky's fill light (0.013, 0.012
against the look-dev's world light of 0.007, 0.006 in the table above).

| Region | Stage 6 | Stage 6, stops | Stage 7 | Stage 7, stops |
|---|---|---|---|---|
| Window pane | 0.49, 0.33, 0.32 | -1.44 | 0.67, 0.66, 0.72 | -0.59 |
| Gable in the eaves' shade | 1.74, 1.90, 1.71 | +0.88 | 1.63, 1.84, 1.68 | +0.82 |
| Tank | 1.69, 1.40, 1.41 | +0.54 | 1.63, 1.37, 1.39 | +0.51 |
| Near tree's crown | 1.05, 0.90, 0.92 | -0.11 | 0.90, 0.85, 0.90 | -0.21 |
| Sky, low left (the lean-to's eave crosses it) | 0.95, 1.06, 1.15 | +0.05 | 0.91, 1.04, 1.15 | +0.02 |

The other regions moved by 0.02 stops or less. The near tree's crown went
the wrong way: the bounce's places beyond a crown's rim used to be asked
above the crown and are asked over the ground now, where the crown's own
shadow lies, so its underside gets about an eighth less of the red light
from below. That is what a tree does, but the crown was already darker than
the look-dev's and is now outside 0.15 stops: thirteen of the 26 regions of
stage 6 are within it, one fewer. The window pane is a 27th region of
`game_compare.py` from this stage on.

## Grass with body

![](screenshots/homestead_engine/08_tufts.jpg)

At stage 7 the grass was the frame's weakest part, and for two unlike
reasons: the tufts by the house were a pale haze with the soil showing
through, and the veld past the yard read as bare orange ground.

**The tufts by the house.** The look-dev's clump left of the steps hides
most of the ground under it: 35 % of its pixels have the soil's colour (red
over green above 1.8, in scene-linear light). At stage 7 that was 73 %.
Three things were behind it:

- **Blades left out.** A model's first level was cut to 2 600 triangles,
  which kept 40 to 54 % of the blades of the three low mounds (4 626 to
  6 422 triangles a scan). The first level is the whole scan now
  (`SETS["tufts"]` in `game_cover.py`).
- **The screen-space bounce took a blade for a white surface.** The pass
  reads a pixel's albedo as its lit colour over what a white surface in its
  place would show (`veLitReflectance`). A blade lit from behind is bright
  where a white surface with its normal would be in shade, so it came out as
  white and took the whole of the red light off the sunlit soil under it:
  through a 5 degree lens the clump's mean red was 0.253 with the pass and
  0.225 without, against the look-dev's 0.213.
- **No shade inside a tuft.** Little of the sky's light and of the ground's
  bounce gets past the outer blades of a tuft, which is what makes the
  look-dev's tufts dark inside. Nothing in the engine knew: the ambient
  light is the same for every blade, and screen-space occlusion among blades
  a pixel wide is noise. `game_cover.py` now measures it for every vertex
  with 64 rays against the tuft's own blades and stores it in the vertex
  colours' alpha, and the tuft materials read alpha as occlusion
  (`"vertexOcclusion": 1`, new: `StandardMaterial::setVertexOcclusion`).
  It dims the fill light and leaves the sun to the shadow maps. A surface
  with that option also keeps the screen-space bounce and occlusion off
  itself (the thin G-buffer carries a flag for it), which settles the
  second point ([01-architecture.md](01-architecture.md) §5.1).

The hero frame, two boxes (scene-linear, as `game_compare.py` reads a frame):

| | Look-dev | Stage 7 | Every blade, nothing else | Stage 8 |
|---|---|---|---|---|
| Clump left of the steps: pixels the soil's colour | 35 % | 73 % | 61 % | 35 % |
| Its red over green | 1.70 | 1.97 | 1.89 | 1.76 |
| Its luminance | 0.132 | 0.149 | 0.128 | 0.124 |
| Strip right of the steps: pixels the soil's colour | 49 % | 87 % | 78 % | 56 % |
| Its red over green | 1.76 | 1.96 | 1.90 | 1.77 |
| Its luminance | 0.116 | 0.141 | 0.135 | 0.122 |

And the clump through a 5 degree lens, where a blade is several pixels wide:

| | Look-dev | Every blade, before the two shading fixes | Stage 8 |
|---|---|---|---|
| Mean colour | 0.213, 0.126, 0.043 | 0.253, 0.140, 0.041 | 0.214, 0.130, 0.043 |
| Red over green | 1.70 | 1.80 | 1.64 |
| Luminance at the 5th, 50th and 95th percentile | 0.024, 0.107, 0.361 | 0.043, 0.130, 0.368 | 0.029, 0.112, 0.360 |

The shade inside the clump (the 5th percentile) and its colour are the
look-dev's now. Two things that were suspected and ruled out on the way:
the coarser level the shadow maps draw (`RendererSettings::shadowLodBias`),
and the cut-out's alpha coverage.

![](screenshots/homestead_engine/08_veld.jpg)

**The veld.** The stage 5 tints had been set so that the veld's mean colour
was the look-dev's, and it was (0.09 stops under near the yard, 0.07 over in
the middle distance). What it was made of was not: through a long lens,
short pale cards far apart on orange ground, none of them with a shadow.

- **Size.** The field's tufts were scaled 1.4 to 3, and the layers' height
  noise took up to half of that off again: 63 % of the look-dev's mean
  height. 1.4 is the scale of the look-dev's strips by the house; its field
  has 1.9 to 3.3, and so has this one now (`VELD_SCALE`, with
  `heightVariation` 0.2).
- **Colour.** Tufts and ground had both been tinted towards the orange of
  the mean. The tufts now have nearly the scans' own colour and the ground
  between them the colour of the look-dev's litter (`PLAIN_TINT`, from its
  `VELD_TINT`).
- **Shadows.** The layers cast shadows to 25 m, which the hero camera never
  sees: the veld in its frame begins some 38 m away. They cast to 50 m now; from
  25 m on it is the crossed cards that cast them.
- **Shade beyond the shadows.** Past its shadows every tuft stood in full
  sun from foot to tip. With shadows drawn to 90 m as a trial, the middle
  distance of the frame (about 100 m away and beyond, on level ground) was
  38 % brighter than the look-dev's, and the frame took half as long again.
  So a grass
  layer can now shade itself where the map has none of its shadows
  (`GrassLayer::selfShade`, new; 1.25 here): a tuft is taken to stand
  between its neighbours as a stone stands in a pit, its tip in the sun and
  its foot losing the sun as the field gets denser and the sun lower, and
  less of it when the sun is behind the viewer. It adds nothing to the
  shadow pass ([01-architecture.md](01-architecture.md) §5.9).

| | Look-dev | Stage 7 | Stage 8 |
|---|---|---|---|
| Near veld: light against the look-dev's, stops | | -0.09 | -0.11 |
| Its red over green | 1.67 | 1.75 | 1.67 |
| Pixels the soil's colour | 10 % | 36 % | 18 % |
| Luminance at the 25th, 75th and 95th percentile | 0.110, 0.197, 0.275 | 0.122, 0.187, 0.225 | 0.106, 0.192, 0.254 |
| Veld in the middle distance: light against the look-dev's, stops | | +0.07 | +0.01 |
| Its red over green, red over blue | 1.73, 3.75 | 1.84, 4.57 | 1.76, 4.16 |
| Pixels the soil's colour | 27 % | 60 % | 41 % |
| Luminance at the 25th, 75th and 95th percentile | 0.189, 0.290, 0.312 | 0.227, 0.282, 0.316 | 0.195, 0.285, 0.348 |
| Red over green of its brightest quarter | 1.76 | 1.97 | 1.89 |

The veld reads as grass now, with tufts that have a lit and a shaded side.
It is not the look-dev's field yet. There the blades close into one golden
mass and the brightest thing in it is sunlit straw; here the brightest
quarter of the middle distance is still the orange ground between the tufts
(the last row), because the far tufts are cards with the picture of a
sparse scan, and because the shade a field throws on itself does not reach
the ground between its tufts. The other regions of the frame moved by 0.02
stops or less, except the yard's bottom strip (0.09 over the look-dev's at
stage 7, 0.01 under now: the tufts in it are darker). Thirteen of the 26
regions are within 0.15 stops of the look-dev, as at stage 7.

**What it costs** is known on the software rasteriser only, where the frame
takes nearly twice as long as at stage 7. Seconds a frame from the hero
camera (`VE_BENCH`):

| | Stage 7 | Every blade, with the shading fixes | Stage 8 |
|---|---|---|---|
| Frame | 19.0 | 27.2 | 35.8 |
| Shadow pass | 7.0 | 13.8 | 21.3 |
| Opaque pass | 9.5 | 10.6 | 10.8 |
| The three grass layers | 0.26 | 0.26 | 0.44 |

The shadow pass is where to look first on a graphics card: it draws the
yard's tufts one level below the camera's (the 3 865 tufts are 12.1 million
triangles at their first level and 5.4 million at their second; 7.6 and 3.4
million at stage 7), and the veld's tufts out to 50 m. The hero camera's
23 degree lens is the worst case for the yard's tufts, whose levels go by
size on screen. What to turn, without Blender: the three grass layers'
`shadowDistance` (50 m), `selfShade` (their levels: the models' `lodSwitches`) in
`scenes/homestead_hero.json` (`VELD_FIELDS` in `game_scene.py`), the
foliage layer "Tufts" and its `shadowDistance`, its models' `lodSwitches`
(`TUFT_LODS`, `COVER`), and `RendererSettings::shadowLodBias`. With
Blender: the tufts' triangle budget (`SETS["tufts"]`; 2 600 gives stage 7's
models with the new shading) and the field tufts' (`FIELD_TUFT_BUDGET`),
then `python3 game_cover.py --only tufts`.

## Deep shade under the deck

![](screenshots/homestead_engine/09_under_the_deck.jpg)

The look-dev's house stands on stumps, and the space under its deck is black:
that dark band under the bright boards is what sets the house off the ground.
At stage 8 the engine showed what is in there: the ground four and a half
times as bright as the look-dev's, the foundation by the steps twice, and an
orange glow on the ground behind the deck's front edge. Frames with one light switched off at a time
(`game_scene.py --set ambient=0`, `groundBounce=0`, `giIntensity=0`) split
that light into three parts, each with a cause of its own.

**The fill light took the crawl space for the veranda's floor.** The sky's
light and the ground's bounce learn what is overhead from a map drawn
straight down (see [Light under roofs](#light-under-roofs)), and that map
holds the top-most surface: the veranda's roof. Ground under a deck that is
itself under that roof is lit like the deck. An `AmbientProbe` is the
engine's means for a shut-in space, so the scene has one under the deck
(`UNDER_DECK` in `game_scene.py`): the deck's footprint, from below the
ground to the top of the bearers, with 8 % of the open air's fill light and
a fade of 0.3 m across the deck's edges. The box ends under the joists
because a probe tests a surface half a fade along its normal: with the top at
the boards, the foot of every wall and post on the deck would be half inside.
Sunlight is not the probe's business, so the strip the low sun lights under
the front edge stays lit.

**The screen-space bounce lit the ground with the deck's own front edge.**
`ScreenSpaceGIPass` marches rays through the depth buffer, and a ray that
rises from the ground under the deck passes behind the fascia board on the
screen. The pass took that for a hit, and took the board's colour as bounce
because the board faces back along the ray. But the board's lit face looks
away from the crawl space. The bounce now also asks that the receiving point
lie in front of the surface: the ground by the steps went from 0.063 to
0.023 in a half-size trial frame, against 0.022 with the bounce switched off.

**The same rays stopped behind everything thin.** Whatever was nearer the
camera stopped a ray that passed behind it within the ray's 2.5 m, as an
occluder. From the yard, the wall under the veranda stands behind the
railing and the posts, and their balusters took a part of its fill light
that they do not take in the look-dev. Things are now taken to be 0.5 m
thick along their normal (`ScreenSpaceGIPass::thickness`); deeper than that
a ray goes on to what lies beyond.

| Scene-linear luminance | Look-dev | Stage 8 | Stage 9 |
|---|---|---|---|
| Crawl space, left bay | 0.0028 | 0.0128 | 0.0079 |
| Foundation by the steps, behind the grass | 0.0112 | 0.0204 | 0.0106 |
| Darkest hundredth of the frame | 0.0018 | 0.0087 | 0.0069 |

The crawl space is still nearly three times the look-dev's, and the last row
says why it cannot be much less: all but a thousandth of the engine's frame
is brighter than 0.0047, where the look-dev's blacks go down to 0.0002. With
the fill light off altogether the same box read 0.004, a neutral grey
(a half-size trial frame at stage 8). That floor is under every shaded thing
in the frame. What it is made of is the next thing to find out; the fog is
the first suspect, because it starts at the camera and the look-dev's haze
60 m out.

![](screenshots/homestead_engine/09_veranda.jpg)

The two changes to the bounce reach the whole frame. In stops against the
look-dev:

| Region | Stage 8 | Stage 9 |
|---|---|---|
| Wall in the veranda's shade, low | -0.37 | -0.20 |
| Wall in the veranda's shade, left | -0.35 | -0.09 |
| Wall in the veranda's shade, top | +0.04 | +0.25 |
| Sunlit wall, right | -0.27 | -0.24 |
| Sunlit post | -0.07 | +0.01 |
| Deck floor | -0.06 | -0.23 |
| Deck's front edge | -0.01 | -0.09 |
| Near tree's crown | -0.21 | -0.28 |

The wall keeps the light the balusters took and comes within 0.2 stops in its
lower part and its left bay; its top, which had been right, is now too
bright, and bluer than the look-dev's (twice its blue), so what it has too
much of is sky.

The deck floor is the other way round. It matched at stage 8 for a wrong
reason: the shade the railing lays on it was filled with the light of the
balusters' own sunlit faces, which face away from it. That shade (the
darkest tenth of the box) was 0.054 against the look-dev's 0.036 and is
0.027 now, a little too dark where it was too light; and the sunlit boards
between, 0.41 against 0.46, are about as far under as they were (0.43),
which the false light had covered. The near tree's crown is darker by the
first change (-0.34 with it alone) and lighter again by the second. Twelve
of the 27 regions are within 0.15 stops, one fewer than at stage 8, and
their mean distance is the same 0.23 stops.

Each change to the pass was measured (the first is the testbed's
`render.bounce_light`). A board
with a glowing face hangs a forearm above a floor, as a fascia does above
the ground: the floor behind it, seen under it, gets 0.2 % of the bounce the
floor in front gets (60 % without the new test). And a wall stands 1.4 m
behind a row of bars in the fill light alone: it is 56 % brighter than with
the thickness set to the rays' length. Cost: the pass does more for every ray (a normal
and a position for each sample behind the depth buffer, and rays that go on
past thin things). Single frames on the software rasteriser took 90 ms
before and 131 ms after at full size, and at half size 18 to 31 ms before
and 27 ms after, so what it costs is within what such frames vary by; it is
unmeasured on a GPU, where the pass took 1.3 ms.

## Capturing a frame

```bash
cd build/bin
SAVANNA_POSE=-10.80,8.40,-17.04,-147.6,1.5 SAVANNA_FOV=22.9 \
VE_RAY_TRACING=0 VE_HEADLESS=1 VE_CAPTURE=hero.png VE_CAPTURE_FRAME=24 SAVANNA_HUD=0 ./veplayer ../../sandbox --scene scenes/homestead_hero.json
```

`game_scene.py` prints the pose and field of view of each look-dev camera.
On the software rasteriser keep `VE_RAY_TRACING=0`: with ray tracing on the
sandbox crashes now and then inside the rasteriser's compiled shader code (also
in the showcase scene; the cause is not known). From stage 3 to stage 7 the
frame above took 11 minutes on four cores (20 s a rendered frame): neither
the stage 4 passes nor the stage 5 table showed in the total. At stage 8 a
rendered frame takes 36 s (see [Grass with body](#grass-with-body)) and this
capture a quarter of an hour, from a second start with the textures cooked.
Colours settle within six frames, so
`VE_UPSCALER=temporal VE_RENDER_SCALE=0.5` with a lower `VE_CAPTURE_FRAME` is
enough to judge a colour change (15 s a rendered frame); grass blades are too
thin for half size, so judge the cover at full size. Do not edit a shader
while a capture runs: the sandbox reloads changed shader sources and the
frame comes out half one version, half the other.

To see how the frame compares with the look-dev's as light (the table under
[The light](#the-light); `--assets DIR` if the assets were written
elsewhere than `sandbox/assets`):

```bash
python3 tools/blender/homestead/game_compare.py build/bin/hero.png --map difference.jpg
```

## Not there yet

- The wall in the veranda's shade is flat where the look-dev's is brighter
  towards the floor: 0.20 stops under in its lower part, 0.25 over at the
  top (0.37 under and 0.04 over at stage 8, before the balusters stopped
  taking its fill light). The look-dev has a second, warm light there that the
  engine's sky has not, the sunlit deck floor's bounce from below: see
  [Light under roofs](#light-under-roofs). The screen-space bounce sees too
  little of that floor through the railing to deliver it.
- Next to nothing in the frame is darker than 0.005 scene-linear, where the
  look-dev goes down to 0.0002: the darkest hundredth of the frame is at
  0.0069 against 0.0018. It lifts every deep shade (the space under the
  deck is still 2.8 times the look-dev's). Not taken apart yet: see
  [Deep shade under the deck](#deep-shade-under-the-deck).
- The gable under the eaves is 0.85 stops too bright, and the tank 0.52.
  The sky's light on the gable is nearly twice the look-dev's world light
  there: its HDRI is darker away from the sun than the engine's sky. The
  bounce on it was one and a half times the look-dev's at stage 6 (0.015,
  0.004 against 0.010, 0.003), and stage 7 took a tenth off it; why it is
  still more is not known.
- The window panes have two thirds of the look-dev's light. A pane mirrors
  the engine's sky model, dimmed by the scene's ambient intensity, and one
  colour for the ground; the look-dev's mirrors the scene, which in that
  direction is two to three times as bright. That needs a reflection probe
  or screen-space reflections on transparent surfaces. The room behind the
  glass has not been looked at.
- The ground's bounce asks at four places 2.5 m from a surface whatever its
  height. For a wall that is the ground that lights it; for a tree's crown
  5 m up it is the ground right under the crown, in its own shadow, where a
  crown is lit from a much wider circle. The near tree's crown is 0.28 stops
  under the look-dev's (0.11 at stage 6, 0.21 at stage 8). And a shadow less than 1.5 m deep
  at those places (a low wall, a high sun) is still not seen.
- Sunlit plaster shows 0.84 of the look-dev's light, evenly in all three
  channels (0.82 before the bounce reached the foot of the wall), where
  timber, the deck and the dish are within a tenth of theirs. Not looked
  into: its baked colour or its occlusion map.
- The yard is uneven against the look-dev's: 0.38 stops darker to the right,
  by the tank, 0.19 brighter in the tree's shade, and a box of bare soil in
  front of the steps is 0.40 stops brighter and more orange (0.286 against
  0.217). The look-dev lays its dust in patches from a noise; the port's
  discs do not follow them, but taking the discs away changed nothing in
  that box: its cause is not known.
- The deck floor is 0.23 stops under the look-dev's. Its sunlit boards are
  0.15 stops under, like the roof and the plaster; and the railing's shade
  seems to cover more of it than in the look-dev (the box's lower quartile
  and median are 0.08 and 0.18 against 0.10 and 0.21). Why is not looked
  into: the shadow maps' texels against a 4 cm baluster are the first thing
  to check. Until stage 9 the screen-space bounce hid both with light that
  could not have got there.
- Low things on the house's shaded side get too much of the ground's bounce.
  The beam along the deck's east edge shows 0.035 against the look-dev's
  0.018, with an orange cast, and the grass in the house's shade in front of
  it 0.027 against 0.007. A likely cause, not tested: the ground beside that
  edge lies in the house's shadow for the first metres, and a beam half a
  metre up sees a quarter of the sunlit ground beyond that a wall three
  metres up sees, while the bounce asks at one distance whatever the height
  (next item).
- The yard's finest grain. The look-dev's displaced ground is speckled with
  gravel a few millimetres across, every grain with its shadow. Seen at 8
  degrees a flat texture is foreshortened seven to one and cannot show that,
  and neither the parallax steps nor the micro shadows are that fine: the
  yard has three quarters of the look-dev's fine grain. More and smaller
  scattered pebbles are the next thing to try.
- Long shadows of small things. With the sun at 28 degrees the look-dev's
  tufts lay shadows nearly twice their height across the yard. Here the
  cascades gave a tuft next to none (the stage 3 frame) and a contact shadow
  reaches 0.35 m. Not measured again since stage 8 gave the tufts their
  blades back; the shadow maps still draw them a level coarser than the
  camera does.
- The veld is tufts with ground between them where the look-dev's field
  closes into one golden mass of long blades (see
  [Grass with body](#grass-with-body)). Beyond 25 m a tuft is two crossed
  cards with the picture of a sparse scan; the shade a field throws on
  itself (`selfShade`) does not fall on the ground between its tufts; and
  past 160 m there is no grass at all (the layers' `radius`; the look-dev
  scatters to 170 m and the frame sees further). Near the yard the
  look-dev's tufts are longer in the blade than these.
- Grass layers do not read the tufts' baked occlusion: their shaders take
  the vertex colours' rgb, not the alpha.
- The stones are paler, smoother and rounder than the look-dev's.
- The sky: the band on the horizon is 0.67 stops brighter than the
  look-dev's, the upper sky has 0.81 of its blue and 1.27 of its red, and
  the clouds are larger and softer than its cumulus.
- The far tree's crown is 0.76 stops lighter than the look-dev's and bluer:
  it is thinner here and more sky shows through it. The tank is 0.54 stops
  lighter. Neither moved at stage 5.
- The grey drums' sunlit sides are 9 and 17 % darker than the look-dev's and
  yellower (1.55 of red over blue against 1.35); half of their surface is
  bare metal, which shows the sky more than the light on it, and the sky
  here is the less blue one. The bucket's dark side has nearly twice the
  look-dev's red (the table under
  [Bounce and occlusion](#bounce-and-occlusion)). Not looked into.
- The table carries colour only: the look-dev's vignette and film grain are
  not in the engine's frame.
- The contact shadows are dithered: at the fringe of a tuft's shadow the
  dither shows as stipple until temporal anti-aliasing has settled.
- On an RTX 5070 Ti Laptop at 1600x900 the hero view takes 9.7 ms of GPU
  time (it took 75 before the depth pre-pass, the light visibility pass and
  the grass's GPU culling: docs/01-architecture.md, 5.6a), 7.1 ms with DLSS
  Quality. The yard's tufts are the largest item left: about 1.3 ms for
  3 million triangles, drawn twice. What the engine changes of stages 4 to 8
  add on a graphics card has not been measured one by one (stage 8's tufts and
  veld shadows, which nearly double the frame on the rasteriser: see
  [Grass with body](#grass-with-body); the occlusion change
  makes the screen-space pass evaluate the lighting for more pixels; a wall
  under a roof takes about 20 depth lookups for its sky light instead of 9,
  and up to 8 more depth and 4 more shadow lookups for the bounce; since
  stage 7 a lit pixel in the open, within the sky visibility's range, takes
  4 more depth lookups for the bounce, and up to 4 more shadow lookups
  where the ground lies lower and in shade).
- Only the hero camera has been compared; the other four look-dev cameras
  and the room have not.
- Foliage layers do not sway: the tufts by the house stand still while the
  veld moves.
- The texture sizes are not budgeted: 26 textures of 4096 px, 188 MB of
  files (the composed soil alone is 30 MB of JPEG), 0.58 GB in memory once
  cooked. And the scene has no test of its own.
