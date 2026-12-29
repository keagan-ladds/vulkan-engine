# World builder (proposal)

**Status:** proposal, nothing built. Section 14 lists what to settle first.

## 1. Goal

A standalone tool that makes the base of a Far Cry 2 sized world (8 x 8 km,
D39) from a hand-painted layout: landforms per biome, erosion, rivers, roads
and flat ground for outposts. The engine loads the result, and the editor
keeps its job: local sculpting, dressing and placing things by hand.

- **Directed, not random.** A person decides where the desert is, where the
  river runs and where the outposts are. The tool makes that look natural.
- **Repeatable.** Change one setting, run it again, keep the hand work.
- **Native.** It writes the engine's own data: a heightmap, a biome map, and
  `River`, `TerrainSpline` and `TerrainStamp` objects.

**Not goals:** a general Gaea replacement (only what our biomes need);
generating worlds while the game runs; caves and overhangs (the terrain is a
heightfield); placing foliage (the engine's rules do that from biomes and
environmental maps); building outposts (the tool prepares the ground, people
build them); a node-graph editor in the first version.

## 2. Where we are

| Need | Today | Missing |
|---|---|---|
| Heights | `Terrain::heightmap` (16-bit PNG or `.r16`), rebuilt when the file changes | - |
| Biomes | height / slope / noise rules, stamps, splines, brush paint | **a biome map image** (engine change E1) |
| Rivers, lakes, roads | splines that carve, paint and clear vegetation | something to generate them |
| Flat sites | `TerrainStamp`, `Flatten` mode | something to place them |
| Generated objects next to hand-made ones | prefab instances: a scene stores only what differs from the prefab file | **reloading a prefab changed outside the editor** (E2) |
| Erosion | none | all of it |
| Flow | `TerrainMaps`: pit filling and flow accumulation at 16 m, on the CPU | an implementation that works on plain grids |
| GPU compute | `Renderer::createComputePipeline`; `vecook` runs a headless engine | grid buffers and read-back for the tool |
| Landforms | `tools/make_test_heightmap.py`, and scene-sized generators for a dune sea, a delta and a valley in `tools/blender/{desert,swamp,menu}` | one reusable set, in C++ |

The terrain composes its ground in this order: heightmap, stamps, border
mountains, brush edits, water, roads. The tool feeds the first step and adds
objects to the later ones, so hand edits already sit on top of its output.

## 3. Principles

1. **Layout is authored, detail is generated.** The layout is small enough to
   repaint in minutes.
2. **Coarse to fine.** Each stage adds detail at a finer grid and doesn't
   move what the stage before decided.
3. **Metres everywhere.** Settings are in metres, degrees and km², never in
   pixels, so a preview and a full bake describe the same world.
4. **The tool owns its files, people own the rest.** It never edits a scene
   file or an object it didn't make.
5. **Don't bake what the engine carves.** River channels and road beds stay
   out of the heightmap. The heightmap holds the *valley*, the `River` object
   cuts the *channel*. Otherwise both cut, and moving a river leaves a scar.
6. **A bake is a version.** The exported files are the world. Generating
   again on another machine or driver may differ slightly.

## 4. Parts

| Part | What it is |
|---|---|
| `worldgen/` (`ve_worldgen`, namespace `ve::worldgen`) | Static library beside `effects/`: grids, operations, recipe, export. No editor or gameplay code. |
| `veworld` | Command line: `bake`, `preview`, `check`, `diff`. For scripts, CI and agents. |
| `worldbuilder` | The app: paint the layout, tune layers, see the real terrain. |

Games link neither the library nor the tools. The library uses `ve/core`,
`ve/gfx` and `ve/render` (compute pipelines); only the app may use the scene,
world and editor-style UI. `check_layering.py` and `check_docs.py` scan only
the engine (and, for docs, effects), so both have to learn about `worldgen/`.

**Why not in the editor:** a full bake wants most of the GPU and about a
gigabyte of grids, and its undo and data model have nothing in common with a
scene's. A shared library still leaves room for an editor "Rebake" button.

## 5. The world's source files

```
sandbox/assets/worlds/heron_coast/
  world.json          the recipe: settings and layers
  layout/
    biomes.png        painted regions, 513 x 513 (16 m), one value per biome
    elevation.png     painted rough height, 513 x 513, 16-bit
    features.json     drawn rivers and roads, sites, locked areas
  baked/              written by the tool, never by hand
    height.r16        4097 x 4097 (2 m)
    biomes.png        2049 x 2049 (4 m), 8-bit
    features.prefab   rivers, roads, site stamps
    manifest.json     bake id, recipe hash, tool version, feature ids
```

