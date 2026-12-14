# The construction kit

Modular building pieces on a 2 m grid: foundations, floors, timber framing,
walls in four materials, roofs, doors and windows, veranda parts, a fence.
Buildings are put together from them piece by piece, in the editor, in a
script, or by a game's build mode, and can be extended a cell at a time.

![the homestead](screenshots/kit_homestead.jpg)

```bash
SAVANNA_SCENE=scenes/homestead.json ./savanna     # a homestead built from the kit, three more in other materials, every piece laid out
```

| Where (under `sandbox/assets/`) | What |
|---|---|
| `models/kit/<piece>.gltf` | a glTF per piece: `<piece>_LOD0/1/2`, `<piece>_COL`, `SNAP` markers (and `EXCL` on foundations) |
| `models/kit/construction_kit.blend` | the Blender source, every piece in a row (not packaged) |
| `models/kit/kit.json` | triangle counts per level |
| `prefabs/kit/<piece>.prefab` | a prefab per piece (Create > Prefab in the editor) |
| `materials/kit_mud / kit_plaster / kit_stone.material` | the masonry, drawn by `sandbox/shaders/masonry.frag` |
| `scenes/homestead.json` | the example scene |

The same pieces in plaster (left), mud brick and timber:

![material variants](screenshots/kit_variants.jpg)

Every piece, laid out east of the yard:

![the pieces](screenshots/kit_pieces.jpg)

## The grid

Blender axes (x right, y back, z up); a piece's front faces -y.

- A **cell** is 2 x 2 m. Foundations, floors and roofs are centred on a cell.
- **Walls** stand on a cell's edge: 2 m along x, outside towards -y. Corner
  piers (masonry) or posts (framed walls) stand on the cells' corners and
  cover the walls' ends.
- A **storey** is 2.5 m. A piece's origin is at the level it stands on:
  foundations hang below it (their top is the floor), walls rise from it,
  beams lie on the wall tops with their top 2.66 m above the floor, and roofs
  and gables stand on the beams.
- **Roofs pitch 1 in 2.** `roof_slope` rises 1 m over its cell, `roof_gable`
  (the ridge) 0.5 m to its middle, so a building 3 cells deep is slope, ridge
  (1 m higher), slope turned round. Every roof plane laps 0.1 m over the one
  below it. `roof_lean` is the veranda's (0.5 m over the cell).

## The pieces

| Kind | Pieces |
|---|---|
| Foundations, floors | `foundation` (0.5 m), `foundation_raised` (1 m), `floor_tile`, `floor_wood` |
| Framing | `post`, `post_short` (veranda), `beam`, `brace`, `lintel` (an open bay) |
| Walls, per material `mud`, `plaster`, `timber`, `tin` | `wall_full_*`, `wall_half_*` (1 m), `wall_low_*` (1.25 m), `wall_door_*`, `wall_window_*`, `gable_side_l_*` / `gable_side_r_*` (under a slope), `gable_peak_*` (under a ridge), `gable_peak_tall_*` (under a ridge between two slopes) |
| Corners | `corner_mud`, `corner_plaster` |
| Roofs | `roof_flat`, `roof_slope`, `roof_slope_eave`, `roof_lean`, `roof_gable`, `roof_hip` |
| Openings | `door_wood`, `door_metal`, `window`, `shutter`: placed at the same spot as the wall they go into |
| Extensions | `veranda_floor` (a deck on its own posts), `stairs` (3 steps down from floor level), `railing` |
| Perimeter, details | `fence`, `gate`, `lamp`, `sign`, `satellite_dish`; sandbags, the watchtower and the water tank are the outpost kit's ([12-outpost-kit.md](12-outpost-kit.md)) |

65 pieces, 2.5 MB. A masonry wall is under 200 triangles at its finest level
(the shader draws the blocks), a tin wall about 700 (folded sheets), a roof
cell 400-800.

