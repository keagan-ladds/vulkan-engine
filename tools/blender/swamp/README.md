# Swamp foliage (Blender)

Plants of an African swamp (the Okavango Delta) as game meshes: papyrus, reeds,
bulrushes, sedges, floating grass and water lilies as grass tufts, and the
first four also as whole plants for near the camera; fan palms, wild date
palms, the island fringe's evergreens, the water fig and drowned trees as
foliage, the trees cut down from scanned ones. The research, the species and the budgets are in
[docs/23-swamp-foliage.md](../../../docs/23-swamp-foliage.md).

The set uses the jungle's and the savanna's tools (`../jungle`, `../savanna`):
`swamp.py` names the set `swamp` (which names every texture, material and
folder), adds its own drawn sprites, atlases, baked cards, grasses and
species, and calls them. Exports are reproducible.

## Run

```sh
cd tools/blender/swamp
python3 ../homestead/fetch_assets.py --manifest ../jungle/assets.json    # Poly Haven scans, once
python3 ../homestead/fetch_assets.py --manifest ../savanna/assets.json
python3 scans.py fetch               # the two scanned trees from Poly Haven (2k glTF, 4k bark maps; about 190 MB)
python3 scans.py wood                # the scans' trunks, decimated for three levels (cached)
python3 scans.py bake                # sixteen branch units photographed from the scans
python3 swamp.py atlas --sheet       # the atlases, with a contact sheet of each
python3 swamp.py bake                # papyrus heads, fan leaves, clumps, lily rafts and fronds to cards (minutes)
python3 swamp.py atlas               # again, now with the baked cards
python3 swamp.py shots --sheet swamp_plants      # one picture per plant and a sheet of them all
python3 swamp.py export              # game models, textures and materials -> sandbox/assets/{models,textures,materials}/swamp
python3 game_scene.py --preview map.png          # terrain/swamp_delta.png and scenes/swamp_foliage.json; a map of the zones
```

Everything made on the way lands in `.cache/` (git-ignored).

## Files

| File | What it does |
|---|---|
| `swamp.py` | The set: painted sprites (lily pads and petals, reed plumes, the bulrush's head), modelled papyrus heads and fan palm leaves, the atlases, the baked cards, the seven grasses and the eleven species; commands `atlas`, `bake`, `shots`, `export`. |
| `scans.py` | Scanned trees as game trees: reads a Poly Haven tree, sorts it into trunk, twigs and leaves, groups the leaves into branch units by twig, photographs units into cards, decimates the trunk, and builds a tree of them (`tree`). Commands `fetch`, `stats`, `bake`, `wood`. |
| `game_scene.py` | The sandbox scene and its heightmap: channels, lagoons, floodplain and islands, the water, and every plant zoned by the ground's height against the water level. |

## Floating plants

Grass that grows in water (`GrassLayer::inWater`) roots on the bed. A floating
plant therefore needs a bed at a known depth:

- **Water lilies**: the tuft's pads lie `LILY_DEPTH` (0.5 m) above its root.
  `game_scene.py` gives every lagoon a flat shelf at exactly that depth, and
  the lily layer grows only in water 0.47 to 0.53 m deep, with no height
  variation, tilt or sway. Change `LILY_DEPTH` in both files together.
- **Hippo grass**: a tuft about 2.3 m tall on a shelf 1.15 m down along the
  channels, so its top metre stands out of the water.

## Scanned trees

`scans.py` expects a tree as Poly Haven's `island_tree_01` and `_02` are made:
one mesh whose materials are a trunk (a photogrammetry surface with its own
unwrap), twigs (tubes) and leaves (small meshes), with the leaves' cut-out in
`<model>_leaves_alpha_2k.png`. `python3 scans.py stats MODEL` says what it
finds. A tree built another way (leaves on cards, no twig tubes) will not
convert.

The scan's own UVs and normals are kept on the trunk (`Mesh.n` carries known
normals through the exporter), so its bark photograph fits. A felled tree's
stump is a plain tube and takes a tiling bark instead (`STUMP_BARK`).
