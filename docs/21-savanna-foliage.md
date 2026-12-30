# Savanna foliage

What an East African savanna is made of, which plants a savanna biome needs to
be recognised as one, and how each is built with the tools the jungle set
already uses ([20-jungle-foliage.md](20-jungle-foliage.md)). The research comes
first; [What was built](#what-was-built) says what exists now: 22 plants and 7
grasses in `tools/blender/savanna` and the sandbox scene
`scenes/savanna_foliage.json`. The savanna the game has today
is four generated plants (`tools/foliage/treegen.py`: umbrella thorn, fever
tree, baobab, bush) with drawn textures, and procedural grass blades.

How to read it: figures with a link come from that source's search summary (the
pages were not read in full). Figures marked † are general knowledge that no
source confirmed in this pass; check them against photographs before modelling.

## Which savanna

Africa has several savannas that look different from each other
([FAO ecological zones](https://www.fao.org/4/Y1997e/y1997e0h.htm)):

| Type | Where | Look |
|---|---|---|
| **Acacia-Commiphora bushland and grassland** | East Africa and the Horn: Serengeti, Mara, Tarangire, Tsavo | Flat-topped thorn trees over grass, open plains, thicket on ridges |
| Miombo woodland | South-central Africa (Zambia, Tanzania, Mozambique) | Near-closed *Brachystegia* woodland to about 30 m; broad leaves, no thorns |
| Mopane woodland | Hot valleys of the south (Zambezi, Limpopo) | One tree with butterfly-shaped leaves, as scrub or tall woodland |
| Sudanian woodland | The belt south of the Sahel | *Isoberlinia*, *Combretum*, *Anogeissus* over very tall grass |

Build the first: it is the picture "African savanna" brings to mind, and the
plants the game has already belong to it. The reference is the Serengeti-Mara
plains with their woodland edge
([Southern Acacia-Commiphora bushlands](https://Www.Wikipedia.org/wiki/Southern_Acacia-Commiphora_bushlands_and_thickets)).
Miombo and mopane are separate biomes for later, not variations of this one.

### Its structure

A savanna is a grassland with trees in it, and the plant list has to follow
that order of importance.

| Layer | Height | What it looks like |
|---|---|---|
| Large trees | 8-20 m | Scattered, each standing alone; flat or rounded crowns, bare trunk below the browse line |
| Small trees | 3-7 m | Thorn trees and corkwoods, many-stemmed, in loose groups; leafless for part of the year |
| Shrubs and thicket | 1-5 m | Clumps, not a layer: on ridges, round termite mounds, along drainage lines |
| Regrowth | 0.3-2 m | Thorn saplings held down by fire and browsing, dotted through the grass |
| Grass | 0.05-3 m | The biome itself: tufts with soil between them; height set by rain and grazing |

Five things make it read as a savanna, and each one is a placement rule as much
as a model:

- **Grass first.** The plains are treeless except for an occasional thorn tree
  or desert date; trees gather on ridges and along water
  ([IntechOpen chapter](https://www.intechopen.com/online-first/82828)).
- **Three grass heights, by rainfall.** In the Serengeti the dry south-east is
  short grass (*Sporobolus ioclados*), the centre mid-height (*Themeda
  triandra*, *Digitaria macroblephara*, *Pennisetum mezianum*), the wetter
  north tall (*Hyparrhenia filipendula*, *Themeda*, *Sporobolus pyramidalis*,
  *Heteropogon contortus*)
  ([grassland survey](https://britishecologicalsociety.org/applied-ecology-resources/document/19850780446)).
- **Grazing makes lawns.** Heavily grazed patches turn into short, dense
  "lawn" grasses next to ungrazed tussocks
  ([grazing lawn study](https://www.frontiersin.org/articles/10.3389/fevo.2020.613835/full)),
  and grazing removes the fuel that fire needs
  ([grazing and fire](https://par.nsf.gov/biblio/10513496-grazing-herbivores-reduce-herbaceous-biomass-fire-activity-across-african-savannas)),
  so short, tall and burnt patches lie side by side.
- **Islands.** Rock outcrops (kopjes) carry their own trees: more evergreen,
  fewer spines than the plain around them
  ([kopje study](https://research.wur.nl/en/publications/rocky-outcrops-form-islands-of-high-and-unique-tree-biodiversity-/)).
  Termite mounds hold the fire-shy plants, such as *Grewia* and the candelabra
  euphorbia, that the open ground does not
  ([termite mounds](https://agris.fao.org/search/es/records/65dec4bf0f3e94b9e5d117e9)).
  Rivers have a strip of real forest
  ([Serengeti plants](https://oneserengeti.commons.gc.cuny.edu/plants/)).
- **Two seasons, two colours.** Green in the rains; straw, gold and red-brown
  for the rest of the year †. Many of the small trees stand bare in the dry
  season †.

## The plants

"Have" is what the game has now. Order is the suggested build order within each
group.

### Trees

| Plant | Species | Size | Why it is in | Where it goes | Have |
|---|---|---|---|---|---|
| Umbrella thorn | *Vachellia tortilis* | 5-20 m; big ones flat-topped and wider than tall, small ones round ([SANBI](https://pza.sanbi.org/node/9642), [Useful Tropical Plants](https://tropical.theferns.info/viewtropical.php?id=Acacia+tortilis)) | The silhouette of the biome | Scattered on plains edge and woodland | Yes, to rebuild |
| Whistling thorn | *Vachellia drepanolobium* | To 6 m; thin, nearly leafless, covered in swollen black thorn galls ([Wikipedia](https://en.wikipedia.com/wiki/Whistling_thorn)) | Grows as whole fields of one tree; unlike anything else | Dense stands on flat clay ground † | No |
| Desert date | *Balanites aegyptiaca* | 8-12 m; round to flat crown, drooping twigs, long green spines; evergreen or nearly ([Feedipedia](https://feedipedia.review.fao.org/node/181), [Zoo Barcelona](https://zoobarcelona.cat/en/node/852)) | The lone tree of the open plain; green when the rest is bare | Singly on grassland | No |
| Corkwood | *Commiphora africana*, *C. schimperi* | 3-5 m †; stout pale trunk with peeling papery bark, bare most of the year † | The other half of "Acacia-Commiphora"; dominant in the eastern Serengeti ([Serengeti plants](https://oneserengeti.commons.gc.cuny.edu/plants/)) | Stony ridge tops, with gum acacia | No |
| Small thorn tree | *Senegalia senegal*, *Vachellia hockii*, *V. seyal* | 3-7 m †; several stems, open ragged crown | The bulk of the woodland by number ([CSIRO Wildlife Research](https://publish.csiro.au/WR/WR18001)) | Woodland, ridges, in groups | No (the bush is the nearest) |
| Stink-bark acacia | *Vachellia robusta* | Large †; upright spreading crown, not flat | The second big tree, so not every large tree is an umbrella ([CSIRO Wildlife Research](https://publish.csiro.au/WR/WR18001)) | Woodland, drainage lines | No |
| Fever tree | *Vachellia xanthophloea* | Tall †; smooth yellow-green bark | Marks water from far off | Swamp edges, river banks | Yes, to rebuild |
| Sausage tree | *Kigelia africana* | 8-25 m; dense round crown, hanging fruits 25-100 cm ([SANBI](https://pza.sanbi.org/node/10459), [Kew](https://adoptaseed.kew.org/seed/sausage-tree.html)) | The fruits are unmistakable; deep shade | River banks | No |
| Fig | *Ficus sycomorus* † and a rock fig | Wide, low-branching †; pale roots gripping rock | The big tree of rivers and kopjes ([Serengeti plants](https://oneserengeti.commons.gc.cuny.edu/plants/)) | River banks; cracks in kopjes | No |
| Candelabra euphorbia | *Euphorbia candelabrum* | To about 10 m †; a short trunk under a crown of upright green ribbed arms | A succulent tree: the kopje and termite mound marker | Kopjes, mounds, never in open grass | No |
| Baobab | *Adansonia digitata* | Have it | Not a Serengeti tree †, but the giant of the drier parts of the same zone † | A region of its own, a few per square kilometre | Yes |
| Dead tree | any of the above | | Elephants and fire leave standing dead trunks and fallen ones † | A few per hundred trees | Stumps only |

### Shrubs and low plants

| Plant | Species | Size | Why it is in | Where it goes |
|---|---|---|---|---|
| Sicklebush | *Dichrostachys cinerea* | 3-7 m, round crown about 3 m wide, thorny ([SANBI](https://pza.sanbi.org/node/10042)) | The standard thorny thicket shrub across Africa | Overgrazed ground, thicket edges |
| Croton | *Croton dichogamus* | Usually 2-5 m, pyramid-shaped or straggling ([Useful Tropical Plants](https://tropical.theferns.info/viewtropical.php?id=Croton+dichogamus)) | Pale leaves that turn orange †: colour in the thicket | Ridge thickets |
| Guarri | *Euclea divinorum* | 2-5 m †, dense, dark evergreen | Stays dark green through the dry season; forms thickets ([thicket study](https://academic.oup.com/jpe/article/5/4/400/908201)) | Drainage lines, mounds, thicket |
| Raisin bush | *Grewia* spp. | 1-3 m †, many thin stems | The termite mound shrub ([termite mounds](https://agris.fao.org/search/es/records/65dec4bf0f3e94b9e5d117e9)) | On and round mounds |
| Thorn regrowth | saplings of the thorn trees | 0.3-2 m | *V. hockii*, *V. seyal* and whistling thorn regenerate thinly through the grass ([IntechOpen chapter](https://www.intechopen.com/online-first/82828)) | Sparse, everywhere trees are near |
| Dwarf shrub | *Maerua subcordata* and the like | Under 0.6 m ([thicket study](https://academic.oup.com/jpe/article/5/4/400/908201)) | Breaks up the grass at knee height | Short-grass plains |
| Aloe and wild sisal | *Aloe*, *Sansevieria* † | 0.3-1 m | Succulent rosettes for rock and mounds † | Kopjes, mounds |
| Termite mound | not a plant | 1-3 m † | The thing the thicket clumps grow on | Every few hundred metres |

### Grasses

| Grass | Species | Size and look | Zone |
|---|---|---|---|
| Lawn grass | *Cynodon dactylon*, *Digitaria macroblephara*, *Sporobolus ioclados* | A few centimetres to ankle height †, dense, creeping ([lawn grass study](https://www.frontiersin.org/articles/10.3389/fpls.2014.00568/full)) | Short-grass plains; grazed patches anywhere |
| Red oat grass | *Themeda triandra* | 0.3-1.5 m tufts to 0.5 m wide; drooping wedge-shaped red-brown seed heads; leaves redden with age. About half the grass cover where grazing is moderate ([SANBI](https://pza.sanbi.org/node/11053), [Feedipedia](https://feedipedia.org/node/367), [species profile](https://www.mq.edu.au/__data/assets/pdf_file/0009/1342548/Themeda-triandra-BA.pdf)) | Mid and tall grass: the main one |
| Spear grass | *Heteropogon contortus* | 0.2-1 m; seed heads with long twisted awns that tangle ([SANBI](https://pza.sanbi.org/node/11956)) | Tall grass, mixed in |
| Thatching grass | *Hyparrhenia* spp. | 1-3 m canes with a reddish tinge; leaves 30-60 cm long, under 1 cm wide; loose feathery heads ([EcoCrop](https://ecocrop.apps.fao.org/ecocrop/srv/en/cropView?id=6826), [NSW WeedWise](https://weeds.dpi.nsw.gov.au/Weed/Thatchgrass), [ID sheet](https://environment.nt.gov.au/__data/assets/pdf_file/0006/407472/Thatch-grass-ID-sheet-2017.pdf)) | Tall grass; road and river edges |
| Dropseed | *Sporobolus pyramidalis* | Waist-high † tufts with narrow upright spikes | Tall grass |
| Wire grass | *Pennisetum mezianum* | Knee-high †, stiff branching stems | Mid grass on clay |
| Reeds and sedges | have them | | Water's edge |

## How they are made

The jungle's way (`tools/blender/jungle/`): game meshes generated in Blender,
three levels of detail, painted wind weights, rendered there first, then
exported. What changes for the savanna:

1. **Thorn tree crowns are baked sprays, laid flat.** An acacia leaf is a
   feather of feathers with leaflets a few millimetres long: no leaf meshes.
   A twig with its leaves, thorns and pods is modelled once, rendered from
   above into a card, and the crown is built from those cards lying nearly
   horizontal in two or three layers. The flat layers are what make the
   umbrella; the current generated acacia uses upright cards and reads as a
   ball. From below, the cards need to be seen through: low alpha coverage,
   sky between the leaves.
2. **The wood shows.** A savanna tree is half bare branch. Trunks and limbs
   keep the tree generator's skeleton, with more of the budget on wood than the
   jungle trees have, and the skeleton rules differ per tree: umbrella thorn
   forks low and spreads flat, corkwood is stout and stubby, whistling thorn
   is a thin stem with short side twigs carrying galls (small dark spheres,
   two triangles' worth each at distance).
3. **A browse line.** Nothing below about 2 m on a mature tree and a level
   underside to the crown †: animals eat everything they reach. It is a rule
   in the generator, not a model.
4. **Leafless variants.** Corkwoods and the small thorn trees need a bare
   dry-season variant; it is the same skeleton with the cards left off.
5. **Grass is tuft meshes on grass layers.** `GrassLayer` already draws a mesh
   per clump with levels of detail, two tints, a density and height mask, and
   wind. Each grass in the table is one tuft model: crossed cards of blades cut
   from a photograph, plus separate seed-head cards for red oat, spear and
   thatching grass, since the heads are what catch the light. One layer per
   zone (lawn, mid, tall), each mixing two or three tuft models. Soil has to
   show between tufts: tussock grass does not make a carpet.
6. **Seasons are tints.** One set of tuft and leaf textures in a neutral
   straw-green, with the layer's two tints carrying green (rains) or gold (dry).
   Dry season is the default: it is the expected look and what the current
   scenes are tinted for.
7. **Wind.** Grass moving in waves is the savanna's motion, and the grass
   layers do it now. Trees get painted weights as the jungle plants have:
   thorn tree crowns stiff with fluttering leaf cards, whistling thorn nearly
   rigid, tall grass heads the loosest thing in the scene.

### Source material

Only Poly Haven (CC0) is reachable from here. What it has that fits, from its
index on 2026-12-20:

| Asset | Use |
|---|---|
| `fever_tree_bark` (texture) | The fever tree's own bark |
| `bark_brown_01`, `bark_brown_02`, `tree_bark_03` (textures) | Rough dark bark for the thorn trees |
| `grass_bermuda_01` (model, 224 k triangles) | Bermuda grass is *Cynodon dactylon*, one of the lawn grasses: bake to cards |
| `grass_medium_01`, `grass_medium_02` (models, over 1 M triangles) | Blade shapes for mid-height tufts: bake to cards |
| `withered_grass`, `grass_ground`, `sparse_grass` (textures) | Dry grass ground between tufts |
| `dry_ground_01`, `mud_cracked_dry_03`, `dry_mud_field_001` (textures) | Bare soil, pans, dry river beds |
| `dead_tree_trunk`, `dry_branches_medium_01` (models) | Dead wood |
| `shrub_01` to `shrub_04` (models) | Leaf shapes for the broad-leaved shrubs (croton, guarri) |

It has no acacia leaf, thorn or pod, no corkwood bark and no euphorbia, so
those are drawn, as the jungle's palm leaflets were. Its Karoo set
(`quiver_tree`, `wild_rooibos_bush`, `crystalline_iceplant`) is South African
semi-desert: wrong here, useful for the desert biome.

## Budgets (proposed before building)

Taken from what the jungle set cost, not measured for these plants.

| Kind | Triangles, level 0 / 1 / 2 | Variants | Impostor |
|---|---|---|---|
| Large tree | 6,000 / 3,000 / 800 | 3 | Yes |
| Small tree | 2,500 / 1,200 / 400 | 3, plus bare | Yes |
| Shrub | 1,200 / 500 / 150 | 3 | No |
| Regrowth, dwarf shrub, aloe | 300 / 120 / 40 | 2 | No |
| Grass tuft | 40 / 16 / 6 | 2 per grass | No |

Two limits from the jungle work apply:

- **Impostor memory.** Every variant of every tree layer gets a 3072 x 3072
  atlas of about 100 MB, and its stump gets another. Nine tree kinds at three
  variants would be 27 atlases and as many again for stumps: over 5 GB. Either
  hold trees to two variants, or make the two engine changes noted in
  [20-jungle-foliage.md](20-jungle-foliage.md) first (no impostor for stumps;
  an atlas size per layer).
- **Shadow cost.** The jungle's frame time went to crowns overhead filling the
  near shadow cascades. A savanna has open sky over the camera almost
  everywhere, so it should cost far less; that is an expectation, not a
  measurement.

## Build order

1. **Grass**: lawn, red oat, thatching and spear grass tufts, and the three
   zone layers. This changes the biome more than any tree.
2. **The plains set**: umbrella thorn (rebuilt), desert date, whistling thorn,
   thorn regrowth, termite mound.
3. **The woodland set**: small thorn tree with a bare variant, corkwood,
   stink-bark acacia, sicklebush, croton, guarri, raisin bush.
4. **The water set**: fever tree (rebuilt), sausage tree, river fig.
5. **The kopje set**: candelabra euphorbia, rock fig, aloe and wild sisal.

## What was built

Everything in the tables above except the baobab (the game has one), the rock
fig, and reeds and sedges (the game has them). The tools are in
[tools/blender/savanna](../tools/blender/savanna/README.md).

![The grasses, as the game scatters them](screenshots/savanna/savanna_grass.jpg)

**Grass.** Eleven grasses (and four green forest grasses for the jungle scene,
[docs/20-jungle-foliage.md](20-jungle-foliage.md), made the same way on a `forest` atlas), each a `GrassLayer` tuft: five cards at level 0
(three leaning out of one foot, two crossed upright) and three at level 1; 32
to 40 and 6 to 8 triangles. Past 26 m the cards give way to **far blades**:
seven, then (past 60 m) four plain blades several times a real blade's width,
21 and 12 triangles, opaque and untextured, coloured by vertex from the foot
and the tips of the cards they replace. A card's blades are thinner than a
pixel out there, and the alpha cut-out turns them into speckle that crawls as
the camera moves; a few broad shapes with nothing to cut out stay whole pixels
and hold the field's colour. The layers set no `texture`, so every level draws
with its own material (`savanna_leaf_grass`, `savanna_grass_far`). Each card is a whole tuft baked
side-on in Blender (scanned dry blades, drawn culms and seed heads: rusty red oat
clusters, spear grass awns, dropseed spikes, thatching grass plumes). The lawn
adds a flat card of creeping grass seen from above. Four of the grasses are
tall, on an atlas of their own (`savanna_grass_tall.png`): golden bristle
grass (*Setaria sphacelata*, 1.1 to 1.7 m) in broad patches of the plain;
yellow thatching grass (*Hyperthelia dissoluta*, 2 to 3 m) in stands tens of
metres across; and by the river guinea grass (*Megathyrsus maximus*, 1.4 to
2 m) and elephant grass (*Cenchrus purpureus*, 2.4 to 3.4 m), both green.

**Greener by the river.** A `Floodplain` biome is painted 130 m wide along
the river with a 45 m falloff, its ground a greener colour. Every grass layer
names it in `tintBiomes` with a green `tintColor`
(`GrassLayer::tintBiomes`, [06-world.md](06-world.md)): the grass is tinted by
the biome's weight, so it is straw on the plain, green by the water and a
gradient across the falloff, with no extra layers. The tall river grasses,
whose cards are green already, take a lighter tint of their own instead.

![Golden bristle grass on the plain](screenshots/savanna/savanna_tall_grass.jpg)
![Thatching and elephant grass on the river bank](screenshots/savanna/savanna_river_grass.jpg) The grass shader reads only
the base colour, so the export multiplies part of the baked occlusion into the
grass atlas (`savanna_grass_tufts.png`).

![The plants, each by a 2 m pole](screenshots/savanna/savanna_plants.jpg)

**Plants.** Two variants of each tree, three of the shrubs and the commonest
small trees, three levels of detail each, from three 2048 px atlases:

- `thorn`: drawn feathery leaves, white thorns, whistling-thorn galls, pods and
  flower puffs, and twelve sprays baked from them;
- `broad`: scanned oval, small and narrow leaves, drawn aloe and sisal leaves
  and euphorbia skin, and nine broad-leaf sprays;
- `grass`: the blades, culms, seed heads and baked tufts above.

Thorn trees lay their sprays level in layers: that is what makes the flat
umbrella. Broad-leaved trees hang them out from the twigs. Twigs thinner than a
few centimetres are left to the spray cards, which is most of the saving: wood
was over half the triangles before. The candelabra's arms are jointed tubes of
star section mapped to a drawn rib; the termite mound is a lumpy cone of the
laterite scan with a turret or two, and has no stump. The look-dev renders are
the game meshes.

| Kind | Triangles, level 0 / 1 / 2 | Plants |
|---|---|---|
| Large tree | 3,400-7,900 / 1,300-3,500 / 450-1,100 | umbrella thorn, stink-bark, fever tree, desert date, sausage tree, fig, candelabra, dead tree (1,500) |
| Camp thorn | 17,900 / 9,200 / 2,200 | one tree to stand under, not to scatter: its limbs and pads of leaves are drawn by hand |
| Small tree | 700-1,500 / 450-550 / 60-200 | small thorn (and bare), corkwood (and bare), whistling thorn |
| Shrub | 700-1,500 / 450-1,000 / 70-330 | sicklebush, croton, guarri, raisin bush, thicket (its level 2 has about 200) |
| Low | 120-500 / 60-300 / 15-50 | thorn sapling, dwarf shrub, aloe, wild sisal, termite mound |

The fig and sausage tree are over the proposed 6,000 at level 0 (7,800 and
7,900): big round crowns need more cards than a flat one. Trees have two
variants, not three, for the impostor memory reason above.

![The rocks, each kind by a 2 m pole](screenshots/savanna/savanna_rocks.jpg)

**Rocks.** Granite, from Poly Haven's scans of Namaqualand (South Africa): the
rounded, exfoliating boulders of a kopje, the rock island that breaks the plain.
`rocks.py` collapses each scan (40,000 to 110,000 triangles) to a game budget
and bakes a normal map from the full scan onto level 0, in the scan's own UV
layout, so the scan's colour and occlusion/roughness maps are used as they are
and the detail lost to the budget comes back as shading. The models carry their
tangents, in the frame the normal map was baked in. A scan of several pieces
gives a variant per piece. The scans are welded first (glTF splits a vertex
wherever its UVs do, and collapsing a mesh split like that tears it open along
the seams) and closed (one boulder's underside was never scanned: tilted on a
slope, the hole showed black at its foot), and edges sharper than 60 degrees
stay hard on the game meshes.

| Kind | Variants | Triangles, level 0 / 1 / 2 | Collider | Size at scale 1 | Textures |
|---|---|---|---|---|---|
| Large boulder | 2 | 2,500 / 850 / 260 | 160 | 2.5 x 3 m, 1.5 to 1.9 m high | 2048 |
| Boulder | 3 | 1,500 / 500 / 160 | 90 | 0.7 to 2.5 m, 0.5 to 0.9 m high | 1024 |
| Rock | 2 | 600 / 200 / 60 | 40 | 0.55 m | 1024 |
| Small rock | 4 | 300 / 100 / 32 | none | 0.2 m | 1024 |
| Stones | 5 | 120 / 40 / 16 | none | 0.1 m | 1024 |

The last picture of the sheet is one large boulder at its three levels. There
is no outcrop: Poly Haven's two Namaqualand cliffs are faces scanned from the
front only, open behind, which a rock standing free on a plain cannot be. The
heart of a kopje is the large boulders scaled up two to three times instead.

They take 12 MB of textures (a material per scan: colour, baked normal,
occlusion/roughness) and 1.2 MB of models. In the scene they are six foliage
layers after the plants (so the plants keep their placement), still, colliding
as `Stone` down to the half-metre rocks, tilted half-way to the slope and sunk a
little. All six share one patch noise (the same `seed` and `clusterFrequency`)
and each takes a wider share of it (`clusterCoverage` 0.18 to 0.36): large
boulders at two to three times their size piled at the heart of a patch
(`Kopjes`), large boulders and boulders round them, rocks and stones spilling
out into the grass. That makes a kopje every few hundred metres rather than
rocks sprinkled evenly. None has an impostor: level 2 of the large boulder is
260 triangles, and the small kinds are gone by 60 to 260 m. The stones and
small rocks cast no shadows (contact shadows ground them) and the rocks only
within 25 m.

The rocks cost little: from the track view below, in the same session on the
software renderer, a frame took 26.5 s with them and 26.1 s without (opaque 3.2
against 3.0 s, sun shadows 11.7 s either way: this session's renderer ran
several times slower than the run the cost note below was measured in), with
14,700 instances drawn against 3,700. Standing inside a kopje, 22.8 s.

![Standing in a kopje, in the sandbox](screenshots/savanna/savanna_game_kopje.jpg)

**In the sandbox.** `scenes/savanna_foliage.json` (written by
`game_scene.py`): a square kilometre of red-oat sward with patches of lawn,
tussock, spear and wire grass; umbrella thorns, desert dates and stink-barks
over it, groves of small thorn trees, whistling thorn, corkwoods, dead trees,
candelabras and termite mounds with thickets; a dry river whose banks carry
fever trees, figs, sausage trees, guarri, dropseed and thatching grass; and a
track; kopjes of granite boulders, with rocks and stones about them. Trees can be felled
(stumps); shrubs have no collision.

```bash
cd build/bin
SAVANNA_SCENE=scenes/savanna_foliage.json ./savanna
# one frame without a window:
SAVANNA_SCENE=scenes/savanna_foliage.json SAVANNA_POSE=-60,0,40,60,-3 VE_HEADLESS=1 VE_CAPTURE=savanna.png VE_CAPTURE_FRAME=20 \
VE_BENCH=4,24 SAVANNA_HUD=0 xvfb-run -a ./savanna
```

![From the track, in the sandbox](screenshots/savanna/savanna_game_track.jpg)

![Across the plain, in the sandbox](screenshots/savanna/savanna_game_plain.jpg)

Both are frames of the sandbox on a software renderer (no ray tracing):
from the player's eye where the scene starts, beside the track, and across the
plain north of the river (`game_scene.py --start -40,-90,200` moves the start).

**The look.** A dry-season afternoon under a dusty sky. It is all scene
settings (`LOOK` in `game_scene.py`, on the `SceneLook` object), not the
assets: the standard grade (the Gran Turismo 7 tonemapper, saturation 1.05,
temperature -3) at +0.45 EV, a sun tinted toward straw (1.0, 0.9, 0.72), a little
more multiple scattering, sun shafts and bloom, and ground fog of 0.0015 that
thins with height. The weather starts `Hazy` (more haze and cloud, a slightly
weaker sun); the weather sets the atmosphere's haze every frame, so
`SceneLook`'s own `haze` would do nothing here. Until the Gran Turismo 7 grade
became the standard the scene was bleached with AgX (saturation 0.78, contrast
0.92, 30 warmer); the pictures here were taken with that.

![The older grades: ACES, a cool grey first try, and the bleached AgX](screenshots/savanna/savanna_grade.jpg)

**Cost.** On the software renderer (4 cores, `SAVANNA_SHADOW_RES=1024
SAVANNA_VELOCITY=0`) a frame of the track view at 1600 x 900 took 3.7 s in one
run and 6.6 s in another: opaque 1.7 s and sun shadows 0.6 s of the first. The
jungle took 79 s at 960 x 540; with open sky overhead, the near shadow cascades
no longer fill with leaf cards many layers deep. Peak memory was 4.4 GB, against
the jungle's 6.8 GB; most of it is the impostor atlases of the 8 big-tree layers
and their stumps (the small trees have none). Neither has been measured on a GPU.

The testbed's `render.savanna_plants` checks every model: variants, three
lighter levels, the budgets, translucent leaves, colliders on trees and
mounds only, painted wind weights, the grass tufts, and the rocks: their levels
and budgets, colliders, no wind, and tangents that agree with the frame the
engine would build from the same UVs.

### The vista

`scenes/savanna_vista.json` is one view composed to set the standard for the
savanna: a track through tall grass, thorn trees, and an escarpment beside a
low sun. `tools/blender/savanna/vista.py` writes it and its 2 km of land
(`terrain/savanna_vista.png`) in seconds, with numpy and Pillow only; it takes
the plants from the committed `savanna_foliage.json`.

```sh
python3 tools/blender/savanna/vista.py            # --preview land.png: the land from above
SAVANNA_SCENE=scenes/savanna_vista.json ./savanna
```

![The savanna at sunset: the foliage scene at 17:54 with its old grade, and the vista at 17:15](screenshots/savanna/savanna_vista.jpg)
![Where the track reaches the scarp](screenshots/savanna/savanna_vista_scarp.jpg)

**Endless grass.** Blades are drawn to 620 m, not to the horizon. What hides
the end:
- `Far grass`, a layer of plain blades 1.5 m apart, reaches past the others
  (0.5 ms), and the ground beyond is the colour of lit grass.
- `selfShade` 0.35 rather than 1: deep shade starts where real shadows stop,
  and against a low sun it drew a dark band across the plain.
- The plain rolls by a few metres, so each swell hides the ground behind it.
- Trees stand on the line where the grass meets the haze.

**The land** is a scarp built of beds (`BEDS`): a talus apron, then walls with
ledges between them, broken along joints, its foot wandering in bays and
headlands, with two buttes and a hill in front. Three things make it read as
rock from a kilometre away:
- The terrain's `lodFactor` is 14. At the default 2.5 land 900 m off is drawn
  in 16 m cells, which skip every ledge.
- The sun's path is turned (`sunPathYaw` 14) to stand left of the scarp, and
  the fog is thin (0.00026): haze towards the sun hid the wall.
- No trees grow above the plain (`maxHeight`): up there a trunk is thinner than
  a pixel and the crowns floated over the skyline.

Up close: the heights are blurred over one sample (`softened`), or a wall that
crosses the 2 m grid at a slant is a row of teeth; `fallen_rocks` lays 1540
boulders in clumps on the talus as `FoliageEdits`; and the track, two wheel ruts
with grass on the crown (`RUTS`, `materials/savanna_track.material`), turns along
the foot. The walls are still a heightfield: at arm's length the rock texture is
soft and nothing overhangs.

**The composition** is data at the top of the file: where the player stands,
the track, `TREES` by angle and distance from the eye, the birds.

**Cost.** About 15 ms of GPU time at 1920 x 1080 on an RTX 5070 Ti Laptop
(another game open), 3 of it the depth pre-pass, which draws the grass; the
foliage scene at sunset took 11.8 ms. The two tall grasses stop at 180 and
190 m, where `Far grass` takes over.

### In the game's world: tried, not used

`tools/blender/savanna/into_game.py` edits `scenes/savanna.json` in place: the
vista's light, grasses, trees, escarpment and butte, the plants of the jungle and
swamp scenes, and the hero homestead for the camp's huts. The game's world doesn't
use it: every autotest suite loads that scene, and it made each run slower to load
and larger in memory (several at once no longer fitted). To bring it back, run the
script, set `config.renderer.maxInstances = 1u << 20` in `sandbox/src/main.cpp` and
move the autotest's hut steps to the homestead; a scene of its own, next to the one
the tests load, would leave the tests alone.

![What it gives: the camp from the player's start](screenshots/savanna/savanna_in_game.jpg)

### Not done yet

- The game's world (`scenes/savanna.json`) still grows its generated plants.
- A green season: the atlases are dry-season colours. The scans' green maps
  could make a second set with the same layout.
- Frame time on a real GPU, cooked impostors, and the two impostor engine
  changes (none for stumps, a size per layer), which would allow three tree
  variants.
- The rock fig, and the kopjes' own plants: the euphorbia, aloe and sisal
  layers do not know where the rock patches are. A bare granite dome or
  outcrop (no scan of one is closed behind; it would have to be modelled).
- Reference photographs were not gathered (see below): shapes and colours are
  from descriptions.

## Not checked

- No vegetation survey was read in full; species lists come from search
  summaries of the linked pages. There is no ranking by abundance for trees or
  shrubs, only "increasing" and "declining" groups.
- Everything marked †: heights of corkwood, the small thorn trees, stink-bark
  acacia, fever tree, euphorbia, guarri, raisin bush and the lawn, dropseed and
  wire grasses; the browse line height; whistling thorn's tie to clay soil;
  the baobab's absence from the Serengeti; season colours; termite mound size.
- No reference photographs were gathered. Each plant needs a few before it is
  modelled, as the jungle plants had.
