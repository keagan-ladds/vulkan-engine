# The scene editor (`ve_editor`)

Goal: build and tweak scenes visually instead of in C++, while behaviour stays
in C++ (the Unity split). Use the standalone editor for a game that is a folder of
assets and code ([29-game-projects.md](29-game-projects.md)): projects, code that
reloads, Play (in the view or standalone), packaging. This page is about what it is built on.

**Where the code is.** `editor/` is a library of its own, `ve_editor`, on top of the
engine (D50). A program that edits links it and calls `ve::Editor::install(engine)`
right after making the engine: `veditor` does, and the testbed for its `editor.*`
tests. The engine calls it through `ve::EditorHook` and knows nothing
else about it, so a finished game has no editor in it.

**Size and resolution.** The window opens at `EngineConfig::width` x `height`
(`VE_RESOLUTION=2560x1600` overrides it) in real pixels: Windows does not
stretch it on a scaled display. The interface follows the display's scaling
(150 % in Windows: half as large again) as long as 1600 x 900 units fit, so a
small window keeps its room; `VE_UI_SCALE=1.25`, `EngineConfig::uiScale` or
`UiLayer::setScale()` set it by hand. ImGui code works in interface units:
`io.DisplaySize` and `io.MousePos` are pixels divided by `UiLayer::scale()`.

**What it draws** is only what lies over the view: the gizmo, icons, brushes, debug
shapes (with ImGui). It has no panels. Those are the program's, `veditor/qt`
([29-game-projects.md](29-game-projects.md), 6a), and call the editor's public
operations (`beginChange()` / `endChange()`, `moveUnder()`, `addComponent()`,
`createPreset()`, `assetFiles()`, `savePrefab()`, `tools()`...). `EditorHost`
(`Editor::setHost`) holds what the editor asks of the program. What panels show is
kept apart from how: `AssetDocument` (a material, biome or plant being edited),
`RiverProfile` (the plot, drawn on a `Canvas`), `WorldMap`.

## Stages

