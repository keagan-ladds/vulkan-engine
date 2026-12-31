# The village kit

Buildings that share their textures. The homestead's walls, timber and roof
are baked into atlases of its own, hundreds of MB for one house. A village of
houses built from this kit loads its textures once; a further house costs its
mesh (a few MB), and a sheet of lettering if it has signs.

Tools: `tools/blender/village/`. Shader: `standard_building.frag`
([03-conventions.md](03-conventions.md), "Buildings from shared textures").
Buildings: the **Dusty Heron**, a roadside bar (`scenes/dusty_heron.json`), and
the **homestead**, a second version of the baked one
(`scenes/homestead_village.json`).

## Textures

`textures.py` writes `textures/village/`, seventeen files, about 62 MB on the GPU
(block compressed, with mips):

| Set | Size | What |
|---|---|---|
| `plaster_*` | 2048 px, 2 m | Plaster with its colour taken out: a material's `baseColor` paints the wall |
| `brick_*`, `brick_height` | 2048 px, 2 m | What shows where the plaster is gone |
| `trim_*` | 2048 px, 4 x 4 m | The trim sheet: planks, painted planks, beams, concrete, painted steel, rust |
| `iron_*`, `rust_*` | 1024 px, 1.4 m and 1.1 m | Flat galvanised iron and the rust under it, for sheets whose waves are modelled |
| `wall_mask` | 1024 px | Breaks up painted edges (R), varies the colour slowly (G) |

A wall in another colour is one line in `MATERIALS` (a `.material` file, no
texture). The trim sheet's bands repeat along U; `trim_uv(band, along, across)`
gives the texture coordinate of a point in metres. `village_trim_*` are the same
sheet in other tones, also without a texture. A roof is either flat and uses the
outpost kit's corrugated iron, or has its waves modelled and uses `village_iron`.

## What makes each house its own

- **Vertex paint** (`kit.py`): dirt, plaster loss and occlusion for every
  vertex. `Mesh.wall` takes `wear` and `dirt` as functions of the place on the
  wall. `bake_occlusion` bakes ambient occlusion in Cycles (seconds) and
  gathers dirt where it is closed.
- **Shape**: `Mesh.beam` breaks its edges and sets timber slightly askew;
  `build` warps the whole house by about a centimetre, so nothing is quite
  straight.
- **Undercoat**: on `village_wall_marigold` the dirt paint is the grey render
  under the colour, so a wall has two depths of wear: flaked to the render, and
  broken to the brick.
- **Rust** on `village_iron` is the wear paint: 0 is a new sheet, 1 a brown one.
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
./veplayer ../../sandbox --scene scenes/dusty_heron.json
```

## The Dusty Heron

A long low hall behind a stepped front, a brick kitchen, a terrace under
patched iron with a serving hatch, a water tank, and a neon heron on a pylon by
the road: 49,000 triangles, 12 materials, one 1024 px sheet of its own. Its
name, signs and shape are made up. `bar.py` holds the plan in metres at its
top. The world round it is the homestead's; `game_scene.py` scatters the plants
and stones.

## The homestead

`homestead.py` turns the baked homestead (`models/homestead`,
[16-homestead-in-engine.md](16-homestead-in-engine.md)) into a building of the
kit. It needs no Blender, and takes seconds:

```sh
python3 homestead.py                                    # models/village/homestead_*.gltf
python3 ../homestead/game_scene.py --variant village    # scenes/homestead_village.json
```

It keeps the shapes. Every separate piece (a plank, a stone, a sheet of iron)
gets texture coordinates along its own grain and the nearest of the kit's tints.
What the atlases showed of wear it paints on the vertices: flaked colour, bare
brick, rust, shade. They are where they were. Where a wall's triangles are too
large to hold the paint, it splits them (`Soup.refined`); the line between the
room's two colours is cut into the mesh (`Soup.cut`).

| On the GPU | Baked | Shared |
|---|---|---|
| Textures of its own | 447 MB | 4 MB (curtains and glass) |
| Textures of the kit | | 66 MB, once for the village; 8 MB if the bar is there |
| Meshes, all levels | 56 MB | 40 MB |

(Counted from the files: a byte a texel with mips, 68 bytes a vertex.) Props,
furniture, trees and ground are the same in both scenes and not counted.

What it gives up: stains, drips and cracks finer than the vertices (about 5 cm),
the chipped edges of the timber close up, and the nails in the gable. Decals can
bring back the ones that matter.

A further house costs its mesh. `homestead.py` can make any house baked the same
way into one of the kit's; the numbers that know this house are at its top and
in `wall_piece`.

## Limits

- The bar has one level of detail: fine for one bar, not yet for a street of houses.
- The bar's doors do not open and there is no room inside, only the shallow bar
  behind the hatch.
- Up close a shared texture has no drips or stains of its own where the
  homestead's baked walls do: that is what decals are for.
- `standard_building.frag` has not been timed on a real GPU.

The building shader's test: `render.building_shader`.
