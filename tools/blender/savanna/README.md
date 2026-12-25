# Savanna foliage (Blender)

Trees, shrubs, low plants, grasses and rocks of the East African thorn savanna as game
meshes, built and rendered in Blender (`bpy` as a Python module, Cycles on CPU).
The species, the method and the budgets are in
[docs/21-savanna-foliage.md](../../../docs/21-savanna-foliage.md).

These are a second plant set of the jungle's tools
([../jungle](../jungle/README.md)): `atlas.py` points them at the savanna
(`leaves.SET = "savanna"`, its scans, drawings and atlases), `flora.py` adds
its species, barks and layers. `export.py` and `game_scene.py` put them in the
sandbox: `models/savanna`, `textures/savanna`, `materials/savanna` and the
scene `scenes/savanna_foliage.json`.

## Run

```sh
cd tools/blender/savanna
python3 ../homestead/fetch_assets.py --manifest assets.json   # Poly Haven scans, once
python3 atlas.py --sheet         # drawn and scanned sprites -> the three atlases, with a contact sheet of each
python3 sprays.py                # twig sprays and grass tufts baked to cards, then the atlases again (about 5 minutes)
python3 shots.py --sheet savanna_plants              # one picture per plant, and a sheet
python3 shots.py lawn red_oat thatch --sheet grass   # a patch of each grass, as the game scatters it
python3 rocks.py --render --sheet rocks_sheet        # granite scans -> game rocks with baked normals (a minute; the renders two more)
python3 export.py                # game models, textures and materials -> sandbox/assets (no Blender needed)
python3 game_scene.py            # sandbox/assets/scenes/savanna_foliage.json
```

`HOMESTEAD_THREADS=4` uses four cores; `--quality draft` renders faster.
Everything made lands in `.cache/` (git-ignored).

## Files

| File | What it does |
|---|---|
| `assets.json`, `assets.lock.json` | The Poly Haven scans used (grass, shrub leaves, bark, ground, skies), pinned by hash. |
| `atlas.py` | Draws what no scan has (feathery thorn-tree leaves, thorns, galls, pods, aloe and sisal leaves, euphorbia skin, grass culms and seed heads), cuts the rest from the scans, and lays out the three 2048 px atlases: `thorn`, `broad`, `grass`. |
| `sprays.py` | Models a leafy twig or a whole grass tuft and bakes it to one card of the atlases (30 of them). |
| `flora.py` | The plants: one function per species, a seed per variant. Thorn trees lay their spray cards level in layers, broad-leaved trees hang them out; shrubs are stems with cards along them; the euphorbia is ribbed tubes, the termite mound a lumpy cone. |
| `grasses.py` | The eleven grasses (four of them tall, 1.1 to 3.4 m, on the `tall` atlas) and the jungle scene's four forest grasses (`forest` atlas) as `GrassLayer` tufts: five cards at level 0 (three leaning out, two upright), three at level 1, then far blades: seven and four plain broad blades with no texture or cut-out, in the cards' colours. `export.py --keep-cards` remakes only those and leaves the cards and their texture as they are on disk. |
| `blades.py` | Grass tufts of real blades (`models/savanna/blades_red_oat`, `blades_thatch`, `blades_tussock.gltf`): folded, drooping, tapering strips and seed stalks, coloured per vertex from green foot to straw tip, no texture. Plain Python (numpy), no Blender. For ground close to the camera, with `GrassLayer::bladeLight` 1 and `shadowLod` 1. |
| `rocks.py` | The rocks: Poly Haven's Namaqualand granite scans (40,000 to 110,000 triangles a scan) welded, closed and collapsed to five kinds' budgets (hard edges past 60 degrees), a normal map baked from the full scan onto level 0 in the scan's own UVs, colliders for the kinds big enough to stand against. A scan of several pieces gives a variant per piece. |
| `shots.py` | Look-dev pictures: each plant alone by a 2 m pole, each grass as a scattered patch. |
| `export.py` | The plants through the jungle's exporter; the grasses as `models/savanna/grass_<name>.gltf`; the grass atlas with its baked occlusion multiplied in (`savanna_grass_tufts.png`, the grass shader has no occlusion map); the rocks as `models/savanna/rock_<kind>.gltf` with tangents (the baked normal map's frame), and a material per scan: its colour, occlusion/roughness and baked normal maps. |
| `game_scene.py` | Writes `scenes/savanna_foliage.json`: terrain, dry river with its banks, a track, 28 foliage layers (6 of them rocks) and 7 grass layers. |

The thicket (`flora.thicket`) is built the other way round from the other shrubs: a lumpy opaque body, covered with
the kit's own leafage tile, under cards that each hold a whole mass of sprays (`export.write_thicket_atlas`, drawn
from the broad-leaf atlas). The open shrubs show sky between their stems and vanish at a hundred metres; it stays a dark
clump to the horizon. Use it for scrub that is looked at from far off, the others where the player walks.

The camp thorn (`flora.camp_thorn`) is the one tree meant to be looked up into from below. Its limbs are splines drawn
by hand (`CAMP_LIMBS`), only the twigs grow by rule, into the pads of `CAMP_PADS`; `gnarled_wood` gives its bark ridges,
hollows and collars where a branch leaves. Two variants, one the other way round. It reads the thorn atlas and a bark the
kit has, through materials of its own (`savanna_leaf_camp`, `savanna_bark_camp`), so it costs no texture memory.

## Budgets

Triangles at the three levels of detail (`export.py` prints them):

| Kind | Level 0 | Level 1 | Level 2 |
|---|---|---|---|
| Large trees | 3,400 to 7,900 | 1,300 to 3,500 | 450 to 1,100 |
| Camp thorn (`flora.camp_thorn`) | 17,900 | 9,200 | 2,200 |
| Small trees | 700 to 1,500 | 450 to 550 | 60 to 200 |
| Shrubs | 400 to 1,500 | 250 to 1,000 | 70 to 330 |
| Low plants | 120 to 500 | 60 to 300 | 15 to 50 |
| Grass tufts | 32 to 40 | 6 to 8 | 4 |
| Blade tufts | 2,500 to 3,000 | 350 to 500 | 70 to 90, then 10 to 20 |
| Rocks | 120 to 2,500 | 40 to 850 | 16 to 260 |

The testbed's `render.savanna_plants` holds them to 8,000 / 2,500 / 1,600 /
600 / 48 at level 0, and each rock kind to its own (`rocks.KINDS`). Twigs thinner than a few centimetres are left to the
spray cards (`_tree`'s `min_radius` grows with the trunk and the level).
