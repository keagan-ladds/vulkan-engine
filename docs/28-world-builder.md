# World builder

**Division of work:** the world builder makes the land: terrain features and
biomes, described in a file. Rivers, roads, outposts and everything else on it
are made in the editor (D47).

**Status:** phases 1 to 3 of section 13 are built (`worldgen/`, `veworld`), and the
first version of phase 5, the World Builder window in the editor (section 11);
the rest is the plan. Whether phase 3's slice is fun to drive is for a person to say.
Section 0 says how to use what exists, and what it measured.

## 0. What is built

```
veworld bake    sandbox/assets/worlds/river_basin            # -> baked/height.r16, biomes.png, manifest.json
veworld check   sandbox/assets/worlds/river_basin            # bakes without writing; exits with 1 when the map has errors
veworld preview sandbox/assets/worlds/river_basin            # -> baked/preview.png, a shaded map
veworld preview sandbox/assets/worlds/river_basin --biomes   # the same, coloured by the baked biome map
```

(in `build/bin`; bake before loading the scenes: of `baked/` only
`manifest.json` and, if used, `network.prefab` belong in the repository, because
the ids that hand edits hang on are in them: `./veplayer ../../sandbox --scene scenes/river_basin.json`.)

| World | What it is |
|---|---|
| `river_basin` | First draft of a game map: valleys between flat-topped hills, desert, savanna, jungle and swamp, inside a ring of mountains, described in `layout/land.json`. The scene has its rivers, roads and ten sites, two of them (Sawmill, Lakeside post) with buildings, as ordinary objects to edit |
| `erosion_example` | Mountains, a massif, a plateau and plains, to judge the erosion on. Its layout is painted: `tools/make_example_layout.py` |

**Drawing it:** in the editor, Window > World Builder. Section 11 says how. What follows is the file it writes.

**The land** is described in `layout/land.json`: terrain features and biome
regions with names, in metres from the middle of the map (x east, z south).

```json
{"version": 1,
 "ground":  {"rise": 12, "reach": 1600, "biome": "Savannah"},
 "regions": [{"biome": "Jungle", "along": "Heron valley", "width": 480}],
 "features": [
   {"name": "Heron valley", "type": "valley", "line": [[2850, -1350, 30], [1900, -850, 19], [0, 150, 2]], "width": 140},
   {"name": "Highland", "type": "plateau", "outline": [[1000, -2900], [2600, -2950], [2500, -1400]], "height": 120, "biome": "Hills"},
   {"name": "Rim", "type": "mountains", "border": [130, 960], "height": 240, "peaks": 300, "foothills": 120, "biome": "Mountains"},
   {"name": "Lagoon", "type": "lake", "at": [1450, 2200], "radius": [340, 170], "depth": 5}]}
```

| Type | What it does |
|---|---|
| `valley` | A line with the height of its floor at each point. The land between valleys follows the nearest floors and rises `ground.rise` metres over `ground.reach`. Hills stay out of it. **Draw a river along it in the editor** |
| `plain` | Level ground at `height`, for example a marsh just above the water |
| `hill`, `plateau` | Rise `height` above the ground around, round or flat on top; where they overlap the highest wins |
| `mountains` | `height`, plus `peaks` and `foothills` |
| `lake` | `depth` below the sea level |
| `area` | Nothing by itself: a named place for a biome or a layer |

