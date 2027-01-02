# World as data: terrain, biomes, foliage, grass, weather (Phase W)

Goal: everything that makes up a level can be edited per scene in the editor:
terrain shape, biomes, what grows where, weather and time of day. A new scene
starts empty; you add a Terrain, stamps, biomes and vegetation from the
Create menu.

## Stages

| Stage | Contents | Status |
|---|---|---|
| W1 | Weather, DayNightCycle, Water as registered scene objects (effects module) | ✅ |
| W2 | `ve::Terrain`: procedural heightfield (seed, noise layers, border mountains), chunk meshes, heightfield collider, `TerrainStamp` children (flatten / raise / lower, movable with the gizmo), rebuild when edited | ✅ |
| W3 | Biomes as data on the Terrain: ground colours, where they occur (height / slope / noise patches), biome stamps; per-point biome weights blended at borders | ✅ (rules + stamp painting; vegetation still reads them from code) |
| W4 | Data-driven vegetation: `.foliage` and `.grass` files that biomes list, `FoliageExclusion` (meshes from glTF with manual LOD chains, or a code-registered `MeshLibrary` entry; per-biome density; spacing, scale, colliders...). GrassPass LOD chain (near mesh -> mid mesh -> cards). Regenerates when the terrain changes | ✅ |
| W5 | Savanna moved onto all of it: terrain + biomes + vegetation in `scenes/savanna.json`, procedural tree meshes registered in the MeshLibrary | ✅ |

## Notes from W1-W3
- **Savanna's world is now data.** `scenes/savanna.json` holds the Terrain
  with four biomes (Savannah, Swamp, Camp, Rocky) and four stamps (Swamp basin
  with noisy pools, Kopje, Small kopje, Camp clearing), plus Water, Weather and
  DayNightCycle. The old `sandbox/src/Terrain.*` is gone.
- **Terrain queries are snapshot based.** `Terrain::data()` returns an
  immutable `TerrainData`; worker threads keep their copy alive. Game code
  should look the terrain up (`Terrain::find(scene)`) rather than holding a
  reference: the editor can replace scene objects (Open scene).
- **Play/Stop restores in place:** existing objects get their saved state
  re-applied, deleted ones are re-created and new ones removed.

## Notes from W4-W5
- **Vegetation is data.** Savanna's plants are files its biomes list (they
  were objects in the scene until 2026-12; "Biomes and plants are files"
  below), and the scene has `FoliageExclusion`s on the camp clearing and the
  huts. Only the procedural meshes stay in code (`registerPropMeshes()` ->
  `ve::MeshLibrary`).
- **Everything follows the terrain.** Foliage and grass rebuild (throttled)
  when the terrain's `version()` changes, when their settings change, or when
  an exclusion moves. The Terrain itself now rebuilds only when its fields,
  position or stamps actually change (Play/Stop no longer rebuilds it).
- **Headless runs for tests.** `VE_HEADLESS=1` renders offscreen with a hidden
  window; `VE_CAPTURE=out.png [VE_CAPTURE_FRAME=N]` saves a frame.
  `veplayer <project> --scene <file>` starts in another scene.

## Authoring LOD chains in Blender
Export glTF (`.glb` / `.gltf`, +Y up) with one object per level:

| Object name | Becomes |
|---|---|
| `Grass_LOD0`, `Grass_LOD1`, `Grass_LOD2` | the levels of variant "Grass", nearest first |
| `LOD0`, `LOD1`... | the same, for a file with one variant |
| an empty named `Tree_LOD0` with child meshes | one level; the children are merged |
| `Tree_COL` / `COL` / `UCX_Tree` | collision (its convex hull) for that variant / all variants; not drawn |
| `Rock_A`, `Rock_B` (no LOD names) | one variant each, a single level |

- These are the rules for scattered meshes (grass, foliage, spline
  instancers). A model placed as an object reads the same names, but draws
  its coarser levels where `_LOD0` is: docs/03-conventions.md, "Levels of
  detail and collision meshes of placed models".
- A level's position is ignored (its rotation and scale are kept), so you can
  lay the levels out side by side in Blender. Blender's `.001` suffixes are
  ignored.
- Separate files work too: `mesh = "grass_lod0.glb; grass_lod1.glb"` is one
  file per level, and `mesh = "rock_a.gltf | rock_b.gltf"` lists models whose
  variants all belong to the layer (each part is read like a path of its own).
  Mind the difference: with `;` the second file is the first one's next level,
  not another variant.
- **Grass** (`GrassLayer::mesh`): the root at the origin. Each level is scaled
  so LOD0 is 1 unit tall, then the layer's `minHeight..maxHeight` sets the real
  height. The base colour texture's alpha is cut out at `alphaCutoff`, so a card
  level just works. Base colour factors and vertex colours tint the mesh, and
  the vertex height (0..1) is the wind sway weight. Levels change by the model's
  `lodSwitches` (docs/03-conventions.md, "Models cook too"), where the tallest
  clump has that size on the screen, dithered over `lodBlend`.
  Several variants mix: every clump has one of them, all equally often, and the
  tallest is as tall as `maxHeight` says, the others in proportion. Each costs
  its own draw calls, not more clumps. For other shares than equal ones, list a
  model twice, or make a `.grass` file of each with its own density.
  With no `mesh` the layer generates blades: clumps of `bladesPerClump`
  strips, each `bladeSegments` pieces long (3 by default), tapering to the tip
  and arcing over by `bladeCurve` (0 = straight). `2 * bladeSegments - 1`
  triangles a blade: give short undergrowth 1 or 2 segments.
  **Colour**: `colorA` and `colorB` multiply the texture, mixed by a noise
  (`colorFrequency`). `tintBiomes` adds a tint that follows the terrain: biome
  rules like `biomes` (`"Floodplain:1, Riverbank:0.5"`), whose summed weight
  (0..1) is how far the grass there goes towards `tintColor`. Paint a biome
  along a river with a wide falloff and the grass turns green towards the
  water gradually. A clump's colour runs from its own A / B mix through
  `colorB` to `tintColor` as the weight grows (one mask channel carries both
  mixes). The tint does not change where grass grows.
