# Jungle foliage

The plants for a second biome, an African lowland rainforest: built in Blender
as game meshes, rendered there first, then exported to the sandbox, where
`scenes/jungle.json` grows a forest of them ("In the game" below). The savanna
keeps its own plants (`tools/foliage/`); swamp and desert sets are meant to
follow the same way.

- Tools: `tools/blender/jungle/` (`README.md` there has the commands).
- Pictures: `docs/screenshots/jungle/`.
- In the game: `models/jungle/`, `textures/jungle/`, `materials/jungle/`,
  `scenes/jungle.json` (all under `sandbox/assets/`).

## Which forest

"African jungle" means the Guineo-Congolian rainforest: the Congo Basin and the
coastal forests from Gabon and Cameroon west to Sierra Leone. Its structure is
what the plant list has to reproduce:

| Layer | Height | What it looks like |
|---|---|---|
| Emergents | 40-60 m | A few giants standing clear of the canopy, on plank buttresses |
| Canopy | 25-40 m | A closed roof of crowns; straight, branchless boles below it |
| Understory trees | 10-25 m | Thin trees waiting for a gap; pioneers where a gap has opened |
| Shrubs and saplings | 1-5 m | Sparse in deep shade, thin-stemmed, with big dark leaves |
| Ground herbs | 0-3 m | Carpets of giant herbs wherever light gets in; ferns; aroids where it is wet |
| Climbers | all | Lianas from the ground to the crowns; climbing palms |

