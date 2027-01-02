# Rivers, lakes and water (proposal)

**Status:** design agreed (D43, section 13); phases 1-4 built (section 12).

## 1. Goal

Water you author like roads: draw a river, lake or swamp in the editor and
the world follows. The river cuts its bed, the banks and the plants around
it change, the surface flows, and it all streams and cooks like the terrain.
The target is a Far Cry 2 sized map: rivers that wind, branch and meet, lakes
and swamps, and roads that cross on bridges or fords.

What the user asked for:

- **Spline rivers** with, at every control point: width, depth, bank
  falloff and edge noise.
- They **paint** exclusions and biomes.
- **Lakes and other bodies of water**: closed shapes or a water level.
- The surface **flows**: flow directions in the shader, foam, rapids.
- It works with **streaming and far looks**: a simple mesh and shader far
  away, the full shader close up.
- It **prepares for interaction**: wading and driving make ripples and foam.
  This document recommends what goes in the engine and what goes in the game.

**Not goals (for now):** simulated water (no flooding, no water that moves
over terrain, no dams that fill up); oceans with waves (the existing `Water`
plane stays the sea). (Under water was a non-goal at first: it is section 15.)

## 2. Where we are

| Piece | Today | File |
|---|---|---|
| Road splines | `TerrainSpline`: flat across `width` x each point's width factor, `falloff` banks, ground-following profile smoothed over `smoothing` m, `heightOffset`, biome paint, surface mesh, wheel tracks. Applied after stamps and brush edits, in scene order | `world/TerrainSpline.hpp`, `TerrainData::generateHeight` (Terrain.cpp:214) |
| Riverbeds | a `TerrainSpline` with a negative `heightOffset`: the bed is flat, there is no water in it, and the "river" can run uphill | (same) |
| Spline points | position + **one** width factor | `scene/Spline.hpp` (`SplinePoint`) |
| Stamps | analytic only: Flatten (to a height, + noise pools) or Raise (a cone / dome, + ridged noise) | `TerrainStampShape` (Terrain.hpp:137), `TerrainData::baseHeight` (Terrain.cpp:375) |
| Water | `vfx::Water`: **one flat plane** (default 640 m) at its object's height. `water.frag` does depth-tinted colour, procedural-noise ripples, sky reflection, sun glint, shore foam from scene depth, rain, and ray-traced reflections in the `.rt` variant | `effects/src/vfx/Water.*`, `effects/shaders/water.frag` |
| Water level | `Terrain::waterLevel`: one height for the whole world. Ground below it turns to mud; the maps treat everything below it as lakes | Terrain.cpp:501, `TerrainMaps` |
| Rivers in the maps | made up from flow: an upstream area of at least `riverArea` km² counts as water for `waterDistance` and `moisture`. Not drawn | `TerrainMaps.hpp` |
| Vegetation | `FoliageExclusion` with `spline` (a corridor), sub-biome `TerrainMask`s, biome rules, `environment` rules on the maps | `world/Vegetation.hpp` |
| Cooking | per 256 m sector, stamped with a hash of the sources reaching it; roads and stamps are sources | 08-world-streaming.md |

So what we have is a riverbed without water, and water without a river. This
proposal joins the two and gives them one shared description.

### Image stamps (the user's side question)

**Built since** (`Mode::Image`, which adds; the other blends below are not
built): see docs/06-world.md. As it was when this was written: stamps are analytic
shapes: `TerrainStampShape::Mode` is `Flatten` or `Raise`
(`engine/src/ve/world/Terrain.hpp:137-160`), evaluated as a radial falloff in
`TerrainData::baseHeight` (`engine/src/ve/world/Terrain.cpp:375-410`). The
sculpt brushes are radial too, with no alpha image (`Terrain::Brush`,
Terrain.hpp:574; `Terrain::applyBrush`, Terrain.cpp:1484). Only one height
image exists: the heightmap for the **whole** terrain (`TerrainShape::heightmap`,
loaded by `TerrainHeightmap::load` from a 16-bit PNG or a raw `.r16`,
Terrain.cpp:173-212).

That loader and its bilinear `sample(u, v)` are what an image stamp needs, so
adding one is small: `Mode::Image` with an image path, a size in metres, the
object's yaw as the rotation, a height scale, a blend (add, max, min, or
replace with a falloff) and the usual falloff. The image's hash goes into the
sector stamps, as the heightmap's does. Rivers don't depend on it (lake beds
could use one later), so it is listed as a separate piece of work (section 12).

## 3. Principles

1. **One description of the water, read by everyone.** The terrain (carving,
   mud), vegetation (exclusion, banks), the maps (distance to water,
   moisture), the surface meshes, gameplay (depth, flow) and the cook all read
   the same immutable water data. Nobody keeps their own copy of where a river is.
2. **Water is part of the terrain snapshot.** Rivers and lakes join stamps,
   roads and masks in `TerrainOverlays`. They arrive in `TerrainData`, so a
   worker that samples heights sees the water that carved them. That keeps them
   consistent with no extra locking, and the sector stamps get them for free.
3. **The surface is computed, not placed.** A river's water height comes from
   the ground along it, smoothed, and never rises downstream. You draw the
   path; you don't place the water height at every point (unless you want to:
   section 4.2, locks).
4. **The engine gives mechanisms, the game gives rules** (as with networking,
   D38): queries, meshes, flow, a disturbance simulation and buoyancy belong in
   the engine; what splashes, how loud, and whether a truck stalls belong in
   the game.
5. **The look is a plug-in.** The engine builds the water geometry, with flow
   in its vertices. The shaders that draw it live in `effects/`, as
   `water.frag` does today, and are registered through a hook. The layering
   rule stays: the engine never includes effects code.

## 4. Data model

### 4.1 Per-point values on splines

`SplinePoint` has one value besides its position: `width`. Rivers need
several, and roads would like some too (a per-point falloff, for example).
Proposal: **named per-point channels on `Spline`**:

```cpp
spline.setChannel("depth", {2.0f, 2.5f, 1.2f, 0.4f});  // one value per control point
const SplinePath::Sample s = path->at(d);
float depth = path->channel(s, "depth", /*fallback*/ 1.0f); // interpolated like width
```

- They are stored with the points, and inserting, removing or reversing
  points keeps them in step. They are saved as `"channels": {"depth": [...]}`
  next to `points`, so existing scenes don't change.
- They are interpolated along the path like `width` (each channel's value at
  each sample is stored in the path), so `closest()` returns them too.
- The editor's point inspector lists a spline's channels. The component that
  uses them (River, Lake, TerrainSpline) declares the names and defaults it
  reads, and the inspector shows them with a range and a tooltip.

The alternative is a `RiverPoint` array on the River object, kept in step
with the Spline's points by hand. That is simpler at first, but every tool
that edits points (insert, delete, reverse, undo) would have to know about it.

### 4.2 River

`ve::River` (`world/Water.hpp`): a GameObject with a Spline, drawn from source
to mouth (the point order is the flow direction; Reverse flips it).
Create > Water > River / Stream / Rapids presets.