An 8192 m terrain at 2 m has 4097 samples a side, at 4 m 2049, at 8 m 1025
and at 16 m 513. The grids share their corner samples, so changing resolution
never shifts the world.

### The recipe

A list of layers, applied top to bottom. Each has an operation, its settings,
and an optional mask.

```json
{
  "version": 1,
  "size": 8192,
  "seed": 7,
  "heightRange": [-50, 950],
  "biomes": {"1": "Savannah", "2": "Desert", "3": "Jungle", "4": "Swamp"},
  "layers": [
    {"id": "base",   "op": "layoutElevation", "v": 1, "warp": 180},
    {"id": "dunes",  "op": "dunes",  "v": 1, "mask": {"biome": "Desert", "blend": 250},
     "height": 60, "spacing": 900, "windDegrees": 215},
    {"id": "kopjes", "op": "kopjes", "v": 1, "mask": {"biome": "Savannah", "blend": 120},
     "perKm2": 1.5, "height": [15, 45]},
    {"id": "valleys", "op": "streamPower", "v": 1, "strength": 0.6, "minValleyArea": 0.2},
    {"id": "gullies", "op": "hydraulic", "v": 1, "rain": 1.0, "maxSlopeDegrees": 38}
  ]
}
```

- `id` names a layer. Its random seed is the world seed mixed with the id, so
  adding or reordering a layer doesn't reshuffle the others.
- `v` is the operation's version. Changing how an operation looks means a new
  version; old recipes keep their result until someone upgrades them.
- Masks combine a biome region, a height range, a slope range, a painted
  image and noise.
- Internally the list is a graph (each layer's inputs are named; the default
  is the layer above). A node editor could be added without a new format.

## 6. The pipeline

| # | Stage | Grid | Result |
|---|---|---|---|
| 1 | **Layout** | 16 m | regions with natural borders (warped by noise), rough elevation |
| 2 | **Landforms** | 8 m | each biome's shapes, blended over 100-300 m borders |
| 3 | **Sites and drawn rivers** | 8 m | ground pulled gently towards them, so valleys form around them |
| 4 | **Large erosion** | 8 m | connected valleys, ridges and drainage over the whole map |
| 5 | **Rivers** | 8 m | drawn rivers fitted to the valleys, plus discovered ones |
| 6 | **Detail** | 2 m | fine landform detail, detailed erosion, slopes settled |
| 7 | **Roads** | 8 m | routed between sites |
| 8 | **Biome map** | 4 m | final regions, changed by what erosion made |
| 9 | **Export and checks** | - | the files above and a report |

Erosion runs over the whole map, not per tile or per biome, so valleys cross
region borders and no seam is possible.

One 4097 x 4097 field of floats is 67 MB. Detailed erosion needs about ten
(ground, sediment, water, four outflows, velocity), so under 1 GB of GPU
memory. If that is too much for a GPU, stage 6 can run in overlapping tiles.

**Caching:** each layer's result is kept under a hash of its settings, version
and inputs. Changing a road setting doesn't erode again.

### Resolution and previews

Erosion gives different results on different grids. So stage 4, which decides
the valleys, **always runs at 8 m**, also for previews. A preview skips or
coarsens only stage 6. The large shapes you approve are the ones you get.

## 7. Operations for the first version

| Group | Operations |
|---|---|
| Shape | `layoutElevation`, `noise` (fractal, ridged, warped), `terrace`, `image` (a height image placed and blended) |
| Landforms | `dunes` (crests along the wind, slip faces near 34°), `kopjes` (rock hills), `mesa`, `delta` (channels, islands, lagoons), `hills` |
| Erosion | `streamPower`, `hydraulic`, `thermal` |
| Features | `rivers`, `roads`, `sites` |
| Control | `smooth`, `lock` (section 9) |

The dunes, delta and hills start from the Python generators we have, whose
look is already tuned in the desert, swamp and menu scenes.

## 8. Algorithms

(Papers named from memory; check them when building each part.)

### Large erosion: stream power

Each cell is lowered in proportion to how much water passes and how steep it
is, while the land is pushed up towards the painted elevation:

`dh/dt = uplift - K * area^m * slope^n`, with m about 0.5 and n = 1.

