# In-engine editor (Phase E)

Goal: build and tweak scenes visually instead of in C++, while behaviour stays
in C++ (the Unity split). Press **F2** in any game built on the engine, or use
the standalone editor, `veditor`, for a game that is only a folder of assets and
code ([29-game-projects.md](29-game-projects.md)): the same editor, plus projects,
code that reloads, Play in its own process, and packaging.

**Size and resolution.** The window opens at `EngineConfig::width` x `height`
(`VE_RESOLUTION=2560x1600` overrides it) in real pixels: Windows does not
stretch it on a scaled display. The interface follows the display's scaling
(150 % in Windows: half as large again) as long as 1600 x 900 units fit, so a
small window keeps its room; `VE_UI_SCALE=1.25`, `EngineConfig::uiScale` or
`UiLayer::setScale()` set it by hand. ImGui code works in interface units:
`io.DisplaySize` and `io.MousePos` are pixels divided by `UiLayer::scale()`.

## Stages

| Stage | Contents | Status |
|---|---|---|
| E1 | Reflection (types describe their fields), scene files (JSON), persistent object IDs | ✅ |
| E2 | Editor MVP: hierarchy, inspector, GPU picking, move/rotate/scale gizmo, debug shapes, Play/Stop with restore, undo/redo, save/load, editor camera | ✅ |
| E2b | Savanna's hand-placed content moved to `sandbox/assets/scenes/savanna.json` (camp, huts + audio zones, torches, crates, reed screens, sunstones, ambience, PlayerStart) | ✅ |
| E3 | Prefabs ✅ (Edit > Save as prefab, Create > Prefab, `PrefabInstance` link), prefab overrides + propagation ✅ (inspector: override count, Apply / Revert / Unpack; instances in blue), snap points ✅ (dragging an object with `SnapPoint`s snaps it onto others', drawn on the selection; toolbar "Snap points"), asset browser ✅ (thumbnails, drag & drop into the scene and onto fields, cook settings), asset picker ✅ (every asset path field; save picker for new files), multi-select ✅ (Ctrl / Shift click, box select, a shared gizmo around a pivot, shared fields in the inspector, duplicate / delete / group / Save as prefab on the selection; hierarchy filter by name and `t:Type`) | ✅ |
| E4 | World tools: terrain sculpt/paint ✅, foliage Place / Erase and exclusions ✅ (`FoliageEdits`, `FoliageArea`, `FoliageExclusion`), splines, rivers and lakes ✅ | ✅ |

## Design

The editor is one class (`ve::Editor`) whose member functions are spread over
one file per part: `Editor.cpp` (modes, menus, scene files),
`EditorHierarchy.cpp`, `EditorInspector.cpp`, `EditorUndo.cpp` (snapshots,
undo / redo), `EditorSelection.cpp` (the selection set and what works on all
of it) and `EditorViewport.cpp` (camera, picking, gizmo, terrain
tools); shared private helpers live in `EditorInternal.hpp`. The panels share
most of their state (selection, undo, the edit snapshot), so separate panel
classes would add plumbing without hiding anything.

### Reflection (`ve/scene/Reflection.hpp`)
- `TypeRegistry` maps type names to `TypeInfo`. A `TypeInfo` holds:
  - a factory for components or GameObject classes;
  - a `dynamic_cast` matcher;
  - the list of fields;
  - an optional `onChanged` hook, run after an edit or a load. For example,
    AudioSource re-applies its settings and Rigidbody rebuilds its body.
- A field is a name, a kind (bool, int, float, vec2/3/4, colour, string,
  enum, asset path) and an accessor, plus UI hints (range, step, tooltip).
- Registration:
  - engine types: each module's `registerXTypes(TypeRegistry&)` (scene types in
    `registerBuiltinTypes()`), all called once by the Engine;
  - effects: `vfx::registerTypes()`, called by `addDefaultEffects`;
  - game types: `VE_REGISTER_TYPE(...)` in a game .cpp. The executable's
    object files are always linked, so static registrars work there.
- Asset fields (models, audio clips) are stored as paths.