- **Foliage** (`FoliageType::mesh`): real size. Its levels, when they change and
  whether it ends in an impostor are the model's settings, `<model>.model`
  (docs/03-conventions.md, "Models cook too"): `{"autoLods": 2, "impostor": true}`
  simplifies a one-level mesh and adds a baked octahedral impostor, worth it for
  heavy trees such as the savanna's 12k-triangle acacias; `lodSwitches` and
  `meshLevels` say where each takes over (`meshLevels` 1 = LOD0, then the
  impostor). `vecook` or the first run makes them. Everything that uses the
  model follows, and the editor's Preview window shows the result.
  Older projects: `python tools/convert_lods.py <project>/assets` moves what
  foliage, grass and splines said into the models. `collision`:
  Auto (the `_COL` nodes), a primitive sized by `colliderSize`, or the convex
  hull of LOD0.
- The log says what was found, e.g. `FoliageType 'Plants': 1 variant(s) from
  plant.glb, 3 level(s) + impostor, 1 authored collider(s)`.

## Splines: fences, powerlines, roads

A `Spline` component (scene/Spline.hpp; editing: docs/05-editor.md
"Splines") is the path; what follows it is another component or object on
the same GameObject:

- **`SplineInstancer`** (world/SplineInstancer.hpp; Create > Spline > Fence /
  Powerline): a mesh repeated along the path, as GPU instances with the
  model's LOD chain, impostor and variants (picked at random per item).
  - Items every `spacing` m (`fitEnds` lands them on both ends), or one per
    control point (`atPoints`: poles exactly where you put them).
  - Items are dropped onto the terrain (`followGround`) and stand upright unless
    `tiltWithGround`. Their axes are +X along the path, +Y up, +Z to the right;
    `offset`, `yaw`, `randomYaw`, `scaleRange` and `jitter` vary them.
  - Cables or rails: `cableAttach` lists points in the item's local space;
    each gets a tube from every item to the next. `cableSag` is the sag at
    mid-span as a fraction of the span (0 for rails, about 0.03 for powerlines).
  - `collision` gives each item a static box collider (from LOD0's bounds).
  - Everything rebuilds when the spline, the fields or the terrain change,
    live while you drag points in the editor.
- **`TerrainSpline`** (world/TerrainSpline.hpp; Create > Spline > Road / Two-track /
  Path): a road, track, path or riverbed. The terrain applies every road after
  its generator, stamps and brush edits, in scene order (later roads win where
  they cross):
  - The ground is made flat across `width` (times each point's width
    factor) and blends back into the land over `falloff`: the embankments.
  - Height: with `followGround` (default) the ground under the road, smoothed
    along it over `smoothing` m, so point heights don't matter; off, the
    spline's own height (ramps, causeways, cuttings). `heightOffset` sinks or
    raises it (a riverbed: negative, with a wide falloff).
  - Where it crosses a river or lake it goes through: the ground keeps the
    water's bed (a ford), and the road comes down to it on both sides. For a
    bridge, end the road on each bank.
  - `landTint` (0..1) gives the surface some of the land's colour beside it
    (the biomes' and sub-biomes' ground there), so that one road suits the
    savanna and the jungle. It is a tint, not a blend of textures: the road keeps
    its own detail. The material needs `vertexColorWeight` 1.
  - `biome` paints a terrain biome under it (blending out over `biomeFalloff`).
  - `material` lays a surface mesh over it (UV u across, v along every
    `uvLength` m) for edges sharper than the terrain's 2 m samples. Its
    vertex colour alpha fades from 1 at the road's edge to 0 over `edgeFade`
    m beyond it (and at the ruts' outer edges), so with a `Transparent`
    material that has `vertexColorWeight` 1 the surface blends into the
    terrain instead of ending in a hard line. Use a colour texture without
    an alpha channel there: the ground textures keep their blend height in
    A, which a transparent material would read as opacity (the generator
    writes `textures/ground/<name>_albedo_rgb.png` copies for this). The
    Savanna's road materials use the soil the "Camp" biome paints, with
    `baseColor` above 1 to match its recoloured brightness.
  - **Wheel tracks** (a two-track dirt road, grass down the middle): set
    `tracks` (2) and the material is laid as that many ruts instead of one
    surface: `trackSpacing` apart (1.7 m), `trackWidth` wide (0.45 m), each a
    strip with a packed, darker floor `trackDepth` below soil pushed up at its
    edges, the edges wandering in and out by `trackEdgeNoise` (`trackSeed`
    picks the pattern). Add a FoliageExclusion with `spline`, `grass` and
    `tracks` on (and a small `falloff`, ~0.12 m): it clears grass only in the
    ruts, with the same ragged edges as the meshes, so grass keeps the crown
    and the verges; keep a wider `foliage` exclusion for trees, and paint the
    biome lightly (`biomeStrength` ~0.3-0.45). Ruts are narrower than grass mask
    texels: the mask keeps how much of each texel they clear (its w), and
    near the camera a fine detail texture (8 texels/m, 96 m square, rebaked
    on a worker as the camera moves) draws them sharply. Savanna: the
    "Two-track" east of the camp (`materials/tire_track.material`).
  - Editing a road re-shapes only the land around it, like a brush stroke:
    sample tiles, LOD meshes, colliders and nearby foliage / grass. Things
    standing on the ground (spline instancers) follow. Navmeshes don't:
    call `NavMeshSurface::rebuild(area)`.
  - The editor draws the road's width and falloff (orange) and any vegetation
    corridor (green) around the selected spline.
- **Keeping vegetation off the line:** `FoliageExclusion` with `spline` on is
  a corridor `width` metres wide (times each point's width factor) along the
  object's spline. `foliage` / `grass` choose what it clears (grass thins out
  over `falloff`); `tracks` (on a road with wheel tracks) clears only its ruts. The Fence preset clears trees 3 m wide and keeps the grass;
  the Powerline preset clears a 14 m corridor of trees. Like every exclusion,
  moving it re-places only the vegetation around it.

### Rivers and lakes

`River` and `Lake` (world/WaterBody.hpp; Create > Water > River / Stream /
Lake / Pond / Swamp; design and phases: [11-rivers.md](11-rivers.md)) are
water drawn with a spline:

- A **river** is an open spline drawn from source to mouth (the point order is
  the flow). Its channel is `width` wide at the water line and `depth` deep at
  the centre (`bankShape`: 1 a V, 2 a U, 4+ a flat bed), its banks blend back
  into the land over `bankFalloff`, and its shorelines wander by `edgeNoise`
  (each side its own pattern, `edgeNoiseScale` m per wiggle). Per point:
  the width factor and the "depth", "bank", "noise" and "speed" channels
  scale those (the point inspector shows them): make a ford by setting a
  point's depth to 0.2.
- Its **water surface** follows the ground along it, smoothed over
  `smoothing` m (plus `surfaceOffset`), and never rises downstream: where the
  land rises under the path, the river cuts through. A point with "lock" 1
  holds the water at its own height (water just upstream pools up to it, a
  weir). A river ends at the height of the water it flows into (a
  tributary) and starts at the height of the water it leaves (a fork):
  `joinsInto` / `branchesFrom` when set (the editor sets them when you drag
  an end onto a river or into a lake; `findWaterJoin` finds the water from
  code), else whatever river's water or lake its last / first point is in. No river surface is below the terrain's `waterLevel` (the
  sea), so one that reaches the sea ends at it.
- Where the land beside the water is lower than the water, the banks become a
  levee `freeboard` above it: water never spills over.
- A **lake** is a closed spline (the shoreline) with the water at its object's
  height. It digs its bed to `depth`, reached `shelf` m in from the shore, with
  `bedNoise` bumps (shallows; islands in a swamp); `carve` off only fills
  what the terrain already has below the level.
- The terrain applies water after its generator, stamps and brush edits and
  before roads: a road that follows the ground across a river dips into its
  bed (a ford). Ground near any water line turns to mud.
- **Query it**: `Terrain::water(x, z)` gives a `WaterSample`: `wet`, `surface`,
  `depth`, `flow` (m/s, along rivers: fastest at the centre, from depth and
  slope unless `flowSpeed` is set), `shore` (m to the shoreline, > 0 in the
  water) and `body` (the River / Lake id; 0 the sea). Thread-safe.
- Changing a water body re-shapes its own land (where it was and where it
  is), that of the rivers whose surface depends on it (the ones flowing into
  it or leaving it, and theirs in turn) and of the roads following the ground
  across those; nothing else rebuilds or re-cooks. Changing its look
  (colours, foam, ripples) re-shapes nothing. Water bodies count in the
  cooked sectors' stamps the same way.
- Where a river flows into other water, its surface becomes the other's once
  inside it (easing down to it before), and its ribbon fades out by how far
  inside it is, its edges sooner: the two surfaces meet flat, without a seam.
- A `vfx::Water` plane (the sea) is drawn everywhere at its height, also
  under lakes and rivers whose beds go below it, where it shows through. Keep
  it below every carved bed, or use a Lake with `carve` off over the low
  ground instead (Savanna's swamp: "Swamp water").
- **Painting** (on both): `biome` paints a Terrain biome on the banks (at
  `biomeStrength`, fading out over `biomeFalloff` m beyond the water line),
  `bedBiome` one under the water (full a metre in from the shore).
  `bankSubBiome` lays a sub-biome `bankSubBiomeWidth` m either side of the
  water line (fading over 2 m), as a `TerrainMask` would: its layer factors
  and grass apply there. `clearFoliage` / `clearGrass` keep foliage and grass
  out of the water and `shoreMargin` m beyond it (fading in over a metre;
  negative lets it into the shallows), exact on noisy shores, so no
  `FoliageExclusion` is needed. A `GrassLayer` with `inWater` grows only in
  the water, where it is `minWaterDepth..maxWaterDepth` deep (reeds).
- **Drawn** by `WaterSurface` (made by the first River / Lake; one per
  scene): a ribbon along each river and a grid over each lake, a chunk per
  256 m sector, built from the terrain snapshot whenever it changes. The
  edges reach `overlap` (1.5 m) under the banks, so the shoreline is where
  the water meets the ground. Rivers flow (their speed and direction are in
  the vertices), foam at rapids (a drop of more than ~1.2 % over 10 m) and
  where rivers join, and a river fades out over the water it flows into.
  Each body's look is its `WaterLook` fields: `deepColor`, `shallowColor`,
  `absorption`, `shoreFoam`, `rapidsFoam`, `flowScale`, `flowStrength`,
  `rippleScale`, `rippleStrength`, `caustics` (bright lines of focused sunlight on the bed,
  0 = none), `causticScale` (cell size, m), `causticDispersion` (rainbow
  fringes, 0 = white), `refraction` (they never re-shape the terrain).
  Looking in, the bed shows through the water (bent by the ripples, each
  colour absorbed along the way: `vfx::WaterRefractionPass` copies the scene
  for it). The
  shader is the effects' (`vfx::riverWaterMaterial`, `river.frag`); without
  the effects module nothing is drawn. The `Water` plane (vfx) stays the sea.
  Three levels of detail per 256 m sector, built on a worker: near (within
  `nearDistance`, 500 m: 2 m sections), mid (8 m) and far (beyond
  `farDistance`, 1500 m: 32 m sections and a cheap shader the full one
  fades into first, so there is no pop); the settings are on the scene's
  `WaterSurface` (one per scene, hidden in the hierarchy).
- **Things in the water** (`ve/world/WaterInteraction.hpp`):
  - A `WaterDisturber` component on a foot, a wheel or a hull is tracked by
    the scene's `WaterSurface` (in `lateUpdate`). It reads the position (with
    `offset`) and the motion from the transform, and the depth from
    `Terrain::water()`. While it is in the water it pushes the ripple
    simulation in proportion to its speed through the water, with a splash
    when it comes in fast from above. It leaves `foam` and fades out deeper
    than 1.5 to 3 m.
  - It raises `WaterEvent`s (`Enter`, `Leave`, `DepthPast` for each of its
    `depthMarks`) through its `onWater` and `WaterSurface::listen`. Its
    `inWater()`, `depth()`, `velocity()` and `water()` are there to poll.
  - `WaterSurface::splash(pos, radius, strength)` is a one-off push (m).
  - `Buoyancy` floats a dynamic `Rigidbody`:
    - sample points (default: the corners of 80 % of the shape) are each
      pushed up by the water they displace;
    - `drag` pulls it towards the water's velocity, so the flow carries it
      (`flowPush`);
    - `angularDrag` calms its spin;
    - `submerged()` says how much of it is under.
  - The ripples themselves are the effects module's `vfx::WaterSimPass`:
    - nested windows around the camera (`RendererSettings::waterSim`:
      `WaterSimSettings`; 3 x 512² from 32 m by default, changeable at runtime);
    - a damped wave equation carried by the river's flow;
    - foam that decays;
    - `river.frag` adds its normals and foam.

  F1 > Water shows the disturbers, the settings, the cascades and the cost.

Savanna: the "Swamp river" from the north-west hills through a ford on the
dirt road into the swamp, the "Kopje stream" joining it, and the "Hippo pool"
west of the swamp. They paint "Swamp" on their banks and "Rocky" on the
river's bed, lay the "Riverbank" sub-biome (no baobabs or quiver trees, few
acacias, taller grass) along the shore, and "River reeds" grow in their
shallows. The player wades (a `WaterDisturber` at the feet: ripples, foam,
slower walking the deeper it gets), thrown rocks splash, and three barrels
drift down the river (`DriftingBarrels`, `sandbox/src/RiverLife.cpp`:
`Buoyancy` and a `WaterDisturber` each, put back at the top when they reach
the swamp).

### Shoals and flocks

`Flock` (world/Flock.hpp) is a shoal of fish in a river or a flock of birds:
animals that follow a spline together, keep clear of the bed, the banks and
the hills, and flee from `FlockThreat`s and shots. See
[26-wildlife.md](26-wildlife.md).

### Sub-biomes: what is different in some places of a biome

A biome decides the ground and what grows there. A **sub-biome**
(`TerrainSubBiome`) overrides part of that in some places and leaves the rest: an
oasis or a salt flat in a desert, a clearing in the savanna, the mown land under a
powerline, a river's bank. The biome itself stays, so what goes by it (ambience, the
plants the sub-biome doesn't mention) goes on. A place with nothing in common with
its surroundings is a biome of its own. It is a `.subbiome` file, which scenes share;
the Terrain lists the ones it uses (`"subBiomes": [{"asset": "biomes/Oasis.subbiome"}]`):

```json
{"version": 1, "name": "Oasis", "parent": "Desert",
 "ownGround": true, "color": [0.2, 0.35, 0.1], "material": {"albedo": "textures/grass_soil.png", "size": 3},
 "foliage": [{"type": "*", "times": 0}, {"type": "foliage/Palms.foliage", "density": 0.8}],
 "grass":   [{"type": "*", "times": 1, "height": 1.5}, {"type": "grass/Reeds.grass", "density": 0.4}]}
```

- **Plants** (`foliage`, `grass`): an entry per plant, and `"*"` for all without one.
  `density` is how dense the plant is here whatever the biome says, so one the biome
  doesn't have grows here only; `times` multiplies what the biome gives it. `"*"` only
  takes `times`. `{"type": "*", "times": 0}` replaces the biome's plants altogether: alone it
  is a bare clearing. `height` makes grass taller or shorter. No list: no difference.
- **Ground** (`ownGround`): the fields a biome has for its look, `material` included, blended
  in over the biome's. Without it the ground is the biome's.
- **Where it lies:**
  - a `TerrainMask` component names it. On an object with a Spline it is a corridor
    `width` wide (the powerline's); without, a circle of `radius` (a clearing). Both fade out
    over `falloff`, scaled by `strength`. Several masks can lay the same sub-biome.
    (With `biome` instead it lays a whole biome there, over what the land has: a patch
    of jungle in the savanna. Test: `world.biome_mask`.)
  - a river's or lake's `bankSubBiome` lays it along the shore.
  - by itself, with `coverage` above 0: a biome's placement rules (`minHeight`, `maxHeight`,
    `maxSlope`, noise patches).
  - `parent` names the biome it is part of: whatever lays it, it lies only there and fades
    out with that biome. Empty: in every biome.
- Where several overlap, they apply in the Terrain's order, the later ones over the earlier.
- Moving or editing a mask refreshes only the ground and plants around it; a changed
  file makes the terrain anew.
- The editor draws a mask's corridor or circle in purple. The Terrain logs a
  mask naming a sub-biome it doesn't define, and a `parent` it doesn't have.
- In code: `TerrainData::subBiomeWeight`, `foliageDensity`, `grassDensity`; `Terrain::spread`
  for how much of a biome, a sub-biome or a plant is expected at a point.
- Files of earlier versions (`layers`, `grassHeight`, `extraFoliage`, a number for `foliage`)
  are still read; saving writes them as above.
- Test: `world.sub_biomes`.

![Powerline corridor sub-biome](screenshots/spline_powerline_subbiome.png)

Savanna: a paddock fence east of the camp (a closed spline, posts and two
rails), a powerline from the south-east to the camp, a dirt road west from
the camp (5 m, painted "Camp" earth, a `materials/dirt_road.material` surface,
trees cleared 14 m wide and grass 7 m) and a footpath north towards the swamp.
![Dirt road](screenshots/spline_road.png)

The powerline lays the "Powerline corridor" sub-biome (16 m wide): no trees,
a few bushes, rocks kept, grass at 45 % height. Tests: `world.spline`,
`world.spline_instancer` and `world.road` in the testbed.

## Realistic foliage models (F8)

`tools/foliage/` generates the trees and plants the Savanna scene uses as
glTF files (`models/foliage/*.gltf`, textures in `textures/foliage/`): LOD0-2
nodes per variant, `_COL` trunk hulls, stumps for the `Stump` state; the
engine adds an impostor (`"impostor": true` in the `.model` files). Leaves carry
`KHR_materials_diffuse_transmission`, which the model loader turns into
`StandardMaterial::setTranslucency` (backlit leaves; `RendererSettings::translucency`
switches it off globally). See `tools/foliage/README.md` for the generator,
the Blender add-on and how to tune or add a species. Instance groups grow
with variants x levels x materials: Savanna raises
`RendererSettings::maxVisibleInstancesPerView` to 4M.

Trees sway in the wind: `FoliageType::windSway` (metres of top bend per
m/s of wind) and `windFlutter` (leaf jitter, metres per m/s) are applied to
every LOD's `StandardMaterial`s with `setWind`, using the LOD0 mesh height as
the reference height. The bend grows with (height / reference)², so trunks
stay planted; each instance gets its own phase, and gusts follow the wind
slot's gustiness (`frame.globalParams[0]`). Shadows bend the same way, and
the sway is in the motion vectors, so TAA and DLSS keep swaying leaves sharp.

The wind is each layer's own, also where layers use the same `.material` file
or model: it goes on a copy of the material (`StandardMaterial::windCopy`),
one per wind and height, so a palm and a knee-high herb can share a leaf
atlas. A copy follows the material it was made from: editing the file shows
on every plant. It adds no draw calls (a layer's variants are drawn on their
own anyway). The shared material itself stays still, for props that use it.
A state's meshes sway with the plant where they use its materials, by the
plant's height, so a stump hardly moves.

That bend moves a plant as one piece. A model says which of its parts move
on their own with **painted wind weights**, four values a vertex
(`Vertex::wind`, bytes for 0..1; in a glTF the `_WIND` attribute, a VEC3 or
VEC4 of normalized bytes or floats):

| Value | Meaning |
|---|---|
| branch | 0 at the trunk, 1 at the tip of a branch, frond or leaf: how far the vertex rides its branch's own slower sway. `FoliageType::windBranch` (`StandardMaterial::setWindBranch`) is the metres a weight of 1 moves per m/s of wind. |
| flutter | 0 on wood and where a leaf joins its stalk, 1 at leaf tips and edges: how much of `windFlutter` the vertex gets. |
| phase | One value for everything that must move together (a branch with its leaves, a stalk with its blade), different from its neighbours'. 0..1 is a full turn, so a phase that runs round a crown may wrap. |
| authored | 1 when the weights are painted (a VEC3 `_WIND` counts as painted). 0, the default of every mesh without them, keeps the unpainted behaviour: no branch sway, and a flutter that grows with height. |

Whatever shares a phase must also meet with the same branch weight, or a
leaf parts from its twig. A plant made by a script can write the weights as
it builds (the jungle plants do: `tools/blender/jungle/plants.py`); a
hand-made one can be painted in Blender: a colour attribute named `_WIND`
on the vertices (red = branch, green = flutter, blue = phase, alpha 1) is
exported as that glTF attribute when "Attributes" is ticked in the exporter's
mesh options (checked with Blender 5.3; whether painted values pass through a
colour-space conversion on the way has not been checked). Impostors and
ray-traced shadows use the still mesh.

## Design notes

**Terrain.**
- `ve::Terrain` is a GameObject class (registered).
- Height = base noise (fbm) + secondary hills + border mountains + stamps,
  applied in order:
  - Flatten: blend towards a height.
  - Raise: dome or ridged hill.
  - Lower: basin down to a height, with noisy pools.
  - Image: adds the heights of a grayscale image (`image`, a 16-bit PNG or
    `.r16`) over a square of `imageSize` metres, turned with the object; white
    adds `height`, black nothing. For landforms no formula gives, set into a
    procedural world: the escarpment of
    `tools/blender/savanna/into_game.py` (docs/21-savanna-foliage.md). Leave the image's edges black, or fade them
    with `falloff`. Re-exporting the file rebuilds that land. Test:
    `world.image_stamp`.
- Each stamp has a radius and a falloff, and can force a biome.
- Stamps are `TerrainStamp` components on any GameObject, usually children of
  the terrain, so you place them with the gizmo.
- The terrain watches its parameters and its stamps' transforms, and rebuilds
  when they change: a changed field rebuilds everything, a moved or edited
  stamp, road or mask only the land around it (old and new place). Dependent
  systems (foliage, grass) see the terrain's `version()` change and regenerate
  (just that area for a local change).
- **Nothing rebuilds while you drag.** While the editor drags something (gizmo,
  spline point, an inspector field), terrain, foliage and grass wait, and
  rebuild once it's released and stayed released for
  `Engine::editSettleSeconds` (0.35 s): grabbing it again in that time doesn't
  start clearing foliage. Code asks `Engine::worldEditsHeld()`; tools other
  than the editor call `Engine::setInteractiveEdit(bool)`. Terrain brushing
  stays live.
- **Collider tiles rebuild in the background.** A changed tile's heights are
  sampled on the job pool and its old body stays until the new one is ready;
  only a missing tile under the camera, a character or a dynamic body is made
  on the spot.
- **Imported heightmaps.** `Terrain::heightmap` takes a 16-bit grayscale PNG
  (8-bit works, coarser) or a raw `.r16` (square, little-endian: what Gaea,
  World Machine and Houdini export) covering the terrain's whole extent,
  first row at the lowest z. `heightRange` (default 0-1000 m) is what black
  and white mean. It replaces `baseHeight` and the procedural hills;
  `proceduralOnHeightmap` (0..1) adds that much of the hills / waves back on
  top for detail. Stamps, roads, masks, border mountains and brush edits all
  apply over it, so a big world can come from a terrain tool and still get
  its camps flattened and its roads cut. Re-exporting the file (same path)
  rebuilds the terrain in the editor. Use a resolution that matches
  `cellSize` (an 8 km terrain at 2 m: 4097 x 4097); it's interpolated
  otherwise.
- **Biome maps.** `Terrain::biomeMap` takes an 8-bit grayscale PNG over the whole
  terrain, first row at the lowest z, one pixel value per biome;
  `biomeMapNames` names them (`"Desert:1, Savannah:2"`). Its regions replace the
  biomes' own rules (height, slope, coverage) and fade into each other over
  `biomeMapBlend` metres; pixels with a value that isn't named keep the rules.
  Stamps, roads, water banks and the paint brush go over it. Re-exporting the
  file rebuilds the terrain in the editor. `veworld` writes one
  (docs/28-world-builder.md). Test: `world.biome_map`.
- **Cooked sectors.** The terrain is split into 256 m sectors (D39); a
  sector's file (`cooked/world/<terrain id>/<x>_<z>.vesector`) holds its
  sample tiles' heights (16-bit, quantized over each tile's own range: under
  1 cm error for a 1000 m range) and biome weights (8-bit), with a stamp: a
  hash of everything those samples come from (the terrain's shape fields, its
  biome rules, the heightmap and biome map under the sector and a little around it, the
  stamps, rivers and roads reaching it with the heightmap and brush edits along those
  that follow the ground and along the rivers they meet, the brush edits in and around it).
  The same scene gives the same stamps in every snapshot. Tests: `world.cooked_sectors`,
  `world.image_sectors`, `world.river_sectors`. Look-only fields (colours,
  materials, water level) and streaming settings aren't in it. A snapshot
  reads a tile from its sector file when the stamp matches and generates it
  otherwise, so an edit just makes the sectors it touches live again until
  they're recooked. The editor recooks stale sectors in the background
  (nearest the camera first, a few per second, when the engine cooks on
  demand; `Terrain::backgroundCook`); `vecook --world scenes/level.json` cooks
  them offline (incremental; `--force` for all), and `--package` ships them.
  `Terrain::cookStatus()` / `cookSectors()` for tools and tests. Cooking needs
  `cellSize` to divide 256 m into whole 64-cell tiles (0.5, 1, 2, 4 m); each
  file records its cell size and sample counts, so changing resolution only
  means recooking. Files are zstd-compressed: Savanna's 4 km terrain is 256
  sectors, 9.4 MB at 2 m with 6 biomes; the 8 km test world 37 MB. A snapshot
  decides per sector, on first use, whether it reads the file or generates,
  and keeps that for its life (a sector cooked meanwhile doesn't change under
  what was already sampled); after `cookSectors()` the terrain takes a fresh
  snapshot that reads them.
