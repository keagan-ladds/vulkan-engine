# Jungle foliage (Blender)

Plants of the African rainforest as game meshes, built and rendered in Blender
(`bpy` as a Python module, Cycles on CPU). The species, the method and the
budgets are in [docs/20-jungle-foliage.md](../../../docs/20-jungle-foliage.md).

`export.py` and `game_scene.py` put them in the sandbox: models, textures,
materials and the scene `scenes/jungle.json`.

Another plant set uses the same tools: `tools/blender/savanna` sets `leaves.SET`
(which names every texture, material and folder), its own scans, drawings and
atlases, and its own species, then calls these. A set's exports are
reproducible: run twice, they give the same bytes.

## Run

```sh
cd tools/blender/jungle
python3 ../homestead/fetch_assets.py --manifest assets.json   # Poly Haven scans, once (about 450 MB)
python3 bake.py                  # sprays and fronds to cards, then the atlases (about 4 minutes)
python3 leaves.py --sheet        # the atlases alone, with a contact sheet of each
python3 pack.py                  # the leaves the plants use, in the one atlas the game reads (about a minute)
python3 lookdev.py --sheet       # one picture per plant and a sheet of them all
python3 lookdev.py kapok --seeds 1,2,3 --quality draft
python3 scene.py                 # the plants together: a trail through the forest
python3 export.py                # game models, textures and materials -> sandbox/assets (no Blender needed)
python3 game_scene.py            # sandbox/assets/scenes/jungle.json
```

`HOMESTEAD_THREADS=4` uses four cores. Everything made lands in `.cache/`
(git-ignored): `textures/` the atlases, `bakes/` the baked cards, `renders/`
the pictures.

**Without the scans**, models still export: `export.py --no-textures` needs only
the committed `sprites.json` (each leaf's proportions, outline and place in the
atlas). To repack the atlas without them, give `pack.py` the three atlases it
is made from, which the game used until they were merged and git still has:

```sh
mkdir -p .cache/three
for a in canopy palm understory; do for m in albedo.png normal.jpg orm.jpg; do
  git show f8fb888:sandbox/assets/textures/jungle/jungle_${a}_$m > .cache/three/jungle_${a}_$m
done; done
python3 pack.py --from .cache/three && python3 export.py
```

## Files

| File | What it does |
|---|---|
| `assets.json`, `assets.lock.json` | The Poly Haven scans used (leaves, bark, ground, skies), pinned by hash. |
| `leaves.py` | Cuts leaves out of the scans, turns them stalk-down and packs the three atlases (albedo with alpha, normal, occlusion/roughness). |
| `bake.py` | Models a leafy twig or a palm frond in full and bakes it top-down to one card of the atlas. |
| `plants.py` | The plants: one function per species, a seed per variant. Leaves are bent strips, wood comes from `tools/foliage/treegen.py`. Each vertex gets wind weights as it is built (`Mesh.shoot`, `Mesh.field`): what swings as one branch, and where leaves flutter. |
| `cards.py` | Cuts leaf cards to their leaf's outline, with the vertices they have anyway: less empty card to draw and trace. |
| `pack.py` | Packs the three atlases' leaves by those outlines into the shared `jungle_leaves` atlas (pixels copied, not resampled) and writes `sprites.json`. |
| `sprites.json` | Written by `pack.py`, committed: every leaf's proportions, outline and place in the shared atlas. |
| `lookdev.py` | Renders each plant alone next to a 2 m pole, labelled with its triangles and height. |
| `scene.py` | Scatters every plant along a forest trail for a look at them together. |
| `export.py` | Writes each plant as `models/jungle/<name>.gltf` (variants, three levels of detail, collider, stump unless the species is in `NO_STUMP`), the textures and the material files. Exporting a few species keeps the other rows of `jungle_plants.json`. |
| `game_scene.py` | Writes `scenes/jungle.json`: terrain, trail, air, one foliage layer per plant (`LAYERS`) and four grass layers (`GRASS`; the tufts are made by `../savanna/grasses.py`). |

## Add a plant

1. If it needs a new leaf, add a `sprite(...)` to `leaves.py` (a rectangle of a
   scan, or a drawn or baked source) and run `leaves.py --sheet` to check the
   cut-out.
2. Write its builder in `plants.py` under `@species(name, latin, layer, about)`.
   It receives a `Mesh` and a seeded `random.Random`; build with `blade`,
   `palmate`, `tube`, `wood` and `crown_cards`. For the wind, wrap what
   swings as one piece (a stalk and its blade, a twig and its leaves) in
   `with m.shoot(origin, reach):`; a blade built outside one swings on its own.
3. `python3 lookdev.py <name> --seeds 1,2,3 --quality draft` until it reads
   right, then add it to the table in the doc.
4. For the game: set `m.trunk` in the builder if it has one (collider and
   stump), run `export.py <name>` and add a layer to `LAYERS` in `game_scene.py`.

## Levels of detail

`plants.build_mesh(name, seed, lod)` builds level 0, 1 or 2 from the same
random numbers, so the levels are the same plant. The builders thin
themselves: `blade` and `palmate` leave out a share of the leaves
(`Species.lod`) and enlarge the rest, `tube` drops thin stalks (and a leaf's
stalk with its leaf) and sides, `wood` drops twigs.

Every jungle plant says what its levels spend with a `Level` each
(`@species(..., levels=)`): the share of leaves and their growth, quads along
and across a blade, sides and rings of the wood, the thinnest stalk and branch
kept. A species without them (the other plant sets') gets the general rules.
A flat card (`cols=1`) vanishes seen edge-on: keep two columns on large single
leaves such as palm fronds. After changing `segs`, run `pack.py` again: cards
with other outlines may need more room round a leaf. It says so and changes
nothing if the leaves no longer fit.

## The leaf material

Alpha test at one half (as the engine does), per-leaf vertex colour, and
light through the leaf: `TRANSLUCENCY` of the light goes through, tinted by
the albedo lifted `TRANSMIT_GAIN` times and pulled toward yellow-green (both
per atlas: thick understory leaves pass less than thin canopy leaves). That is
what makes a back-lit leaf glow instead of going black. The engine's
standard material has the same control (`StandardMaterial::setTranslucency`,
read from a glTF's `KHR_materials_diffuse_transmission`), so the look carries
over on import.