| Field | Per point (channel) | Meaning |
|---|---|---|
| `width` | width factor | wet width at normal water level (m) |
| `depth` | `depth` | water depth at the centre of the channel (m) |
| `bankFalloff` | `bank` | how far the banks blend back into the land on each side (m) |
| `bankShape` | | cross-section exponent: 1 = a V, 2 = a U, 4+ = a flat-bottomed box |
| `edgeNoise` | `noise` | how far the shoreline wanders in and out (m), with `edgeNoiseScale` (m per wiggle) and `edgeSeed` |
| `freeboard` | | the banks are lifted to at least this far above the water (m) where the land beside the river is lower than the water: no water spilling over the land |
| `flowSpeed` | `speed` | surface speed (m/s); the default comes from width, depth and slope (section 4.4) |
| `smoothing` | | length (m) over which the water surface is smoothed along the river (as for roads) |
| `surfaceOffset` | | moves the surface up or down from the computed profile (m) |
| `lock` | `lock` (0/1) | a point whose own height is the water height (a weir, a waterfall's top, a level to hold under a bridge) |
| `biome`, `biomeFalloff`, `biomeStrength` | | biome painted on the banks (mud, reeds) |
| `bedBiome` | | biome painted under water (gravel, silt) |
| `bankSubBiome`, `bankSubBiomeWidth` | | sub-biome laid along the banks (reed beds, no tall trees) |
| `clearFoliage`, `clearGrass`, `shoreMargin` | | the wet area and `shoreMargin` m beyond it keep foliage / grass out |
| `joinsInto` | | the River or Lake (an `ObjectRef<>`) this one flows into; set by snapping its last point onto another river or into a lake (empty: the water its last point is in) |
| `branchesFrom` | | the River or Lake this one leaves (a fork or delta arm); set by snapping its first point (empty: the water its first point is in) |

**Cross-section** at distance `s` from the centre line, with half-width `h`
(width x factor / 2, + edge noise) and surface height `y`:

```
bed(s)  = y - depth * (1 - (s/h)^bankShape)          for s <= h
ground  = mix(bed(h)... land, falloff over bankFalloff)  for h < s <= h + bankFalloff
banks   = max(ground, y + freeboard) within the falloff where the land is below the water
```

The edge noise is a 1D noise along the river's length, one pattern per side,
so the two banks wander independently: points, gravel bars and bays. It
changes the carve, the masks and the shoreline. The water mesh doesn't follow
it (section 6.1).

### 4.3 The water surface profile

As a `followGround` road does, the river samples the ground along its path
every 2 m (`kProfileStep`) **before** any water carving, smooths it over
`smoothing` m, and then:

1. **Never uphill**: walking downstream, `y[i] = min(y[i], y[i-1])`. Where the
   land rises under the path (a ridge, or a heightmap seam), the river cuts
   through it, and the carve deepens there. The editor warns when the cut is
   deeper than a threshold, as it means the path is drawn badly.
2. **Locks** pin the surface at locked points. Between locks it is a monotonic
   fit of the smoothed ground. A downstream lock higher than its upstream
   neighbour is clamped, with a warning.
3. **Joins**: a river that `joinsInto` another ends at the other's surface
   height at the join point, and its profile is raised upstream if it needs to
   be (a tributary never ends below the river it feeds). Rivers are solved in
   dependency order (main stems first), and the editor refuses to make a cycle.
4. **Into a lake**: a river whose mouth is inside a lake ends at the lake's
   level; a river that leaves a lake starts at it.
5. The steepness of the result (the drop per metre) is kept per profile
   sample. It decides flow speed, rapids and foam (section 6.2).

This profile is the only thing that depends on the ground along the **whole**
river. It is computed once per snapshot (cheap: a 5 km river is 2500
samples). An edit upstream can lower the water everywhere downstream, so the
"reach" of a river edit is the river's whole bounds, as for followGround roads
today (`TerrainData::editReach`).

### 4.4 Flow

The flow direction is the tangent of the spline, so nothing needs to be
painted for rivers. Speed across the channel follows a simple profile:
fastest at the centre line (where the water is deepest), slowing to 20 % at
the banks, faster on the outside of bends (from the curvature). Speed along
the river comes from slope and depth, `v ~ k * sqrt(depth * slope)` (a
Manning-like rule, clamped), unless `speed` is set on the point.

### 4.5 Lakes, ponds and swamps

`ve::Lake`: a GameObject with a **closed** Spline that is the shoreline. The
water level is the object's height (move it with the gizmo). Create > Water >
Lake / Pond / Swamp.

| Field | Meaning |
|---|---|
| `carve` | on: dig the bed to `depth` inside the shore. Off: fill what the terrain already has (a basin from a heightmap) up to the level, inside the outline; the outline only needs to be roughly right |
| `depth`, `shelf` | deepest point (m); the bed reaches it `shelf` m in from the shore (a smoothstep on the distance to the shore) |
| `bedNoise`, `bedNoiseScale` | bumps on the bed: shallows, islands that break the surface (a swamp) |
| `bankFalloff`, `edgeNoise`, `freeboard` | as for rivers |
| biome / sub-biome / clearing fields | as for rivers |

- The outline's width factor (and channels) apply around the shore: a wider
  bank here, a steeper one there.
- **Islands**: a child Lake with `island` set raises land out of its parent.
  This comes later; until then, bed noise makes islands in swamps.
- A **swamp** is a shallow lake (0.3-1 m) with strong bed noise, the Swamp
  biome on its banks and bed, reeds through the shallows, and dark, slow,
  still-water shading.
- The global `Terrain::waterLevel` and the `vfx::Water` plane stay as the sea
  (or a world-wide water table) and keep working as they do now. The plane
  shows through any lake or river carved below it, so a level whose "sea" is
  really low ground (Savanna's swamp) uses a Lake with `carve` off instead.

### 4.6 Where it lives

```
River / Lake (GameObjects in the scene, + Spline)
      │  (Terrain gathers them, like roads and masks)
      ▼
TerrainOverlays::rivers / lakes ──► TerrainData (immutable snapshot)
      │                               ├─ profiles solved (dependency order)
      │                               ├─ generateHeight: carve after stamps + edits, before roads
      │                               ├─ generateBiomes: bank / bed biomes
      │                               └─ water(x, z) → WaterSample
      ▼
WaterSurface (meshes, LOD, materials)    vegetation / maps / gameplay read water(x, z)
```

```cpp
/// The water at a point (TerrainData::water, thread-safe).
struct WaterSample {
    bool wet = false;      ///< inside a river, lake or below the sea level
    float surface = 0.0f;  ///< water height (m, world)
    float depth = 0.0f;    ///< surface minus ground (m)
    glm::vec2 flow{0.0f};  ///< surface velocity (m/s, world x, z)
    float shore = 0.0f;    ///< distance to the nearest shore (m; beyond the wet edge: negative)
    uint32_t body = 0;     ///< which river / lake (object id); 0 = the sea
};
```

`Terrain::water(x, z)` is the same query as the snapshot's `water(x, z)`, for
game code (wading, buoyancy, footsteps, AI that avoids deep water). Sea level
answers too, so game code has a single call to make.

## 5. Terrain carving

- **Order**: generator (heightmap / fields) → stamps → brush edits →
  **rivers and lakes** → roads → (cooked). Water carves after the hand edits
  because a river must hold its water whatever was sculpted. Roads come after
  water so that they cross it:
  - **Fords**: under a river or lake a road never raises the ground; it
    can only lower it. Its height is clamped to the bed, fading in over the
    first 0.3 m of depth (`TerrainData::generateHeight`). So the water always
    flows over a road and is never dammed by it, followGround or not.
    Drawing the river shallower there (`depth` 0.3 at that point) makes a
    drivable ford. Road meshes use `"mode": "Ground"` materials so the water
    covers them (they show through it like the rest of the bed).
  - **Bridges**: a road with `bridge` on stops flattening wherever the water
    query says wet (it keeps its profile across but doesn't fill the channel),
    and the game places a bridge prefab or a `SplineInstancer` deck there.
    Bridge abutments: the road's falloff still shapes the banks.
- **Relation to roads**: the code is shared. The closest-point lookup and
  bounds test, the profile smoothing and the falloff blend in
  `generateHeight` move into one helper used by both. A river is "a road whose
  profile is the water surface minus a cross-section, and that never goes
  uphill". The old way of making a riverbed (a road with a negative
  `heightOffset`) keeps working.
- **Relation to stamps**: a lake is a Flatten stamp with an outline instead
  of a radius, and a bed instead of a flat target. Image stamps (section 2)
  would later let a lake bed or a canyon come from an image.
- **Performance**: carving costs about what roads cost: per sample, a bounds
  test, then `closest()` against the paths that reach it. For dozens of rivers,
  the overlays get a coarse grid (256 m: the sectors) listing which rivers and
  lakes reach each cell, so a sample only tests its cell's entries. The roads
  get it too.
- **Mud**: the ground colour's "near water" mud currently tests against the
  global `waterLevel` (Terrain.cpp:501). It uses `water(x, z).surface` instead,
  so river banks and lake shores get mud, with a wet band at the waterline.

## 6. The water surface

### 6.1 Meshes

- **Rivers**: a ribbon along the profile, one cross-section every ~2 m
  (closer on tight bends), 4-16 vertices across (about 1 per metre of width).
  Its edges reach **past** the wet width, `overlap` m (default 1.5 m) into the
  banks and under the ground. The visible shoreline is where the water plane
  meets the terrain, softened by the shader's depth fade (as now). So the
  edge noise, the ruts of a ford and every bump of the bank show in the
  shoreline with no extra geometry, and the mesh can stay smooth.
- **Lakes**: the outline (plus overlap) triangulated (ear clipping, with an
  interior grid every 8 m so vertex flow and fog work), flat at the level.
- **Joins**: a tributary's ribbon ends at its parent's centre line. In the
  last `joinBlend` m (default: the parent's half-width) its vertex flow blends
  into the parent's, and its surface into the parent's height. Where the two
  overlap, the tributary's vertex alpha fades to 0, so the overlap isn't drawn
  twice. Rivers ending in lakes do the same over the lake.
- **Vertex data** (the fixed vertex format already has room for it):

  | Attribute | Holds |
  |---|---|
  | position | surface point (world, per chunk origin) |
  | normal | up (the surface is nearly flat; slope comes from the profile) |
  | uv | u = across (0 left bank .. 1 right bank), v = metres along the river (texturing, foam streaks) |
  | tangent.xz | flow velocity (m/s) |
  | tangent.w | flow phase offset (so neighbouring rivers don't pulse together) |
  | color.r | turbulence 0..1 (rapids: from the drop per metre and the speed) |
  | color.g | distance to the shore, normalised (foam lines, shallower colour) |
  | color.b | body kind: 0 still (lake / swamp), 1 flowing |
  | color.a | edge / join fade |

### 6.2 Shading: flow, foam, rapids

The current `water.frag` lights a procedural noise height field. Up close it
reads as still water. Moving water needs textures moved along the flow:

- **Flow-mapped normals** (the standard two-phase method: Vlachos, "Water
  Flow in Portal 2", SIGGRAPH 2010). Sample a tiling detail normal map twice,
  offset by `flow * phase` with two phases half a cycle apart, and cross-fade
  them with a triangle weight so the stretch resets without a visible pop.
  Here the flow is the interpolated vertex flow, so spline rivers need no
  flow texture. Two scales (fine ripples, broad swell) and the existing wind
  ripples are added on top; still water (`color.b` 0) gets only wind and rain.
- **Foam**, from four sources added together and drawn as a tiling foam
  texture moved with the same flow phases:
  1. **shore**: shallow water, from scene depth (the existing foam), wider
     where the flow is fast;
  2. **rapids**: `color.r` turbulence, broken up by noise, with rougher normals
     and a whiter body colour;
  3. **obstacles**: where the water depth behind the surface is small but the
     shore distance is not (a rock or a post in the stream), foam trails
     downstream. This is approximated from the depth buffer, and the
     interaction simulation (section 9) does it properly;
  4. **joins**: a foam line where two flows meet.

  (As built, the shore's foam and the simulation's are drawn from the foam
  sheet, and shore foam is off by default: section 16.)
- **Rapids** come from the profile: a drop of more than about 2 % over 10 m
  gives turbulence, which raises the normal strength and foam. Where a lock
  makes a sharp drop (a weir or small fall), there is a band of foam. Real
  waterfalls (a vertical sheet) are a mesh of their own and come later.
- **Body colour and clarity** per body (`deepColor`, `shallowColor`,
  `absorption` on each River / Lake, as on `Water`): a clear stream, a brown
  swamp, a green lake.
- **Ray tracing**: the `.rt` reflections carry over unchanged. Water stays out
  of the acceleration structure (transparent queue), so it doesn't reflect itself.
- **Textures**: tiling water normal maps (two scales) and a foam texture are
  generated by `tools/generate_assets.py`, like the ground textures (read
  normals with `veUnpackNormal`: cooked normal maps are BC5).
- **Upscaling (risk)**: the surface moves while its depth doesn't. Temporal
  upscalers (TAA, DLSS) reproject the scene behind the transparent surface
  and can smear or ghost the moving foam. The water writes no motion vectors
  (it is transparent). The plan is to measure first. If it smears: give DLSS a
  reactive / transparency mask (the water's alpha) and give TAA a
  reduced-history weight under water.

### 6.3 Not textures, but maybe later

A **baked flow texture** per sector (2 m texels, flow xz + foam) for places
the spline flow can't describe (eddies behind a rock, a bay where a river
enters a lake). It would be painted with a flow brush in the editor and
sampled where it exists, instead of the vertex flow. The vertex format
reserves nothing for it; the shader would read it by world position. Leave it
until the spline flow shows where it falls short.

## 7. Painting: exclusions, biomes, maps

- **Biomes**: `biome` on the banks (out to `biomeFalloff` beyond the wet
  edge) and `bedBiome` under the water, both in `generateBiomes` next to the
  roads' paint. The edge noise applies, so the bank paint follows the ragged
  shore.
- **Vegetation**: a river or lake is an **exclusion source in itself**. With
  `clearFoliage` / `clearGrass` on, the wet area plus `shoreMargin` keeps
  foliage and grass out, without having to add a `FoliageExclusion` on top.
  Underneath, the existing exclusions get a new kind, "water": a sample is
  excluded when `water(x, z).shore > -shoreMargin`, so it is exact on noisy
  shores and lakes of any shape. A grass layer can **opt in** to water
  (`inWater`: reeds, water lilies, with `minDepth..maxDepth`); the default is
  out.
- **Banks as a sub-biome**: `bankSubBiome` lays a sub-biome along the shore,
  `bankSubBiomeWidth` wide (fever trees and reeds yes, baobabs no) through
  the existing `TerrainMask` path. Rule-driven sub-biomes ("distance to
  water"), mentioned as a future step in 06-world.md, become easy here.
- **Environmental maps**: the global pass rasterises the authored water (wet
  samples from `water(x, z)`) as water sources for `waterDistance` and
  `moisture`, on top of the flow-derived rivers (`riverArea`), which stay
  for worlds without authored water. A new map, `waterDepth`, lets rules place
  things by depth. Savanna's fever trees then follow the rivers you draw.
- **Navigation**: water deeper than an agent's wading depth becomes a
  non-walkable (or costly) Recast area. This is a gathered-input change, so
  cached nav tiles pick it up.
- All of it is part of the sector stamps: moving a river makes stale the
  sectors it left and reached, as for a road today. A river counts the rivers
  and lakes it meets, named or found by position, and the brush edits along
  itself and those rivers (test: `world.river_sectors`).

## 8. Streaming, cooking and far looks

| What | Cooked? | How |
|---|---|---|
| Carved heights, bank / bed biomes | yes, already | the terrain sectors (`.vesector`); rivers and lakes join the sources in the sector stamp |
| River profiles (surface, slope, speed per 2 m) | yes, one small file per world | `cooked/world/<terrain id>/water/profiles.vewater`, stamped by the rivers, lakes and the terrain under them. A few KB per km, read whole at load (a world has kilometres of rivers, not thousands) |
| Water sample grid (surface, depth, flow, shore per 2 m) | yes, per sector, only for sectors with water | a new product in the `.vesector`, for `water(x, z)` at runtime without re-running `closest()` |
| Surface meshes | no | built from the profiles on workers, in milliseconds, like terrain meshes: their LODs depend on the camera |

**Chunks.** The surface is cut into one chunk per (body, sector): a 5 km river
crosses about 25 sectors, so it becomes about 25 chunks, culled and LOD'd one
by one. A `WaterSurface` system (engine, `world/WaterSurface.hpp`, one per
scene, like the foliage system) streams them around focus points (the camera
and players):

| Level | Distance (defaults) | Mesh | Shader |
|---|---|---|---|
| **Near** | 0-500 m | full ribbon (2 m steps, 1 m across) | full: flow normals, foam, rapids, depth colour, RT reflections, interaction ripples |
| **Mid** | 500-1500 m | 8 m steps, 4 across | the same shader with the flow detail faded out (no second phase, no foam texture) |
| **Far** | 1500 m to the terrain's view distance | 32 m steps, 2 across, all bodies in the sector merged into one mesh | `water_far`: body colour + fresnel sky reflection (SkyViewLUT) + sun glint, no depth read, no flow, no RT. A few ALU ops per pixel |

- Levels switch with hysteresis and cross-fade over a few metres (a dithered
  alpha, as foliage LODs do), so rivers don't pop as you drive.
- Far chunks are always streamed for the whole terrain's visible range (they
  are tiny: a sector's far water is a few hundred triangles). That way a river
  seen from a hill kilometres away is there, as the far foliage lists are.
- **Edges far away**: at a distance the terrain is coarse (LOD), and a water
  plane edge buried 1.5 m into a bank can show through a lower-resolution
  bank, or a bank can cover a thin river. Far chunks therefore use a wider
  overlap and a small depth bias, and a far river narrower than a few pixels
  fades out (a minimum screen width), rather than flickering.
- **Editing**: changing a river rebuilds its profile, then the chunks of the
  sectors it touched (on workers, the old ones drawn until the new ones are
  ready), with the same "nothing rebuilds while you drag" settle as the terrain.

## 9. Water interaction: engine vs game

The user's next step: walking and driving through water make it react and
foam. Recommended split:

**Engine** (mechanisms, reusable by any game):

| Piece | What it does |
|---|---|
| `Terrain::water(x, z)` / `WaterSample` | depth, surface, flow, body at any point, thread-safe (section 4.6) |
| `WaterDisturber` component | a source of disturbance on an object: a radius, a strength, optionally a local offset (one per foot, wheel or hull). The engine reads its motion (from the transform: no game code needed) and its depth from `water()`, and feeds the simulation only while it is in the water. A `WaterSurface::splash(pos, radius, strength)` call for one-off events (a thrown rock, an explosion) |
| Ripple + foam simulation | an effects-module render pass that the engine's disturbers feed: a heightfield wave simulation (compute, 2D wave equation with damping) in **nested cascades** around the main camera (below), each scrolled in whole texels. A second texture per cascade holds foam that disturbers add, that the flow carries (advected with the same flow as the shading) and that decays over seconds. The near water shader adds its normals and foam |
| `Buoyancy` component | physics helper: sample points on a rigid body, each pushed up by the displaced depth from `water()`, with drag and the flow's push. Drifting barrels, boats, a truck that floats up in a deep crossing |
| Events | `WaterSurface` raises enter / leave water and "depth changed past N" for objects with a disturber: gameplay listens instead of polling |

**Adaptive detail: cascades.** Detail matters right in front of the player
(the ripples around their legs, the bow wave of a wheel) and much less 60 m
away, where a texel covers several pixels anyway. So the simulation is a
clipmap, like the sun's shadow cascades: several square windows centred on
the camera (ahead of it, in the view direction, by a fraction of the window),
each twice the size of the one inside it at the **same texel count**, so each
has half the detail. For example, three cascades of 256²: 32 m at 12.5 cm,
64 m at 25 cm, 128 m at 50 cm. That covers the same 128 m as one 512² window
at 25 cm for 75 % of its memory and work, with twice the detail where it is seen.

- Every disturber writes into every cascade it is inside, at that cascade's
  resolution (small splashes add almost nothing to a coarse cascade; the
  wake of a truck is carried by all of them).
- Each cascade runs its own wave equation with its own texel size. The
  time step is limited by the texel size (CFL), so the fine cascade takes
  substeps while the coarse ones may step every frame or every other frame.
- The shader samples the finest cascade that holds the pixel and blends into
  the next one over the outer 10 % of each window, so no border is visible.
  Outside the last cascade there is only the flow shading.
- Cascades scroll in whole texels of their own size as the camera moves, and
  the texels that come in start flat.

**Water without a terrain.** `vfx::Water` (the sea) registers its plane with the scene's `WaterSurface` (`setPlane`), so the
ripples, foam, splashes, disturbers and `Buoyancy` work on it too. `ve::waterAt(scene, x, z)` asks for the water of
terrain and planes together, and `ve::waterCrossing(scene, from, to)` says where a path goes into it.

**Settings** (`WaterSimSettings`, part of the renderer's quality settings,
changeable at runtime; a change re-creates the textures and starts flat):

| Setting | Default | Meaning |
|---|---|---|
| `enabled` | true | off: no simulation; disturbers are still tracked (events, buoyancy) |
| `cascades` | 3 | number of nested windows (1-4) |
| `resolution` | 512 | texels across each window (64-1024) |
| `innerSize` | 32 m | size of the finest window; each next one is twice the size |
| `lookAhead` | 0.25 | how far the windows sit ahead of the camera, as a fraction of their size |
| `foam` | true | froth and foam (section 16; off: ripples only) |
| `maxDisturbers` | 64 | disturbers fed per frame, nearest the camera first |

A low quality preset might be 2 cascades of 128²; a high one 4 of 512².
F1 > Water shows the cascades and their cost.

**Game** (rules and look):

- what counts as a disturber and how strong it is (a hippo vs a gazelle; the
  truck's wheels at its speed);
- splash and spray particles, footstep and wading sounds (the engine says
  "in water, this deep, this fast": the game picks the effect);
- consequences: slower movement in water, swimming, a stalled engine,
  wet clothes, animals that drink;
- multiplayer: the simulation is local and visual on every machine (each
  client sees its own ripples from the replicated objects' motion), and
  nothing about it is replicated. Gameplay that matters (depth, buoyancy) uses
  the deterministic `water()` query, which is the same everywhere.

Why this split: the simulation is a rendering feature (it lives in effects,
next to the water shader), the query and buoyancy are world and physics
mechanisms (engine), and everything that differs between games, such as the
creatures and vehicles and how they behave, stays in the game. That is the
same line D38 drew for networking. This design prepares for it in three ways:
`WaterSample` carries flow, the vertex format carries flow, and the near
shader has a slot for the simulation's normal and foam.

## 10. Editor

- **Create > Water**: River, Stream (narrow, shallow, fast), Lake, Pond,
  Swamp. Each preset fills in sensible widths, depths, biomes and clearing,
  and starts point editing, like the road presets.
- **Point editing** as for splines (docs/05-editor.md, "Splines"). The point
  inspector shows the river's channels (depth, bank, noise, speed, lock) with
  ranges and tooltips, and edits several selected points at once.
- **Viewport drawing** for the selected body: the wet edge (blue, with its
  noise), the bank falloff (cyan), the overlap of the mesh (dim), flow arrows
  every 20 m sized by speed, rapids in white, joins as a ring. Every river in
  the scene shows a thin blue line when the Water tool is active.
- **Joining**: dragging a river's first or last point onto another river (or
  into a lake) snaps it and sets `joinsInto` / `branchesFrom`. A small icon
  shows the join, and dragging away undoes it.
- **Profile window**: the selected river unrolled along its length, with the
  ground under it (before carving), the water surface, the bed, locks and
  rapids. You drag locks up and down there. Warnings show the places where
  the river cuts deep through a rise, or where a lock was clamped.
- **F1 > Water**: chunks per level, triangles, profile solve time, sectors
  with water, the simulation window, disturbers in water.

## 11. Testing

What to check in each phase (the testbed's `world.rivers`, `world.in_water` and
`render.water_*` hold the ones that stayed):

- **Profile**: the surface never rises downstream; locks hold; a tributary
  ends at its parent's height (within 1 cm); a river into a lake ends at the
  level.
- **Carve**: depth at the centre line = `depth` (± a sample's interpolation);
  the banks are at least `freeboard` above the water inside the falloff;
  cooked == live for sectors with water.
- **Paint**: no tree stands in water; reeds (an `inWater` grass layer) only
  grow within their depth range; `waterDistance` is 0 in a drawn river.
- **Mesh**: no gaps at joins (the vertices of the join row match the parent's
  surface); every chunk has a far level; a teleport leaves no chunk at a wrong
  level.
- **Query**: `water()` on a ford, in a lake, on dry land, at sea level.
- **Interaction** (phase 6): a disturber walking through a river leaves foam
  behind it, downstream; a buoyant crate floats at the right depth.
- **Pictures**: `SAVANNA_TOUR` views of a river bend, a confluence, a ford, a
  swamp and a far river from a hill (A/B with `VE_RAY_TRACING=0` and with DLSS).

Savanna gets the content: a river from the north-west hills that branches
around an island, takes a tributary, passes under the camp road on a bridge,
crosses the two-track at a ford and ends in the swamp, which becomes a Swamp
lake. The 8 km test world gets a river system in its existing valley
(`tools/make_test_heightmap.py` already carves one).

## 12. Phases

Each phase ships something usable, keeps the build warning-free, and ends
with docs, CHANGELOG and a test.

1. **Data and carving.** Spline channels; `River` and `Lake` with every
   carving field; profiles (monotonic, locks, joins, lakes); carving in
   `TerrainData` (the code shared with roads, plus the overlay grid); mud from
   `water()`; `WaterSample` and `Terrain::water`; sector stamps; profiles and
   water grids cooked. Editor: Create > Water, wet edge / bank / flow lines
   drawn. *Done when*: Savanna's river and swamp lake carve, cook, and pass the
   profile and carve checks. (No water drawn yet: the old plane still fills
   the swamp.)
   **Done (2026-12):** `Spline` channels (`addChannel`, `setPointChannel`,
   `SplinePath::channel`; saved with the points; the point inspector edits
   them). `River` / `Lake` (`world/WaterBody.hpp`) as terrain overlays
   (`TerrainOverlays::rivers / lakes / seaLevel`); `TerrainWater.cpp` solves the
   profiles (smoothed ground, never uphill, locks, joins, the sea: no river
   surface below `waterLevel`), carves channels (cross-section, edge noise per
   side, banks and levees) and lake beds (shelf, bed noise; `carve` off only
   fills), and answers `water(x, z)`. Roads that follow the ground sample it
   after the water (fords). Mud near every water line. Water bodies are
   cooked-sector sources (one hash over all of them, since their surfaces
   depend on each other; rivers read edits along their length), and any water
   change re-shapes the land of all water bodies and of the followGround
   roads crossing them. Editor: Create > Water (River, Stream, Lake, Pond,
   Swamp), the water line, bank and flow arrows drawn for a selected river,
   the level for a lake. Savanna: "Swamp river" from the north-west hills
   through a ford on the dirt road into the swamp (sea level), the "Kopje
   stream" joining it, and the "Hippo pool". Checked: monotonic surfaces, depth at the centre (within 3 cm), banks above
   the water, the stream ending at the river's height, the river at the sea's,
   the ford (0.23 m, flowing 1 m/s), the pool's depth and a dry camp.
   **Different from the design:** joins are found by position only (a river's
   end within another's wet width plus half its bank falloff, or inside a
   lake); phase 5 added `joinsInto` / `branchesFrom`, which win over
   position when set. **Not yet:** the overlay
   grid (each sample still tests every body's bounds: fine for tens of
   bodies), cooked profiles and water grids (profiles are solved again for every
   snapshot; carved heights are cooked with the sectors), bridges (`bridge` on roads), and a cooked == live check with
   water in the editor test.
2. **Painting.** Bank / bed biomes, water exclusions, `inWater` grass,
   `bankSubBiome`, authored water in the environmental maps (+ `waterDepth`),
   nav area. *Done when*: trees stay out of the water, reeds grow in the
   shallows, fever trees follow the new river.
   **Done (2026-12):** `TerrainWaterPaint` on `River` and `Lake`: bank and bed
   biomes (in `generateBiomes`, before the later-biomes-paint-over step, so
   roads still paint over rivers), `bankSubBiome` (added to `subBiomeWeight`,
   so layer factors and grass follow it), `clearFoliage` / `clearGrass` with
   `shoreMargin` (`TerrainData::waterKeep`, folded into `foliageDensity` and
   `grassDensity`), `GrassLayer::inWater` with a depth band. The maps' global
   pass marks authored water (every wet cell, and each river's path every 8 m
   so narrow streams count) as water for `waterDistance` / `moisture`; the new
   `waterDepth` map comes from `waterAt` (maps version 4). Savanna: the
   river, stream and pool lost their `FoliageExclusion`s and paint "Swamp" /
   "Rocky" and the "Riverbank" sub-biome; a "River reeds" layer grows in their
   shallows. Checked: no
   trees in the water, the bank / bed / sub-biome weights, no baobabs on the
   banks, grass cleared in the water but not for an `inWater` layer, and the
   maps' depth and distance at the river. **Different from the design:** no
   new exclusion kind; clearing is a density factor (like sub-biomes), which
   reaches foliage, grass and their cooking stamps in one place. **Not
   yet:** the nav area (deep water as non-walkable): left for when a game
   needs agents to avoid water (a gathered-input change in `NavMeshSurface`).
3. **The surface, near.** Ribbon and lake meshes with flow vertex data, joins,
   chunks per sector; the new near shader (flow normals, foam sources, rapids,
   per-body colour) in effects, registered through the engine hook; water
   textures generated. The existing `Water` plane stays as the sea. *Done
   when*: Savanna's river flows visibly in the right direction, foams at its
   rapids and where it meets the tributary, and has no seams at joins (with and
   without ray tracing).
   **Done (2026-12):** `WaterSurface` (`world/WaterSurface.hpp`, one per
   scene, made by the first River / Lake) builds a chunk per (body, 256 m
   sector) from the snapshot (`buildChunks`, any thread), as child objects
   with a `MeshRenderer` each, again whenever the snapshot changes. Rivers:
   a cross-section every 2 m, 4-17 vertices across (1 m), following each
   side's wet edge plus `overlap` (1.5 m), the inner side kept within the
   bend's radius; the strip's border section is in both chunks, so they meet
   exactly. Lakes: a grid (2 m) where any corner is within `overlap` of the
   water. Vertex data as in 6.1 (flow in the tangent, turbulence / shore /
   flowing / fade in the colour). Turbulence comes from the drop over 10 m
   (1.2-4.5 %) and from rivers joining or leaving (foam spots). A river
   fades out over the water it flows into (its parent's half width; a lake
   or the sea: its own width). The look is a plug-in:
   `WaterSurface::setMaterialFactory`, set by `vfx::registerTypes` to
   `vfx::riverWaterMaterial` (`river.vert` / `river.frag`, with an `.rt`
   variant for reflections). `WaterLook` on River / Lake (deep / shallow
   colour, absorption, shore and rapids foam, flow scale and strength, wind
   ripples) changes the material only, never the terrain. **Also:** a river
   ending in other water now eases down to its level over a 3 % grade (it
   used to drop in its last 2 m: a little waterfall), and one leaving water
   eases down from it. **Different from the design:** the water textures are
   generated at startup by the effects (a 256 px tiling ripple texture:
   normal, foam pattern, height), not files from `generate_assets.py`;
   tributaries keep their own flow up to the join (their fade hides the
   change). **Not yet:** a background build (chunks are built on the main
   thread when the snapshot changes: a few ms for Savanna), joins between a
   river and a lake drawn as one, the upscaling check (phase 4).
4. **Streaming and far looks.** `WaterSurface` streaming, mid and far
   levels, `water_far.frag`, cross-fades, the far edge fixes; the upscaling
   check (and the reactive mask if needed). *Done when*: the 8 km tour shows its
   river from 3 km without popping, and the F1 numbers are measured and
   written down here.
   **Done (2026-12):** `WaterSurface` builds all three levels on a worker
   (`jobs::submit`) whenever the snapshot changes, keeping the old surface
   until the new one is ready and reusing the chunk objects that remain.
   Near (2 m sections, 1 m across, 2 m lake cells), mid (8 m, 4 m, 8 m) and
   far (32 m, 2 vertices across, 32 m cells); each (body, sector) picks its
   level from the camera's distance to the sector (`nearDistance` 500,
   `farDistance` 1500, `hysteresis` 40 m), and near meshes are uploaded only
   while near. Every level cuts a river where its centre line crosses a
   sector border, and lake grids are aligned to the sectors, so all levels
   have the same chunks and neighbours at different levels meet exactly (a
   cross-section is a straight line; the bend limit is measured over a fixed
   4 m). `river_far.frag` (with `vfx_water.glsl`, shared with `river.frag`):
   body colour, fresnel sky, a soft glint, no depth read; `river.frag` fades
   into that look over the last 40 % before `farDistance`
   (`WaterMaterialKind`). Rivers narrower than ~3 px fade out at every
   level. The 8 km world has a river ("Big river": 4 km from the eastern
   mountains to the sea, 8 to 36 m wide). **Measured** (RTX 5070 Ti laptop,
   1600x900): the Savanna river filling most of the screen cost 0.6 ms in
   Transparent with ray-traced reflections (0.22 ms without), 5 draw calls,
   before tessellation, caustics and foam (now: section 14, "Cost");
   the 8 km world's river from 1-2.5 km away (`SAVANNA_TOUR_WATER` A/B over
   the river's pixels, summed RGB difference out of 765): drawn far, it is
   within 3-8 of an all-far render; drawn mid, within 3.5 of an all-mid
   one; the full shader there differs from the far one by ~10 even
   unblended, so the switch can't pop by more. From 3 km the river is a
   3-5 px line. **Upscaling**: rapids up close with no upscaling, TAA at
   0.5 scale and DLSS performance (static camera, the water moving): no
   ghosting or trails along the flow; TAA is softer (edge energy 8.9 against
   12.2 native), DLSS keeps the ripples and foam (17.1): no reactive mask
   needed so far. **Different from the design:** far chunks are per body,
   not merged per sector (a few dozen draws for a big world's rivers), and
   the levels switch without a dithered cross-fade (the looks converge
   instead). **Not yet:** a wider overlap far away (every level needs the
   same border sections), far meshes for bodies beyond the camera's far
   plane are still made (tiny).
5. **Editor tools.** Channel inspector, joining by snapping, profile window,
   F1 > Water, presets polished.
   **Done (2026-12):** `River::joinsInto` / `branchesFrom` (`ObjectRef<>` to
   a River or Lake, saved by id, hidden in the generic inspector): the join
   solve uses the named body when it exists and falls back to position.
   `findWaterJoin(scene, river, p, slack)` finds what an end at p joins (a
   lake around it, else the nearest river centre line within its wet half
   width + slack); the editor's point drag (and `Editor::moveSplinePoint`)
   snaps a river's first / last point onto it within ~14 px and sets or
   clears the link in the same undo step. The viewport draws the terrain's
   own wet edge (noise included, at the water's height), the mesh overlap,
   rapids in white, flow arrows sized by speed, join rings, and the other
   bodies thinly while editing. The point inspector has ranges, tooltips and
   the resulting values for the channels, `lock` as a checkbox, Alt+click /
   **Select all** to edit several points, and a **Joins** section with
   **Disconnect**. `riverProfileView(td, id)` (`RiverProfileView`: ground before
   carving via `TerrainData::groundBeforeWater`, surface, bed, speed, grade,
   locks with wanted / held heights, deep cuts) feeds the River profile
   window (cached per snapshot; drag locks, double-click selects a point,
   warnings for cuts deeper than 4 m and clamped locks). F1 > Water:
   `WaterSurface::stats()` (chunks / triangles per level, bodies, sectors,
   mesh build ms) and `TerrainData::waterSolveMs()`. The presets set looks,
   paint and clearing, with biome names taken only if the terrain has them.
   The editor test's `water:` lines check unjoin / snap (0.000002 m off the
   centre line) / undo / redo, the terrain using the link, two locks with
   the second clamped to the first, and the F1 stats; Savanna's water solves
   in 0.2 ms and its three levels build in ~11 ms on a worker.
   **Different from the design:**
   there is no separate "Water tool": the other bodies show while editing a
   river or lake's points. **Not yet:** dragging a whole river's surface (only
   locks). (The simulation and disturbers in F1 > Water came with phase 6.)
   **Fixed after review (2026-12):** (1) Savanna's 4 km sea plane at y = 0
   showed through the hippo pool (its bed goes below 0): it is replaced by
   "Swamp water", a Lake with `carve` off at level 0 over the swamp basin.
   Lake chunks now also take every cell the shoreline passes near, so a
   ragged shore gives the same chunks at every level. (2) Joins: a river's
   surface takes the other water's height from where it enters it (the ease
   ends there, not at the other's centre line), and its ribbon fades by how
   far inside the other water each vertex is, the edges past its own water
   line sooner: no seam or raised edge over the parent. (3) Editing water
   rebuilt (and re-cooked) the land of every water body and every road
   crossing any of them, and `editReach` then grew it by every river:
   most of Savanna. Now a change reaches the body, the rivers depending on it
   (`Terrain::waterParents`: joins named or found), and the roads crossing
   those; only brush strokes and stamps go through `editReach`; each body's
   cook hash covers its own shape (not its look) and its parents'. Editing
   the kopje stream rebuilds 137 x 185 m (was 393 x 583 m, the swamp river's
   box and more).
6. **Interaction foundations.** `WaterDisturber`, the ripple and foam
   simulation pass, near-shader hookup, `splash()`, `Buoyancy`, enter / leave
   events. Savanna: the player wading leaves ripples and foam, the truck
   throws foam at the ford, barrels drift downstream. Splash particles and
   sounds stay in the sandbox (the game side).
   **Done (2026-12):**
   - **Engine** (`ve/world/WaterInteraction.hpp`):
     - `WaterDisturber` (`radius`, `strength`, `foam`, `offset`, `depthMarks`,
       `onWater`), tracked by `WaterSurface::lateUpdate`. Each frame it gets
       its position, velocity, `water()` and depth. While in the water it
       makes a `WaterImpulse`: a push proportional to its speed relative to
       the flow, plus a splash when it enters falling, fading out deeper
       than 1.5-3 m.
     - `WaterEvent` Enter / Leave / DepthPast, through `onWater` and
       `WaterSurface::listen` / `unlisten`.
     - `WaterSurface::splash()` (ignored on dry land), `impulses()`,
       `disturberStats()`.
     - `Buoyancy`:
       - sample points (default: the corners of 80 % of the shape), each
         lifted by the displaced volume;
       - drag towards the water's velocity (`flowPush` of the flow);
       - `bobDamping` for vertical motion, `angularDrag` for spin;
       - impulses at the points in `fixedUpdate`.
   - **Settings:** `WaterSimSettings` lives in `RendererSettings::waterSim`,
     edited in F1 > Water. F1 > Water also shows the disturbers, the cascades
     (size, texel, corner), the steps, the impulses, the flow-grid CPU time
     and the GPU time.
   - **Effects:** `vfx::WaterSimPass` (added by `addDefaultEffects`).
     - **Different from the design:** full-screen fragment passes into
       RGBA16F cascade textures (r height, g last height, b foam),
       ping-ponged. The effects module has no compute path yet, and this is
       the same work.
     - The windows sit ahead of the camera by `lookAhead` of each one's own
       size. They are snapped to whole texels and scroll their contents.
     - One shared step count, set by the finest cascade's CFL (Courant
       number 0.5).
     - Advection is semi-Lagrangian, from a 32² flow grid per cascade
       (rg flow, b wet; land damps waves 13x). The grid is refilled from
       `TerrainData::water()` when the window has moved a tenth of its size,
       one cascade per frame.
     - Impulses (at most 256, the nearest first) reach the GPU in a 256 x 2
       RGBA32F texture copied from a host buffer.
     - Globals 4-7 carry the corners, texture indices, inner size and count.
       `vfxWaterSim()` (vfx_water.glsl) blends the cascades over their outer
       10 %, and `river.frag` adds the slope to its normal and the foam,
       broken up by its foam pattern.
   - **Savanna:**
     - The player has a disturber at the feet (marks 0.45 / 1.1 m) and walks
       slower the deeper the water.
     - Thrown rocks carry a disturber, so they splash on entry.
     - `DriftingBarrels` (`sandbox/src/RiverLife.cpp`): three buoyant
       barrels drift down the swamp river and go back to the top at the
       mouth or when stuck.
     - There is no truck in the sandbox yet, so its foam waits for a vehicle.
   - **Test:** the testbed's `world.in_water` checks the events (one enter,
     one leave, one each way past a depth mark), ripples while
     wading, a splash in the water, and a crate floating and drifting.
   - **Not yet:** a GPU readback check that foam lands downstream, and
     splash particles and sounds (game side).

   **After review (2026-12):** ripples were too big and seemed late.
   - Finer by default: 512² per window (6.25 cm texels).
   - A disturbance is now shaped by its motion. It raises a bow ahead and a
     trough behind straight away, instead of only a dip that becomes visible
     once rings spread.
   - It pushes about a third as hard, and its slope tilts the normal at most
     0.5. The player's disturber is 0.2 m (the legs).
   - Waves are damped faster (1.6/s) and spread a little slower (1.2 m/s).

   **A more realistic look:**
   - `vfx::WaterRefractionPass` copies the opaque scene before the
     transparent pass, only while full-shader water is drawn
     (`WaterSurface::drawsFullShader`).
   - `river.frag` shows the bed through the water. It is bent by the ripples
     (a world offset projected to the screen, never onto things in front),
     absorbed per colour along the path (`shallowColor`'s hue passes,
     `absorption` sets how fast), and replaced by the light the water
     scatters (`deepColor`, lit). Schlick Fresnel blends it to the reflection.
   - **Caustics** are procedural and not physically simulated
     (`vfx_water.glsl` `vfxCaustics`): the sharp, bright net of lines a
     sunlit pool floor shows.
     - The lines are the edges of Voronoi cells whose centres drift on small
       circles, so the net changes shape. The domain is warped so the lines
       wobble.
     - Each line has a sharp core (at least 1.5 px wide, dimmer when thinner)
       and a soft glow. Brightness varies slowly along the lines.
     - The bed between the lines is a little darker.
     - Running water carries the net along with two phases cross-faded.
     - They light the bed where the sun's refracted ray entered the surface.
     - They are faint in very shallow water (they build up from 0.1 to
       0.7 m deep, as the waves need depth to focus the light). They fade
       again with depth, in shade, with a low sun, and where a cell shrinks
       to a few pixels.
     - **Dispersion** (optional): the red and blue nets are offset from the
       green along the sun's direction. This gives coloured edges, wider in
       deeper water but never more than a fraction of a line's width: the
       colours overlap, so a line stays white through its middle (three
       separate coloured lines are not what dispersion looks like).
   - New `WaterLook` fields:
     - `caustics`: 0.7, 0 = off. The Pond and Swamp presets use less.
     - `causticScale`: the cell size, 0.6 m.
     - `causticDispersion`: 0.35, 0 = white lines.
     - `refraction`: 0.5.
   - Without the refraction pass the old blended look is used.

Separately: **image stamps** (`TerrainStampShape::Mode::Image`, section 2):
done, adding only.

Later, when needed: waterfalls as meshes, baked flow textures with a flow
brush, islands as lake children, refraction (sampling the scene colour behind
the surface). (Underwater views: done, section 15.)

## 13. Decisions (agreed 2026-12)

All in D43:

1. **Per-point values**: named channels on `Spline`.
2. **Rendering split**: the engine builds geometry, flow and LODs; shaders
   and the simulation live in effects, registered through a hook.
3. **Carving order**: rivers and lakes carve after brush edits, before roads.
4. **Maps**: authored water is added to the flow-derived rivers.
5. **Interaction**: cascaded simulation windows around the camera, every
   size and resolution a runtime setting (`WaterSimSettings`, section 9), for
   the quality settings to come.
6. **Image stamps**: after the rivers, as a separate task.

## 14. Tessellation near the camera

The chunk meshes are coarse (2 m cells near the camera): right for a surface
that is flat, wrong for ripples a few centimetres across, which were only
normals. Near the camera the full water shader therefore **tessellates** the
mesh and moves the new vertices by the water's real height, so a wake, a
splash's ring or a wave stands in the picture as geometry: it hides what is
behind it, meets a hull or a leg at the right height, and has a silhouette.

- **Engine: tessellation stages for any mesh shader.** `ShaderDesc::tessControl`
  / `tessEvaluation` name `.tesc` / `.tese` files; the forward and wireframe
  pipelines then draw patches (`PipelineBuilder::tessellation`). Depth-only,
  shadow and velocity passes keep the plain mesh. Devices without
  tessellation shaders (`DeviceFeatures::tessellation`; `VE_TESSELLATION=0`
  to test that) ignore the two fields, so **the vertex shader still writes
  `gl_Position`** and the material looks as it did before. Shared includes
  see `VE_TESSELLATION_STAGE` in both stages.
- **How fine** (`river.tesc`): an edge is split until its pieces are
  `edgePixels` long on screen, never shorter than `minEdge` metres, and not
  at all beyond `distance`. The level of an edge comes from its own two
  endpoints only, so the two triangles that share it (also across chunks and
  across LOD levels) split it alike: no cracks. Patches outside the view are
  culled before they are split.
- **Where the vertices go** (`river.tese`, `vfx_water_height.glsl`): the
  ripple simulation's height (section 9, metres) times the water's
  `rippleScale`, plus the wind's waves (`WaterLook::waveHeight`, 0 = flat).
  The displacement fades out between 50 % and 90 % of `distance`, so where
  tessellation ends the surface is the plain mesh again. The shading
  (`vfx_river.glsl`) doesn't use the geometry's normal: it is what it was.
- **Cost.** The triangles are nearly free (0.05 ms); shading them is not: a GPU
  shades whole 2x2 blocks for each small triangle, so pixels were lit several
  times over. The water is therefore lit **once per pixel**
  (`RendererSettings::surfacePass`, docs/01-architecture.md 5.6a):
  `river_surface.frag` stores flow, turbulence and material for each triangle,
  `river_shade.frag` lights the pixel from that, and `river.frag` draws only
  where a river fades over other water. All of them share `vfx_river.glsl`,
  which uses no screen derivatives. Measured (RTX 5070 Ti laptop, 1600x900,
  ray tracing, the water across half the picture; the Transparent pass): the
  tigerfish river about 11 ms lit triangle by triangle, 4.6 ms so; the
  savanna's 15 and 7 ms. What is left is mostly the light (shadow rays, sky),
  the caustics, and the reflection ray (about 1 ms).

`WaterTessellationSettings` (in `RendererSettings::waterTessellation`,
changeable at runtime, F1 > Water):

| Setting | Default | Meaning |
|---|---|---|
| `enabled` | true | off: the plain mesh everywhere |
| `edgePixels` | 12 | target length of a split edge on screen (smaller = finer, costlier) |
| `minEdge` | 0.08 m | finest edge: detail below the simulation's texel is wasted |
| `distance` | 80 m | no tessellation beyond; displacement fades out before it |
| `maxLevel` | 48 | cap on the splits of one edge (the device's limit also applies) |

A water look of the game's own (`WaterSurface::setMaterialFactory`) opts in by
giving its shader the two stages when `WaterMaterialKind::tessellation` is set.
Not tessellated: the far water shader, and the sea plane (`vfx::Water`).

## 15. Under water

`vfx::UnderwaterPass` (effects; in `vfx::Effects::underwater`) draws the view
from in the water. It asks what water the camera is in: a river or lake
(`Terrain::water` at the camera, then that body's `WaterLook` from
`WaterSurface::look(body)`) or a `vfx::Water` plane; and takes the picture's
style from **that body**: a peat-brown swamp, a green lake and a clear sea
look different from inside with no settings on the pass.

| From the body | Gives under water |
|---|---|
| `deepColor`, `absorption` × `underwaterFog` | the fog: light is taken away per metre, red first (the same model the surface uses for what lies under it), and the water's own colour comes in instead, lit by sun and sky and darker with depth |
| `caustics`, `causticScale` | caustics on everything under the surface, the same pattern the surface shader shows from above, fading with depth |
| `godRays` (0 = none) | shafts of sunlight through the water: a short march along the view ray, shadowed by the sun's shadow map, brightest looking towards the sun |
| `rippleScale`, `waveHeight`, flow | where the water line is on the lens, and how it moves |

**The water line.** With the camera half in the water, the picture above the
line is the normal picture, untouched, and below it is the underwater one. The
lens is a small dome around the camera (just beyond the near plane): a pixel
is under water when its point on the dome is. That makes the line bow when the
eye is a little above or below the surface, lets it follow ripples and waves
(the same height the tessellated surface is moved by), and the pass adds the
uneven way water clings to glass, slowly changing, so the line is never ruled
straight, not even on a still lake. The water's own shaders stop the surface
at the same dome, which is what keeps the two halves from disagreeing: there
is no sliver of surface on the wrong side of the line.

**The meniscus** is the band along that line (`meniscusWidth`, pixels at 1080
lines): the water curving up the glass. It bends the view (a little from
above, strongly from below), is dark in its core with the water's colour, and
has a thin bright rim on the air side. `meniscusStrength` 0 leaves a plain
cut.

**Chromatic aberration** (`chromaticAberration`, 0 = none): water bends blue
light more than red. The meniscus is a prism, so its bent image has coloured
edges; and under water the colours come apart towards the edges of the view,
as through a flat mask or camera port (nothing at the centre, most in the
corners). From below, the rim of Snell's window is a thin rainbow for the same
reason (the surface shader's, always on).

**From below**, the surface shaders (`river.frag`, `water.frag`,
`vfxWaterUnderside`) draw the underside: straight up, the world above through
Snell's window; beyond 48.6° from the vertical the surface is a mirror of the
water under it; the sun glints on its ripples.

Pass fields scale the body's values for a game (`fog`, `caustics`, `godRays`;
`godRaySteps`, `distortion` for the slow wobble of the whole view) and
`state()` says what the pass found (in water, eye under, depth of the eye, how
much of the picture is covered, which body), for the game's sound, swimming
and screen effects. The pass runs in the Transparent stage after the fog
(order 60), so bloom, tonemapping and the grade treat the result like any
picture.

Not included: rivers are taken as level at the camera (fine for a lens-sized
patch; a steep rapid's slope is not followed), no drops running off the lens
after surfacing, no particles in the water (silt, bubbles): those are the
game's.

Testbed: `render.water_tessellation` (the dent of a splash is a real hollow,
waves move the water's edge on a plate, the plain mesh without device
support) and `render.underwater` (nothing above the line, fog and its colour
order, the meniscus band, caustics, god rays, Snell's window).

## 16. Foam

The game is fresh water, and fresh water's foam is short-lived: a splash is
white for a moment, leaves a patch of bubbles, and seconds later the water is
clean. Three things make that.

**Froth and foam in the simulation** (`water_sim.frag`). The state keeps two
amounts. *Froth* (a) is water full of air, white all through: a disturber or a
splash puts it in, and it clears in a fraction of a second
(`WaterSimPass::frothDecay`, 3 /s). *Foam* (b) is the bubbles lying on the
surface afterwards: part of the froth that clears becomes foam, and more forms
where the surface moves up or down faster than `WaterSimPass::breakSpeed`
(0.8 m/s: the crown of a splash falling back and its first rings; a wading
person's ripples stay under it). Foam forms unevenly (a noise over the water
decides where more of it comes up), fades at `foamDecay` (0.45 /s, half gone
in a second and a half) and drifts with the flow like the ripples.
`WaterSurface::splash` makes froth by its strength (full froth from 0.25 m).

**The foam sheet** (`vfx::foamSheet`, `FoamSheet.hpp`). Foam is drawn from a
tileable picture of a raft of bubbles: about 2 mm to 2.5 cm across, packed
biggest first so small ones fill the gaps, each a dome with its own normal, a
bright rim and (the big ones) a clear middle. No scanned foam sheet with a
free licence was within reach, so the sheet is made by the engine; it is
cooked like the clouds' noise (`vfx::registerGeneratedData`, 1024², about
half a second to make when a run has no cook cache). Every texel also says
*how much foam there has to be before it shows*: low in the patches and
strands that are left last, lower for small bubbles than for big ones (the big
ones burst first), highest for the fine froth between the bubbles. So the same
sheet draws every stage: full foam is a packed raft, less of it opens holes,
then only clusters and strands are left, then lone bubbles.

**The surface shader** (`river.frag`, `vfxFoam` in `vfx_water.glsl`). The
amount of foam at a pixel is the simulation's foam plus froth, or the shore's,
whichever is more. The sheet turns it into cover (0.6 m tiles; a larger,
blurred copy of the sheet moves each tile's patches so the tiling doesn't
show; far away, where a pixel holds many bubbles, cover goes by the share of
them that show). Foam is lit as what it is: matte, with the bubbles' normals,
so it has its own shading and the mirror of the sky is gone where it lies;
the sun glints on the big bubbles' domes, and the water shows through their
clear middles. Over 1 the sheet fills in to plain white froth, and the water
under and around fresh foam pales (air in it), hiding the bed. On a river
the sheet moves with the flow (two phases, as the flow normals do).

**Shore foam is the water body's** (`WaterLook::shoreFoam`, 0 by default: a
lake or a slow river has no foam at its edge). Above 0 it draws thin foam in
the last 30 cm of depth, mostly where the water is fast (over about 1 m/s);
still water gets half. Rapids and joins keep their own broken white water
(`rapidsFoam`).

Not included: spray (drops in the air: the game's particles), bubbles under
the surface as particles, foam on the sea plane (`vfx::Water` keeps its own
simple shore foam) and in the far level's shader. A deep splash seen from low
down shows a comb of water over its froth for a few frames: the near wall of
the hollow hides part of it, and the water writes no depth to sort that.

Testbed: `render.water_foam` (a splash is a white patch, a second and a half
later thin foam with open water in it, ten seconds later nothing; a bank has
no foam at `shoreFoam` 0 and a line of it when turned up).