### Persistence rules
- `GameObject::persistent` and `Component::persistent` (both false by default)
  decide what gets saved.
  - The editor sets them on what it creates.
  - The scene loader sets them on what it loads.
  - Code-spawned objects (a game's HUD, the player...) stay non-persistent.
    They can be selected and edited live, but changes aren't saved.
- Components that a GameObject class creates itself (e.g. a Torch's own
  PointLight) stay non-persistent. The class exposes its own fields instead.
- Each GameObject has a 64-bit random `id`, used for parenting in files and
  for undo.
- Imported glTF models are placed via a `ModelInstance` component (path +
  static colliders). It instantiates the model's nodes as non-persistent
  children when it starts; nodes named `SNAP_*` / `BOX_*` / `EXCL_*` / `PROBE` become
  snap points, placement boxes and foliage exclusions (docs/03-conventions.md,
  "marker nodes"). `PrimitiveRenderer` covers blockout shapes.

### Scene file (JSON)
```json
{ "version": 1,
  "objects": [ { "id": "8f2c…", "type": "GameObject", "name": "Hut", "parent": "0",
                 "active": true, "tag": "",
                 "position": [x,y,z], "rotation": [x,y,z,w], "scale": [x,y,z],
                 "fields": { … },
                 "components": [ { "type": "ModelInstance", "enabled": true,
                                   "fields": { "path": "models/rondavel.gltf" } } ] } ] }
```
Saved to the game's *source* assets folder (`VE_SOURCE_ASSETS_DIR`, set by
`ve_setup_game`), so edits are not lost when the build copies assets again.
Load with `ve::SceneSerializer::load(scene, "scenes/x.json")`.

### How a game uses scene files (Savanna as the example)
- **Level content goes in the file.** Anything placed by hand goes in
  `scenes/<level>.json`, made of registered GameObject classes
  (`VE_REGISTER_TYPE`) plus engine components. Terrain, vegetation, water,
  weather and day/night are scene objects too (docs/06-world.md); code keeps
  behaviour and generated meshes (`ve::MeshLibrary`).
- **Classes stored in files must be default constructible.** They fetch shared
  resources themselves in `start()`, e.g. Savanna's `propMaterial()` or a lazily
  created shared mesh, and find other objects by name, e.g.
  `scene().find("Player")`.
- **Load at startup:** `auto level = SceneSerializer::load(scene, "scenes/savanna.json");`.
  Then use the returned roots for anything code needs from the level: spawn
  the player at the `PlayerStart` marker. Opening another scene in the editor
  does not run that code again, so Savanna's `EditorStart` puts the player at
  the marker when the editor hands over: always on Play; on F2 if another scene
  was opened, the marker was moved, or the player is under the terrain.
- **To set where the player starts,** move or turn the scene's `PlayerStart`
  (hierarchy, filter `t:PlayerStart`; Create > Savanna makes one) and save. The
  player stands on the terrain under it; untick `onGround` to use its own
  height, for a floor or a roof.
- **Variations are data.** `ModelInstance::hiddenNodes = "Door"` gives the hut
  without a door.
- **Derive counters from the scene, don't hard-code them.** For example, the
  sunstone total is collected + remaining, so stones added in the editor count.

### Editor (`ve/editor/Editor.hpp`)
- **Modes:**
  - Off: the normal game.
  - Edit: the game is paused and the editor UI is shown. Objects with
    `runInEditor` still update (foliage streaming, weather, day/night), and an
    editor fly camera takes over.
  - Play: the game runs inside the editor. Stop restores every persistent
    object from a snapshot taken at Play.
  - F2 toggles Off ↔ Edit (Play → Stop).
- **Windows from outside the engine:** `Editor::addWindow({title, draw, unsaved,
  save})` adds one to the View menu. While `draw` returns true (it has the
  keyboard) the editor's own shortcuts are off. The World Builder is one
  ([28-world-builder.md](28-world-builder.md), section 11).
- **Picking:** on click, `PickingPass` renders object IDs of every visible
  MeshRenderer into an R32_UINT target, and the pixel is read back next frame.
  Lights, cameras, audio sources and zones get clickable screen icons. Selection
  goes to the nearest persistent ancestor (clicking a hut wall selects the
  hut).