Solved implicitly from the outlets upstream (Braun and Willett, 2013), it is
stable with very large time steps and costs about the same per step whatever
the step size. It runs on the CPU: the order of cells makes it awkward on a
GPU, and at 1025 x 1025 it doesn't need one. Pits are filled each step with
the priority-flood method `TerrainMaps` uses.

`K` varies by biome: rock resists, sand and mud don't. Desert dunes get close
to none, or the drainage erases them.

### Detailed erosion: shallow water on the GPU

Rain, flow between neighbouring cells, and sediment picked up where water is
fast and dropped where it slows (Mei and others, 2007). It makes gullies,
fans and flat valley floors. It suits compute shaders because each cell reads
only its neighbours. A slope-settling pass (`thermal`) runs with it.

Droplet erosion was the alternative. It is simpler on the CPU, but parallel
droplets write to the same cells, which costs speed or repeatability.

**The large valleys must survive:** stage 6 is limited to a set height change
(default 12 m) from the result of stage 4.

### Rivers

- **Drawn rivers** are authoritative. Before stage 4 the ground along them is
  lowered to run downhill, so the erosion adopts them as main valleys.
- **Discovered rivers** follow flow accumulation above an area in km², down to
  the first drawn river, lake or map edge.
- Each becomes a simplified spline with `width` and `depth` growing with the
  upstream area. `River` computes its own water height, so the tool writes
  only the path. Joins are left to the engine, which finds the water a river
  ends in.
- A biome can refuse discovered rivers (a dune sea) or turn them into dry
  beds: a `TerrainSpline` with a negative `heightOffset`.

### Roads

Shortest paths over the 8 m grid between the sites a road links. Cost rises
steeply with gradient, with water, and with turning; reusing an existing road
is cheap, so roads merge and form a network (after Galin and others, 2010).
Water is crossed at narrow, shallow places, and each crossing is reported so a
person can choose a ford or a bridge. Exported roads follow the ground and are
split at junctions, which keeps each spline's bounds small: the terrain skips
a road by its bounds when it samples.

### Biome map

The painted regions with noisy borders, then rules on the finished ground:
swamp only near water, jungle climbing wet valleys, rock on cliffs. Pixel
values stand for biome names, so they are never interpolated; the engine blends
the weights (E1).

## 9. Living with hand edits

This decides whether the tool stays useful after week one.

### Generated objects are one prefab

`features.prefab` holds every generated river, road and stamp. The scene has
one instance of it, which costs the scene file one entry.

- Move or tune a generated river in the editor: the scene records an
  **override** on that object. The next bake keeps it. An override replaces a
  whole field, and a spline's points are one field: move one point and that
  river keeps its entire path from then on, while its other settings still
  follow the bake.
- Delete one: recorded as removed, and it stays removed.
- Overrides are matched by part id (`pid`), so **ids must be stable**. A drawn
  feature gets its id from its name in `features.json`. A discovered river is
  matched to the previous bake through the manifest (nearest mouth, similar
  path); unmatched ones get a new, never reused id. Overrides of a feature
  that is gone are dropped silently on load, so `veworld diff` lists the
  features a new bake removes.
- Don't press *Apply* on the instance: that writes the edits into the
  generated file, and the next bake removes them. E2 blocks it.

### Sites

A generated site is a flattening stamp and a named, empty marker object.
The outpost is a separate hand-made object in the scene. Outposts can't be
children of the generated prefab, because a streamed prefab loads as one unit
and each outpost must stream alone.

### Sculpting

Brush edits are height *offsets*. They survive a bake, but a mound sculpted on
a hillside looks wrong if the hill moves away. Two answers:

1. **Locks.** A locked area keeps the previous bake's height and biome, blended
   to the new one over a margin. Lock a region when its outpost is done.
2. **`veworld diff`** compares two bakes and lists where the ground moved by
   more than 0.5 m under brush edits or placed objects, before you accept.

**Working order:** settle the layout and large erosion, then lock and sculpt
region by region.

## 10. Engine changes

Small, and useful without the tool.

- **E1. Biome map import.** `Terrain::biomeMap`: an 8-bit image over the
  terrain with a value-to-name table, over the biome rules and under stamps,
  splines and brush paint. Counts in the sector stamps. Already proposed as a
  task of its own.
