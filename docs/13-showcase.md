# The showcase scene

`sandbox/assets/scenes/showcase.json`: a small waystation on a savanna track,
built to show what the renderer does with production-quality content rather
than the sandbox's low-poly props. Tall dry grass, umbrella thorn acacias,
bush thickets, granite kopjes, red earth.

```bash
SAVANNA_SCENE=scenes/showcase.json ./savanna        # walk around it (F2: the editor)
```

The scene has no HUD, pickups or lantern: its `SceneLook` object turns the
sandbox's game props off and sets the fog, haze, clouds, bloom, grading and
GI for it (`sandbox/src/Props.hpp`). `SAVANNA_HUD=0` hides the HUD in any scene.

## What is in it

| | Source |
|---|---|
| Props (barrels, crates, jerrycans, generator, tools, furniture, a covered car...), rocks, boulders, kopjes, bushes | [Poly Haven](https://polyhaven.com) photoscans, CC0, cut down to three levels of detail plus a collider each |
| Ground: dry grass turf, laterite, red earth, the dirt track, cracked ground, rock | Poly Haven scanned materials, CC0, with height maps (terrain parallax) |
| Acacias (three trees) | modelled by `make_acacia.py`: Poly Haven has none. Scanned bark, leaf sprays drawn by the script |
| Buildings, fences, poles, tower, tank | the outpost kit ([12-outpost-kit.md](12-outpost-kit.md)). Poly Haven has no shacks or huts |
| Grass | the engine's `GrassLayer` blades (two layers), lit by `sandbox/shaders/grass.frag` |

Every scan's page and licence is listed in
`sandbox/assets/models/showcase/assets.json` and
`sandbox/assets/textures/showcase/ground.json`.

## Regenerating it

Needs `pip install bpy pillow` and network access to `api.polyhaven.com` and
`dl.polyhaven.org` (downloads are cached in `--cache`, default `~/.cache/showcase_assets`).

```bash
python3 tools/blender/showcase/make_assets.py     # scans -> models/showcase, prefabs/showcase
python3 tools/blender/showcase/make_acacia.py     # the acacias
python3 tools/blender/showcase/make_ground.py     # ground materials -> textures/showcase
python3 tools/blender/showcase/make_scene.py      # scenes/showcase.json
```

`make_assets.py` holds the list (`ASSETS`: name, kind, LOD0 triangle budget,
options). What it does to a scan:

- Joins its parts, or with `"variants"` splits a scan that holds several
  plants / rocks side by side into one model each, centred.
- LOD0 at the budget, LOD1 and LOD2 at 30 % / 7 % of it (plants: 50 % / 20 %).
  Hard surfaces and rocks by edge collapse. Plants by removing whole leaves
  and twigs at random (never the big parts: trunks stay) and only a light
  collapse after: collapsing a leafy scan far below its triangle count tears
  the leaves into shards.
- A convex-hull collider (`_COL`; plants: a box around the trunk; `"col"`).
- Textures renamed to `<asset>_albedo / _normal / _orm`, 1K for small props
  and 2K from 1.5 m up (`"tex"` overrides), so the engine classifies them by
  suffix. No `.material` files: the glTF materials are used as they are.

## Views

| | |
|---|---|
| The yard from the track | `SAVANNA_SCENE=scenes/showcase.json SAVANNA_POSE=-14,8.1,15,-52,3 ./savanna` |
| Out in the grass | `SAVANNA_SCENE=scenes/showcase.json SAVANNA_POSE=-45,8.4,40,-70,3 ./savanna` |
| From above | `SAVANNA_SCENE=scenes/showcase.json SAVANNA_POSE=-60,26,70,-40,-10 ./savanna` |
| Ground close up (parallax) | `SAVANNA_SCENE=scenes/showcase.json SAVANNA_POSE=-14,8.1,16,-60,-28 ./savanna` |

Headless: add `VE_HEADLESS=1 VE_CAPTURE=shot.png VE_CAPTURE_FRAME=60 VE_BENCH=4,64`.

## Known limits

- The buildings are the procedural outpost kit and are plainer than the scans
  around them.
- The grass is procedural blades, not scanned grass cards.
- The acacia leaves are drawn, not photographed; from below the canopy the
  cards read as flat sheets.