| Stage | Contents | Status |
|---|---|---|
| E1 | Reflection (types describe their fields), scene files (JSON), persistent object IDs | ✅ |
| E2 | Editor MVP: hierarchy, inspector, GPU picking, move/rotate/scale gizmo, debug shapes, Play/Stop with restore, undo/redo, save/load, editor camera | ✅ |
| E2b | Savanna's hand-placed content moved to `sandbox/assets/scenes/savanna.json` (camp, huts + audio zones, torches, crates, reed screens, sunstones, ambience, PlayerStart) | ✅ |
| E3 | Prefabs ✅ (Edit > Save as prefab, Create > Prefab, `PrefabInstance` link), prefab overrides + propagation ✅ (inspector: override count, Apply / Revert / Unpack; instances in blue), snap points ✅ (dragging an object with `SnapPoint`s snaps it onto others', drawn on the selection; View > Snap parts together), asset browser ✅ (thumbnails, drag & drop into the scene and onto fields, cook settings), asset picker ✅ (every asset path field), multi-select ✅ (Ctrl / Shift click, box select, a shared gizmo around a pivot, shared fields in the inspector, duplicate / delete / group / Save as prefab on the selection; hierarchy filter by name and `t:Type`) | ✅ |
| E4 | World tools: terrain sculpt/paint ✅, foliage Place / Erase and exclusions ✅ (`FoliageEdits`, `FoliageArea`, `FoliageExclusion`), splines, rivers and lakes ✅ | ✅ |

## Design

The editor is one class (`ve::Editor`) whose member functions are spread over
one file per part: `Editor.cpp` (modes, shortcuts in the view, scene files),
`EditorObjects.cpp` (parenting, components, prefab instances), `EditorUndo.cpp`
(snapshots, undo / redo), `EditorSelection.cpp` (the selection set and what works
on all of it), `EditorAssetFiles.cpp` (the list of files, cook settings),
`EditorViewport.cpp` (camera, picking, gizmo, terrain brush) and one for each kind
of tool; shared private helpers live in `EditorInternal.hpp`. The parts share
most of their state (selection, undo, the edit snapshot), so separate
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
- `ve::Curve` and `ve::Gradient` fields are drawn and edited with the mouse; `.fromTo()` names a vec2's numbers *from* and *to*.
- `kindOf<Base>()` makes a type one of the kinds of `Base`; `TypeRegistry::kindsOf<Base>()` lists them (layers of an effect).
- An asset type with a `component` can be dragged into the view: that makes an object with the component, its `field` set to the file.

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
  does not run that code again. In a project the editor edits the scene without the
  game's code running, and Play starts the game from the beginning
  (`GameModule::startScene`), so the marker is always the one in the scene.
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
  - Edit: the game is paused and the editor's tools are in the view. Objects with
    `runInEditor` still update (foliage streaming, weather, day/night), and an
    editor fly camera takes over.
  - Play: the game runs inside the editor. Stop restores every persistent
    object from a snapshot taken at Play, and the time scale. The game's
    `Engine::quit()` only stops playing (`Engine::onQuitRequested`); the editor
    itself ends with `Editor::exitProgram()`.
    What the game made is removed, and the renderer's options, the passes that
    run and the weather go back too. While playing the view is the game's
    camera, or the editor's as long as the game has none.
  - Off is what a program without a host starts in (tests); `veditor` is always in
    Edit or Play, and F2 switches between them.
- **Documents beside the scene:** `Editor::addDocument({title, unsaved, save})` has
  something else with changes of its own asked about when the program closes. The World
  Builder's land is one ([28-world-builder.md](28-world-builder.md), section 11).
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

### Working it from code

Programs that work the editor without a mouse (the agents' tools, [33-ai-agents.md](33-ai-agents.md)) use the
same operations as the panels, and these: `beginGroup()` ... `endGroup(label)` makes everything between them one
undo step, `cancelGroup()` takes it back as if it never was; `view()`, `setView()` and `frameSelection()` move the
view; `pickObject(pixel, found)` says what is at a pixel without selecting it; `brushTerrain()`, `placePlants()` and
`erasePlants()` do what the brushes do. A change that isn't one of the editor's operations goes between
`beginEdit(object)` and `endEdit(label)`.

### Selecting several objects
| Where | What |
|---|---|
| Viewport / hierarchy click | select only that object |
| Ctrl + click | add it, or take it out if it was selected |
| Shift + click | viewport: add it; hierarchy: everything between the last click and it, as listed |
| Left drag on empty space | box select: whole objects (as a click picks them) whose bounds lie fully inside; Shift or Ctrl adds |
| Ctrl + A / Esc | select everything the hierarchy lists (with a filter: its matches) / nothing |
| Hierarchy filter | words in the name, and `t:Name` for the object's class or one of its components (`t:light`, `lamp t:pointlight`) |

The last object selected is the **active** one: the inspector's tools
(prefab, terrain, foliage, spline) and the single-object gizmo work on it
alone, and the inspector says how many are selected.

- **Gizmo:** with several selected, one gizmo moves, turns and scales them
  all around a pivot: the middle of their positions, or with **View > Turn
  around the active object** the last one selected (and, without World axes, its axes).
  Each object turns with the gizmo and keeps its offset from the pivot,
  scaled; its own scale is multiplied. A selected object's children follow
  it rather than being moved twice. One undo step per drag.
- **Inspector:** "N objects". Transform edits change only the
  element you touched on every object (dragging Position X lines their X up,
  Y and Z stay theirs). A class's fields are shown when all are the same
  class; components when every object has one of that kind (the n-th of a
  kind goes with the n-th). Values that differ are drawn in amber
  with the active object's value; editing sets it on
  all (for vectors and colours, only the changed elements). Adding and removing
  components works on every object. Each edit is one undo step.
- **Edit menu, hierarchy context menu, shortcuts:** Duplicate (Ctrl+D),
  Delete (Del), Group (Ctrl+G: a new empty object at their centre, under
  their common parent if they share one, keeping where they are) and **Save
  as prefab** (groups them first, then saves the group) work on
  the whole selection, each as one undo step. Objects made by game code
  aren't deleted (a status message says so). F frames the whole selection.
  Dragging a selected object in the hierarchy moves every selected one.
- **Code:** `Editor::selection()`, `isSelected`, `addToSelection`,
  `toggleSelection`, `selectMany`, `boxSelect`, `transformSelection`,
  `duplicateSelection`, `deleteSelection`, `groupSelection`,
  `selectAllVisible`, `setPivot`, `setHierarchyFilter` /
  `matchesHierarchyFilter`. The testbed's `editor.multiselect` checks them.

### Assets
The Assets panel (`veditor/qt/AssetsPanel.cpp`): folders on the left, the open folder's
files as tiles in the middle, the selected one's details on the right.
- **Finding assets:** the search box searches every folder (by path); the
  type list shows one kind (models, textures, prefabs, materials, sounds, scenes...);
  the slider sets the tile size. The list is re-scanned every 5 s, or on
  Assets > Refresh (`Editor::refreshAssetBrowser`), by a worker: the last
  list stays up until the new one is ready, and no frame waits for the disk.
  `Editor::assetFiles` is that list, `listAssets` the part of it with some extensions.
- **Thumbnails** (`AssetThumbnails`): images are shrunk on a worker, models are
  drawn on their own (one per frame), prefabs
  use their menu icon. Image and model thumbnails are cached as PNGs in
  `<cook cache>/editor-thumbnails/` and made again when the asset or its
  settings file is newer.
- **Adding to the scene:** double-click, "Add to the scene" or the right-click
  menu put the asset in front of the camera; dragging a tile into the view
  drops it where the mouse points (on the ground). Models become a
  `ModelInstance`, prefabs an instance, sounds an `AudioSource`, images a
  decal (`DecalProjector`). Scenes open, and data files (.material, .biome,
  .mood, a game's own kinds) open in the Asset panel. `Editor::placeAsset(path, position)` does
  the same from code.
- **Preview** (a button in the details, or the right-click menu; `veditor/qt/PreviewPanel.cpp`) shows a
  model, plant, grass, prefab or material on its own in a window. Drag to turn it, use the wheel or
  the slider to move it away. Below the picture is what each level costs and how far it reaches, the
  one the game draws at that distance in bold; choose a level instead to see it at any distance, and
  **Fit to view** to look closely at one where it takes over. **Wireframe** draws the triangles' edges over
  it, in the colours of the view's wireframe (green for LOD 0 ... magenta for an impostor's card). Saving the model's settings updates it.
  The light is a plain sun and sky, without shadows or wind. `ve::ui::PartsRenderer` draws it.
- **From a field to its asset:** the arrow button after a field that names a file, or a biome or
  sub-biome, selects it in this panel and opens it if it is edited in the Asset panel, where the
  back button returns (`goToAsset`).
- **New assets:** a right-click in the panel, or Assets > New, has a submenu for each
  category: Audio, Rendering, World, and the game's own. Every kind of data file that is
  registered is there (`TypeBuilder::asset`), also those of the project's code
  (docs/03-conventions.md, "A kind of asset of your own").
- **Cook settings:** the details panel edits the settings file next to the
  asset:
  - images: `<image>.texture` (type, mipmaps, compression, max size, alpha
    mips, filter, wrap). Saving writes it and reloads the texture in place
    (`AssetManager::reloadTexture`): everything using it updates at once,
    from the source image (max size applied) or, once cooked, the cooked copy.
  - models: `<model>.model` (levels and impostor, and when they change, for everything that
    uses the model; a .material per glTF material slot). Save writes it; "Save and process" also cooks it. Objects
    placed or loaded from then on use it (`AssetManager::forgetModel`).
  - sounds: `<sound>.audio` (compression, quality, mono, sample rate), used by
    the next cook.
  "Defaults" deletes the settings file. The panel also says whether the
  cooked copy is current ("Ready", "Out of date", "Not processed yet"). Code: `Editor::saveTextureSettings` /
  `saveModelSettings` / `saveAudioSettings` / `resetAssetSettings`.

### Asset fields
Fields that hold an asset path (`FieldRef::assets(".png .jpg")`) can be typed in, picked
from a searchable list of the matching files, or set by dropping a file from the Assets
panel on them. New files (Save scene as, Save as prefab, a
new material) are chosen in the system's own dialog, inside the project's `assets/`.

### Lists and names
A string field that holds several things has a row for each: music tracks, one-shot
sounds, biomes with their weights, squads. **+ Add** chooses one more, from the files of
the right kind or from what the scene has; a click on a row chooses another instead;
the arrows reorder, x removes. Files can also be dropped on the list. Each of these is
one undo step.

A field that names one thing (a biome, a music mood, a mixer bus, an object with a
Spline) is a drop-down of what there is. Biomes and sub-biomes are the terrain's, followed
by the project's other `.biome` / `.subbiome` files, marked "not on this terrain". A saved name or file that
doesn't exist any more is kept and shown in yellow. Where game code can add names
later (buses, collision layers, input actions), **Other name...** takes any text.

**Where a plant grows by the terrain's maps** (`environment` of a .foliage or .grass file) is such
a list: a row for each map with **within** or **not within**, the range, and how softly it ends.
All rows must hold. "Not within" moisture 0.7 to 1 keeps a plant off wet ground.

Scene files keep the same strings as before ("a.ogg; b.ogg", "Savannah:1, Swamp:0.5").
Your own components get this by describing the field
(`ve/scene/FieldList.hpp`; docs/29-game-projects.md, 6a).

### Sound
Ambience and placed sounds (a campfire) play in Edit mode, heard from the editor's
camera; **music only plays in the game**. Play and Stop start every sound over, so nothing
a game started goes on after Stop. While the game runs standalone the editor is
silent. **Listen** in the Assets panel plays the selected file at any
time; it can be paused, stopped and moved through with the slider, and ends when another file is selected.

### Effects
Effect files open in the effect editor, a program of its own with a timeline and a small stage:
[31-effect-files.md](31-effect-files.md). What is saved there shows here at once.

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
in the viewport. Press **Tab** (or **Edit points** in the Tools panel) to edit:

| Input | Does |
|---|---|
| Click a point | select it; drag to move it along the ground |
| Shift + drag | move the point up / down |
| Ctrl + click | add a point: on the curve it is inserted there, else after the selected point (or at the end) |
| Alt + click | add / remove a point to the selection: width and channel edits in the Tools panel apply to every selected point (**Select all** selects them all) |
| Delete | remove the selected point (not the object) |
| Esc / Tab | stop editing (the move gizmo is back: it moves the whole spline) |

"Snap to ground" puts dragged and added points on the terrain or on colliders
(whichever the mouse ray meets first); off, they move in the horizontal plane
at their height. The Tools panel shows the selected point's local position and
width (systems on the spline use it: a road narrowing) and the spline's
named channels (a river's depth, bank, noise, speed and lock factors), plus **Reverse** and
**To ground**. Every change is one undo step. The yellow tick at the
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
  `branchesFrom`, a fork or delta arm). The Tools panel shows them
  (**Disconnect** clears one); dragging the end away from the water clears it
  too. A river with no join set still joins whatever water its end is in.
- **Channels.** The Tools panel shows a river's channels with their
  ranges and tooltips and what they come to (`= 1.2 m`); `lock` is a
  checkbox (hold the water at the point's height).
- **Profile** (Tools panel) opens the **River profile** window: the
  river unrolled from source to mouth with the ground under its centre line
  before carving (brown), the bed, the water (blue; rapids white), deep cuts
  (red) and locks (diamonds). Drag a lock up or down to move its point (one
  undo step); double-click to select the nearest point. Warnings list deep
  cuts through a rise and locks the solve couldn't hold. The colors are
  named in a row above the plot.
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
whole world with `--cook --world`. Keep what shapes the world (terrain stamps,
roads, foliage exclusions and areas) on objects in the scene file.

**Set it up** in the World Builder: with nothing selected on the map its form has
**World streaming**, with the scene's visible top-level objects that can stream.
Plain objects and prefabs are ticked; the game's own classes aren't, as they may
count on staying loaded; what shapes the land, navigation and networked objects
aren't listed. **Set up streaming** gives the ticked ones a `Streaming` component and
the scene a WorldStreamer with a folder named after it (`scenes/big.sectors`), as one
undo step. Save, and the scene is split. New objects that should stream are listed
there again. An object streams with its children: group things by place. If the scene
has a NavMeshSurface, set its `streamRadius` so that it follows the camera.

**Save scene as** gives the copy a folder of its own. Changing `sectorFolder` takes every
object along, clearing it puts them all back into the scene file, and so does deleting
the WorldStreamer; the old files stay on disk. A sector file that can't be read (a merge
conflict) is never written over: its objects are missing, the status and the World
Builder name the file, and a save that would have to put something into it writes
nothing. Repair the file and save or open the scene again, or delete it to have it made anew.

### Biomes and plants
Biomes, sub-biomes, foliage and grass are files that scenes share, not objects:
Assets > New > World. Select the Terrain:
**Biomes** and **Sub-biomes** in the Tools panel list the files it uses, with
buttons to add one, make one, order them, take one off and open it. A biome's
file says what grows there and how densely; the terrain grows it. Files are
edited in the Asset panel, and every scene that lists them follows.

**A sub-biome** says what is different in some places of a biome (a clearing, an oasis, a salt
pan; docs/06-world.md):
- **Where it lies:** **Lay** in the terrain's Tools (biomes have it too, for a patch of another biome) makes an area of it in front of the camera (a
  TerrainMask: move it, set its radius, or give the object a Spline for a corridor). Rivers and lakes
  name one for their banks. With a `coverage` above 0 it lies by itself, in patches, by height and
  slope. `parent` keeps it inside one biome.
- **Ground:** with **Own ground** it has colours and textures of its own; else the biome's stay.
- **What grows here**, for foliage and for grass: **Replace the biome's** leaves nothing but the plants
  you add (none: bare ground). Without it the biome's stay, at a density (and height, for grass)
  you choose, and a plant you add is set by itself, or as a share of what the biome has.

**Show where it grows**, in the same panel, colours the ground by where a biome, a sub-biome, a plant or
a grass is expected: yellow fully, blue a little, dark not at all. It counts all the rules (biomes,
heights, slope, patches, environment maps, clearings) and follows each change after a moment. Of a
terrain larger than 2 km it covers the 2 km around the camera.

### Plants by hand
Select the Terrain: **Plants by hand** in the Tools panel has
**Place** (pick a plant; click to place one, drag for a row at its
spacing, random yaw / scale / variant) and **Erase** (a radius over one
layer or all of them; what it would take out is marked). Each stroke is one
undo step; "Clear all hand edits" removes them. They're kept in the
Terrain's `FoliageEdits` component (saved with the scene): placed instances
taken out by id ("Layer@gx,gz"), added ones by layer name and position, so
they survive rule changes and cooking (docs/06-world.md). For a whole
region thinner or denser, add a `FoliageArea` to an object instead.

### Terrain tools (E4)
Select the Terrain: **Shape and paint** in the Tools panel has a brush
(Raise, Lower, Smooth, Flatten, Paint), radius and strength. In the
viewport the brush outline follows the ground; hold the left mouse button to
apply (Shift swaps Raise/Lower; Ctrl+click with Flatten picks the target
height). Each stroke is one undo step; "Clear all edits" removes them.

- Edits are a layer on top of the generator (`TerrainEdits`): a height offset
  and a painted biome per sample, stored only in the 64-cell tiles that were
  touched, relative to the terrain's centre (they stay put when you resize or
  move it). They are saved in the scene file (Terrain's hidden `edits` field:
  heights in cm, biome and strength bytes, base64 per tile).
- Code can brush too: `terrain.applyBrush(brush, {x, z}, dt)`.
- While you drag anything (gizmo, spline point, a panel's field), the
  terrain, foliage and grass don't rebuild; they do once it's released for
  0.35 s (`Engine::worldEditsHeld()`, docs/06-world.md). Brushing is live.
- Brushing rebuilds only the brushed area: sample tiles, LOD meshes and
  physics tiles elsewhere are kept, foliage re-places just the nearby cells
  (`FoliageSystem::refresh`; chopped / picked instances keep their state) and
  grass re-bakes its textures in the background (`GrassPass::refresh`).
  Listeners ask `Terrain::changedOnlyIn(version, area)`.
