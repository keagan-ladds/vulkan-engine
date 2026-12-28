# The outpost kit

A set of buildings, fences and props for a dusty roadside settlement: a
trading store and a garage (the two hero buildings), corrugated iron shacks,
a plastered hall, a watchtower, sandbags, oil drums.
It is the sandbox's example of **placed models with authored levels of
detail**: every piece is modelled in Blender at three levels plus a collision
mesh, and the engine switches between them on the GPU.

![the trading store](screenshots/outpost_store.jpg)
![the garage](screenshots/outpost_garage.jpg)

```bash
cd build/bin
SAVANNA_SCENE=scenes/outpost.json ./savanna          # the kit's own test scene (F2: the editor)
SAVANNA_SCENE=scenes/showcase.json ./savanna         # the hero buildings, dressed (13-showcase.md)
```

## What's in it

| Where (under `sandbox/assets/`) | What |
|---|---|
| `models/outpost/<piece>.gltf` + `.bin` | one glTF per piece: `<piece>_LOD0`, `_LOD1`, `_LOD2`, `<piece>_COL`, and an `EXCL` empty on buildings (no grass or bushes inside) |
| `models/outpost/outpost_kit.blend` | the Blender source: every piece in a row, its levels behind one another (not packaged) |
| `models/outpost/kit.json` | triangle counts per level (the table below) |
| `textures/outpost/<name>_albedo / _normal / _orm.jpg` | tiling PBR sets photographed by Poly Haven (CC0), 1-2K, and the dirt / rust / brick overlays |
| `materials/outpost_<name>.material` | the VE Painted materials the models' slots resolve to (by name): a base set plus dirt and wear layers masked by vertex colours (R dirt, G wear) |
| `prefabs/outpost/<piece>.prefab` | a prefab per piece: a `ModelInstance` with static colliders |
| `scenes/outpost.json` | the test scene: 102 pieces at a crossroads, three checkpoints |

Triangles per level, of the collision mesh, and material slots (= draws):

| Piece | | LOD0 | LOD1 | LOD2 | Collision | Materials |
|---|---|---|---|---|---|---|
| `trading_store` | Trading store | 16090 | 1042 | 116 | 514 | 13 |
| `garage` | Garage | 13204 | 1494 | 90 | 530 | 14 |
| `shack_small` | Tin shack (small) | 6702 | 242 | 14 | 132 | 8 |
| `shack_long` | Tin house (gable) | 15292 | 468 | 26 | 200 | 11 |
| `shack_plank` | Plank workshop | 6014 | 364 | 14 | 192 | 8 |
| `stall` | Roadside stall | 6080 | 334 | 20 | 120 | 10 |
| `hall` | Plastered hall | 10290 | 464 | 32 | 228 | 10 |
| `shelter` | Open shelter | 1464 | 100 | 30 | 72 | 4 |
| `watchtower` | Watchtower | 3264 | 240 | 44 | 116 | 6 |
| `fence_reed` | Reed fence | 296 | 64 | 4 | 12 | 2 |
| `fence_tin` | Tin fence | 1140 | 68 | 4 | 12 | 3 |
| `sandbag_wall` | Sandbag wall | 672 | 336 | 10 | 12 | 1 |
| `sandbag_low` | Sandbag wall (low) | 240 | 120 | 10 | 12 | 1 |
| `sandbag_corner` | Sandbag corner | 864 | 432 | 20 | 24 | 1 |
| `barrier` | Concrete barrier | 38 | 30 | 18 | 24 | 1 |
| `oil_drum` | Oil drum | 612 | 48 | 16 | 20 | 1 |
| `oil_drums` | Oil drums | 2448 | 180 | 68 | 80 | 3 |
| `tyre` | Tyre | 224 | 90 | 24 | 20 | 1 |
| `tyre_stack` | Tyre stack | 1120 | 450 | 120 | 80 | 1 |
| `crate` | Crate | 244 | 18 | 10 | 12 | 1 |
| `crate_stack` | Crate stack | 832 | 56 | 40 | 48 | 1 |
| `signpost` | Signpost | 102 | 36 | 22 | 12 | 2 |
| `utility_pole` | Utility pole | 250 | 36 | 16 | 12 | 2 |
| `water_tank` | Water tank | 556 | 138 | 58 | 80 | 5 |
| `market_table` | Market table | 268 | 126 | 20 | 60 | 3 |
| `bench` | Bench | 28 | 26 | 10 | 12 | 2 |

