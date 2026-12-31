# World cooking and streaming (proposal)

**Status:** proposal; sector size, world size, height range and terrain source decided (D39, D40). Built so far: heightmap import (the terrain source) and phase 1 (cooked terrain sectors: see 06-world.md, "Cooked sectors"). It replaces the
earlier "world streaming for placed objects" proposal (kept below as part of
the design: section 6) and adds cooking the procedural world.

## 1. Goal

A large open world, Far Cry 2 sized (about 50 km²) or larger, that is:

- **procedural where that helps**: terrain shaped by fields, stamps, roads
  and masks; foliage and grass placed by rules that read biomes and
  environmental maps (moisture, temperature, shade, distance to water...);
- **hand-crafted where it matters**: faction camps, villages, and vistas
  composed on purpose (a sunset over a kopje above the savanna), with the
  procedural layers adjusting around them and accepting hand edits;
- **cheap at runtime**: the game streams finished data around the players
  and doesn't re-run the rules, so the rules can be as expensive as they need
  to be.

The model is the one Far Cry 5 described (GDC 2018, "Procedural World
Generation of Far Cry 5", from memory): artists author with procedural tools
plus hand edits in the editor; the results are **cooked** per world tile, in
the editor as they work and offline for builds; the game loads cooked tiles.

**Not goals (for now):** simulating unloaded areas (traders travelling
between towns), procedural generation at runtime for new worlds (roguelike
maps), editing worlds bigger than memory in the editor (phase 8).

## 2. Where we are

| System | Today | Unit |
|---|---|---|
| Terrain heights / biomes | generated on demand from fields + stamps + roads + masks + brush edits, cached per tile, immutable snapshots | 128 m tile (64 cells x 2 m) |
| Terrain mesh | quadtree LOD built on a worker pool | node |
| Terrain collision | heightfield tiles near the camera / characters (sampled on the job pool) | 128 m tile |
| Foliage | rules evaluated per cell on workers (deterministic per cell), streamed around the camera | 64 m cell |
| Grass | GPU, density textures baked in the background around the camera | 16 m tile |
| Navmesh | Recast tiles, optionally streamed | 32 m tile |
| Placed objects | all loaded with the scene | scene |
| Static batches | instance groups per 64 m region | 64 m region |

Everything procedural is already **deterministic and local**: a tile or a cell
depends only on the sources and the seed. That's what makes it cookable.

## 3. Principles

1. **Sources vs derived data.** Sources are what people edit and what's in
   version control: terrain fields, stamps, splines, masks, brush edits, biome
   and foliage rules (`.biome`, `.foliage`...), hand edits, placed objects.
   Derived data is computed from them: heights, normals, biome weights,
   environmental maps, foliage instances, grass density, nav tiles, far
   looks. Derived data is never edited by hand and never committed.
2. **Cooked data is a cache.** Each cooked product of each sector carries a
   stamp: a hash of everything it was made from (the sources that reach the
   sector, rule files, cooker version, seed), exactly like the asset cooker's
   stamps. Stale or missing: recooked. The procedural pipeline stays the
   authoring tool; the cook is how its output gets to the game.
3. **The editor stays live.** Editing previews immediately (the incremental
   rebuilds we have now), then the touched sectors are recooked in the
   background. Nobody waits for a cook to see their change.
4. **The runtime reads, it doesn't generate.** A packaged game only loads
   cooked sectors. Development builds fall back to live generation for a
   sector that isn't cooked yet (as today), with a warning in the overlay.
5. **One grid.** Cooked data, object streaming, collision, navigation and
   multiplayer interest all use the same sectors, so a sector loads as one
   unit.

## 4. The sector grid

- A **sector** is a square of the world, **256 m** a side (decided, D39). It
  is the unit of cooking, of files and of streaming.
- It contains the existing units unchanged: 2 x 2 terrain tiles, 4 x 4
  foliage cells, 8 x 8 nav tiles, 16 x 16 grass tiles, 4 x 4 static-batch
  regions.
- An 8 km x 8 km world (64 km²) is 32 x 32 = 1024 sectors.
- Sectors are addressed by integer `(x, z)`, world origin at a corner.

Why 256 m: small enough that the loaded set around a player (a radius of
about 1 km for gameplay data) is ~50 sectors and a sector loads in a frame
or two of background work; large enough that the file count stays in the
low thousands and a village fits in one or two sectors.

## 5. What gets cooked

Per sector, in one file (`<world>/sectors/x_z.vesector`, packaged into the
`.vepak` like other cooked data), each product with its own stamp:

| Product | Contents | Rough size per sector |
|---|---|---|
| **Heights** | 16-bit heights (129 x 129 at 2 m, plus a skirt for normals across borders), range and offset | 33 KB |
| **Biome weights** | the 2-4 strongest biomes per sample, 8-bit weights | 33-66 KB |
| **Environmental maps** | moisture, temperature, shade (sky visibility / sun hours), distance to water, flow accumulation, slope, curvature, exposure: 8-bit, 4 m | 4 KB each |
| **Foliage instances** | per layer: position (16-bit x / z within the sector, 16-bit height), yaw, scale, variant, override state: ~8 bytes each, split into a near list and a far list (the instances that are seen from far away: big trees, rock formations) | 10k instances: 80 KB |
| **Grass** | density / type textures (what the background bake makes today) | 16-64 KB |
| **Navigation** | Recast tiles (static geometry: terrain + static colliders + foliage colliders) | 50-200 KB |
| **Placed objects** | the records of streamed objects in the sector (section 6) | small |
| **Far looks** | merged static meshes / impostors of the sector's placed objects, for distant views (phase 6) | varies |

A 64 km² world at a few hundred KB per sector is a few hundred MB of cooked
data: fine on disk, and only the loaded sectors are in memory.

**Not cooked:** terrain render meshes (built from cooked heights in
milliseconds, and their LODs depend on the camera), and anything a save game
changes (a chopped tree is an override on top of the cooked instances, as
now).

### Environmental maps

This is where cooking pays for itself. Some maps need the whole world (water
flows downhill from far away; distance to the nearest river can be
kilometres), which is too expensive to sample while streaming:

1. **Global pass** at a coarse resolution (16 m, the whole world: 512 x 512
   for 8 km): flow accumulation, distance to water bodies and rivers,
   large-scale moisture, temperature from altitude + latitude + biome.
2. **Sector pass** at 4 m: slope, curvature, exposure, shade (horizon angles
   over the sector + a margin), and the global maps refined with local detail.
3. Foliage and grass rules get them as inputs alongside the biome weights:
   `density = f(biome, moisture, shade, slope...)`. The rule files stay the
   same kind of data they are now, with more inputs.
4. At runtime only what gameplay or shading reads is kept (wetness for
   puddles, temperature for an ambience): the rest stays in the cooker.

The editor shows each map as an overlay on the terrain (F1 > World maps) so
rules can be tuned against what they read.

### Hand edits on procedural content

Vistas need "this tree here, not those": edits stored as **sources**, applied
by the cooker after the rules, so re-running the rules keeps them:

- **Removals**: foliage instances removed by id (`FoliageInstanceId` is already
  stable) or by painted mask / exclusion shape (what `FoliageExclusion` does).
- **Additions**: instances placed by hand (layer, variant, transform), stored
  per sector, drawn and collided like generated ones.
- **Rule overrides per area**: a mask that changes a layer's density or swaps
  its variants inside a region (sub-biomes already do part of this).

Same idea as prefab overrides: the base is generated, the differences are
authored, and both are kept.

## 6. Streaming placed objects

(The earlier proposal, now per sector.)

- **Per object** (a `Streaming` component on the root):
  - `mode`: `AlwaysLoaded` (default, today's behaviour) or `Streamed`;
  - `loadDistance` (default from the streamer, e.g. 200 m);
  - `farLook`: none, or a far proxy drawn while unloaded (the sector's far
    look, or the object's own).
- A streamed object's **sector** is where it is at scene load or when it
  unloads (a pushed cart goes to the sector it's in).
- **Whole prefab subtrees stream together**; children don't stream alone.
- The `WorldStreamer` keeps **records** (the object's JSON, which for a prefab
  instance is prefab + overrides, plus its saved state) per sector and:
  - **loads** records within `loadDistance` of any focus point (the camera,
    every player; on a host, every connected player): `createObject` with the
    original ids, then `loadState`;
  - **unloads** beyond `loadDistance x 1.25`: captures `Saveable` state into the
    record, destroys the object;
  - works to a per-frame budget, nearest first; registers a load task so a
    loading screen waits for the sectors around the start.
- Destroyed by gameplay = record removed (never comes back). Ids are stable,
  so `ObjectRef`s resolve again when a sector reloads.

| Area | With streaming |
|---|---|
| Save games | Loaded objects as today; unloaded ones from their records (the streamer is a Saveable). |
| Editor | Edit mode loads everything, unless the world uses sector files (phase 8): then it streams around the editor camera; Play mode streams. |
| Physics | Colliders exist only while loaded; dynamic bodies unload with their sector. |
| Navigation | Nav tiles are cooked (they don't need loaded colliders); agents exist where things are loaded. |
| Multiplayer | The host streams around every player; spawn / despawn replication and interest management follow. |
| Audio | Sources on streamed objects come and go with them, with the usual fades. |

**Scene files per sector (optional, phase 8):** splitting a big world's scene
into one file per sector keeps merges small when several people edit and
lets the editor load only part of the world.

## 7. Cooking: when and where

| Where | When | What |
|---|---|---|
| **Editor, live** | while editing | the current incremental preview (dirty areas only); nothing waits for cooking |
| **Editor, background** | a few seconds after edits settle, and on save | recooks the sectors whose stamps changed, on the job pool; F1 shows "sectors: 3 stale, cooking..." |
| **Editor, menu** | World > Cook all / Cook dirty | everything / everything stale, with progress |
| **Offline** | `vecook --world <scene>` (or `<game> --cook --world`), CI | full or incremental cook; `--package` includes the sectors |
| **Game (dev)** | a sector has no current cook | generated live as today (slower), warned once |
| **Game (packaged)** | always | cooked only; a missing sector is an error |

**Dirty tracking** reuses what incremental rebuilds already know: every source
reports the area it affects (stamps, roads and masks their bounds; brush edits
their tiles; a changed field or rule file everything that uses it). A sector's
stamp hashes the sources overlapping it plus a margin (shade and curvature
look past the border). Global maps have their own stamp; when they change,
the sectors' map products recook, but heights don't.

**Determinism:** the cooker runs the same code as the live preview, so what
you see while editing is what ships. Cooking also removes platform float
differences from the picture: everyone loads the same bytes.

## 8. Runtime flow

```
focus points ──► WorldStreamer: sectors within range ──► load list (nearest first)
                       │
                       ▼  (job pool)
             read sector file ──► heights ─► Terrain tile cache (no generation)
                                ├► maps ──► kept for gameplay / shading
                                ├► foliage lists ─► FoliageSystem cells (no rules)
                                ├► grass maps ──► GrassPass tiles (no bake)
                                ├► nav tiles ──► NavMesh
                                └► object records ─► created on the main thread (budgeted)
```

The existing streaming systems keep their own distances (foliage near / far,
grass window, collision near characters); they ask the streamer for a
sector's data instead of computing it. The far foliage list lets distant
trees and rock formations show kilometres away without loading the sector's
full instance list.

## 9. Phases

Each phase ships something usable and is measured before the next.

1. **Sectors and cooked terrain.** The grid; `.vesector` files with per-product
   stamps; heights + biome weights cooked (editor background + `vecook
   --world`); Terrain reads cooked tiles, live fallback in dev. Savanna's 4 km
   map cooks; the testbed's `world.cooked_sectors` checks cooked == live, and stale
   detection after a stamp moves. Measure: terrain CPU at runtime, load time.
   **Done (2026-11):** `TerrainCook.hpp` (sector files, `TerrainSectorCache`),
   `TerrainData::setCooking` / `sectorStamp` / `cookSector`, `Terrain`
   background cook + `cookSectors()`, `vecook --world`. Savanna: 256 sectors,
   35 MB; a second run recooks nothing (stamps are stable across runs);
   EditorTest frame 689 checks cooked == live (max 0.8 mm height error) and
   that moving a stamp makes exactly the two sectors it left and reached
   stale. Not yet: the editor World menu (Cook all), an F1 line, compression,
   and failing (rather than generating) in a packaged game. Results below
   Measured (Release, lavapipe): the test terrain's 16 tiles read in 2 ms
   vs 7 ms generated; savanna's second run read all 1032 tiles it touched
   and generated none, but its load time didn't change (2.9 s: the terrain
   is cheap to generate and GPU work dominates loading). The win grows with
   what generation costs (heightmaps, many stamps and roads) and is what
   phases 2-3 build on: cooked foliage and environmental maps.
2. **Cooked foliage.** Rules run in the cooker; `FoliageSystem` loads per-cell
   instance lists (near / far); save-game overrides on top as now. Measure:
   foliage streaming CPU, memory.
   **Done (2026-11):** `FoliageCook.hpp` (`.vefoliage` sectors: per (layer,
   cell) instance lists with their own stamps), `FoliageSystem::setCooking` /
   `cookSector` / `cookSectors` / background cook, `Foliage` sets it up over
   the terrain's cook folder, `vecook --world` cooks foliage after terrain;
   all cooked files zstd-compressed. Terrain snapshots keep one read mode per
   sector, and foliage stamps include it, so cooked foliage always matches
   the terrain samples the game reads. EditorTest frame 690+: cooked cells
   == live placement (0 of 30600 differ), a clearing makes 4 sectors stale,
   the background cook redoes them. Not yet: a separate far list (far trees
   still come from the near cells, as before).
   **Measured** (Release, lavapipe, the 8 km test world, `SAVANNA_TOUR`): the
   whole world (1024 sectors, terrain + 13 foliage layers) cooks in 3.2 s;
   37 MB terrain + 68 MB foliage. Touring six views, live: 141k (cell,
   layer)s placed at 0.07-0.33 ms each; cooked: all 142k read at
   0.002-0.08 ms each, no tile or cell generated. Settle times per view were
   the same (2.75-7 s: GPU-bound on the software renderer).
3. **Environmental maps.** The global and sector passes; the maps as rule
   inputs; F1 overlays. Savanna: trees that follow water courses and shade.
   (Since 2026-12 the maps are baked by the editor, not cooked on demand: docs/06-world.md, "Terrain maps".)
   **Done (2026-11), D41:** `TerrainMaps` (slope, shade, flow, waterDistance,
   moisture; global pass 16 m: priority flood with a jittered pit queue so
   water crosses filled basins along meandering paths, accumulation, exact
   distance transform; sector pass 4 m), cooked per sector + global with
   content-derived stamps, `environment` rules on FoliageType / GrassLayer,
   foliage stamps include the maps, F1 > World maps, `SAVANNA_TOUR_MAPS`.
   Savanna: fever trees on wet ground, acacias on dry. EditorTest checks the
   maps on a made-up terrain (slope on a hill side, shade in a pit, flow at
   the foot of a hill, distance and moisture by a lake), cooked == computed,
   rule parsing, and that every fever tree stands on wet ground.
   **Measured** (Release, 8 km world): the global pass + every map picture
   4 s live; cooked: terrain 1.0 s + foliage 2.9 s + maps 1.2 s for the whole
   world, 15 MB of maps; a cooked tour reads no map sector at all (cooked
   foliage only needs their stamps). The F1 overlays are pictures in a
   window, not drawn on the terrain.
4. **Object streaming.** `Streaming`, `WorldStreamer`, records, save games,
   load task (section 6). Savanna: a few remote points of interest streamed.
   **Done (2026-11):** `WorldStreamer.hpp` (`Streaming`, `StreamingFocus`,
   `WorldStreamer`): records per 256 m sector, loads / unloads nearest first
   to a time budget, a loading-screen task, the same ids on reload, Saveable
   state kept in the record (`save::captureObject` / `applyObject`), save
   games keep the records (`Scene::setUnloaded`: streamed out isn't
   "removed"), gameplay-destroyed objects stay gone, F1 > World streaming.
   Savanna: three remote outposts (door, fences, lamp, fuel barrel) streamed
   at 220 m; players are focuses. The testbed's `scene.streaming` checks start state,
   load on approach (0.25 s), unload, save while out + load, the door's state
   across all of it, and that a destroyed outpost stays gone. Not yet: far
   proxies (phase 6: done), scene files per sector (phase 8), streaming
   NetworkObjects (each machine streams around its own focuses).
5. **Grass and navigation cooked.** Grass density per sector, nav tiles per
   sector.
   **Done (2026-12):** `GrassCook.hpp` (`.vegrass`: a GrassLayer's mask per
   sector on its bake's texel grid, stamped with its mask fields, the
   terrain, maps and exclusions; the bake reads current sectors, the rest is
   evaluated live; background cook nearest first; `vecook --world`).
   `NavCook.hpp` (`.venav`: navmesh tiles kept by a hash of their gathered
   input, settings and placement: same input, stored tile, no Recast; written
   as tiles build). Grass masks are still baked into the GrassPass's window
   texture (the cooked bytes go in as they are; no per-tile upload path yet).
   The editor test compares cooked grass texels with live evaluation and
   rebuilds a navmesh area that comes back from the cache with the same path.
6. **Far looks.** Far foliage lists drawn as impostors kilometres away; far
   proxies for streamed objects.
   **Done (2026-12):** `FoliageRules::farDistance` (far lists per (layer,
   sector) from the cooked cells, last LOD only, no colliders / states,
   hidden per cell while the near cell is loaded; `farMaxInstances`,
   `FoliageStats::far*`, `farListErrors()` for tests) and
   `Streaming::farDistance` (far proxies: the unloaded object's
   MeshRenderers kept with its record and drawn by a non-persistent static
   object while a focus is in range; save games get them from the loaded
   copy). Savanna: eight tree / boulder layers near to 600-800 m, far to
   2-3 km; the outposts' proxies within 1.5 km. (Checked when built: no far
   instance is drawn twice or missing after a teleport.) The testbed's
   `scene.streaming` checks a proxy before / after loading and after a save.
   **Measured** (Release, lavapipe, camp at 80 m): 23k near instances in
   4k cells + 92k far in 1.9k lists, vs 96k instances in 31k cells before,
   with the same picture. Not yet: merged / simplified meshes for proxies
   (they draw the object's own meshes), far looks cooked per sector.
7. **Hand edits on procedural content.** Authored removals, additions and
   rule-override areas, with editor tools (paint removal, place instances).
   **Done (2026-12):** `FoliageEdits` (on the Terrain, saved with the
   level: removed placed instances as "Layer@gx,gz", added ones as layer +
   x, z, yaw, scale, variant) and `FoliageArea` (circle / box / spline
   corridor with a falloff: per-layer density factors, 0 = none, 2 = up to
   twice the keep chance). Edits are applied on top of the cell lists, cooked
   or placed (`FoliageSystem::setEdits`), so they don't make sectors stale
   and only the cells around a change are re-placed; areas change placement,
   go into the cell stamps and recook their sectors (`setAreas`). Added
   instances get ids in a band of their own (`additionId`, `isAddition`):
   they stream, draw, collide, chop and save like placed ones. Layers are
   named, so reordering them keeps the edits. Editor: select the Terrain,
   **Plants by hand** > Place (click / drag at the layer's spacing) or Erase
   (a radius; one layer or all); one undo step per stroke.
   `FoliageSystem::instancesNear` / `isLoaded` for tools and tests. The
   editor test removes a placed acacia, adds one, clears an area: shown at
   once, the added one choppable, the area's sector stale, all of it intact
   after the background recook and a rebuild from cooked cells. Not yet:
   variant swaps per area, painted removal masks (use an area at 0).
8. **Big worlds in the editor.** Scene split per sector; the editor loads
   sectors around the camera; cooking runs on what's loaded plus what's dirty.
   **Done (2026-12):** `WorldStreamer::sectorFolder`: streamed objects live in
   one JSON file per sector (`<folder>/<sx>_<sz>.json`, the objects as the
   scene file has them, sorted by id) instead of the scene file
   (`Scene::setStoredElsewhere` keeps them out of it). A sector's file is
   read only when a focus comes within reach (its objects become records,
   created when in range), so neither the game nor the editor holds the
   whole world. Edit mode streams too, around the editor camera; saving the
   scene writes the sector files whose objects changed (an object counts in
   the sector it stands in now; files of sectors never read aren't
   touched). Undo brings a streamed-out object back first; Play / Stop
   restores the streamer's records with the scene. Save games keep which
   sectors were read and the loaded objects from them as records. Background
   cooks (terrain sectors and maps, foliage, grass masks) in a sector-file
   world being edited cover only `cookDistance` (1 km) around the camera
   plus the sectors edits made stale (`WorldStreamer::cookScope`); the rest
   waits for `--cook --world`. Converting a level: **Set up streaming** in the
   World Builder (docs/05-editor.md, "Big worlds"), or set `sectorFolder` on its
   WorldStreamer and save. Nothing is lost on the way: a file that can't be read
   is left alone (`damagedSectorFiles`), another folder gets every object
   (`setSectorFolder`), and an editor calls `releaseAll` before the streamer goes
   (`scene.sector_files`, and `panels` in `tools/test_editor.py`). A scripted run (removed with savanna's own executable) switched savanna to
   sector files and checked that Edit mode streams and cooks only around the camera,
   that the outposts leave the scene file for three sector files, that
   moving one rewrites one file, and that reopening far away reads none and
   coming back finds the edit. Not yet: terrain stamps, roads and foliage
   rules on streamed objects (keep what shapes the world in the scene file),
   a sector-bounds overlay, locking sectors for several editors.

Phases 1-3 are the core of "cook the world" (the runtime stops generating,
and rules get expensive inputs); 4 is "stream the world"; 5-8 complete it.

## 10. Questions to settle before building

1. ~~**Sector size**~~: **256 m** (decided).
2. **World size**: **8 x 8 km**, 32 x 32 = 1024 sectors (decided).
   **Height range: 0-1000 m** in 16 bits, 1.5 cm steps (decided).
3. ~~**Terrain source**~~: **both** (decided): an imported heightmap as the
   base where there is one (`Terrain::heightmap`, built), the procedural
   fields where there isn't, optionally mixed (`proceduralOnHeightmap`), with
   stamps, roads, masks and brushes over either. The cooker treats the
   heightmap file as one more source.
4. **Foliage view distance**: how far should big trees be visible? That sizes
   the far lists and the impostor budget.
5. ~~**Which environmental maps** first?~~ Slope, shade, flow, distance to
   water, moisture (decided: D41). Temperature later (altitude + biome).
6. **Cooked data in version control**: never (CI and each machine cook), or
   a shared cache server later for big worlds?
7. **Multiplayer in phase 4**, or single-player first with the host streaming
   only around itself?

Once these are settled the decisions go into `decisions.md` and phase 1
starts.