- **E2. Generated prefabs.** Notice a prefab file changed on disk and
  `prefab::rebuild` its instances with their overrides. The overrides must be
  taken against the *old* prefab before the cache drops it; against the new
  one, every change in the bake would look like a hand edit. A
  `"generated": true` flag in the file disables *Apply*.
- **E3. Heights from memory.** Let the app hand `Terrain` a height grid
  directly instead of writing 32 MB files for a live preview.
- **E4. Heightmap changes per sector.** The heightmap counts in the sector
  stamps as one hash, so any new bake makes every cooked sector stale, even
  with one region changed. Hash the heightmap
  per sector (its samples plus a margin) instead of as a whole file.

E1 and E2 are required. E3 is for the app. E4 saves recooking; measure first:
the 8 km world cooked in seconds in Release (08-world-streaming.md).

Scene setup: `heightRange` must match the recipe, and `proceduralOnHeightmap`
and `borderHeight` / `borderNoise` should be 0, or the engine adds its own
hills and rim over the bake.

## 11. The app

- **Layout view:** the map from above. Brushes for biome and elevation, tools
  to draw rivers and roads and drop sites, overlays for slope, flow and
  biomes.
- **Layers:** the recipe as a list: add, reorder, switch off, tune.
- **3D view:** the real `Terrain` with the game's materials and foliage.
- **Bake:** preview or full, with progress and cancel; the check report; the
  difference from the last accepted bake.

The first three phases need none of this: any paint program makes the layout
images, and `veworld preview` writes a shaded picture of the map.

## 12. Checks

`veworld check` fails a bake, or warns, on:

- a site under water, on a steep slope, or not reachable by road;
- a road steeper than its limit; a river that flows uphill along its path;
- heights clipped at `heightRange`; a biome with less area than planned;
- travel time between neighbouring sites outside a chosen range (Far Cry 2
  lives on the pace of its drives).

**Tests:** unit tests on small grids (water always reaches an edge, sediment
is conserved, a settled slope is under its limit, the same recipe gives the
same CPU result); GPU erosion against a CPU reference on 257 x 257 within a
tolerance; overrides surviving a second bake; and a testbed test that loads a
small bake.

## 13. Phases

Each ends with something to look at and a decision to go on.

| # | Contents | Done when |
|---|---|---|
| **1** | `ve_worldgen`, recipe, layout, noise, `streamPower`, `thermal`, `veworld bake` / `preview`; heightmap out | an 8 km map with believable valleys runs in the sandbox. **If the erosion disappoints, stop here**: a Gaea heightmap can replace stages 2-6 |
| **2** | E1, biome map, the four biomes' landforms and borders | all four are recognisable from the air and at eye level |
| **3** | E2, rivers, roads, sites, checks | a 2 x 2 km slice with two biomes, a river, a road and two outposts is fun to drive |
| **4** | GPU `hydraulic`, detail; locks and `diff` | slopes hold up on foot; a bake keeps sculpted regions |
| **5** | The app, E3 | the layout is painted and baked without leaving it |
| **6** | Erosion outputs for materials (sediment, wear), E4, more operations | as the world needs them |

Phase 3 comes before detailed erosion on purpose: whether the layout plays
well matters more than gullies, and is cheaper to change early.

**Risks**

| Risk | Answer |
|---|---|
| Erosion takes long to tune | phase 1 tests the riskiest part first, with a way out |
| The tool grows into a product | an operation is added only when a biome needs it |
| Bakes break hand work | stable ids, locks, `diff`; tested from phase 3 |
| GPUs differ | the bake is the version (principle 6); CPU stages are repeatable |

## 14. Questions to settle

1. **Where do baked files live?** The heightmap is 32 MB and changes whole
   each time; the repository has no Git LFS, and the test world's heightmap is
   ignored. Recommended: commit layout, recipe, prefab and manifest, and put
   the heightmap and biome map in **Git LFS** for accepted bakes only. The
   manifest's bake id catches a mismatched pair.
2. **One 8 x 8 km map, or two smaller ones** like Far Cry 2's north and south?
   Recommended: one. The formats allow either.
3. **Which way does the climate run?** A plausible gradient (say dry in one
   corner, wet in the opposite one) makes four biomes on 8 km believable. This
   is the first layout decision.
4. **C++ from the start?** Recommended: yes. A Python prototype is quicker to
   begin, but erosion is where it is slowest, and phase 1 would be written
   twice.

Once these are settled, the decision goes into `decisions.md` and phase 1
starts.