How the levels differ:

- **LOD0**: corrugated sheets folded along the texture's ridges, each a
  little out of line with its own paint; chamfered timber; frames, studs,
  rafters, purlins, doors, shutters; inside faces and furniture, so buildings
  can be entered; ambient occlusion baked into the vertices.
- **LOD1**: flat walls that keep their door and window openings, one slab per
  roof plane, doors as single boards, furniture as slabs.
- **LOD2**: a silhouette: closed walls with a dark panel where each opening
  was, roof planes, outside faces only; a sandbag wall is one block.
- **Collision**: boxes: walls (door openings left open, windows closed), roof
  slabs, floor slabs, a box or cylinder per prop.

Levels of one piece draw the same random layout (the generators draw the
same numbers at every level), so tints and proportions don't change when a
level switches. Buildings switch at the engine's default sizes; props carry
`lodScreenSize` custom properties to keep their full detail only close up.

## The hero buildings

`trading_store` and `garage` are not made by the generic `building()`
function (a box of sheet walls under a roof) but part by part, the way one
would model them by hand:

- **Trading store**: masonry 24 cm thick with deep reveals, lime-white over an
  oxide-red dado; green joinery (double door, shutters folded back, barred
  windows, louvred gable vents, barge boards). The floor stands 45 cm above
  the ground on a plinth; three steps lead up to a veranda 2.5 m deep on
  braced posts with a balustrade, a lean-to roof, a gutter and a downpipe
  into a rain drum, a sign over the eave, a serving hatch with its flap
  propped open. Inside: a shop with a counter and shelves, a store room
  behind a partition, a back door.
- **Garage**: ochre-painted brick under a mono-pitch roof carried forward as
  a canopy on brackets; a vehicle bay under a steel lintel with a roller door
  half up in its guides; a side door with a barred fanlight; steel-barred
  windows; a hoist beam with a chain block, a bench and shelves inside; a
  tin lean-to on poles along one side; a concrete apron.

Both have `PROBE` room markers (interior ambient) and `EXCL` footprints that
cover the veranda and the lean-to. Shared parts for more buildings of this
kind: `masonry()` (a thick wall painted in bands), `slab()`, `ramp()`,
`bars()`, `shutter_pair()`, `gable_roof()`, `railing()`.

## Why it's cheap to draw

- **A small set of shared materials.** Each is a tiling texture mapped at a
  fixed size in metres (2 m per repeat for corrugated iron, 1 m for planks...),
  so texel density is the same everywhere and nothing needs its own texture.
  Variety comes from **vertex colours**: how dirty and how worn each sheet,
  drum or board is (the VE Painted masks), with more dust near the ground.
- **Static batching.** Every piece is static, so all copies of a piece in a
  64 m region are one instance group: culled, LOD-selected and drawn by the
  GPU with one indirect draw per material slot and level.
- **Detail is spent near the camera only**: the folded sheets and timbers of
  LOD0 (6-16 thousand triangles a building) drop to a few hundred triangles
  at LOD1 and a few dozen at LOD2.

## Regenerating it

```bash
pip install bpy numpy pillow        # or run make_kit.py inside Blender (-b --python)
python3 tools/blender/outpost_kit/make_textures.py   # textures/outpost/ (downloads from Poly Haven; --only a,b for some sets)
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