Field studies split the trees the same way: treelets under 10 m, understory
trees of 10-20 m, lower canopy 20-30 m and upper canopy above 30 m ([Rabi plot,
Gabon](https://pmc.ncbi.nlm.nih.gov/articles/PMC4871370)).

Two things set this forest apart from an Amazonian or Asian one, and both are
in the list:

- **Forests of one tree.** *Gilbertiodendron dewevrei* (limbali) forms stands
  where 50 to 90 % of the trees are that one species, over large areas from
  Nigeria to the eastern Congo; its deep shade keeps other trees from
  regenerating under it ([Heimpel et al. 2024](https://iris.unito.it/retrieve/3fe66be2-be85-4753-a683-460c47bc8207/Heimpel.etal.2024_Gilbertiodendron.pdf),
  [Nouabalé-Ndoki study](https://biology.ed.ac.uk/sites/default/files/2024-06/A%20study%20of%20monodominant%20Gilbertiodendron%20dewevrei%20forest%20in%20the%20Nouabal%C3%A9-Ndoki%20National%20Park%2C%20Republic%20of%20Congo.pdf)).
- **Forests with a floor of giant herbs.** "Marantaceae forest" has an open
  canopy over a continuous layer of two-to-three-metre herbs of the arrowroot
  and ginger families (*Megaphrynium macrostachyum*, *Haumania*, *Aframomum*)
  and almost no young trees ([review](https://pmc.ncbi.nlm.nih.gov/articles/PMC4237126),
  [Congo Basin dominance states](https://hal.umontpellier.fr/hal-02586110/document)).
  *Megaphrynium* is an unbranched herb 1 to 2.5 m tall with large oval leaves;
  *Haumania* is a wiry vine.

The rest of the list (kapok, umbrella tree, oil and raffia palms, the ferns and
aroids) is the standard picture from floras and field guides of the region; it
was not checked against a survey for this document.

## The plants

Chosen so that each layer has its most recognisable member, and so that every
silhouette is different. "Built" = modelled and rendered in this stage.

| Plant | Species | Layer | Why it is in | Built |
|---|---|---|---|---|
| Kapok | *Ceiba pentandra* | Emergent | The giant of the forest: grey column, plank buttresses, flat wide crown | yes |
| Limbali | *Gilbertiodendron dewevrei* | Canopy | The tree whole forests are made of: dense dark dome of big hanging leaves | yes |
| Umbrella tree | *Musanga cecropioides* | Understory / pioneer | First tree back in every gap and along every road: stilt roots, half-metre hand-shaped leaves | yes |
| Oil palm | *Elaeis guineensis* | Palm | Native here; forest edges, river banks, old village sites | yes |
| Shade shrub | *Rinorea*, *Psychotria*, saplings | Shrub | The thin dark shrubs of the forest floor | yes |
| Arrowroot thicket | *Megaphrynium macrostachyum* | Herb | The giant-herb floor of open forest | yes |
| Wild ginger | *Aframomum* spp. | Herb | Grows with the arrowroots; leaning feathered canes | yes |
| Sword fern | *Nephrolepis biserrata* | Herb | The common big fern of gaps, logs and palm crowns | yes |
| Swamp arum | *Cyrtosperma senegalense*, *Anchomanes* | Herb | Arrow-leaved aroids of wet ground | yes |
| Raffia palm | *Raphia* spp. | Palm | Swamp forest; the longest leaves of any plant (also the swamp biome's) | yes |
| Wild banana | *Ensete gilletii* | Herb | Paddle leaves in clearings and on slopes | yes |
| Lianas | *Landolphia* and others | Climber | Loops and hanging stems between trunk and crown | next |
| Strangler fig | *Ficus* spp. | Canopy | Lattice of roots round a host trunk | next |
| Dragon tree | *Dracaena arborea* | Understory | Tufts of strap leaves on bare forked stems | yes |
| Feather-leaved canopy tree | *Piptadeniastrum africanum* | Emergent | Flat crown of fine twice-feathered leaves; huge thin buttresses | next |
| Stilt-rooted riverside tree | *Uapaca guineensis* | Canopy | Stands on a cone of stilt roots along rivers (also the swamp biome's) | next |
| Rattan | *Laccosperma*, *Eremospatha* | Climber | Spiny climbing palms | later |
| Tree fern | *Alsophila manniana* | Understory | Wet ravines and mountain forest | later |

## How they are made

The aim is photographic leaves on meshes a game can draw by the thousand.

1. **Leaves are scans.** Poly Haven (CC0) has photogrammetry scans of plants of
   the right families: an arrowroot-family *Calathea* for the giant herbs, a
   *Pachira* (the kapok's own subfamily) for the hand-shaped leaves, an aroid,
   a fern, broad tree leaves. `leaves.py` cuts each leaf out of its scan with
   its normal and roughness maps, turns it stalk-down, and packs them into
   atlases. Palm leaflets and banana leaves have no scan; they are drawn.
2. **Big leaves are meshes.** A leaf longer than a hand is a strip of quads
   bent along its midrib and folded across it, mapped to its picture: 8 to 30
   triangles. Stalks are three-to-five-sided tubes.
3. **Crowns are baked sprays.** A tree's twig with its fifteen leaves, and a
   palm frond with its two hundred leaflets, are modelled in full, laid flat
   and rendered from above into colour, normal and occlusion pictures
   (`bake.py`). The tree then carries each spray as one folded card.
4. **Wood is the tree generator's.** Trunks and branches come from the
   skeleton code of `tools/foliage/treegen.py` (space colonisation, pipe-model
   radii) with scanned bark; buttresses and stilt roots are added as their own
   pieces.
5. **Rendered as built.** The look-dev pictures show the game mesh itself, with
   the alpha test and the per-leaf vertex colours the engine uses, under a
   forest HDRI in Cycles. What is not in them cannot be lost on import.

6. **Light through the leaves.** A leaf lit from behind glows; without that a
   forest seen against the light is black. The leaf material sends 35 to 45 %
   of the light through, tinted by the albedo lifted about twice and pulled
   toward yellow-green (thick understory leaves less than thin canopy leaves).
   The engine's standard material has the same control
   (`StandardMaterial::setTranslucency`, read from a glTF's
   `KHR_materials_diffuse_transmission`), so it carries over on import.

`scene.py` scatters all of them along a trail for a look at them together:

![A trail through the forest](screenshots/jungle/jungle_scene.jpg)

## Budgets

Triangles of the three levels of detail (variant 1; the pictures show the
first). A lower level keeps a share of the leaves, each a little larger, and
simpler wood. Beyond the last level a tree or palm is drawn as an impostor the
engine bakes itself; the understory plants are not, since they are never drawn
far enough away to need one. An impostor atlas is 3072 x 3072 with an albedo
and a normal image, about 100 MB of video memory uncompressed, and each variant
of each layer (and of its stump) has its own.

| Plant | Triangles (level 0 / 1 / 2) | Height | Variants | Atlas |
|---|---|---|---|---|
| Arrowroot | 888 / 400 / 56 | 2.3 m | 3 | understory |
| Swamp arum | 560 / 170 / 72 | 1.4 m | 3 | understory |
| Sword fern | 600 / 272 / 80 | 0.9 m | 3 | understory |
| Wild ginger | 2,304 / 1,632 / 408 | 2.8 m | 3 | understory |
| Shade shrub | 1,696 / 1,288 / 264 | 3.2 m | 3 | understory, bark |
| Wild banana | 704 / 236 / 92 | 5.7 m | 3 | palm |
| Oil palm | 2,203 / 1,058 / 201 | 13.8 m | 3 | palm, bark |
| Raffia palm | 1,600 / 725 / 105 | 12.5 m | 3 | palm, bark |
| Dragon tree | 2,942 / 1,386 / 442 | 7.3 m | 3 | palm, bark |
| Umbrella tree | 8,716 / 4,032 / 642 | 13.9 m | 3 | canopy, bark |
| Limbali | 7,900 / 3,990 / 1,137 | 25.7 m | 3 | canopy, bark |
| Kapok | 9,903 / 5,127 / 1,697 | 40.3 m | 2 | canopy, bark |

Three leaf atlases of 2048 px (understory, canopy, palm), each with a normal
and an occlusion/roughness map, serve every plant; bark is three tiling scans
at 1024 px in the game. The plants with a trunk also carry a collider (a prism
round the trunk) and a stump model for the chopped state.

![Each plant next to a 2 m pole](screenshots/jungle/jungle_sheet.jpg)

Three leaf atlases of 2048 px (understory, canopy, palm), each with a normal
and an occlusion/roughness map, serve every plant; bark is six tiling scans.

## In the game

`export.py` writes every plant as `models/jungle/<name>.gltf` the way
`tools/foliage/treegen.py` writes the savanna's trees (variants side by side,
`<Name>_LOD0..2`, `<Name>_COL`, `<name>_stump.gltf`), the atlases and bark
photos to `textures/jungle/` and a material file per atlas and bark to
`materials/jungle/`. Leaves are alpha-tested, coloured per leaf by vertex
colour, and translucent (`translucency` 0.5 to 0.6), so they glow against the
light as in the look-dev.

**Wind.** Every vertex carries the engine's painted wind weights
([06-world.md](06-world.md)), written by `plants.py` as it builds: wood has
no flutter, a blade's flutter grows from 0 at its stalk to 1 at its tip and
edges, and each of these swings as one branch with its own phase: a cane or
stalk with its blade (arrowroot, arum, banana), a ginger cane or shrub twig
with its leaves, a palm or fern frond, an umbrella tree branch or dragon tree
fork with its rosettes. A big tree's limbs and sprays sway more the further
they are from the bole, in a wave that runs round the crown, and nothing
below the crown moves. The scene's layers set a small whole-plant bend
(`windSway`), the branch sway (`windBranch`) and the leaf flutter
(`windFlutter`).

`game_scene.py` writes `scenes/jungle.json`: a terrain whose ground is leaf
litter, a foot trail, damp air (`SceneLook`: fog and sun shafts) and one
`FoliageType` layer per plant. Kapoks stand about 50 m apart, the canopy of
limbali, umbrella trees and palms fills in between them (each layer `avoid`s
the bigger ones), and the understory grows in thickets. The trees can be
chopped (`ChoppableTree`, with their stumps); the herbs have no collision.

```bash
cd build/bin
SAVANNA_SCENE=scenes/jungle.json ./savanna
# one frame from a camera, without a window:
SAVANNA_SCENE=scenes/jungle.json SAVANNA_POSE=-55,0,22,-60,8 VE_HEADLESS=1 VE_CAPTURE=jungle.png VE_CAPTURE_FRAME=20 \
VE_BENCH=4,24 SAVANNA_HUD=0 xvfb-run -a ./savanna
```

![The trail in the sandbox](screenshots/jungle/jungle_game_trail.jpg)

![Further along the trail](screenshots/jungle/jungle_game_bend.jpg)

Both are frames of the sandbox on a software renderer (no ray tracing), from
the player's eye where the scene starts and further along the trail
(`game_scene.py --start 52,9,250` moves the start).

**Cost.** The map is 1 km across because a forest is dense everywhere: the
layers ask for a few hundred thousand plants on a square kilometre, most
of them ferns and arrowroot. On the software
renderer (4 cores) a frame from the trail start takes about 79 s at 960 x 540:
sun shadows 53 s, motion vectors 17 s, opaque 9 s. The shadows are not a matter
of how many plants cast them: with the shadow distances cut from 160 m and 50 m
to 60 m and 15 m a third as many are drawn and the pass still takes 35 s, which
points at the crowns overhead filling the near cascades many leaf cards deep.
`SAVANNA_SHADOW_RES=1024` halves the cascades' side (default 2048) for runs
where that matters more than shadow detail, and `SAVANNA_VELOCITY=0` drops the
motion vector pass. A view from above the canopy sees every tree to the view
distance and is heavier still. None of that has been measured on a GPU yet.

Memory, same run: 6.8 GB, of which 3.8 GB is video memory, nearly all of it
the 34 impostor atlases of the tree and palm layers and their stumps.

The testbed's `render.jungle_plants` checks every model: variants, three
lighter levels, translucent leaves, colliders on trunks only.

### Grass

The forest floor has four grasses, each a `GrassLayer`
([docs/06-world.md](06-world.md)) in patches of noise:

| Layer | Species | Size | Where |
|---|---|---|---|
| Basket grass | *Oplismenus hirtellus* | 0.14-0.26 m, a creeping mat of short broad leaves | Over much of the floor |
| Forest sedge | *Scleria*, *Mapania* | 0.4-0.7 m, long dark blades arching to the ground | Clumps |
| Forest grass | *Leptaspis zeylanica*, *Olyra latifolia* | 0.6-1.0 m, wide short leaves under thin spikes | Clumps |
| Palm grass | *Setaria megaphylla* | 1.3-1.9 m, long broad pleated leaves | Stands, tens of metres apart |

They are made by the savanna's grass tools
([docs/21-savanna-foliage.md](21-savanna-foliage.md), `tools/blender/savanna`:
`sprays.py` bakes each tuft to a card, `grasses.py` builds the game tuft), with
green, broad blades, on an atlas of their own (`forest`). So their files are
with the savanna's: `models/savanna/grass_<name>.gltf` and
`textures/savanna/savanna_grass_forest.png`. A tuft is five cut-out cards to
10 m and three to 26 m; past that it is seven, then four plain broad blades
with no texture and nothing cut out, so far grass does not break into
speckle. The trail keeps grass off itself (`FoliageExclusion`). Grass does not
keep off trunks: a tuft can stand against a tree's foot.

`render.jungle_plants` also checks that the scene has the four layers and that
each model is cards, then untextured far blades.

## Not done yet

- A jungle biome inside the main world (`scenes/savanna.json` still grows the
  old procedural jungle trees where its "Jungle" biome is): the layers of
  `scenes/jungle.json` can be copied there with `"biomes": "Jungle:1"`.
- Frame time on a real GPU, and tuning from it: view distances, the level
  thresholds, fewer and larger leaf cards in the shadow maps.
- Cooked impostors: they are baked when the scene loads (minutes on a
  software renderer, the first time). A `<model>.gltf.model` with
  `{"impostor": true}` cooks them; tried, but not compared for cost yet.
- Impostor memory: stumps inherit their tree's impostor, and every atlas is
  the same size whatever the plant. Neither can be set per layer yet.
- The plants marked "next" and "later" above (lianas, strangler fig and two
  more canopy trees).
- Leaf scans are 2k; hero close-ups would want the 4k files.
