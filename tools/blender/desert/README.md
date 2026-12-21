# Namib desert (Blender and scene tools)

The Namib desert biome: its ground, dunes and a first pass of plants (the savanna's models), as game
assets. The research, the plant list, the budgets and the build order are in
[docs/22-desert-foliage.md](../../../docs/22-desert-foliage.md). The tools follow the
savanna's ([../savanna](../savanna/README.md)) and reuse its rocks.

## Run

```sh
cd tools/blender/desert
python3 ground.py          # Poly Haven sand, gravel and riverbed scans -> sandbox/assets/textures/desert (once; no Blender)
python3 game_scene.py      # the dune heightmap and sandbox/assets/scenes/desert_foliage.json
python3 game_scene.py --preview dunes.png   # also a shaded picture of the heightmap
```

Downloads land in `.cache/` (git-ignored).

| File | What it does |
|---|---|
| `ground.py` | Fetches six Poly Haven (CC0) ground scans (red dune sand, gravelly sand, sandy gravel, stony ground, cracked clay, granite) and writes their maps as terrain materials, with `ground.json` (source, metres a repeat). It also composes `dune_ripples`: the red sand with wind ripples 12 cm apart laid over it, for the dunes' gentle flanks |
| `game_scene.py` | Writes `terrain/desert_dunes.png` (16-bit heights, 1537 x 1537 over 1536 m: 1 m a sample) and the scene |

The landscape is modelled on the Sossusvlei: a sea of red sand in the south-west
whose edge runs diagonally across the map, a gravel plain in the north-east, a
dry river crossing the plain from the east and dying in a white clay pan walled
in by dunes, with dead camel thorns standing on it, and a granite inselberg on
the plain.

The dunes are generated, not sculpted. Linear dunes 270 m apart run north to
south, their crests snaking, branching and rising and falling, higher (24 to
62 m) the deeper into the sea; three star dunes (80 to 110 m) stand among them,
each a peak with three or four sinuous arms. Small dunes cross their flanks and
a sheet of sand lies between them. Then the sand slides wherever it stands
steeper than its angle of repose (32 degrees), coarse to fine (8, 4, 2 and 1 m)
so that it can move tens of metres, which is what makes the slip faces. The
terrain paints the slopes gentler than about 27 degrees with the rippled sand
and the slip faces with plain sand, so the ripples stop where the slip faces
start, as they do in the Namib. The inselberg is a few granite domes run
together, split by clefts along its joints, bare rock to the top with grit and
fallen blocks round its foot. The testbed's `render.desert_ground` checks the
heightmap and the ground maps.