- **Gizmo:** custom, drawn with ImGui:
  - Translate: axis arrows plus plane squares.
  - Rotate: three rings.
  - Scale: axis boxes plus a uniform centre handle.
  - World/local space; snapping (Ctrl or toggle).
- **Debug shapes:** drawn over the scene with ImGui. They cover the
  selection's bounds, collider shapes, AudioZone shapes, point light ranges and
  audio source distances.
- **Undo/redo:** per-object JSON before/after snapshots. Property edits apply
  in place; structural changes (create, delete, reparent, add/remove
  component) re-create the object. An edit to several objects is one entry
  holding each object that changed.

### Selecting several objects
| Where | What |
|---|---|
| Viewport / hierarchy click | select only that object |
| Ctrl + click | add it, or take it out if it was selected |
| Shift + click | viewport: add it; hierarchy: everything between the last plain / Ctrl click and it, as listed (Ctrl + Shift adds the range) |
| Left drag on empty space | box select: whole objects (as a click picks them) whose bounds lie fully inside; Shift or Ctrl adds |
| Ctrl + A / Esc | select everything the hierarchy lists (with a filter: its matches) / nothing |
| Hierarchy filter | words in the name, and `t:Name` for the object's class or one of its components (`t:light`, `lamp t:pointlight`); **Select all** selects the matches |

The last object selected is the **active** one: the inspector's tools
(prefab, terrain, foliage, spline) and the single-object gizmo work on it
alone, and the menu bar shows how many are selected.

- **Gizmo:** with several selected, one gizmo moves, turns and scales them
  all around a pivot: the toolbar's **Pivot: centre** (the middle of their
  positions) or **Pivot: active** (the active object; with Local, its axes).
  Each object turns with the gizmo and keeps its offset from the pivot,
  scaled; its own scale is multiplied. A selected object's children follow
  it rather than being moved twice. One undo step per drag.
- **Inspector:** "N objects selected". Transform edits change only the
  element you touched on every object (dragging Position X lines their X up,
  Y and Z stay theirs). A class's fields are shown when all are the same
  class; components when every object has one of that kind (the n-th of a
  kind goes with the n-th). Values that differ are drawn in amber (a mixed
  checkbox shows a dash) with the active object's value; editing sets it on
  all (for vectors and colours, only the changed elements). Add component /
  Remove from all work on every object. Each edit is one undo step.
- **Edit menu, hierarchy context menu, shortcuts:** Duplicate (Ctrl+D),
  Delete (Del), Group (Ctrl+G: a new empty object at their centre, under
  their common parent if they share one, keeping where they are) and **Save
  selection as prefab** (groups them first, then saves the group) work on
  the whole selection, each as one undo step. Objects made by game code
  aren't deleted (a status message says so). F frames the whole selection.
  Dragging a selected object in the hierarchy moves every selected one.
- **Code:** `Editor::selection()`, `isSelected`, `addToSelection`,
  `toggleSelection`, `selectMany`, `boxSelect`, `transformSelection`,
  `duplicateSelection`, `deleteSelection`, `groupSelection`,
  `selectAllVisible`, `setPivot`, `setHierarchyFilter` /
  `matchesHierarchyFilter`. The testbed's `editor.multiselect` checks them.

### Asset browser (View > Asset browser)
A window docked under the scene: folders on the left, the open folder's
assets as tiles in the middle, the selected asset's details on the right.
- **Finding assets:** the search box searches every folder (by path); the
  type combo shows one kind (Model, Texture, Prefab, Material, Sound, Scene…);
  the slider sets the tile size. The list is re-scanned every 5 s, or on
  Refresh (`Editor::refreshAssetBrowser`), by a worker: the last list stays up
  until the new one is ready, and no frame waits for the disk. The asset
  pickers and the menus that list files (File > Open, Create, Assets) show the
  same list (`Editor::listAssets`).
- **Thumbnails** (`AssetThumbnails`): images are shrunk on a worker, models are
  drawn on their own (one per frame; "Model previews" off = a badge), prefabs
  use their menu icon. Image and model thumbnails are cached as PNGs in
  `<cook cache>/editor-thumbnails/` and made again when the asset or its
  settings file is newer.
