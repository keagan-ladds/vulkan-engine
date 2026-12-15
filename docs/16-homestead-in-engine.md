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

## How the assets are made

Everything is a script in `tools/blender/homestead/`; they need `bpy` 5.x,
`numpy` and `Pillow`.

| Script | What it writes |
|---|---|
| `game_export.py --part walls\|structure\|roof\|openings\|props\|plants` | One model of the house per part: `models/homestead/<part>.gltf` with `_LOD0/1/2` and a `_COL` collision mesh, its texture atlases in `models/homestead/tex/` and a material file per atlas in `materials/homestead/` |
| `game_export.py --part hills` | The hill ridge 800 m out as one backdrop model |
| `game_ground.py` | The yard's dust: a CC0 Poly Haven ground scan as `textures/homestead/yard_dust_*` |
| `game_scene.py` | `scenes/homestead_hero.json`, and the `SAVANNA_POSE` / `SAVANNA_FOV` of every look-dev camera |

All take `--assets DIR` to write into another assets folder than
`sandbox/assets`.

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
is laid out from the look-dev's blueprint (`layout.py`): soil biomes for the
compacted earth, the swept dust and the trodden paths, terrain stamps and
splines that paint them, boxes that keep grass out of the house's footprint.
`--set FIELD=VALUE` tries a value of the scene's look, day cycle or terrain
without editing the script.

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

With them the sunlit roof, wall and dish of the hero frame are within a few
percent of the look-dev's and the shaded wall within 40 %.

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
enough to judge a colour change in a third of the time.

## Not there yet

- Ground cover: the look-dev's grass tufts along the deck and the steps, its
  stones, the grain of its displaced soil.
- Trees: the two thorn trees are the showcase's acacias standing in.
- The hill ridge is lit from the wrong side until it is baked again, and the
  terrain's rim hides its foot.
- Posters, the hanging maize and a few other pieces are black in the shade
  until the parts are baked again with `orient()`.
- The assets, a `SAVANNA_AUTOTEST` check and the scene are not in
  `sandbox/assets` yet.
