# The outpost kit

A set of buildings, fences and props for a dusty roadside settlement:
corrugated iron shacks, a plastered hall, a watchtower, sandbags, oil drums.
It is the sandbox's example of **placed models with authored levels of
detail**: every piece is modelled in Blender at three levels plus a collision
mesh, and the engine switches between them on the GPU.

![overview](screenshots/outpost_overview.jpg)
![street](screenshots/outpost_street.jpg)

```bash
cd build/bin
SAVANNA_SCENE=scenes/outpost.json ./savanna          # walk around it (F2: the editor)
```

## What's in it

| Where (under `sandbox/assets/`) | What |
|---|---|
| `models/outpost/<piece>.gltf` + `.bin` | one glTF per piece: `<piece>_LOD0`, `_LOD1`, `_LOD2`, `<piece>_COL`, and an `EXCL` empty on buildings (no grass or bushes inside) |
| `models/outpost/outpost_kit.blend` | the Blender source: every piece in a row, its levels behind one another (not packaged) |
| `models/outpost/kit.json` | triangle counts per level (the table below) |
| `textures/outpost/<name>_albedo / _normal / _orm.png` | 11 tiling PBR sets, 256-1024 px |
| `materials/outpost_<name>.material` | the materials the models' slots resolve to (by name) |
| `prefabs/outpost/<piece>.prefab` | a prefab per piece: a `ModelInstance` with static colliders |
| `scenes/outpost.json` | the test scene: 102 pieces at a crossroads, three checkpoints |

Triangles per level, of the collision mesh, and material slots (= draws):

| Piece | | LOD0 | LOD1 | LOD2 | Collision | Materials |
|---|---|---|---|---|---|---|
| `shack_small` | Tin shack (small) | 380 | 66 | 14 | 96 | 5 |
| `shack_long` | Tin house (gable) | 754 | 134 | 26 | 108 | 5 |
| `shack_plank` | Plank workshop | 378 | 54 | 14 | 96 | 4 |
| `stall` | Roadside stall | 354 | 86 | 20 | 96 | 6 |
| `hall` | Plastered hall | 1030 | 224 | 32 | 120 | 5 |
| `shelter` | Open shelter | 212 | 52 | 30 | 72 | 3 |
| `watchtower` | Watchtower | 524 | 164 | 44 | 116 | 5 |
| `fence_reed` | Reed fence | 112 | 32 | 4 | 12 | 2 |
| `fence_tin` | Tin fence | 52 | 36 | 4 | 12 | 2 |
| `sandbag_wall` | Sandbag wall | 672 | 336 | 10 | 12 | 1 |
| `sandbag_low` | Sandbag wall (low) | 240 | 120 | 10 | 12 | 1 |
| `sandbag_corner` | Sandbag corner | 864 | 432 | 20 | 24 | 1 |
| `barrier` | Concrete barrier | 34 | 26 | 18 | 24 | 1 |
| `oil_drum` | Oil drum | 236 | 28 | 16 | 20 | 1 |
| `oil_drums` | Oil drums | 944 | 120 | 68 | 80 | 1 |
| `tyre` | Tyre | 224 | 90 | 24 | 20 | 1 |
| `tyre_stack` | Tyre stack | 1120 | 450 | 120 | 80 | 1 |
| `crate` | Crate | 172 | 10 | 10 | 12 | 1 |
| `crate_stack` | Crate stack | 688 | 40 | 40 | 48 | 1 |
| `signpost` | Signpost | 54 | 26 | 22 | 12 | 2 |
| `utility_pole` | Utility pole | 122 | 24 | 16 | 12 | 2 |
| `water_tank` | Water tank | 224 | 98 | 58 | 80 | 5 |
| `market_table` | Market table | 92 | 70 | 20 | 60 | 3 |
| `bench` | Bench | 28 | 26 | 10 | 12 | 2 |

How the levels differ:

- **LOD0**: separate tin sheets, each a little out of line with its own tint,
  patches, timber frames, purlins, doors, propped-open shutters, stones on
  the roofs; inside faces, so buildings can be entered.
- **LOD1**: flat walls that keep their door and window openings, one slab per
  roof plane, doors as single boards; sandbags with fewer segments.
- **LOD2**: a silhouette: closed walls with a dark panel where each opening
  was, roof planes, outside faces only; a sandbag wall is one block.
- **Collision**: boxes: walls (door openings left open, windows closed), roof
  slabs, floor slabs, a box or cylinder per prop.

Levels of one piece draw the same random layout (the generators draw the
same numbers at every level), so tints and proportions don't change when a
level switches. Buildings switch at the engine's default sizes; props carry
`lodScreenSize` custom properties to keep their full detail only close up.

![levels](screenshots/outpost_lods.jpg)

## Why it's cheap to draw

- **11 materials for everything.** Each is a tiling texture mapped at a
  fixed size in metres (2 m per repeat for corrugated iron, 1 m for planks...),
  so texel density is the same everywhere and nothing needs its own texture.
  Colour variety comes from **vertex colours**: a tint per sheet, drum or
  board, and a darker, redder band near the ground like dust thrown up by rain.
- **Static batching.** Every piece is static, so all copies of a piece in a
  64 m region are one instance group: culled, LOD-selected and drawn by the
  GPU with one indirect draw per material slot and level.
- **Thin geometry is two quads**, not a box; corrugation, plank gaps, weave
  and drum hoops are in the normal maps.

## Regenerating it

```bash
pip install bpy numpy pillow        # or run make_kit.py inside Blender (-b --python)
python3 tools/blender/outpost_kit/make_textures.py   # textures/outpost/
python3 tools/blender/outpost_kit/make_kit.py        # models, .blend, materials, prefabs
python3 tools/blender/outpost_kit/make_scene.py      # scenes/outpost.json
```

All three are seeded: the same models, textures and layout every run. To change a piece, edit its
function in `make_kit.py` (a `Builder` collects faces; `wall()`, `roof()`,
`sandbag()`, `drum()`... are the shared parts), or open `outpost_kit.blend`,
edit the objects by hand and export the piece's four objects (plus `EXCL`)
as glTF Separate with +Y up, custom properties and the active vertex colour.
Keep the names: the engine pairs `_LOD1`, `_LOD2` and `_COL` with `_LOD0`
(docs/03-conventions.md, "Levels of detail and collision meshes of placed
models").

A new piece: add a function and a row in `PIECES`; the prefab is written for
you. Place it in `make_scene.py` (`place(name, x, z, yaw)`, `run(...)` for
fence lines) or in the editor (Create > Prefab).

## Checking it

| View | Command (in `build/bin`, add `VE_HEADLESS=1 VE_CAPTURE=shot.png VE_CAPTURE_FRAME=40 VE_BENCH=4,44`) |
|---|---|
| Street, from the west checkpoint | `SAVANNA_SCENE=scenes/outpost.json SAVANNA_POSE=-52,5.8,2.5,-95,0 ./savanna` |
| From above the east end | `SAVANNA_SCENE=scenes/outpost.json SAVANNA_POSE=44,11,9,80,-12 ./savanna` |
| From 200 m (far levels) | `SAVANNA_SCENE=scenes/outpost.json SAVANNA_POSE=-150,22,60,-112,-6 ./savanna` |

`SAVANNA_AUTOTEST=1` loads one kit model and prints `[autotest] model LODs:`
lines (node pairing, switch sizes, batching, collider). The F1 overlay's
instancing section (`Camera per LOD: a / b / c / d`) shows the levels change
as you walk away from the settlement.
