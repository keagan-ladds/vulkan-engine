# The village kit

Buildings that share their textures. The homestead's walls, timber and roof
are baked into atlases of its own, hundreds of MB for one house. A village of
houses built from this kit loads its textures once; a further house costs its
mesh (a few MB), and a sheet of lettering if it has signs.

Tools: `tools/blender/village/`. Shader: `standard_building.frag`
([03-conventions.md](03-conventions.md), "Buildings from shared textures").
First building: the **Dusty Heron**, a roadside bar
(`scenes/dusty_heron.json`).

## Textures

`textures.py` writes `textures/village/`, eleven files, about 53 MB on the GPU
(block compressed, with mips):

| Set | Size | What |
|---|---|---|
| `plaster_*` | 2048 px, 2 m | Plaster with its colour taken out: a material's `baseColor` paints the wall |
| `brick_*`, `brick_height` | 2048 px, 2.5 m | What shows where the plaster is gone |
| `trim_*` | 2048 px, 4 x 4 m | The trim sheet: planks, painted planks, beams, concrete, painted steel, rust |
| `wall_mask` | 1024 px | Breaks up painted edges (R), varies the colour slowly (G) |

A wall in another colour is one line in `MATERIALS` (a `.material` file, no
texture). The trim sheet's bands repeat along U; `trim_uv(band, along, across)`
gives the texture coordinate of a point in metres. Roofs use the outpost kit's
corrugated iron.

## What makes each house its own

- **Vertex paint** (`kit.py`): dirt, plaster loss and occlusion for every
  vertex. `Mesh.wall` takes `wear` and `dirt` as functions of the place on the
  wall. `bake_occlusion` bakes ambient occlusion in Cycles (seconds) and
  gathers dirt where it is closed.
- **Shape**: `Mesh.beam` breaks its edges and sets timber slightly askew;
  `build` warps the whole house by about a centimetre, so nothing is quite
  straight.
- **Decals** for one-off damage: cracks, stains, bullet holes.

## Rebuild

```sh
cd tools/blender/village
python3 textures.py                       # fetches two Poly Haven scans (CC0)
python3 bar.py --font AlfaSlabOne-Regular.ttf   # needs bpy; Google Fonts, OFL
python3 game_scene.py
```

Without the font, `bar.py` keeps the painted sheet that is in the repository.
Then, from `build/bin`:

```sh
SAVANNA_SCENE=scenes/dusty_heron.json ./savanna
```

## The Dusty Heron

A long low hall behind a stepped front, a brick kitchen, a terrace under
patched iron with a serving hatch, a water tank, and a neon heron on a pylon by
the road: 49,000 triangles, 12 materials, one 1024 px sheet of its own. Its
name, signs and shape are made up. `bar.py` holds the plan in metres at its
top. The world round it is the homestead's; `game_scene.py` scatters the plants
and stones.

## Limits

- One level of detail: fine for one bar, not yet for a street of houses.
- The doors do not open and there is no room inside, only the shallow bar
  behind the hatch.
- Up close a shared texture has no drips or stains of its own where the
  homestead's baked walls do: that is what decals are for.
- `standard_building.frag` has not been timed on a real GPU.

Test: `render.village_bar`.