- **Cooked foliage.** What a Foliage object's rules place is cooked per
  sector too (`cooked/world/<terrain id>/foliage-<hash of its name>/<x>_<z>.vefoliage`):
  every (layer, 64 m cell)'s instance list, stamped with the layer's
  placement fields (not its meshes' LODs, view distance, shadows or
  colliders), the terrain under and around the cell (its sector stamps,
  sub-biome masks, and whether those samples were cooked), and the
  exclusions reaching it. A current cell loads instead of running the rules;
  anything else is placed live. A building placed on the savanna (an
  exclusion) makes the few sectors around it stale, and the background cook
  redoes them (`FoliageCooking::background`, on when the engine cooks on
  demand). `vecook --world` / `<game> --cook --world` cook it after the
  terrain; use the game's `--cook` when layers use `MeshLibrary` meshes the
  game registers (it must register them before `cookToolMain`). Savanna: 13
  layers, 17 MB; the 8 km test world 68 MB, cooked with its terrain in 3 s
  (Release). A cooked cell loads in ~0.002-0.08 ms instead of 0.07-0.33 ms.
- **Far lists** (world cooking phase 6): big trees and rock formations are
  seen kilometres away, but only need their impostor there. A layer with
  `farDistance` > `viewDistance` keeps its near cells (all LODs, colliders,
  states, promotion) within `viewDistance` and draws on out to
  `farDistance` from far lists: one per (layer, 256 m sector), the sector's
  cells read from the cooked file (or placed live), each instance drawn with
  the layer's last LOD only, no shadows past `shadowDistance`, no colliders.
  A far instance hides while its near cell is loaded and comes back when that
  unloads, so the two never draw the same tree and leave no gap; instances
  whose state changed (chopped) aren't drawn far. Sectors wholly inside the
  near disc aren't loaded. Far lists stream after near cells, under the same
  instance budget; `farMaxInstances` sizes their groups (0 = estimate). F1 >
  Foliage shows them per layer. Savanna: the eight tree / boulder layers
  that used 2.5-3 km view distances now load cells to 600-800 m and far lists
  to 2-3 km. From the camp at 80 m height: 23k near instances in 4k cells +
  92k far ones in 1.9k sector lists, instead of 96k instances in 31k cells
  (and the Fever trees no longer overflow); the picture is the same.
  Code-built FoliageSystems can cook too (`FoliageSystem::setCooking`).