- **Adding to the scene:** double-click, "Add to scene" or the right-click
  menu put the asset in front of the camera; dragging a tile onto the scene
  drops it where the mouse points (on the ground). Models become a
  `ModelInstance`, prefabs an instance, sounds an `AudioSource`, images a
  decal (`DecalProjector`). Scenes open, and .material / .biome / .foliage /
  .grass files open in their editor. `Editor::placeAsset(path, position)` does
  the same from code.
- **Cook settings:** the details panel edits the settings file next to the
  asset:
  - images: `<image>.texture` (type, mipmaps, compression, max size, alpha
    mips, filter, wrap). Apply writes it and reloads the texture in place
    (`AssetManager::reloadTexture`): everything using it updates at once,
    from the source image (max size applied) or, once cooked, the cooked copy.
  - models: `<model>.model` (auto LODs, impostor, a .material per glTF
    material slot). Save writes it; "Save + cook now" also cooks it. Objects
    placed or loaded from then on use it (`AssetManager::forgetModel`).
  - sounds: `<sound>.audio` (compression, quality, mono, sample rate), used by
    the next cook.
  "Defaults" deletes the settings file. The panel also says whether the
  cooked copy is current. Code: `Editor::saveTextureSettings` /
  `saveModelSettings` / `saveAudioSettings` / `resetAssetSettings`.

### Asset fields and the picker
Inspector fields that hold asset paths (`FieldRef::assets(".png .jpg")`, or
`assetList(...)` for a "a; b" list) show the path as a button with a small
thumbnail instead of a text box:
- click: the **asset picker**, a searchable list of the matching assets with
  thumbnails and a preview (double-click or Enter picks; "(none)" clears);
- drop an asset dragged from the browser (or the picker) on it to set it;
- × clears it; right-click: show in the browser, copy / paste the path.
List fields show one such row per path and "+ Add". The same picker adds
biome files to a terrain, chooses plant files in biome lists and material
files for model slots, and is behind File > Open > Browse… and Create >
Model / Prefab > Browse…. Code: `Editor::pickAsset(title, filter, current, onPick)`.

New files (Save scene as, Save as prefab, "New … file") use the **save
picker**: the asset folders, the files of that kind in the chosen one (click
one to replace it) and a file name; the extension is added when missing.
`Editor::pickSavePath(title, extension, defaultPath, onPick)`.

