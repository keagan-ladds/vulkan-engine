# Game projects: live code and a standalone editor

**Status:** agreed (D45); stages 1-5 built (section 11 has what was measured),
stage 6 as needed. Section 0 is how to use it, the rest is the design.

## 0. Using it

Build the editor, `veditor`, once, with Visual Studio's compiler. It needs Qt 6.5 or
later (`C:/Qt/<version>/msvc2022_64` is found by itself, else set `CMAKE_PREFIX_PATH`);
without Qt it is left out and the rest builds:

```
cmake --build build-vs --config Release --target veditor
build-vs/veditor/veditor.exe
```

In VS Code, with this repository open: Run and Debug > **Editor** > F5 builds
and starts it (needs the C/C++ extension).

| To | Do |
|---|---|
| Make a game | New project in the window that opens, or `veditor --new <folder> [name]` |
| Add code | Code > New component: writes `code/<Name>.cpp` and opens it in VS Code |
| See a change | Save the file. About a second later the running editor has it |
| Find a mistake | The Code window lists compile errors and caught crashes; click one to open its line |
| Play | F2: here, in the editor's view, with unsaved changes. F2 again, or the game's own Quit, stops and puts the scene back |
| Play standalone | Shift+F2: in a window and process of its own. F2 stops it |
| Set a scene's fog, clouds, sky | Scene > Environment, then the inspector. Saved with the scene |
| Set the game's window, effects, quality | Game > Project settings. Saved in `game.veproject` |
| Debug | VS Code, Run > Play, or Attach to the editor (the project's `.vscode/launch.json`) |
| Share the game | Game > Package the game, or `veditor --package <folder> [out]` |

- An editor built with GCC or on Linux opens, edits and plays projects without
  code; the Code window says so.
- Visual Studio (C++ workload) must be installed to build code or package, and
  the engine's build folder must stay where it is: the editor uses its libraries.
- **Breakpoints after a reload.** Edit the file in Visual Studio, or debug with
  VS Code's generated configurations. Visual Studio ignores breakpoints in a file
  that another program changed while it was debugging: turn off Tools > Options >
  Debugging > "Require source files to exactly match the original version".
- After a caught crash the editor goes on, but save and restart it if something
  behaves oddly: only Play standalone contains everything (section 8).

## 1. Goal

1. Change game code and see it running in seconds, without rebuilding or
   restarting the editor. A compile error leaves the last good code running.
   A mistake in game code doesn't take the editor, or unsaved work, with it.
2. A standalone editor that makes standalone games. A game is a folder of
   assets and code: no engine source, no `main()`, no CMake files.

How code is built and loaded decides what that folder looks like, so this is
one design.

**Not goals:** running code from people you don't trust (mods); a visual
scripting language.

## 2. Recommendation

- **Game code stays C++**, built as a **DLL (the game module)** that the
  editor compiles on save and loads in place.
- **Play runs in the editor's view** by default (D54): the fastest loop, with
  guards that catch most crashes, not all. **Play standalone** runs the game in
  its own process. That is the real sandbox: whatever the game does, the editor
  survives.
- **Edit mode loads the module too**, guarded, because the inspector and the
  viewport need the game's types.
- **Shipping links everything into one `.exe`**, as now: no DLL, no reload code.

The main reason is measured: today's whole game (23,700 lines) already links
and runs as a DLL with **no source changes** (section 4). Any other language
starts by wrapping the engine's API, about 5,600 exported functions before
templates, and rewriting the game.

## 3. The options

| | C++ module (DLL) | Lua | C# / .NET | WebAssembly | Separate process alone |
|---|---|---|---|---|---|
| **Edit to running** | 0.5-1.2 s build, plus the reload | instant | about 1-2 s | like C++, slower tools | build, plus a restart: seconds in a small scene, half a minute in the savanna |
| **Compile error** | old code keeps running | found when the line runs | old code keeps running | old code keeps running | old game keeps running |
| **Null dereference** | caught, state may be damaged | clean error | clean exception | contained (a trap) | the game dies, the editor doesn't |
| **Infinite loop** | can't be stopped safely | can be stopped | can't be stopped safely | can be stopped | end the process |
| **Heap corruption** | not contained | can't happen in Lua code | can't happen in safe code | contained in its own memory | contained |
| **State over a reload** | reflected fields | tables, by hand | reflected fields | reflected fields | none: restart |
| **Debugging** | VS / VS Code, engine and game in one stack | a separate debugger | good, but two debuggers across the boundary | weak on Windows | VS / VS Code, attach |
| **Shipping** | one `.exe` | interpreter + scripts | runtime to ship | runtime to ship | one `.exe` |
| **Existing C++ kept** | all | none | none | little: no direct engine access | all |
| **Engine work** | module loader, build service | bindings for the whole API | bindings, hosting, SDK | bindings with handles, no templates | process link |

Only the C++ columns are measured here; the other three are from general
knowledge. The C# SDK isn't installed on this machine (only the runtime).

Also considered: **Visual Studio's Hot Reload / Edit and Continue** and
**Live++** patch functions in a running process. They work beside this design,
but the first needs a debugger attached, the second is a paid product, and
neither helps the inspector learn a new field or a project build itself.

**Why not a language with a real sandbox?** Lua and C# prevent whole classes
of mistakes. If designers or modders write logic later, Lua fits as one
engine component (`Script`) with a small, chosen API. It adds to this design
rather than replacing it.

## 4. What was measured

Intel Core Ultra 9 290HX Plus, 32 GB, Visual Studio 2026 (14.52), engine built
Release. Throwaway code, not in the repository.

**Build time**, game code unoptimised (`/Od`) with debug information:

| Step | Today | With a precompiled header, as a DLL |
|---|---|---|
| Compile `Power.cpp` (88 lines) | 1.7 s | 0.3 s |
| Compile `Props.cpp` (578 lines) | 3.1 s | 0.9 s |
| Link the whole game with debug information | 0.8 s (`.exe`) | 0.25 s (DLL) |
| Save to finished DLL, small module, Ninja | - | 0.5 s |
| Broken file to error message | - | 0.1 s |

"Today" leaves out MSBuild's own overhead and the restart, which is the larger
part in the savanna: a headless run (the DLL build below, 30 timed frames) took
31 s from start to exit, nearly all of it loading.

**The engine and game as DLLs.** The compiled engine objects linked as a
12 MB `ve.dll`, the savanna's as a 2.3 MB `savanna_game.dll`. The world loaded,
rendered and shut down normally on the GPU (frame time wasn't compared with
the static build). Two findings:

- Exporting everything automatically fails: 83,000 symbols, and a DLL can hold
  65,535. Filtering to non-template `ve::`, `vfx::` and ImGui names gives about
  5,600, and the game needs nothing else. **No export macros are needed**, which
  was D37's main objection to DLLs.
- A header's `static inline` variable gets one copy per DLL. The engine has one
  that matters (`SceneSerializer::s_lastPath`): it moves into its `.cpp`.

**Containment**, each case in its own process, with an SEH + C++ guard around
the call into the module:

| Mistake | Guard in the same process | Notes |
|---|---|---|
| C++ exception | caught | destructors run: the clean case |
| Null dereference, wild read | caught | **destructors don't run**: a lock the code held stayed locked |
| Divide by zero, stack overflow | caught | as above |
| `abort()` | process ends | also failed asserts and exceptions out of `noexcept` |
| Heap corruption | process ends | Windows ends it on purpose; can't be caught |
| Write through a stale pointer | **not noticed** | engine data changed silently |
| Infinite loop | not stoppable | a watchdog can only end the process |

So in-process guards make most mistakes survivable, never safe. Only another
process contains all of them.

**Unloading a module is unsafe.** After `FreeLibrary`, releasing a
`shared_ptr` the old module had made crashed, and so did hashing a
`type_index` from it. The engine keeps both (mesh caches, the scene's type
buckets). Types do match by name between two versions of a module, so the new
one takes over cleanly, but it also accepts *old* objects whose layout may
differ: every one must be made again.

(These were the experiments before building it. Section 11 has the results of the
real thing.)

## 5. A game project

```
MyGame/
  game.veproject        name, engine version, start scene, window and renderer settings
  assets/               scenes/, prefabs/, models/, textures/, audio/, materials/
  code/                 .cpp and .hpp, any subfolders
  shaders/              .vert .frag .comp
  .gitignore            written on creation
  .vscode/              launch.json and IntelliSense paths, written on creation
  .ve/                  generated and ignored: build files, modules, cooked assets, recovery
```

```json
{
  "version": 1,
  "name": "My Game",
  "engine": "0.1",
  "startScene": "scenes/main.json",
  "window": {"width": 1600, "height": 900, "mode": "windowed"},
  "effects": true,
  "passes": {"Bloom": false, "Contact shadows": true},
  "renderer": {"vsync": true, "temporalAA": true, "maxShadowDistance": 160}
}
```

- `code/` may be empty: a new project runs before any code exists.
- `"code": "src"` names another folder for the sources (inside the project;
  `sandbox/` does this).
- Every `.cpp` under `code/` is compiled. The editor writes the CMake project
  into `.ve/build`; nobody edits it. Extra libraries go in the project file.
- Asset paths are unchanged (`models/hut.glb`), so scenes and prefabs work as
  they do now. `EngineConfig::assetPaths`, `shaderPaths` and `cookCache`
  already accept folders elsewhere.
- Delete `.ve/` at any time: it is made again.

### Settings: whose they are

| | Where | In the editor | In code |
|---|---|---|---|
| **A scene's** sky, clouds, fog, exposure, bloom | a `SceneEnvironment` object in the scene file | Scene > Environment | `vfx::SceneEnvironment` |
| **The game's** effects, renderer options, first window | `game.veproject` | Game > Project settings | `ve::GameProject`, `vfx::addProjectEffects` |
| **The player's** resolution, fullscreen, quality | `<save folder>/config/video.json` | - | `Window::setDisplay`, `ve::saveVideoSettings` |

- New projects start with an Environment; Scene > Environment adds one to an
  older scene. A scene without one has the effects as the engine sets them up.
- A pass the project switches off costs nothing, and a scene's fields for it do
  nothing. A scene's `fog` off costs next to nothing.
- With a `Weather` object, that sets cloud cover and density, haze and storms,
  and multiplies the fog; a `DayNightCycle` sets the exposure, and the scene's
  comes on top.
- `window` width and height 0 = the player's display. `mode` is `windowed`,
  `borderless` or `fullscreen`.
- Ray tracing and "Sky and effects" change at the next start; the rest at once.
- What the player saved comes before the project's values, except in headless runs.
- An options menu: docs/03-conventions.md, "Offer video options".

### Code

Components and objects register as today, and need nothing else:

```cpp
#include <ve/ve.hpp>

class Spin : public ve::Component {
public:
    float speed = 1.0f; // radians per second
    void update(float dt) override { transform().rotate({0, 1, 0}, speed * dt); }
};
VE_REGISTER_TYPE(Spin, "Spin") { t.field("speed", &Spin::speed); }
```

A kind of data file is registered the same way (`TypeBuilder::asset`): it is then in the Assets panel,
in Assets > New and in the Asset panel like the engine's own (docs/03-conventions.md, "A kind of asset of
your own").

What `main.cpp` does now (render passes, spawning the player) goes in an
optional class:

```cpp
class MyGame : public ve::GameModule {
    void registerContent() override;                          // meshes made in code: needed by cooking too
    void start(ve::Engine&) override;                         // passes, meshes, input
    void sceneLoaded(ve::Engine&, const Roots& roots) override; // spawn the player, HUD
    std::string startScene(ve::Engine&, const std::string& scene) override; // e.g. a title screen's scene
    void stop(ve::Engine&) override;                          // undo start()
};
VE_GAME_MODULE(MyGame)
```

## 6. Programs

| Program | What it is |
|---|---|
| `veditor` | The editor (section 6a). Opens a project folder, or shows New / Open / Recent. Links `ve.dll` and Qt 6. |
| `vfxeditor` | The effect editor ([31-effect-files.md](31-effect-files.md)): one effect file on a small stage. `veditor` starts it when an effect is opened. Links `ve.dll` and Qt 6. |
| `veplayer` | Runs a project's game: used by Play, and to test without the editor. Links `ve.dll`. |
| `MyGame.exe` | The shipped game: a small generated `main`, the game's code and the engine's static libraries. |
| `testbed` | The engine's tests, static. The `editor.*` ones use `ve_editor` without a window around it. |

The editor (`ve_editor`) is only in `veditor` (and the testbed): neither `ve.dll`,
`veplayer`, `vfxeditor` nor a packaged game has it.

`ve.dll` is linked from the same object files as the static library, so the
engine isn't compiled twice. It carries the engine **and** effects.

**Mixed optimisation.** The editor and engine are optimised with debug
information; game code is compiled `/Od` against the same release runtime
(`/MD`). Game code debugs properly while the engine runs at full speed,
instead of the MSVC Debug build where everything is slow.

**Workflow:** New project (a name, a folder, a template: empty or first
person) -> the editor opens its start scene -> edit; F2 stays Play / Stop ->
"New component" writes a `.cpp` and opens it in VS Code -> save, it reloads ->
Play -> File > Package makes a folder to share.

Changing project restarts the editor process: asset folders, cook cache and
window settings are fixed when the `Engine` starts.

`vemcp`, beside the editor, lets AI agents work it: [33-ai-agents.md](33-ai-agents.md). It is off until
`veditor --mcp on`.

## 6a. The desktop editor (`veditor/qt/`)

Qt owns the window and the main loop; the engine draws into a window of its own
inside it (`Viewport`, a `ve::WindowHost`) and gets its keyboard and mouse from it.
Opening projects, building code, Play and packaging are in `veditor/src`, which knows
nothing of Qt. Decision: D49. The effect editor (`veditor/vfx/`) is a second program made of the same value
widgets, which know their program only as a `FieldHost`. Decision: D58.

| What | State |
|---|---|
| Docking, floating windows, remembered layout, menus, toolbar, shortcuts, dialogs | native |
| Hierarchy, inspector (every reflected field, several objects at once, prefabs) | native |
| Start window: recent, new, open | native |
| Assets (pictures, search, import settings, dragging into the view and onto fields), Code, project settings | native |
| Creating splines, roads, rivers, lakes; save as prefab; unsaved work after a crash | native |
| Asset editor (materials, biomes, plants) | native: a double-click in Assets |
| World Builder | native: a window of its own (Window > World Builder) |
| Terrain, foliage, spline, river and probe tools | native: the Tools panel shows those of the selected object; the river profile has a window |
| Gizmo, icons, debug shapes, F1 overlay | drawn over the view by the engine's ImGui |

**Adding to it.** Everything is registered with the `Shell` (`Shell.hpp`):

- `addPanel({id, title, area, make})`: a dockable panel, listed in the Window menu.
  `Area::Window`: a window of its own, closed until it is asked for.
- `addCommand({id, menu, text, shortcut, icon, run, enabled, checked})`: a menu item,
  and a toolbar button if it has an icon.
- `addInspectorPart(type, part)`: a widget under the fields of a class or component.
- `addTools(part)`: settings shown in the Tools panel while an object they are for is selected.
- `Panel::commands`: what Ctrl+S / Z / Y do while the panel has the keyboard.
- `Form` (`Form.hpp`): a page of labelled values from descriptions of them, with ranges,
  tooltips and "back to the usual value": settings that aren't an object's fields.
- `draggedAsset(data)` (`AssetDrag.hpp`): the asset file dragged onto a widget of yours.
- `every(seconds, owner, update)`: follow the scene. Panels look at it a few times a
  second instead of being told about changes.

A component's fields need nothing: the inspector is made from reflection, a
project's own components included. Change the scene through `ve::Editor`
(`beginChange()` ... `endChange(label)` is one undo step), so undo and "unsaved" work.

A string that holds a list, or the name of something, is described where it is
registered, and gets rows and names to choose from instead of a line of text:

```cpp
t.field("tracks", &Radio::tracks).assetList(".wav .ogg");                                 // "a.ogg; b.ogg"
t.field("guards", &Camp::guards).list(",").choices(ve::objectChoices<Guard>);             // "Ann, Ben"
t.field("biomes", &Herb::biomes).weights("density", 0, 1).choices(ve::biomeWeightChoices); // "Savannah:1, Swamp:0.5"
t.field("grows", &Herb::grows).list(",").ranges("all must hold").choices(mapChoices);     // "moisture:0.5..1, !slope:0.3..1"
t.field("home", &Guard::home).choices(ve::objectChoices<Camp>);                           // one name
```

`choices` takes any function that returns `std::vector<ve::FieldChoice>`; `choicesOf<T>`
one that looks at the component itself (its model's clips).

`tools/test_editor.py panels` clicks and types in the window; its other checks
run whole projects.

## 7. Building and reloading

**Building.** The editor watches `code/`. On a change it runs Ninja on a
worker, as shaders do now (`ShaderHotReload`). Compiler, Ninja and CMake come
from the installed Visual Studio, found as `tools/vscode/msvc-cmake.ps1` does.
A project therefore needs Visual Studio or its Build Tools; assets-only
editing doesn't.

**On an error** nothing is loaded. The Build panel lists file, line and
message; clicking one opens it in VS Code. The status bar shows "running older
code" until it is fixed.

**On success**, between two frames:

1. Take the new files. Every build gets its own folder (`.ve/modules/42/` with
   `game.dll`, `game.pdb` and the stamp in `module.json`), because Windows locks a loaded DLL, and a debugger can
   hold its PDB.
2. Check the stamp: engine version, compiler and settings must match.
3. Write the scene to `.ve/recovery/`.
4. Take a snapshot: persistent objects, plus `Saveable` state when playing.
5. Call `stop()`; destroy **every** object the module's code could be in;
   drop the module's types from the registry. (Jobs still running are left alone:
   their code stays loaded.)
6. Load the new DLL; register its types; `start()`; restore the snapshot;
   `sceneLoaded()`.

**The old DLL is never unloaded** (section 4). It stays until the editor
closes, a few MB per reload. A leftover pointer then runs old code instead of
crashing.

**What survives a reload**

| Kept | Lost |
|---|---|
| Registered fields, by name | Unregistered members, `static` variables |
| `Saveable` state | Coroutine-like progress, timers not in a field |
| Transforms, ids, selection, camera, undo | Raw pointers (use `ObjectRef`) |

A renamed or retyped field takes its default, with a warning. An object whose
type disappeared must keep its data: today an unknown component is dropped on
load, and saving then loses it. **It becomes a "missing type" placeholder that
saves back what it read.** This is needed as soon as a build can fail before
the first load.

## 8. Keeping the editor alive

| Layer | Covers |
|---|---|
| **Play standalone** (`veplayer`) | Everything. A crash shows "Play stopped: access violation in `Torch::update`, Torch.cpp:42", with the log. Stop ends a stuck game. |
| **Guards** in Edit mode and Play | Exceptions, access violations, divide by zero, stack overflow. The object is switched off, the error is shown with its line, and the editor asks to save and restart if locks may be held. |
| **Recovery file** | Heap corruption, `abort()`, loops in Edit mode: the scene is written before each load and every minute after changes; reopening offers it. |
| **Safe start** | A module that was loading when the editor died isn't loaded next time until asked. |

In Edit mode little game code runs: constructors, `start()`, `onChanged`, and
`update()` only for `runInEditor` objects. Guards go around those calls and
around the `GameModule` ones.

A debugger must see the fault first, so guards stand aside while one is
attached.

**Play standalone.** The editor writes the scene with its unsaved changes to
`.ve/play/scene.json` and starts `veplayer`. It opens its own window at first;
putting it inside the editor's viewport can come later. Cost: the scene loads
again (a small test world takes under 5 s, the savanna about 30 s) and both
processes hold GPU memory. Play in the editor's view has neither cost.

Live editing of the running game's objects is lost with a separate process
until the two talk to each other; Play in the view keeps it. Code reload works in
both, since `veplayer` loads modules the same way.

## 9. Debugging

- **VS Code:** the generated `launch.json` has "Play" (starts `veplayer` under
  the debugger) and "Attach to editor". Visual Studio: attach, or open
  `veplayer` as the start program.
- **Breakpoints after a reload** should bind again by themselves, since a
  debugger looks for them in each DLL that loads. The old version stays loaded,
  so it may show the breakpoint in both. Confirmed with Visual Studio, with the
  exception in section 0. It needs a new `.pdb` for every build: the linker
  otherwise updates the old one and keeps its id.
- **PDB locking** is avoided by the folder per build.
- **While stopped at a breakpoint** the editor can't reload. The build runs
  when you save, and loads once you continue.
- **Crashes without a debugger** write a minidump to `.ve/crashes/`, which
  Visual Studio opens at the failing line.
- The engine's PDB ships with the editor, so stepping into the engine works.

## 10. What happens to existing code

- **Savanna is a project** (`sandbox/`, since 2026-12; D51): `veditor sandbox` edits
  it, `veplayer sandbox` plays it, Game > Package the game ships it. Its `main.cpp`
  became `src/Game.cpp`, a `GameModule`. It needs an editor built with Visual Studio:
  projects with code don't build on Linux or with MinGW yet.
- `templates/game` and `ve_setup_game` stay for games that want their own
  `main()`.
- **D37** ("no DLLs") is narrowed by a new decision: shipped games remain
  static, the editor uses a DLL. `00-vision.md` lists a visual editor under
  non-goals and gets corrected.
- Windows with MSVC first. Linux needs no export list. MinGW gets the project
  format but not live code until someone needs it.

## 11. Stages

Each lands alone, with tests and docs.

| # | Contents | Done when |
|---|---|---|
| **1** | `game.veproject`, `veditor`: New / Open / Recent, start scene, sky and effects, Play / Stop in place, "missing type" placeholders. **No code yet** | a new project is created, edited, saved, reopened and played from an empty folder |
| **2** | `ve.dll`, `GameModule`, the build service and Build panel; the module loads at start | a component written in `code/` appears in the inspector; an error is listed and clickable |
| **3** | Reload in place, guards, recovery file, safe start | a changed value shows within 2 s in a small project with fields kept; the null, throw and stack cases leave the editor running; breakpoints checked in both debuggers |
| **4** | `veplayer`, Play in its own process, crash report, Stop on a stuck game | heap corruption, `abort()` and an endless loop leave the editor running |
| **5** | Package: static `.exe`, cooked assets, shaders | the package runs on a machine without Visual Studio; one optimised program, as fast as one built directly |
| **6** | As needed: game view inside the editor, live values from `veplayer`, Lua. (The savanna as a project: done) | - |

Stage 1 doesn't depend on the code option. Stages 2-4 do. If stage 3's reload
proves unreliable, stages 2, 4 and 5 still give fast builds with a quick
restart of Play.

**Results** (the machine of section 4, editor built Release)

| | |
|---|---|
| Save to running in the editor | 0.65-0.9 s in a small project (six reloads in a row); 10-40 ms of it is the reload |
| First build of a project's code | 2-7 s (the precompiled header) |
| Caught in the editor, with function and line | null pointer, division by zero, stack overflow, exception |
| Contained by Play standalone | null pointer, `abort()`, heap corruption, endless loop (Stop) |
| Packaging | about 50 s the first time; an 11 MB program, the engine's shaders and data in one archive, the C++ runtime, and DLSS's libraries (107 MB) |
| A packaged game on its own | runs with only Windows on the `PATH`, its project moved away. **Not tried on a second computer** |

**Speed of a packaged game**, 5,000 moving, separately drawn crates with a script
each, headless, three runs in turn of 600 frames:

| | Frame (CPU) | GPU |
|---|---|---|
| `main.cpp` linking the engine directly | 5.48, 5.50, 5.50 ms | 1.63 ms |
| Packaged by the editor | 5.50, 5.45, 5.51 ms | 1.63 ms |
| `veplayer` (Play: engine DLL, unoptimised game code), one run | 8.3 ms | 2.2 ms |

A packaged game is the same static, optimised program: nothing of the DLL or the
reloading is in it. Judge speed there, not in Play.

**Risks**

| Risk | Answer |
|---|---|
| Something in the engine still points at old module code | old DLLs stay loaded; a test reloads repeatedly while the scene runs |
| Reload in a big world is slow, since objects are made again | measure in stage 3; then recreate only the module's own types |
| The export filter misses a function | the link names it; a test module uses the documented API |
| Game code built against another engine version | the stamp refuses it and rebuilds |

**Tests:** `testbed --test "project.*"` (project file, placeholders, a module's
types replacing the old ones, guarded hooks, video settings) and `core.process`;
`tools/test_editor.py` runs the real editor on projects in a temporary folder:
`edit`, `settings`, `hub`, `panels`, `effects` (opening and placing them, and the effect editor), and with an MSVC build `code` (build, error, reloads), `faults`,
`play` (containment, recovery, safe start), `project` (opened and played as a user does) and `package`.

## 12. What was settled

C++ modules for game code, Play in its own process (by default until D54), and the project
layout of section 5 without a CMake file (D45). Added when agreeing: a packaged
game must be one optimised program that loses nothing to this design.