**Snap points** (docs/03-conventions.md, "Marker nodes"): cells carry four
`SNAP_cell_cell+edge_align` markers on their edges, pieces that stand on an
edge (walls, openings, railings, steps) one `SNAP_edge_cell_align` at their
foot, roofs and beams a `SNAP_top_top+edge_align`. They were written from
the documented convention and checked by the autotest to load as snap
points; how they feel when dragging pieces in the editor has not been tried.

## The masonry shader

`sandbox/shaders/masonry.frag` draws a wall of hand-made blocks under a coat
of render that has partly fallen off:

- The **blocks are computed** per pixel: courses in running bond, every
  block a little different in size, colour, tilt and how far it stands
  proud, ragged at its edges, set in joints. The shading normal is the slope
  of that surface.
- The layout is in **world space** (along the wall and up), not in UVs: the
  pieces of a wall continue each other, nothing repeats from cell to cell,
  and joints stay sharp at any distance. Far away the relief and the joints
  fade to the wall's average instead of shimmering.
- **Render** (mud or lime plaster) lies over the blocks in patches, thick
  enough to catch light at its edges; `cover` (params[7].w) says how much is
  left, so mud brick and plastered walls are the same shader and the same
  meshes with another material file.
- Vertex colours as VE Painted: R = dust from the ground, G = render knocked
  off, A = baked occlusion.

The parameters are documented at the top of the shader. `kit_stone` (the
foundations) is the same shader with other block sizes and no render.

## Building with it

In the editor: Create > Prefab, pick pieces from `prefabs/kit/`. In a
script: `tools/blender/construction_kit/make_scene.py`'s `house()` is the
recipe of the example (which piece on which cell or edge, turned which way):

1. `foundation` and a floor on every cell.
2. A corner pier or post on every corner of the outline.
3. A wall on every edge of the outline (`wall_door_*`, `wall_window_*`,
   `wall_full_*`), turned 0 / 90 / 180 / -90 degrees for front, right, back,
   left; the door, window and shutters at the same spot and turn.
4. A `beam` on every wall, 2.66 m above the floor.
5. Roof cells on the beams, gable pieces under the roof's ends.
6. The veranda: `veranda_floor` cells, `post_short` on their outer corners,
   beams at 2 m, `roof_lean` cells, `railing`s, `stairs`, `brace`s.

An interior needs an `AmbientProbe` the size of the room (the script adds
one per house), or it is lit as brightly as outdoors.

## Regenerating it

```bash
pip install bpy numpy pillow
python3 tools/blender/outpost_kit/make_textures.py --only mud,mud_render   # (all sets: without --only)
python3 tools/blender/construction_kit/make_kit.py      # models, .blend, materials, prefabs
python3 tools/blender/construction_kit/make_scene.py    # scenes/homestead.json (copies the showcase scene's world)
```

`make_kit.py` uses the outpost kit's mesh builder and its timber, plank and
corrugated iron materials. A new piece: a function returning a `Builder` for
each level (0, 1, 2, "col") and a row in `PIECES`.

## Checking it

| View | Command (in `build/bin`; headless: add `VE_HEADLESS=1 VE_CAPTURE=shot.png VE_CAPTURE_FRAME=60 VE_BENCH=4,64`) |
|---|---|
| The homestead | `SAVANNA_SCENE=scenes/homestead.json SAVANNA_POSE=7,8.6,6,35,5 ./savanna` |
| The materials | `SAVANNA_SCENE=scenes/homestead.json SAVANNA_POSE=-8,9.2,13,-8,6 ./savanna` |
| The pieces | `SAVANNA_SCENE=scenes/homestead.json SAVANNA_POSE=22,8.6,8,-40,4 ./savanna` |

`SAVANNA_AUTOTEST=1` prints a `construction kit:` line: a wall piece's snap
point, its levels, that `masonry.frag` draws it, its collider.

## Known limits

- The masonry's silhouette is flat: the blocks are shading, not geometry, so
  a wall's corner is a straight line.
- Walls of two houses' corners don't interlock their courses.
- The example's rooms are empty.
