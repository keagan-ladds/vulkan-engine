# Jungle foliage (Blender look-dev)

The plants for a second biome, an African lowland rainforest, built in Blender
as game meshes and rendered there first. Nothing here is in the game yet: this
stage ends with pictures to judge. The savanna keeps its own plants
(`tools/foliage/`); swamp and desert sets are meant to follow the same way.

- Tools: `tools/blender/jungle/` (`README.md` there has the commands).
- Pictures: `docs/screenshots/jungle/`.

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
| Raffia palm | *Raphia* spp. | Palm | Swamp forest; the longest leaves of any plant (also the swamp biome's) | next |
| Wild banana | *Ensete gilletii* | Herb | Paddle leaves in clearings and on slopes | next |
| Lianas | *Landolphia* and others | Climber | Loops and hanging stems between trunk and crown | next |
| Strangler fig | *Ficus* spp. | Canopy | Lattice of roots round a host trunk | next |
| Dragon tree | *Dracaena arborea* | Understory | Tufts of strap leaves on bare forked stems | next |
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

Triangles of the first level of detail (the pictures show this level). Lower
levels and the far impostor come with the import.

| Plant | Triangles | Height | Textures |
|---|---|---|---|
| Arrowroot | 888 | 2.3 m | understory atlas |
| Swamp arum | 560 | 1.4 m | understory atlas |
| Sword fern | 600 | 0.9 m | understory atlas |
| Wild ginger | 2,304 | 2.8 m | understory atlas |
| Understory shrub | 1,696 | 3.2 m | understory atlas, bark |
| Oil palm | 1,384 | 14.1 m | palm atlas, bark |
| Umbrella tree | 8,716 | 13.9 m | canopy atlas, bark |
| Limbali | 10,408 | 25.0 m | canopy atlas, bark |
| Kapok | 11,379 | 39.2 m | canopy atlas, bark |

![Each plant next to a 2 m pole](screenshots/jungle/jungle_sheet.jpg)

Three leaf atlases of 2048 px (understory, canopy, palm), each with a normal
and an occlusion/roughness map, serve every plant; bark is six tiling scans.

## Not done yet

- The import: glTF with levels of detail, collision hulls, stumps, materials,
  `FoliageType` layers and a jungle biome.
- Wind. The engine's standard shader has no foliage sway.
- The plants marked "next" and "later" above.
- Leaf scans are 2k; hero close-ups would want the 4k files.