### Splines
**Create > Spline** makes a short spline in front of the camera and starts
point editing: a plain Spline, or a preset with what follows it (Fence,
Powerline: `SplineInstancer`; Road, Two-track, Path: `TerrainSpline`; each with a
vegetation corridor; docs/06-world.md "Splines"). **Create > Water** does the
same for rivers (River, Stream: drawn from source to mouth) and lakes (Lake,
Pond, Swamp: a closed shoreline at the object's height), each with its own
widths, depths, colours and clearing, and the bank / bed biomes when the
terrain has one of the usual names (Riverbank, Mud, Swamp, Rocky, Reeds...).
See "Rivers and lakes" below. Select any object with a `Spline` component; its curve is drawn
in the viewport. Press **Tab** (or the inspector's **Edit points**) to edit:

| Input | Does |
|---|---|
| Click a point | select it; drag to move it along the ground |
| Shift + drag | move the point up / down |
| Ctrl + click | add a point: on the curve it is inserted there, else after the selected point (or at the end) |
| Alt + click | add / remove a point to the selection: width and channel edits in the inspector apply to every selected point (**Select all** selects them all) |
| Delete | remove the selected point (not the object) |
| Esc / Tab | stop editing (the move gizmo is back: it moves the whole spline) |

"Snap to ground" puts dragged and added points on the terrain or on colliders
(whichever the mouse ray meets first); off, they move in the horizontal plane
at their height. The inspector shows the selected point's local position and
width (systems on the spline use it: a road narrowing) and the spline's
named channels (a river's depth, bank, noise, speed and lock factors), plus **Reverse** and
**Drop all to ground**. Every change is one undo step. The yellow tick at the
start shows the direction of travel.

### Rivers and lakes
docs/11-rivers.md, section 10. A selected river draws its wet edge as the
terrain has it (with its edge noise, at the water's height), the mesh's
overlap past it (dim), where its banks end (cyan), flow arrows every 20 m
(longer where faster), its rapids in white and a ring at each end that
joins other water (white: joined by snapping; pale: found by position).
While editing points, every other river and lake shows thinly.

- **Joining.** Drag a river's last point onto another river (within its
  water, plus ~14 pixels) or into a lake: it snaps onto the other river's
  centre line and the river's `joinsInto` is set (the first point:
  `branchesFrom`, a fork or delta arm). The inspector's **Joins** shows them
  (**Unjoin** clears one); dragging the end away from the water clears it
  too. A river with no join set still joins whatever water its end is in.
- **Channels.** The point inspector shows a river's channels with their
  ranges and tooltips and what they come to (`= 1.2 m`); `lock` is a
  checkbox (hold the water at the point's height).
- **Profile...** (river inspector) opens the **River profile** window: the
  river unrolled from source to mouth with the ground under its centre line
  before carving (brown), the bed, the water (blue; rapids white), deep cuts
  (red) and locks (diamonds). Drag a lock up or down to move its point (one
  undo step); double-click to select the nearest point. Warnings list deep
  cuts through a rise and locks the solve couldn't hold.
- **F1 > Water**: chunks and triangles drawn at each level, bodies and
  sectors with water, the profile solve and mesh build times.

### Big worlds (sector files)
A level whose WorldStreamer has a `sectorFolder` keeps its streamed objects
(roots with `Streaming`) in one file per 256 m sector instead of the scene
file (docs/08-world-streaming.md, phase 8). In Edit mode such a world
streams around the editor camera like the game does around the player:
fly there and its objects load; edits to an object are kept when it
streams out. **Save** writes the scene file without them and rewrites only
the sector files whose objects changed. Background cooks then stay within
`cookDistance` of the camera (plus what your edits made stale); cook the
whole world with `--cook --world`. To convert a level, set `sectorFolder`
and save. Keep what shapes the world (terrain stamps, roads, foliage
exclusions and areas) on objects in the scene file.

### Foliage tools (hand edits)
Select a Foliage object: the inspector's **Foliage tools** section has
**Place** (pick a layer; click to place one, drag for a row at the layer's
spacing, random yaw / scale / variant) and **Erase** (a radius over one
layer or all of them; what it would take out is marked). Each stroke is one
undo step; "Clear all hand edits" removes them. They're kept in the Foliage
object's `FoliageEdits` component (saved with the scene): placed instances
taken out by id ("Layer@gx,gz"), added ones by layer name and position, so
they survive rule changes and cooking (docs/06-world.md). For a whole
region thinner or denser, add a `FoliageArea` to an object instead.

### Terrain tools (E4)
Select the Terrain: the inspector's **Terrain tools** section has a brush
(Raise, Lower, Smooth, Flatten, Paint biome), radius and strength. In the
viewport the brush outline follows the ground; hold the left mouse button to
apply (Shift swaps Raise/Lower; Ctrl+click with Flatten picks the target
height). Each stroke is one undo step; "Clear all edits" removes them.

- Edits are a layer on top of the generator (`TerrainEdits`): a height offset
  and a painted biome per sample, stored only in the 64-cell tiles that were
  touched, relative to the terrain's centre (they stay put when you resize or
  move it). They are saved in the scene file (Terrain's hidden `edits` field:
  heights in cm, biome and strength bytes, base64 per tile).
- Code can brush too: `terrain.applyBrush(brush, {x, z}, dt)`.
- While you drag anything (gizmo, spline point, inspector field), the
  terrain, foliage and grass don't rebuild; they do once it's released for
  0.35 s (`Engine::worldEditsHeld()`, docs/06-world.md). Brushing is live.
- Brushing rebuilds only the brushed area: sample tiles, LOD meshes and
  physics tiles elsewhere are kept, foliage re-places just the nearby cells
  (`FoliageSystem::refresh`; chopped / picked instances keep their state) and
  grass re-bakes its textures in the background (`GrassPass::refresh`).
  Listeners ask `Terrain::changedOnlyIn(version, area)`.