- **Cooked grass masks** (`GrassCook.hpp`, phase 5). A GrassLayer's mask
  (density, colour mix, height per texel: biome rules, slope, noise
  patches, exclusions, sub-biomes, environment rules) is cooked per sector
  (`cooked/world/<terrain id>/grass-<hash of its name>/<x>_<z>.vegrass`), on
  the grid its window bake samples, as the bytes the bake would make. The
  stamp is the layer's mask fields (not its look, meshes or distances), the
  terrain under the sector, its maps if the layer reads them and the grass
  exclusions reaching it. The bake reads current sectors and evaluates the
  rest live; a stale sector is recooked in the background, nearest the
  camera first. `vecook --world` cooks them after the maps
  (`GrassLayer::cookSectors`); needs `size * maskResolution` texels to divide
  256 m into whole texels.
- **Cached navmesh tiles** (`NavCook.hpp`, phase 5). Each NavMeshSurface tile
  is kept by a hash of exactly what it was built from (the gathered
  triangles and blocked flags, settings, placement) in
  `cooked/world/<terrain id>/nav-<hash of its name>/<x>_<z>.venav`: gathering
  a tile again with the same input (the next run, a rebuild around a change
  that didn't change it, streaming back in) takes the stored Detour tile
  instead of running Recast. Written as tiles are built (when the engine
  cooks on demand), read whenever cooked files are used; nothing to go stale.
  `NavMeshSurface::stats()` counts `tilesCooked` / `tilesBuiltNow`.
- **Terrain maps** (`TerrainMaps.hpp`, `Terrain::maps()`, D41): slope,
  shade (how much sky the terrain around hides, from horizon angles in 8
  directions out to `shadeRadius`), flow (where water collects: upstream
  area, log scale), waterDistance (m to lakes below `waterLevel`, authored
  rivers and lakes, and rivers from the flow: over `riverArea` km²),
  waterDepth (m of water over the ground: rivers, lakes, the sea) and moisture
  (`rainfall`, nearness to water over `wetDistance`, flow).
  **They are baked in the editor and only read by a game.** Baking land in the
  World Builder bakes them as well; a terrain without a world has **Bake maps**
  in the Tools panel; `vecook --world <scene>` bakes missing or old ones. They
  are made from the terrain as the scene has it, its rivers, lakes, stamps and
  brush edits included: a global pass every 16 m (heights, pits filled so
  water always drains, accumulation, exact distance transform), then slope and
  shade every 4 m.
  `Terrain::mapsFolder` names their folder: `worlds/<world>/baked/maps`, or
  `terrain/<scene>_maps`. In it is a file per 256 m chunk (six 8-bit maps),
  read when a place in it is first asked for; a new bake writes only the chunks
  that changed. The 8 km world: 10 MB, 2.4 s in Release.
  The settings are `"maps"` in the world's `world.json`, else `settings.json`
  in the folder; both panels show them.
  **Out of date:** a while after each change the editor compares the ground
  (every 16 m, within 0.25 m), the drawn water and the settings with what was
  baked, and says so in the panel and the log. Painting biomes doesn't count.
  Without baked maps the rules below count as met everywhere, with a warning.
  **Rules**: `FoliageType::environment` / `GrassLayer::environment`, e.g.
  `"moisture:0.75..1"` or `"slope:0..0.3, waterDistance:0..80~20"`: each map
  within [low, high] keeps the candidate, fading out over `~soft` (default a
  tenth of the range) beyond; units are the map's (metres for
  waterDistance). A `!` in front turns a rule round: `"!moisture:0.7..1"` keeps
  the plant off wet ground. All rules must hold; the editor has a row for each. Savanna: fever trees grow on wet ground (`moisture:0.75..1`:
  river banks, lake shores, the swamp), acacias on dry (`moisture:0..0.75`).
  Foliage cooking stamps include the maps of the cells' area. **See them**:
  F1 > World maps (each map as a picture around the camera or over the whole
  terrain), or `SAVANNA_TOUR_MAPS=1` with the tour (PNG of
  every map, plus where fever trees and acacias grow over moisture). Not
  modelled: trees shading the ground (shade is the terrain's), rivers aren't
  drawn (only their effect on maps), closed basins drain across (no lakes
  except below `waterLevel`).
- **Streamed objects** (`WorldStreamer.hpp`, world cooking phase 4): put a
  `Streaming` component on the root of something placed far out (a camp, a
  ruin, a prefab instance) and a `WorldStreamer` in the scene (`loadDistance`,
  default 200 m; `unloadFactor` 1.25; `budgetMs`). It exists only while the
  main camera or a `StreamingFocus` (players) is within its distance; beyond
  it it becomes a record (its JSON, a prefab instance as prefab + overrides,
  and its Saveable state) and comes back from it with the same ids. Save
  games keep the records; destroyed by gameplay, it's gone for good. Edit
  mode keeps everything loaded. Keep terrain stamps, roads and foliage
  exclusions on always-loaded objects (a streamed exclusion would re-place
  foliage each time it streams): Savanna's outposts have their clearing on a
  child of the Terrain and stream only the props.
  **Far proxies**: with `Streaming::farDistance` (> 0) an unloaded object is
  still seen from afar: when it unloads, its plain MeshRenderers (mesh,
  materials, world matrix) are kept with the record, and while a focus is
  within `farDistance` a non-persistent "<name> (far)" object draws them
  (static, so GPU-batched; no shadows, colliders, behaviour, lights or
  skinned meshes). A save game's streamed-out objects get theirs from the
  freshly loaded copy, kept a few frames (behind the loading screen) until
  its meshes exist. Savanna's outposts: `farDistance` 1500 m (test:
  the testbed's `scene.streaming`).
  **Scene files per sector** (`WorldStreamer::sectorFolder`, phase 8): a big
  world's streamed objects are saved in `<folder>/<sx>_<sz>.json` instead of
  the scene file and read only when a focus comes near; the editor's Edit
  mode then streams around its camera and its background cooks stay within
  `cookDistance` (docs/05-editor.md, Big worlds).
- **The 8 km test world.** `python3 tools/make_test_heightmap.py` writes
  `sandbox/assets/terrain/bigworld.r16` (4097², 32 MB, not in git: plains in
  the middle, ridged mountains towards the edges, a river valley);
  `sandbox/assets/scenes/bigworld.json` is the savanna level on it (8192 m,
  `heightRange` -6..994 m, procedural detail on top). Tour it with
  `SAVANNA_TOUR=<folder> ./veplayer ../../sandbox --scene scenes/bigworld.json`: six
  views (overview from 1.5 km, mountains, river valley, jungle edge, savanna
  plain, desert from above) saved as PNGs, each once streaming settled, with
  `[tour]` lines saying what streaming read cooked and generated.
  `SAVANNA_TOUR_MAPS=1` also writes each environmental map of the whole
  terrain and `map_moisture_trees.png` (moisture 1.2 km around the first
  view's target with fever trees red, acacias yellow).
  `SAVANNA_TOUR_VIEWS=1,4` takes only those views, `SAVANNA_TOUR_AT=ex,ez,above,tx,tz`
  one of your own (fractions of the half size), `SAVANNA_TOUR_HIDE=foliage,grass,water`
  removes those first (to see what draws what).
- **Any size.** Samples are generated per 64-cell tile when something needs
  them; the visible ground is a quadtree LOD and colliders exist only near the
  camera, characters and dynamic bodies (see 01-architecture §5.9). Savanna is
  4 km wide (`size` 4096, `cellSize` 2: 2049² samples).
- **Regions.** A Raise stamp with `height` 0 and a large `biomeRadius` paints a
  whole region's biome; its ridged noise (`ridgeAmount`, `ridgeFrequency`)
  shapes it: Savanna's desert uses ~80 m ridges for dunes, its jungle broad
  ridges for rolling hills.

**Biomes.**
- A biome has a name, a ground colour (+ variation colour), and rules: height
  range, max slope, noise frequency/coverage (patches), priority.
- Weight for a point = the strongest matching rule, softened at the edges, or a
  stamp forcing it. Biome 0 is the default (fills the rest).
- Steep slopes show a "rock" colour regardless of biome; near the water line
  the ground goes to mud.
- **Ground materials (splat layers).** A biome can have a tiling `material`
  instead of (or on top of) its colours, and the terrain an optional
  `rockMaterial` for steep slopes and the border mountains. Every map is
  optional:

  ```json
  "material": {"albedo": "textures/ground/sand_albedo.png",
               "normal": "textures/ground/sand_normal.png",
               "roughness": "textures/ground/sand_roughness.png",
               "ao": "textures/ground/sand_ao.png",
               "height": "textures/ground/sand_height.png", "heightScale": 0.05,
               "size": 4.0, "tint": [1, 1, 1], "normalStrength": 1.0, "roughnessValue": 0.9,
               "microShadow": 0.6}
  ```

  `size` is metres per repeat. Normal maps use the OpenGL convention (green =
  up). Without an albedo the layer keeps the biome colour but still adds the
  normal / roughness / AO detail. A height (the `height` map, white = high,
  or else the albedo's alpha, if present) does two things: where layers meet,
  the higher texels win (stones poke through sand) instead of a soft
  cross-fade; and with `heightScale` (metres from the map's black to its
  white; 0.03-0.08 for stony ground, 0 = off) the ground has real relief
  within 18 m of the camera (parallax occlusion; further through a long lens).
  `microShadow` (0..1, 0 = off) lets the AO map shadow the sun as well: under
  a low sun the pits between stones go dark, which is what gives gravel and
  broken earth their grain; at noon nothing changes. Use it with an AO map
  that shows the texture's own pits (bright on open ground, dark only in the
  gaps): a map with a grey base level darkens the whole layer. Normal,
  roughness and AO are
  packed into one texture on load and the height into the albedo's alpha, so a
  layer costs two texture fetches (plus the parallax steps near the camera).
  Far away each layer is drawn 5x, 25x... larger (the scale ladder in
  [01-architecture.md](01-architecture.md)), so nothing needs setting up for
  distant ground to keep its texture.
- `biomeColor` (0..1) recolours a layer with the biome's own colour (with its
  noise and patches), keeping only the texture's light/dark detail: the
  palette stays art-directable, the texture adds pebbles, straw, cracks.
  Savanna's savannah soil uses it so the ground stays golden next to the grass.
- Each terrain vertex blends up to three layers (the three that weigh most in
  its LOD node); whatever weight is left (untextured biomes, mud) shows the
  vertex colour. Rock is projected from three sides, so cliffs don't stretch.
- Distance tiling: beyond ~6 repeats a second copy of each texture, rotated
  and 3.7× larger, is blended in so the repeats stop lining up, and a large
  scale noise (`detailTexture` at `detailScales.y`) varies the brightness
  (empty by default: a neutral grey, no variation; Savanna's scene sets
  `textures/ground_detail.png`).
- Savanna: soil (savannah, camp), sand (desert), leaf litter (jungle) and rock
  (rocky, cliffs); the swamp keeps its colours. The textures come from
  `tools/generate_assets.py`.
- Hand edits: the editor's sculpt and paint brushes (docs/05-editor.md, E4)
  add a height offset and a painted biome on top of all of the above.
- `Terrain::biomeWeights(x, z)` gives the per-biome weights to anyone
  (foliage, grass, gameplay).

**Biomes and plants are files.** Scenes share them; a scene has none of its own.
- The Terrain lists its biomes and sub-biomes by file:
  `"biomes": [{"asset": "biomes/meadow.biome"}, {"asset": "biomes/rocky.biome"}]`.
  The first fills whatever the others leave; later ones lie over earlier ones.
- A `.biome` file is JSON with the fields of `TerrainBiome` (`name`, `color`,
  `coverage`, `material`...; a missing `name` becomes the file name), plus
  what grows there:

  ```json
  {"version": 1, "name": "Rocky", "color": [0.42, 0.38, 0.32], "coverage": 0.35,
   "foliage": [{"type": "foliage/rocks.foliage", "density": 1.0}],
   "grass":   [{"type": "grass/meadow.grass",   "density": 0.25}]}
  ```

- A `.foliage` file holds the fields of `FoliageType`, a `.grass` file those
  of `GrassLayer` (missing keys keep the defaults). Where a plant grows is
  not in its file: the biomes that list it decide.
- **The terrain grows them** (`TerrainPlants`): one foliage layer per
  `.foliage` file, one grass field per `.grass` file. A file's density at a
  point is the sum over the biomes of the biome's weight there times the
  density it gives the file. So a file that several biomes list is one layer,
  which blends across their borders. A density below 0 pushes the plant
  further out of that biome, one above 1 reaches further into its neighbours.
- A layer's name is its file's name (`rocks`): that is what `avoid`,
  `FoliageArea`, sub-biomes and hand edits refer to. Two files of one name in
  the same terrain are reported in the log, and the first is used.
- `Terrain::foliage()` is the foliage in the running scene (chopping,
  queries); it can be null until the terrain has started. The Terrain's own
  settings for it are `foliageMargin`, `foliageCellSize`, `foliageFocus` and
  `foliagePreload`.
- **What stays in the scene** is about places: hand-placed and removed plants
  (`FoliageEdits`, on the Terrain), clearings (`FoliageExclusion`), thinner
  and denser regions (`FoliageArea`), and where a sub-biome lies
  (`TerrainMask`, rivers, lakes).
- **Live editing.** `ve::DataAssets` (`ve/assets/DataAsset.hpp`) caches these
  files. A file changed on disk is reloaded within half a second, and the
  ground or only the plants follow.
- **In the editor:** the Tools panel of a selected terrain has **Biomes** and
  **Sub-biomes** (add or make a file, order, take off), and **Show where it grows**. **Edit**, or a double
  click in the Assets panel, opens a file: changes apply live, in every
  scene that uses it, and are marked unsaved (`*`) until **Save** writes the
  file; **Revert** drops them, and is the way back since asset edits have no
  undo of their own. Unsaved edits win over changes on disk.
- Test: `world.biome_files`.

**Scenes from before 2026-12** have biomes written out in the Terrain, and
`Foliage` / `GrassLayer` / `BiomeVegetation` objects. Those load without their
biomes and plants, with a warning; nothing is lost, and saving keeps them.
Convert the scenes of a project once:

```
python tools/convert_biomes.py <project>/assets --check    # says what it would do
python tools/convert_biomes.py <project>/assets
```

What is the same in several scenes becomes one file. What only shares a name
stays apart (`foliage/Acacias.foliage`, `foliage/jungle/Acacias.foliage`), so
every scene looks as it did; to share one, let the biomes list the same file.
Scripts that make scenes can go on writing the old form with the script's
`load_scene()` and `save_scene()`, as those in `tools/blender` do.

**Vegetation** (`ve/world/Vegetation.hpp`, `LodModel.hpp`).
- Plants reference meshes by:
  - a glTF path. Nodes named `*_LOD0`, `*_LOD1`... (or `LOD0`...) form the LOD
    chain; otherwise the first mesh node is used.
  - or a `MeshLibrary` name, for meshes a game generates in code (Savanna's
    procedural trees).
- `avoid = "Acacias:2.5"` keeps a plant that far from another.
  `biomeThreshold > 0` turns its density into all-or-nothing.
- Game code can still spawn a `Foliage` or `GrassLayer` with rules of its own
  (`biomes = "*:1, Rocky:-1.2"`: `*` is a constant, the weights add up to 1).
- Optional impostor as the last LOD.
- Alpha-masked glTF materials become cutout materials automatically, so grass
  cards just work.
- **Hand edits** (docs/08-world-streaming.md, phase 7): `FoliageEdits` on
  the Terrain holds instances taken out ("Layer@gx,gz") and placed by
  hand (layer, x, z, yaw, scale, variant); the editor's "Plants by hand"
  writes it. They apply on top of the cells (cooked or placed), so the rules can
  change under them. A `FoliageArea` (circle, box or spline corridor, with
  `falloff`) scales layers' density: `layers = "Acacias:0.3, Baobabs:0"`
  (factors above 1 raise the keep chance up to the rules' density). Areas
  change placement: their sectors recook.
- `FoliageExclusion` on any object keeps vegetation out: the camp, inside
  the huts, under building pieces.
  - **Shape:** a circle (`radius`) or a box (`box`, `size`, turning with the
    object's yaw), with an `offset`.
  - **Grass falloff:** grass thins out over `falloff` past the edge.
  - **What it affects:** `foliage` and `grass` each switch on separately.
  - **Changing it while playing** (a building placed or removed, an
    exclusion moved in the editor) doesn't rebuild everything.
    `Foliage` re-places only the cells around the change
    (`FoliageSystem::setExclusions`), keeping chopped / picked states;
    `GrassLayer` re-bakes its window in the background, as it does after
    terrain brush edits. Ghost previews (`PlacementGhost`) are ignored.