- **Shapes:** `outline` (corners), `line` or `along` (the name of a feature with a
  line of its own, anywhere in the file)
  with `width`, `at` with `radius` (a number, or east and south), or `border`
  (a band from so far to so far from the map's edge, for a closed ring).
- **Settings:** `edge` (width of the slope: less is steeper), `ragged` (how far
  the border strays), `uneven` (how much heights differ), `biome` and
  `biomeReach` (it goes on that far beyond the shape). `ve/worldgen/Land.hpp`
  has units and defaults.
- The order in the file doesn't matter: valleys, plains, hills, mountains, lakes.
  A feature's biome lies over the regions'.
- A layer can work in one feature only: `"mask": {"feature": "Great dunes"}`.
- A world has either `land.json` or painted `elevation.png` and `biomes.png`.
- `veworld preview <world>` draws the result in a few seconds.

**Operations:** `layoutElevation`, `noise` (`rolling`, `ridged`), `streamPower`,
`thermal`, `dunes`, `kopjes`, `delta` (islands, channels and pools at the sea
level); masks by biome, terrain feature, height, slope, distance to water,
noise and image.
Jungle hills are a `noise` layer. The landforms run after the erosion, which
would wear them away. `terrace`, `image` and `mesa` of section 7 aren't built.
The settings, with units and ranges, are in `ve/worldgen/Recipe.hpp`; a
misspelt one is an error that names its layer.

**What `streamPower` does beyond section 8:** water leaves a cell in several
directions; rock hardness varies with noise (otherwise valleys follow the
grid); it starts at 32 m and refines to 8 m; hillsides keep a slope limit
(`maxSlopeDegrees`, per biome with `maxSlopeByBiome`); valley floors widen with
the water they carry. `"lakes": true` lets rivers end in painted hollows below
`seaLevel`: without it a river cuts its way out through whatever closes the
land in, such as a ring of mountains.

**The biome map** (`biomeMap` in the recipe): the layout's regions with borders that
stray up to `wander` metres, then `rules` on the finished ground, for example
swamp only within 60 m of water. In the scene, `Terrain::biomeMap` is
`baked/biomes.png` and `biomeMapNames` says which value is which of its biomes;
two values may name the same one (`river_basin` gives its hills the savanna's).

**A first draft of rivers and roads (optional).** With `"network": true` in the
recipe, rivers, roads and level sites sketched in `layout/network.json` are
fitted to the ground and written to `baked/network.prefab`. Off by default:
rivers and roads are drawn in the editor.

```json
{"version": 1,
 "rivers": [{"name": "Heron river", "points": [[2850, -1350], [1900, -850], [0, 150]]}],
 "sites":  [{"name": "Sawmill", "at": [900, -950], "radius": 28}],
 "roads":  [{"name": "East road", "through": ["Lakeside post", [830, -200], "Sawmill"]}]}
```

- A river may leave its line by `rivers.stray` metres to stay on the valley
  floor; one drawn to end that near another flows into it. Streams nobody drew
  start where `rivers.streamArea` km² drain. The ground is the same with and
  without the network, unless `rivers.valley` lowers it along the rivers.
- Roads find their own way through the places listed, keep under
  `roads.maxGradeDegrees` where the land allows, cross rivers head on and share
  stretches. A crossed river is made `fordDepth` deep, or reported as needing a
  bridge when it is deeper than `bridgeDepth`.
- To use the draft, put the prefab in the scene at the origin, press **Unpack** and switch
  the network off again: from then on they are ordinary objects. Left as an
  instance, it follows later bakes and keeps hand edits (section 9).

**Driven** (2026-12): `SAVANNA_DRIVE="road:<name>[:<m/s>]"` puts the jeep on a
road and follows it. All ten roads of `river_basin` can be driven end to
end at up to 14 m/s: about 13 m/s on average, at most 2.2 m off the middle of
the road, fords included. Once, the jeep left `Border road (2)` by 21.7 m after the
ford near Lagoon camp; five more runs of it were clean and the cause isn't known.

**Measured** (2026-12, laptop, Release, 8192 m): `river_basin` bakes in 7.8 s and
previews in 6.3 s, `erosion_example` in 4.9 s and 4.7 s. Most of it is
`streamPower`, which runs the same in both. So the per-layer cache of
section 6 is not built: it would save little yet.

**The ring** of `river_basin` is closed: the easiest way from the middle to
the map's edge crosses ground of about 57 degrees, and the player walks up 48. That
is a property of this bake, not of the tool: more erosion in the mountains
(`strengthByBiome` 0.6 instead of 0.3) opened a pass at 46 degrees in an earlier version. Check again after
changing the ring: `veworld check` does it (`checks.closedToDegrees`).

**How good is the erosion?** Good on mountains: branching valleys, sharp
ridges and spurs from the air and from the ground. Weak close up, where
hillsides are smooth until phase 4's gullies, and it adds little to flat
country, whose look comes from landforms, biomes and plants. A Gaea heightmap
isn't needed to go on.

## 1. Goal

A standalone tool that makes the base of a Far Cry 2 sized world (8 x 8 km,
D39) from described or painted features and biomes: landforms, erosion and a
biome map. The engine loads the result, and the editor does the rest: rivers,
roads, outposts, local sculpting, dressing and placing things by hand.

- **Directed, not random.** A person decides where the desert, the hills
  and the valleys are. The tool makes that look natural.
- **Repeatable.** Change one setting, run it again, keep the hand work.
- **Native.** It writes the engine's own data: a heightmap and a biome map (and,
  for a first draft, `River`, `TerrainSpline` and `TerrainStamp` objects).

**Not goals:** a general Gaea replacement (only what our biomes need);
generating worlds while the game runs; caves and overhangs (the terrain is a
heightfield); placing foliage (the engine's rules do that from biomes and
environmental maps); rivers, roads and outposts (made in the editor); a
node-graph editor in the first version.

## 2. Where we are

| Need | Today | Missing |
|---|---|---|
| Heights | `Terrain::heightmap` (16-bit PNG or `.r16`), rebuilt when the file changes | - |
| Biomes | a biome map image (E1), height / slope / noise rules, stamps, splines, brush paint | - |
| Rivers, lakes, roads | splines that carve, paint and clear vegetation, drawn in the editor (or drafted by the tool) | bridges |
| Flat sites | `TerrainStamp`, `Flatten` mode, placed in the editor | - |
| Generated objects next to hand-made ones | prefab instances: a scene stores only what differs from the prefab file | - (E2) |
| Erosion | `streamPower`, `thermal` on the CPU | detail (phase 4) |
| Flow | `TerrainMaps`: pit filling and flow accumulation at 16 m, on the CPU | an implementation that works on plain grids |
| GPU compute | `Renderer::createComputePipeline`; `vecook` runs a headless engine | grid buffers and read-back for the tool |
| Landforms | `tools/make_test_heightmap.py`, and scene-sized generators for a dune sea, a delta and a valley in `tools/blender/{desert,swamp,menu}` | `dunes`, `kopjes`, `delta` are in C++; the rest as needed |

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
| `worldgen/editor/` (`ve_worldbuilder`, `ve::worldbuilder`) | The World Builder: draw features and biome regions, see the ground, bake. `WorldMap` is all of it but the panel, which is `veditor/qt/WorldPanel.cpp`. |

Games link neither the library nor the tools. The library uses `ve/core`,
`ve/gfx` and `ve/render` (compute pipelines); only `ve_worldbuilder` may use the scene,
world and editor. `check_layering.py` checks both.

**Why a window in the editor, not an app of its own (D48):** the land is drawn
around rivers, roads and buildings that are in the scene. The engine doesn't know
about it: it is a panel of the desktop editor with its own undo and
shortcuts while it has the focus, and `Editor::addDocument` gives it a say when the
program closes with unsaved changes.

## 5. The world's source files

```
sandbox/assets/worlds/heron_coast/
  world.json          the recipe: settings and layers
  layout/
    land.json         terrain features and biome regions
    biomes.png        or painted: regions, 513 x 513 (16 m), one value per biome
    elevation.png     and rough height, 513 x 513, 16-bit
    network.json      optional: sketched rivers, roads and sites
  baked/              written by the tool, never by hand
    height.r16        4097 x 4097 (2 m)
    biomes.png        2049 x 2049 (4 m), 8-bit
    network.prefab   rivers, roads, site stamps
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

The layout's regions with noisy borders, then rules on the finished ground:
swamp only near water, jungle climbing wet valleys, rock on cliffs. Pixel
values stand for biome names, so they are never interpolated; the engine blends
the weights (E1).

## 9. Living with hand edits

This decides whether the tool stays useful after week one.

### Generated objects are one prefab

`network.prefab` holds every generated river, road and stamp. The scene has
one instance of it, which costs the scene file one entry.

- Move or tune a generated river in the editor: the scene records an
  **override** on that object. The next bake keeps it. An override replaces a
  whole field, and a spline's points are one field: move one point and that
  river keeps its entire path from then on, while its other settings still
  follow the bake.
- Delete one: recorded as removed, and it stays removed.
- Overrides are matched by part id (`pid`), so **ids must be stable**. A drawn
  feature gets its id from its name in `network.json`. A discovered river is
  matched to the previous bake through the manifest (nearest mouth, similar
  path); unmatched ones get a new, never reused id. Overrides of a feature
  that is gone are dropped silently on load, so `veworld bake` lists the
  features that are gone.
- *Apply* is switched off for the instance: it would write the edits into the
  generated file, and the next bake would remove them.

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

**Working order:** settle the land and large erosion first, then draw rivers and
roads, build and sculpt in the editor. Baking again moves the ground: rivers
and roads follow it, buildings and `Flatten` stamps keep their old height.
Locks (phase 4) will hold finished regions still.

## 10. Engine changes

Small, and useful without the tool.

- **E1. Biome map import (built).** `Terrain::biomeMap`: an 8-bit image over the
  terrain with a value-to-name table, over the biome rules and under stamps,
  splines and brush paint. Counts in the sector stamps.
- **E2. Generated prefabs (built).** `prefab::reloadChanged` notices a prefab
  file changed on disk and rebuilds its instances with their overrides; the
  editor calls it once a second. The overrides are
  taken against the *old* prefab before the cache drops it; against the new
  one, every change in the bake would look like a hand edit. A
  `"generated": true` flag in the file disables *Apply*.
- **E3. Heights from memory.** Let the app hand `Terrain` a height grid
  directly instead of writing 32 MB files for a live preview.
- **E4. Heightmap changes per sector (built).** A sector's stamp counts the
  heightmap samples and biome map pixels under it plus a margin (two terrain
  cells, and the width regions blend over), not the whole files. A river's or
  a ground-following road's level comes from the ground along all of it, so
  every sector it reaches also counts the heights along it, and along the
  rivers it meets. Tests: `world.image_sectors`, `worldgen.rebake`.

  Erosion works on the whole map: a hill moved in one corner changed the
  rounding of heights in 950 of the river basin's 1024 sectors. So
  `writeBake` keeps a height that is one 16-bit step (12 mm there) from the
  one already in `height.r16`; 99 sectors then differ. The bake id is still
  that of the recipe's result.

  Measured with `vecook --world-only` on `river_basin` (8 km, 1024 sectors, 11
  rivers, 10 roads; Release, 24 threads). Sectors cooked again, and the time
  for terrain, foliage and four grasses together:

  | Change | Terrain | Foliage | Each grass | Time |
  |---|---|---|---|---|
  | Any, before E4 | 1024 | 1024 | 1024 | 7 to 37 s |
  | A 300 m mound added to `height.r16` | 5 | 32 | 19 | 1.6 s |
  | A 45 m hill added to `land.json`, baked again | 181 | 402 | 381 | 3.4 to 3.9 s |
  | A 250 m biome region added to `land.json`, baked again | 203 | 435 | 415 | not timed on its own |

  The times are of runs whose cooked files had been read before; right after
  a cook of the whole world the same runs took 11 to 15 s, nearly all of it
  reading files. Foliage and grass cook more than the terrain
  because they also read the terrain maps, whose water and shade reach further.

E3 is for the app.

Scene setup: `heightRange` must match the recipe, and `proceduralOnHeightmap`
and `borderHeight` / `borderNoise` should be 0, or the engine adds its own
hills and rim over the bake.

### World chunks

What the engine streams in 256 m chunks, and what that means for a baked world:

| | Per chunk? |
|---|---|
| Cooked terrain, foliage, grass, navigation | Yes, for any terrain, baked worlds included |
| Terrain maps | Yes: a file per chunk, only changed ones are written |
| `height.r16`, `biomes.png` | No: one file each for the whole world, loaded and written whole (32 MB for 8 km) |
| Cooking again after a bake | Yes: only chunks whose part of those files changed, and those a changed river or road reaches (E4) |
| Placed objects | Yes, with a `WorldStreamer` in the scene and `Streaming` on what should stream: **Set up streaming** in the World Builder's form does both, and splits the scene file (docs/05-editor.md, "Big worlds") |

## 11. The World Builder window

Window > World Builder in the editor. It opens
the world of the open scene's `Terrain`, or one picked at the top left.

| To | Do |
|---|---|
| Draw a feature | Pick its type, then click along it or around it; double-click or Enter ends it. Circles: drag from the middle. A valley goes from its high end to its low end, and gets a floor that falls all the way |
| Draw a biome region | "Biome region", pick the biome, draw |
| Close the map with mountains | Mountains, with the shape "Map border", click the map |
| Change a shape | Click it, drag its points or all of it. Ctrl+click adds a point, Delete removes the selected point, or the feature when no point is selected |
| Change height, slope, biome, a valley's floor | The settings on the right; with nothing selected, the **Base ground** between the features |
| Add dunes, hills, erosion... | **Add** beside "Layers"; then say where: in which biomes or features, between which heights or slopes, under **Conditions**. Without a condition a layer is everywhere |
| Change, reorder or switch off a layer | Select it in the list: its settings are below. The arrows move it, its tick turns it off |
| Look around | Wheel: zoom. Right or middle drag: move the map |
| Undo | Ctrl+Z and Ctrl+Y, for the land only while the window has the focus |

- **The picture:** the rough shapes follow every change. Once the land has been
  left alone for 0.8 s the finished ground is worked out on a worker (a preview
  bake: some 6 s for `river_basin`); the line at the bottom says which one it is ("Rough preview", "Eroded preview"). **Preview erosion** under the map turns the second one off.
- **Layers** are the `layers` of `world.json` (section 5), applied from the top down
  to the drawn land. Erosion wears what the layers above it made, so dunes, rock hills
  and deltas belong below it; Add puts them there. A layer's name seeds its random
  pattern: renamed, its hills stand elsewhere. Renaming a feature keeps the layers that
  name it; removing it turns off a layer that was only for that feature.
- **Rivers, roads and the water of lakes aren't made by a bake.** A lake drawn here is
  only the hollow: put a `Water` object in the scene at the height of `seaLevel` (0 in a
  new world), as large as the world. Draw rivers in the scene (docs/11-rivers.md). `river_basin`'s
  were drafted once with `"network": true` (section 5) and are ordinary objects since.
- **From the scene:** its rivers, roads, levelled places (rings), prefabs (dots)
  and the camera are drawn over the map, when its `Terrain` uses this world.
- **Bake** saves `land.json` and changed layers, bakes and checks on a worker, and writes `baked/`.
  The scene's terrain loads the new files by itself; rivers and roads follow the
  ground, buildings and levelled ground keep their height. Click an empty place
  to read what the checks found.
- **Terrain maps** (moisture, water, shade...: [06-world.md](06-world.md)) are baked
  after the land, once the scene's rivers have followed it, into `baked/maps/`.
  Their settings show with nothing selected, when the open scene uses this
  world. `veworld bake` doesn't make them (it has no scene, so no rivers):
  `vecook --world-only --world <scene>` does.
- **New...** makes a world: a name, 1 to 8 km, the highest its ground can get and its
  biomes (the project's `.biome` files; the first covers the ground). It writes
  `assets/worlds/<name>/world.json` with the usual layers (rough shapes, erosion, small
  hills) and a `layout/land.json` with level ground (`ve/worldgen/NewWorld.hpp`). With
  **Bake and use in the open scene** it is baked and the scene's Terrain takes its ground, size,
  biome map and biomes, as one undo step; a scene without a Terrain gets one. For a world
  the scene doesn't use, **Use in the open scene** in the form does the same.
- `world.json` keeps everything but the layers that changed as it is written; those become
  a line each (`ve/worldgen/RecipeLayers.hpp`). Tests: `worldgen.layers`, `panels`.
- `land.json` stays a file to edit by hand as well: `comment`s are kept, a feature
  is one line, and a change on disk is read again (or asked about when there are
  unsaved changes). Usual settings and line breaks inside a feature are not kept.

**Not in it yet:** painted worlds; the recipe's other settings (its biomes, `biomeMap` rules, checks: `world.json`,
read again when it changes); overlays for the terrain maps; locks (phase 4).

## 12. Checks

`veworld check` (built, `ve/worldgen/Check.hpp`; limits in the recipe's `checks`)
fails a bake, or warns, on:

- a site under water, on a steep slope, or not reachable by road;
- a road steeper than its limit; a river that flows uphill along its path;
- heights clipped at `heightRange`; a biome with less area than planned;
- travel time between neighbouring sites outside a chosen range (Far Cry 2
  lives on the pace of its drives);
- a crossing that needs a bridge; a way over the ring to the map's edge;
- land that water can't leave (a closed ring without a lake in it): the erosion
  fills it up to its lowest gap. The World Builder window says so while you draw.

For a site on bad ground it suggests a place within 250 m that would do.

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
| **5** | The World Builder window (first version built, section 11), E3 | the layout is drawn and baked without leaving it |
| **6** | Erosion outputs for materials (sediment, wear), E4 (built), more operations | as the world needs them |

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

(Phase 1 went ahead with C++, one 8 x 8 km map, and baked files ignored by git;
where accepted bakes live is still open. The climate is decided: a desert rim,
savanna, and jungle and swamp along the water. See D46.)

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
