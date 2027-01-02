# Architecture Decision Log

Short records of the choices that shape the codebase. Add a new entry (don't
edit old ones) when a decision changes.

---

### D1. Vulkan 1.3 with dynamic rendering + synchronization2
**Chosen:** require Vulkan 1.3 (`dynamicRendering`, `synchronization2`).
**Alternatives:** Vulkan 1.0 render passes/framebuffers.
**Why:** removes `VkRenderPass`/`VkFramebuffer` boilerplate and gives clearer
barrier APIs. Every desktop GPU from roughly 2016 on, and Mesa, supports it.

### D2. One global pipeline layout + bindless textures
**Chosen:** set 0 = per-frame globals (UBO + light/material SSBOs + shadow maps),
set 1 = a 4096-entry bindless texture array; 128-byte push constants.
**Alternatives:** per-material descriptor sets; shader reflection to build layouts.
**Why:** every shader can access everything ("all shaders see lights, matrices"
was a requirement), materials become an index plus raw parameters, and passes
pass texture indices in push constants. That means no descriptor management in
game code and descriptors are bound once per pass.
**Cost:** needs descriptor indexing (Vulkan 1.2 core). Parameters are positional,
not named.

### D3. Fixed vertex format (68 bytes)
**Chosen:** a single `ve::Vertex` (position, normal, uv, tangent, colour, and
four bytes of painted wind weights for foliage).
**Why:** any mesh works with any material/shader, which keeps pipeline creation
trivial. The vertex colour channel suits low-poly procedural art.
**Cost:** memory for unused attributes. Skinning will need an extra vertex
stream rather than a different format.

### D4. "Render graph lite"
**Chosen:** an ordered pass list (stage + order), per-frame declared access,
automatic whole-image barriers, and screen-relative textures.
**Alternatives:** a full render graph with pass culling, aliasing and async compute.
**Why:** it gets most of the benefit (no manual barriers, arbitrary user passes)
at a fraction of the complexity. Passes can still transition textures mid-pass.

### D5. Reversed-Z for the main camera
**Why:** much better depth precision for large outdoor scenes (camera far plane
4 km). Shadow maps keep standard Z because their ranges are small. Both
conventions are documented in 03-conventions.md.

### D6. Unity-style GameObject + Component hybrid
**Chosen:** `GameObject` is subclassable (user requirement: "characters derive
from a base class") *and* holds components (renderers, lights, audio, emitters).
**Why:** behaviour sits naturally on the object while engine features compose.
A full ECS was rejected for now (harder to learn, unnecessary at this scale).

### D7. Effects live outside the engine (`ve_effects`)
**Why:** the requirement was that atmosphere, fog, clouds, weather and particles
"should not be hard-coded into the engine". Building them only on the public API
proves the extension points work and keeps the core small. Global-param slots
0–3 are reserved by convention.

### D8. Forward rendering (not deferred)
**Why:** simpler, handles transparency and custom shaders uniformly, and works
well with a few dozen lights. Clustered light culling is planned (F3) if light
counts grow.

### D9. Third-party via pinned FetchContent tarballs
VMA, ImGui, cgltf, stb and miniaudio are fetched at configure time and compiled
into `ve_thirdparty` with warnings off. Vulkan, SDL2 and glm come from the
system. **Why:** no vendored code in the repo, reproducible versions, small
dependency surface. Each is pinned by the SHA-256 of its archive or by its commit,
not by a tag alone: a tag can be moved, and the build would take what it finds.

### D10. Half-resolution volumetrics with ordered dither
**Context:** full-resolution fog cost 25 ms on Iris Xe.
**Chosen:** half-resolution raymarch, per-pixel light prefiltering, a 3D noise
texture instead of ALU noise, and 4×4 Bayer jitter with a matching 4-tap box
upsample. Result: 3.8 ms.
**Next:** temporal reprojection (F3) for higher quality at the same cost.

### D11. Procedural test content + generated assets
The sandbox's world is generated in code, and its files (textures, glTF, WAV) are
produced by `tools/generate_assets.py`. **Why:** no licensing questions, small
repo, and the importers are still exercised on real files.

### D12. Games consume the engine via `add_subdirectory` (no install/package step; see D37 for packages)
**Chosen:** a game's CMakeLists adds the engine checkout as a subdirectory and
calls `ve_setup_game()`. Outputs land in the game's build folder.
**Alternatives:** installed CMake package (`find_package(vulkan-engine)`), or a git submodule/FetchContent.
**Why:** simplest while the engine changes quickly. You edit the engine and the
game rebuilds it, with no install step. FetchContent from a git URL works the
same way once the engine has a remote; switching to it is a one-line change in
the template.

### D13. Jolt Physics, hidden behind an engine API
**Chosen:** Jolt 5.2.0 (fetched, built with its own CMake), linked privately.
The engine exposes its own `Collider`/`Rigidbody`/`CharacterController`/`PhysicsWorld`.
**Alternatives:** PhysX (heavy SDK), Bullet (older and slower), or exposing Jolt types directly.
**Why:** Jolt is modern, fast, MIT-licensed, and has a proper virtual character
controller (stairs, slopes, pushing), which a Valheim-like game needs. Hiding it
keeps games simple and makes the backend swappable. Its SIMD flags propagate to
`ve_engine`, so it's pinned to SSE4.2 to keep binaries portable.
**Unity-like split:** physics steps after `fixedUpdate`, and Transforms are
interpolated between steps.

### D14. Skip hooks nobody overrides (2026-11 performance pass)
**Chosen:** the base `GameObject`/`Component` versions of `update`,
`fixedUpdate`, `lateUpdate` and `onGui` set a "not overridden" bit when they
run; the Scene stops calling them and skips objects with no hooks at all.
**Alternatives:** per-hook object lists maintained on spawn (needs compile-time
override detection, which reflection factories and subclass chains defeat);
calling every hook every frame (thousands of empty virtual calls plus a
hierarchy walk each).
**Cost:** an override must not call the base's empty hook. Documented in
GameObject.hpp and the handoff gotchas.

### D15. The component registry matches subclasses
**Chosen:** components stay bucketed by exact type; `forEach<T>` caches the
list of buckets whose type is `T` or derives from it (a `dynamic_cast` on one
element) and rebuilds it only when a new component type appears.
**Why:** a `class FlickerLight : public PointLight` was invisible to the
renderer (old known issue 5). Iteration stays a cached lookup per frame.

### D16. Cache point-light shadow faces
**Chosen:** hash every cube face's inputs and skip it when unchanged
(`RendererSettings::cachePointShadows`).
**Alternatives:** explicit "static light" flags (error-prone: something moves
into range and the shadow is wrong); updating faces round-robin (visible lag).
**Why:** point lights in this kind of game (torches, campfires) are static and
mostly surrounded by static geometry. The hash covers everything the depth
cube depends on, so the result is always identical to re-rendering.

### D17. Benchmark mode and software-GPU testing
**Chosen:** `VE_BENCH=<frames>[,<warmup>]` logs averaged main-thread CPU time
(thread clock), frame time, physics step and per-pass GPU timestamps, then
quits; combined with `VE_HEADLESS` and `VE_CAPTURE` it gives reproducible
numbers and screenshots in CI-like environments, including GPU-less machines
with Mesa's lavapipe. Compare builds A/B in alternating runs on the same
machine: absolute numbers drift with machine load.

### D18. Terrain streaming: generator snapshots, sample tiles, CDLOD-style quadtree
**Chosen:** the terrain is a pure function of its parameters and stamps.
`TerrainData` snapshots those inputs and caches 64-cell sample tiles on
demand; the visible ground is a quadtree of fixed-size nodes with geomorphing
and skirts, built on a worker thread; physics tiles follow the camera,
characters and dynamic bodies.
**Alternatives:** geometry clipmaps (need a toroidally updated heightmap on the
GPU and don't suit per-vertex biome colours); streaming baked heightmaps from
disk (needs an offline bake step; the editor edits the generator live).
**Why:** one code path for every world size, no load-time bake, edits stay
live (old meshes keep showing until rebuilt), and every query (foliage,
grass, audio, gameplay) sees exactly the generated samples. Coarse nodes
evaluate the generator directly, so far terrain never forces full-resolution
tiles into memory.


### D19. Multiplayer: host-authoritative co-op, started early
**Chosen:** one player hosts (a listen server); the host owns the world and
clients own only what they control (their character, via
`NetworkTransform`). Everything else is a request to the host (`toServer`),
which applies it and replicates the result (`spawn` / `despawn` / state).
Offline play is a host with nobody connected, so the same code runs in all
modes. Late joiners get a save-game capture as the world snapshot. Transport:
ENet (reliable + unreliable channels over UDP).
**Alternatives:** lockstep (needs a deterministic simulation: physics and
floating point make that impractical); rollback / prediction everywhere (far
more complex, mostly needed for competitive action); client-authoritative
world (simple, but conflicting edits and trivial cheating); a library like
GameNetworkingSockets or yojimbo (heavier, more dependencies; the transport
is hidden behind `ve::net::Transport`, so it can be swapped later).
**Why:** it matches a Valheim-like co-op survival game (few players, friends,
building and gathering where a little latency on actions is fine), it needs
no determinism, and the save system already describes "the world" so joining
mid-game comes almost for free. Started before the gameplay is finished
because single-player-only systems (direct world changes) are what make
networking expensive to add later.
**Cost:** clients feel the round trip on actions until prediction is added
(N3); the host's machine and connection carry the session.

### D20. Removed components leave the object at once, freed at end of frame (2026-11 review)
**Chosen:** `removeComponent` unregisters the component, runs its
`onDestroy()` (if it started) and moves its `unique_ptr` out of the object's
list into a scene-owned list freed in `flushDestroyed`. Hook loops iterate a
snapshot of the component pointers.
**Alternatives:** erase immediately (a component removing itself inside its
own hook freed the code that was running: use-after-free); flag in place and
erase later (every loop over `components()` in engine and game code would
have to remember to skip flagged ones).
**Why:** no dangling `this` inside hooks, and `components()` stays the plain
list callers expect. **Cost:** a removed component lives until the end of the
frame (`isRemoved()` tells a remembered pointer apart).

### D21. Platform-independent default seeds; persistent pipeline cache (2026-11 review)
- A `FoliageType` without a seed derives it with FNV-1a over its name (was
  `std::hash<std::string>`, which differs between standard libraries): the
  same scene places the same trees with every compiler, which saves
  (`FoliageInstanceId` overrides) and co-op between platforms (D19) rely on.
  **Cost:** default placement changed once; saves made earlier with chopped
  or picked instances in seedless layers refer to the old layout.
- `Device` keeps a `VkPipelineCache` on disk (`pipeline_cache.bin` next to the
  executable). Header fields are checked before use; a mismatch or a damaged
  file just starts an empty cache.

### D22. Remembered objects and components are typed handles (2026-11)
**Chosen:** `ObjectRef<T>` (just the id; `get(scene)` = `Scene::findById` plus
a checked cast) and `ComponentRef<T>` (owner id, address and a never-reused
`Component::serial()`, checked against the owner's live components before the
address is trusted). Neither converts back to a pointer by itself.
**Alternatives:** raw pointers + `isDestroyed()` (reads freed memory); bare
`uint64_t` ids with hand-written `findById` + casts (worked, but nothing
enforced it, and checking components by address alone breaks when an address
is reused); a generation-indexed handle table (more machinery than needed).
**Why:** the editor can delete any object at any time, and most bugs the
2026-11 review found were remembered raw pointers. The type now makes the
safe pattern the easy one. **Cost:** a hash lookup (plus a short component
scan) per use; `get()` without a scene only sees the main scene.

### D23. Module layering is enforced, with extension points instead of upward includes (2026-11)
**Chosen:** `tools/check_layering.py` encodes which engine module may include
which, plus a short list of known exceptions with reasons, and fails on
anything else. Lower modules expose extension points that the composition
root (`Engine`) wires up: each module's `registerXTypes(TypeRegistry&)`,
`SkinningSystem::addGatherer` (anim feeds skinning without render including
anim), render's `DebugLineBuffer` (debug pushes lines into it),
`Engine::atShutdown` (world's mesh cache), `Engine::editorPaused`. The model
collider cache moved from `Model` (assets) to `PhysicsWorld::meshCollider`.
**Why:** the module-level rule (engine ← effects ← game) was clean, but inside
the engine includes had drifted sideways and upwards, which makes splitting
the engine or a server build harder. A script keeps it honest; the exception
list should shrink over time.

### D24. One engine job pool (2026-11)
**Chosen:** `ve::jobs` (`ve/core/Jobs.hpp`): hardware threads − 1 workers
(max 15), Normal and Background lanes, cancellable handles, `parallelFor`,
`DrainGroup` for systems that keep their own priority queue (foliage keeps
nearest-first ordering). World systems submit jobs instead of owning threads.
Jobs own their inputs and results (`shared_ptr`), so owners cancel and drop
them without blocking; only jobs that read their owner (foliage) cancel and
wait, bounded by one item. Jolt keeps its own pool, sized by
`jobs::physicsThreadCount()`; it only runs while the main thread waits on a
step.
**Alternatives:** per-system threads (oversubscribed the CPU: foliage alone
started cores − 1 threads per system); a work-stealing scheduler with fibers
(more than this engine needs).

### D25. Asynchronous buffer uploads; dirty-only material uploads; audio filter on the audio thread (2026-11)
- `Device::uploadBuffers` stages into a per-frame ring and queues the copy;
  `flushUploads` records queued copies at the start of the next frame (after a
  barrier against earlier reads and writes, before a transfer → read barrier),
  and `immediateSubmit` flushes them first. Staging blocks are reused under the
  deferred-deletion rule (F + `kFramesInFlight`); deferred destructions still
  pending when copies are flushed move to the flushing frame.
  `uploadBuffersNow` blocks. **Why:** every streamed terrain node, skinned
  mesh and prop used to stall the main thread on the GPU. **Cost:** data is on
  the GPU from the next frame's command buffer on; a pass that creates a
  mesh and draws it in the same frame must use `uploadBuffersNow`.
- Materials copy only dirty slots into each frame's material buffer
  (`MaterialDirtySet`), instead of the whole table every frame.
- Low-pass cutoffs are handed to the audio thread through an atomic and
  applied in a custom miniaudio node's process callback (the main thread used
  to re-initialise a filter the audio thread was running).

### D26. A composition root above the modules; big classes split by concern (2026-11)
**Chosen:** `Engine`'s implementation, which creates every module, wires
their extension points and runs the loop, lives in `ve/app/Engine.cpp`, the
top layer. `ve/core/Engine.hpp` stays where every module can include it as
the service locator, but only forward-declares the subsystems
(`RendererSettings` moved to its own plain-data header for `EngineConfig`).
**Alternatives:** moving the whole `Engine` (header included) to `app/`: every
module that calls `Engine::get()` would then include upwards; replacing the
locator with injected dependencies (a large API change for games).
**Also:** classes that had grown past what one person can hold in mind are
split by concern without API changes: `Renderer` owns `SceneGatherer`,
`ShadowSetup`, `LightClusterer` and `FrameCapture`; the `Editor` is one class
across `Editor*.cpp` files per panel (the panels share most state); physics is
one file per component plus `JoltInternal.hpp`, which keeps D13's rule (Jolt
only in `ve/physics/*.cpp`, now checked by `tools/check_layering.py`).

### D27. Proxy sets: data far away, objects up close; saves store the difference (2026-11)
**Chosen:** `ve::ProxySet` holds stored things as entries with stable ids
(sequential for level content, random for runtime spawns), draws them
instanced, and promotes those near a focus into GameObjects carrying a
`ProxyLink`; demotion captures the object's transform and Saveable state back
into the entry. Save games hold removed ids plus changed or added entries,
against the level's entries as they were at `start()`.
**Alternatives:** one GameObject per item (thousands of objects, per-object
saves); saving the whole list (large saves for untouched levels); dirty flags
(miss changes made through promoted objects).
**Why:** the same pattern foliage already proved, made generic, and the
building block for streaming placed objects (docs/08-world-streaming.md).
**Cost:** a copy of the level's entries in memory; an entry whose object has
Saveable state counts as changed once it has been promoted. Not replicated
over the network yet (N2).

### D28. Static renderers become GPU instances (2026-11)
**Chosen:** `MeshRenderer::isStatic` puts a renderer into an InstanceGroup per
(mesh, materials, castShadows) owned by the Renderer's `StaticBatcher`. The
Scene reports changes (transform dirtying only for objects with batched
renderers, `setActive`, destroy, reparenting, removal, `refresh()`); there is
no per-frame scan. Point-light cube faces get the batched entries in range as
draw items, so the face cache (D16) still hashes what it draws; editor
picking draws them from the batcher.
**Alternatives:** per-frame dirty checks over all statics (the cost being
removed); merging static meshes (breaks per-object picking, removal and
colliders); automatic detection of unmoving renderers (needs the per-frame
scan again).
**Why:** player buildings are thousands of pieces that never move: 3,000
pieces cost ~16 ms of main thread and ~10k draws, now ~10 ms and ~1k, with
the same image. **Cost:** changing a static renderer's fields from code
needs `refresh()`; batched statics have no motion vectors and lose
front-to-back ordering against the per-item opaque list (the opaque pass was
~25 % slower on lavapipe in the stress test); `staticBatching = false`
restores the old path.

### D29. Windows: Vulkan SDK + MSVC, SDL2 from source when missing, UTF-8 process code page (2026-11)
**Chosen:** on Windows the only prerequisites are the LunarG Vulkan SDK and a
compiler (Visual Studio 2022 / Build Tools; MinGW-w64 also works). If no SDL2
CMake package is found, `cmake/Dependencies.cmake` builds SDL2 from source as a
static library, so there's no DLL to ship. MSVC builds use `/utf-8` (sources
are UTF-8), `/bigobj`, `/permissive-`, the DLL C runtime everywhere (Jolt
would default to the static one, which fails to link), and `NOMINMAX` /
`WIN32_LEAN_AND_MEAN`. Every game executable gets a manifest whose
`activeCodePage` is UTF-8 (Windows 10 1903+): `char*` file APIs in stb,
cgltf, miniaudio and `std::filesystem` then take UTF-8 paths as on Linux.
**Alternatives:** requiring vcpkg (another tool to install); converting every
path to wide strings at each C API (40-odd call sites and the third-party
loaders); requiring SDL2 development packages (manual setup, DLL copying).
**Cost:** Windows builds compile SDL2 once (about a minute); Windows versions
before 10 1903 would treat non-ASCII paths in the old code page.

### D30. Decals are applied in the material shaders (clustered forward decals) (2026-11)
**Chosen:** decals are oriented boxes gathered on the CPU each frame (nearest
1024 in view), sorted, written to a `DecalBuffer` (set 0, binding 14) and
binned into the light cluster grid. Material shaders call `veApplyDecals` on
their `VeSurface` before lighting, so a decal changes albedo, normal,
roughness and metallic with per-channel opacity and everything downstream
(lights, shadows, ambient, the thin G-buffer for SSR) sees it. Decal textures
are bindless and sampled with gradients from the position derivatives, so the
per-pixel decal loop may diverge. Normal maps are oriented on the decal's
frame and built on the geometric normal; `flatten` blends the surface's own
normal towards it (standing water).
**Alternatives:** deferred decals (a box drawn after opaque that blends into
a G-buffer: this renderer is forward and has no albedo/roughness targets, so
it could only darken the lit colour or the normal); mesh decals (geometry
clipped to the surface: per-decal CPU work and no channel control); decal
atlases (one texture per decal is simpler with bindless).
**Why:** correct PBR changes to every channel (wet puddles reflect, bullet
holes are rough and dented) for the price of a cluster lookup per pixel, with
no extra pass and no G-buffer. **Cost:** only shaders that call
`veApplyDecals` receive decals (standard and terrain; grass and impostors
don't); each overlapping decal costs up to three texture samples in those
shaders; more than 1024 decals in view keeps the nearest.

### D31. Shared textures by path; material files replace glTF materials by name (2026-11)
**Chosen:** glTF image files are loaded through `AssetManager::loadTexture`
(keyed by canonical path, colour/data and sampler), so separate models share
textures. `*.material` JSON files (`MaterialAsset`, reflection-described,
loaded through `DataAssets`) define a StandardMaterial; a glTF material
uses one when its `material` extras property names it or when
`materials/<name>.material` exists. Each file is one shared `Material`,
updated in place on reload.
**Alternatives:** per-model textures (the old behaviour: duplicated GPU
memory); swapping materials in game code after instantiating (each model
still loads its own textures first, and static renderers need refreshing);
a material library inside each glTF (Blender would have to repeat it per
file); matching only by explicit property (every Blender material would
need it set by hand).
**Why:** a texture used by many buildings is loaded once, and a surface type
is tuned in one file. Name matching needs no Blender work beyond consistent
material names; the property covers the exceptions. **Cost:** a file
silently overrides every glTF material of that name (logged when loaded);
the file's values replace the glTF's entirely (no merging); switching a file
used by static renderers to or from Transparent needs a level reload.

### D32. Cook on demand into a cache, with the same cooker for releases; settings belong to the image (2026-11)
**Chosen:** `loadTexture(path)` uses a GPU-ready cooked copy (KTX2, BC4/5/7,
prebuilt mips) from `<exe>/cooked` when the copy is current, otherwise loads
the source and cooks it on a worker thread for the next run. `vecook` runs the
same cooker over everything for releases and CI. How an image cooks and loads
is decided by the image (`<image>.texture`, else its name), not by callers:
one texture and one cooked file per path. A cooked file stores the cooker
version, the settings' hash and the source's size / time / content hash
(time first, content hash when only the time differs).
**Alternatives:** cooking only when packaging (the shipping formats would never
run during development: compression problems found late); Unity-style import
of every asset with a database / .meta files (slow first open, a database to
keep consistent); caller-chosen formats (the same file could need several
cooked variants, and a release cook couldn't know which).
**Why:** development and release run the same bytes; no import step; a
changed image or setting re-cooks itself. KTX2 because tools can read it; our
reader/writer is ~200 lines. bc7enc/rgbcx because they're small, CPU-only and
permissively licensed. **Cost:** the first run after a change loads source
images (cooked ones from the next run); images used in two roles need a
`.texture` decision; normal-map shaders must rebuild Z (`veUnpackNormal`);
cooked files are compressed on disk only in a packaged `.vepak` (D33).
Audio (phase 3) follows the same scheme: WAV / FLAC -> Ogg Vorbis, the stamp in
the Vorbis comment, settings in `<sound>.audio`. Vorbis rather than Opus:
miniaudio plays it with no extra library, encoding is libvorbis (BSD), and
Opus's 48 kHz-only output would resample everything.

### D33. Releases read from a zstd archive through a VFS overlay; cookers are a registry (2026-11)
**Decision:** every engine file read goes through `ve::vfs` (`core/FileSystem`):
a real file first, then the mounted `.vepak` archives (later ones win), which
overlay the exe folder, so code keeps using ordinary paths (`<exe>/assets/...`,
`<exe>/cooked/...`, `<exe>/shaders/...`). The Engine mounts `<exe>/*.vepak` at
start. `.vepak`: entries zstd-compressed one by one (stored raw when that
doesn't save 3%), the index at the end. `vecook --package` builds a release
from the cooker registry (`assets/Cookers`): cookable sources ship only as
their cooked copies; settings files, hidden files, `.blend`, `.vepackignore`
matches stay out. `AssetManager::exists` / `loadPixels` / `loadAudio` accept
an asset whose source is gone when its cooked copy is there.
**Alternatives:** zip / PhysFS (more code, Deflate is slower to decode and
compresses worse than zstd); one compressed blob (no random access);
rewriting asset paths to archive names at the call sites (every loader
changes, and loose files and archives would behave differently); a
per-kind switch in vecook (every new kind touches the tool).
**Why:** loose files during development and an archive in a release take the
same code path; a patch can be a second archive or a loose file next to the
exe; a new asset kind is one `registerCooker()`. **Cost:** third-party code
that opens files itself must be given a bridge (done: cgltf, miniaudio,
vorbisfile, stb, ImGui fonts); archive reads hold one lock; entries are read
whole (no streaming from inside an archive: miniaudio streams decode from
memory).

### D34. Doc comments on every public declaration; Doxygen for the reference (2026-11)
**Decision:** headers document every public declaration with `///` / `///<`
comments (the first sentence is the summary; units, ranges, special values,
`@param` where a name isn't enough). `tools/check_docs.py` runs Doxygen in
"warn if undocumented" mode; `--changed` fails for the headers a branch
touches (CI: `.github/workflows/docs.yml`). `cmake --build build --target
docs` builds an HTML reference (Doxygen + doxygen-awesome-css) from the
headers and the `docs/*.md` guides.
**Alternatives:** plain `//` comments (IntelliSense shows some, but nothing
can check them and tools don't attach trailing ones); clang-doc (young,
little styling); hosted generators (hdoc: a service); Sphinx + Breathe (a
Python stack on top of Doxygen anyway).
**Why:** `///` is what Visual Studio, VS Code (cpptools) and clangd show on
hover, and Doxygen is a single widely packaged binary; the check keeps
documentation from rotting as the code changes. **Cost:** a Doxygen install
for the check and the reference (the build itself doesn't need it); comment
discipline on every change.

### D35. Models cook to .vemodel; LODs and impostors are cooked offline by vecook on a headless renderer (2026-11)
**Decision:** glTF files cook like images and sounds: `ModelData` (the parsed
model, CPU only) written as `<asset path>.vemodel`, used when current. A
`<model>.model` file next to the model asks cooking for generated LODs, an
impostor and material remaps. Impostors are rendered, so those cooks run on
the main thread with an `Engine`: `vecook` starts a headless one (after the
CPU cooks, only if needed), and a game run cooks a stale model on its first
load. Impostor atlases are stored BC7 with all mips. The cooked file holds
material file *references* (remaps resolved), so material edits stay live.
**Alternatives:** (B) bake on the first game run and keep it in a derived-data
cache (the game would ship without them or the first player would pay for
them; nothing for CI to check); (C) a separate offscreen-rendering cooker
without the engine (a second renderer to maintain, materials and custom
shaders would render differently); settings in the scene's `FoliageType` only
(cooking can't see scenes, and one model is used by many scenes).
**Why:** hand-made models are the common case, so their derived data should
be made once, before shipping, with the same renderer that draws them.
**Cost:** vecook needs a Vulkan device and a display for those models
(`xvfb-run` on servers); a material change recooks the models whose impostors
use it; code-built meshes still bake at load.

### D36. Splines are a component; what follows them is separate; sub-biomes are overlays (2026-11)
**Decision:** `Spline` (scene) only holds points and builds an immutable,
shareable world-space `SplinePath` (sampled polyline + segment grid). Things
built on it are separate: `SplineInstancer` (props and cables),
`TerrainSpline` (roads: applied by the Terrain after its generator and
edits), `FoliageExclusion::spline` (vegetation corridors), `TerrainMask`
(sub-biomes). Road and mask edits are area-limited terrain changes, like brush
strokes. Sub-biomes are named overlays defined on the Terrain that scale
foliage / grass inside whatever biome is there; they never take a biome's
place.
**Alternatives:** one "road tool" object doing everything (fences and
powerlines would each need their own copy of the curve logic); roads as brush
edits baked into the heightfield (no re-editing the curve later); sub-biomes
as ordinary biomes (a powerline corridor would replace savanna's ground and
plant list, and every foliage rule would have to know about it); masks
painted into a texture (fixed resolution and size; areas follow their
splines and stay editable).
**Why:** one curve type for every path-like thing; the terrain stays
procedural and re-editable; a sub-biome is defined once and affects every
layer without touching each FoliageType. **Cost:** closest-point queries per
terrain sample / foliage candidate near roads and masks (a grid keeps them
cheap); navmeshes are not rebuilt automatically after road edits.

### D37. Engine packages: static libraries + headers, installed with CMake (2026-11)
**Decision:** `cmake --install <build> --component VulkanEngine --prefix <dir>`
installs a relocatable package: public headers (not `*Internal.hpp`), the
third-party headers they use (glm, nlohmann/json, VMA, Dear ImGui; SDL2 when
built from source), every static library the engine links, `vecook`, the
compiled shaders and the GLSL includes, and a `find_package(VulkanEngine)`
config with `ve_setup_game()`. Games keep building from source when no
package is found (D12 still works). Headers stay next to their sources; the
install step picks them.
**Alternatives:** DLLs (export macros on the whole API, one compiler and C
runtime across the boundary, STL / templates across DLL lines: fragile for a
C++ engine); moving headers to an `include/` folder first (clearer, but a
large move that isn't needed to package); CPack zips (can come later on top
of the same install rules).
**Why:** games stop compiling the engine and can pin a binary engine
version; static linking keeps a shipped game a single executable. **Cost:** a
package per compiler (MSVC vs MinGW) and build type (Debug libraries carry a
`d` suffix, so both fit in one folder).

### D38. Networking: the engine gives mechanisms, never gameplay rules (2026-11)
**Decision:** the engine's multiplayer support stops at mechanisms any game
needs whatever its rules: identity (stable player ids, player objects,
per-player save files), requests with answers (`reject`, `From`, a request
budget), generic replication (transforms with bodies that follow, Animator
playback, any `Saveable`'s state as JSON patches), interest management by
distance, per-client delta-encoded snapshots, lag-compensation history, a
bad-network simulator and a server mode. What a request means, who may do
it, reach distances, what a player's character holds and inventories are
the game's. `ve::Inventory` left the engine for the same reason (it lives on
as Savanna's `ItemStacks`).
**Alternatives:** engine-side gameplay replication (inventories per player,
pickups, doors, combat) as ready-made systems; a full ECS-style replication
graph with per-field serializers.
**Why:** a different game mode (a shooter, a builder, a race) shouldn't need
engine changes; every gameplay-shaped API in the engine ends up encoding one
game's rules. Replicating `Saveable` state reuses what save games already
cover (late joiners already get the same data through the save capture), so
engine systems (Foliage, Terrain) and game objects replicate with no extra
code. **Cost:** JSON patches are bigger than hand-written deltas (fine for
world changes, not for per-frame state: that's what NetReplicated is for);
interest management hides movement and state but not existence (objects are
spawned on every machine); the server mode still needs a Vulkan device.

### D39. World sectors: 256 m, an 8 km world (2026-11)
**Decision:** the world cooking and streaming design (docs/08-world-streaming.md)
uses 256 m square sectors as the unit of cooking, files and streaming, for an
8 x 8 km world: 32 x 32 = 1024 sectors. Existing units stay as they are inside
a sector (2 x 2 terrain tiles of 128 m, 4 x 4 foliage cells, 8 x 8 nav tiles,
16 x 16 grass tiles, 4 x 4 static-batch regions).
**Alternatives:** 128 m (the terrain tile: finer streaming, ~4x the files);
64 m (Ubisoft-style small sectors, ~16k files for 64 km²: good for many people
editing at once, overhead for a small team).
**Why:** a few hundred KB of cooked data per sector, ~50 sectors loaded around
a player for a 1 km gameplay radius, a village in one or two sectors, and a
file count in the low thousands. Changing it later means re-cooking, not
re-authoring: sources aren't stored per sector.

### D40. Terrain heights: 0-1000 m, from an imported heightmap and/or procedural fields (2026-11)
**Decision:** cooked heights are 16-bit over 0-1000 m (1.5 cm steps). The
terrain's base comes from an imported heightmap (`Terrain::heightmap`: 16-bit
PNG or raw `.r16` from a terrain tool, `heightRange` mapping it to metres)
when one is set, else from the procedural fields; `proceduralOnHeightmap`
mixes procedural detail over an import. Stamps, roads, masks, border
mountains and brush edits apply over either.
**Alternatives:** fully procedural (not manageable for a hand-shaped 8 km
world); heightmap only (loses quick procedural blocking and detail).
**Why:** large landforms are best shaped in a terrain tool, local features
(camps, roads, vistas) best with the engine's stamps and brushes; cooking
makes both equally cheap at runtime, and the heightmap is simply one more
source with a stamp.

### D41. Environmental maps: slope, shade, flow, distance to water, moisture (2026-11)
**Decision:** the first environmental maps (world cooking phase 3) are slope,
shade (sky hidden by the terrain around), flow (upstream area), distance to
water (lakes below the water level + rivers from flow) and moisture (rain +
nearness to water + flow). A global pass every 16 m over the whole terrain
(pits filled by priority flood, accumulation, exact distance transform), a
sector pass every 4 m (slope, horizon shade, the global maps refined), both
from the generator so they don't depend on cooked samples. Foliage and grass
read them through data rules (`environment`: "moisture:0.75..1"); nothing in
the engine knows what a plant wants. Temperature, sun hours and curvature later.
**Alternatives:** only local maps (cheap, but water and moisture need the
whole world upstream); per-game map code (the engine would then grow game
rules).
**Why:** they're what makes a big world read as natural (gallery forest along
rivers, sparse growth on dry ridges) and they're too expensive to compute
while streaming; cooking makes them free at runtime. Sector stamps hash the
global maps around each sector, so a far edit that doesn't change the water
there leaves it current.

### D42. Hardware ray tracing: ray queries alongside the rasteriser (2026-12)
**Decision:** ray tracing is an optional layer on the forward rasteriser, not
a separate renderer. Ray queries (`VK_KHR_ray_query`) from the existing
fragment shaders, no ray tracing pipelines / shader binding tables. One BLAS
per mesh, a TLAS per frame in flight rebuilt every frame (instance groups
expanded on the GPU with their own LOD), materials described for rays by
`RayTracedSurface`. Used for sun shadows (replacing the cascades for
everything rays can see), SSGI and SSR (rays instead of depth-buffer
marching, same accumulation and apply), point and spot light shadows
(rays to the light's source disc instead of cube maps) and water
reflections.
**Alternatives:** full path tracing (far too slow for this content and
the GPUs it targets); ray tracing pipelines (SBT management for little gain
when every hit is shaded from the same material layout); refitting the TLAS
(instances change LOD and visibility every frame anyway, and the build is
0.1-0.2 ms).
**Why:** each effect replaces a known weakness (cascade resolution and
range, missing off-screen GI / reflections) without touching how games write
materials or scenes, and the rasterised path stays the reference on every
other GPU. Ray Reconstruction would need DLSS (not on main); the denoiser is
the existing temporal accumulation and the apply passes' 4x4 filter.


### D44. Authored LODs of placed models ride on static batching (2026-12)
**Decision:** a placed model's levels of detail are a `MeshLodChain` on its
static `MeshRenderer` (`lods`), which the `StaticBatcher` hands to the
instance group it already makes for that mesh. Models fill it from sibling
nodes named `<name>_LOD1..` (and take `<name>_COL` as the collision mesh),
resolved once when the model is built (`Model::nodeRoles`); those nodes
aren't spawned. Renderers that aren't batched draw level 0.
**Alternatives:** a new LOD component choosing a mesh per object per frame
on the CPU (work per object per frame, popping without a crossfade path);
placing buildings as one-instance foliage layers (they stop being objects:
no prefabs, colliders per node, editor picking or save state); generated
levels only (`autoLods` simplifies well, but can't decide that a far shack
is a closed box with dark panels for windows).
**Why:** instance groups already select, crossfade and ray trace LODs on
the GPU, and static renderers already live in them, so authored levels cost
a pointer per renderer and one more field in the batch key. The node names
are the ones foliage models use, so one Blender convention covers both.

### D43. Rivers and lakes: part of the terrain snapshot, drawn by effects (2026-12)
**Decision:** rivers (`River`, an open Spline) and lakes (`Lake`, a closed
Spline at its object's height) are terrain overlays like roads: copied into
every `TerrainData`, carving after brush edits and before roads, painting
biomes, and answering `water(x, z)` (surface, depth, flow, shore distance) for
everyone (vegetation, maps, gameplay). A river's surface is computed from the
smoothed ground along it and never rises downstream; locks, joins and lakes
pin it. Per-point values (depth, bank falloff, edge noise, speed, lock) are
named channels on `Spline`. The engine builds the water geometry (flow in
the vertices), its chunks and LODs; the shaders and the interaction
simulation (cascaded windows around the camera, sizes and resolution as
runtime settings) live in effects. Design: docs/11-rivers.md.
**Alternatives:** a separate water system with its own copy of the shapes
(two descriptions to keep in step, and terrain workers would need to lock
it); flow textures painted per river (flow from the spline tangent needs
none); one simulation window (cascades give the detail where it's seen for
less memory).
**Why:** one immutable description means carving, painting, cooking and
queries can never disagree, and sector stamps cover water for free. Keeping
the look in effects follows the layering rule, and the engine/game split
for interaction follows D38: mechanisms in the engine, rules in the game.

### D45. Game code in the editor is a C++ DLL; shipped games stay static (2026-12)
**Decision:** a game can be a project folder (assets, `code/`, no build files).
The standalone editor compiles `code/` into a DLL against `ve.dll` (the same
engine objects as the static library, exports picked by a filter, no macros),
and replaces it while running: objects are written out, made again by the new
code, and the old DLL is never unloaded. Hooks run behind a guard that switches
a crashing object off; Play runs in its own process. Packaging links the same
code and the static engine into one program. This narrows D37: DLLs are for the
editor only, on one computer, with one compiler.
**Alternatives:** Lua, C# or WebAssembly (bindings for about 5,600 functions, a
second debugger, existing code rewritten); only a separate process (no live
types in the inspector); in-process guards alone (heap corruption, `abort()` and
endless loops still end the editor).
**Why:** measured: under a second from saving to running, all existing C++ kept,
one debugger for engine and game, and a packaged game as fast as one linked
directly. Design and numbers: docs/29-game-projects.md.

### D46. The world builder is C++ beside the engine, and its bakes stay out of git for now (2026-12)
**Decision:** worlds are made by `ve_worldgen` and the `veworld` command from a
painted layout and a recipe, one 8 x 8 km map, in C++ from the start. Layout and
recipe are committed; baked files are ignored and made again in seconds, except
`network.prefab` and `manifest.json` (small text, and they hold the ids hand edits
in scenes hang on). Erosion
always runs on the 8 m grid, so previews show the valleys of the full bake.
**Alternatives:** a Python prototype (erosion is where it is slowest); a
heightmap from Gaea (still possible: it would replace landforms and erosion);
Git LFS for bakes (open until there is a bake worth keeping).
**Why:** a full bake in about 5 s makes repainting and trying again cheap, and
the ground is believable enough to go on. Design: docs/28-world-builder.md.

### D47. The world builder makes land and biomes; rivers and roads are drawn in the editor (2026-12)
**Decision:** a world's terrain features and biome regions are described in
`layout/land.json`. Rivers, roads, sites and everything after them are made in
the editor. The generator for them stays as an option (`"network": true`), off by
default, to get a first draft that is then unpacked into the scene.
**Alternatives:** generating them on every bake (hand edits and bakes then work on
the same objects); removing the generator (a whole road network is still
quicker to correct than to draw).
**Why:** the editor already draws rivers and roads well, and a road is a matter
of taste. What nobody can do by hand is 8 km of believable ground.

### D48. The world builder is drawn in a window of the editor (2026-12)
**Decision:** terrain features and biome regions are drawn in an editor window,
`ve_worldbuilder`, a library beside the engine. It edits `land.json`, with its own undo.
(Its panel is `veditor/qt/WorldPanel.cpp` since D49.)
**Alternatives:** an app of its own (the first plan: a bake is heavy and its data
isn't a scene's); features as objects in the scene (every scene of a world would
hold a copy of the land, and an undo would mean a bake).
**Why:** where a valley should go depends on the roads and places in the scene,
and those are drawn in the editor. A full bake turned out to take seconds on a
worker, not minutes of GPU, so it doesn't get in the editor's way.

### D49. The editor's window is a Qt 6 program that hosts the engine (2026-12)
**Decision:** the standalone editor becomes a native desktop program, `veditor`:
Qt 6 widgets, with the Qt Advanced Docking System for panels. It owns the window and
the main loop. The engine draws into one native child window through
`ve::WindowHost` and runs a frame at a time (`Engine::step()`). Panels, menus, the
toolbar and inspector parts are registered in one place (`Shell`), the built-in ones
too. ImGui stays for in-game UI, the F1 overlay and what is drawn over the view.
The panels moved over in stages; `veditor`, the ImGui editor before it, was removed when
they all had, and the desktop program took over its name (2026-12).
**Alternatives:** ImGui with docking (looks and feels like a tool overlay); wrapping
SDL's window in Qt (two message pumps, keyboard focus gets lost between them); a
web view (a second language and process between the UI and the scene).
**Why:** docking, several windows, native dialogs and text editing come with the
toolkit, and games carry none of it: neither the engine nor a project links Qt.
Qt and the docking library are LGPL, used as DLLs.

### D50. The editor is a library outside the engine (2026-12)
**Decision:** `ve::Editor` moved from `engine/src/ve/editor` to `editor/` (`ve_editor`).
Programs for making games link it and call `ve::Editor::install(engine)`. The engine's
frame loop calls a small interface, `ve::EditorHook`; `EngineConfig::enableEditor` is gone.
`tools/check_layering.py` fails if the engine, the effects or the player include it.
**Alternatives:** leaving it in the engine, switched off (every game ships it, and
engine code can come to depend on it); a build option that leaves it out (two kinds of
engine to build and test).
**Why:** a finished game has no use for an editor, and the desktop editor grows without
touching the engine. Include paths (`ve/editor/...`) stayed the same.
**Later (2026-12):** its ImGui panels (F2 in a program that installs it) are removed: with the
desktop editor they were a second copy of every panel to keep up. `ve_editor` draws only what
lies over the view. A game with its own `main()` makes its scenes in `veditor` too.

### D51. The demo game is a project, and tests are about the engine (2026-12)
**Decision:** Savanna has no executable any more. `sandbox/` is a game project
(`game.veproject`, assets, shaders, `src/` as a game module) that the editor opens, builds,
plays and packages like anyone's game. Its scripted run (`SAVANNA_AUTOTEST` and its suites,
`SAVANNA_EDITORTEST`, `SAVANNA_STREAMTEST`, `tools/nettest.sh`) is gone. The checks in it that
were about the engine became testbed tests; the ones about how Savanna plays, and testbed tests
of its models, are dropped.
**Alternatives:** keeping the executable for tests (two ways to build one game, and the tests
mostly checked the game); keeping the suites beside the project (the same upkeep).
**Why:** a check on a game's behaviour says little about the engine and fails when the game
changes. A testbed test runs in seconds and points at the feature. The demo game is now the
editor's largest real project, so opening, building and playing it tests the editor.
**Cost:** projects with code build only with Visual Studio, so the demo game doesn't run on
Linux until the editor can build code there.
**Later (2027-01):** no test reads `sandbox/` at all, so the demo game can move to a repository of
its own. The editor's checks open a generated project instead.

### D52. Biomes and plants are files, and the terrain grows them (2026-12)
**Decision:** a Terrain lists `.biome` and `.subbiome` files; those list `.foliage` and `.grass`
files with densities. The terrain grows them itself (`TerrainPlants`). Biomes written out in a
scene, and `Foliage`, `FoliageType`, `GrassLayer` and `BiomeVegetation` as scene objects, are
gone. `tools/convert_biomes.py` makes files of the old ones.
**Alternatives:** files beside the old forms, as before (two ways to say where a plant grows, and
the one in the scene can't be shared); reading old scenes silently (their biomes could then never
be edited, since there is no file to edit).
**Why:** a biome made once can be used in every scene, and a change to it reaches them all. What a
scene keeps is about its places: clearings, plants set by hand, where a sub-biome lies.
**Cost:** a change to a shared file changes scenes that aren't open. Old scenes have to be
converted; until then they load without biomes and plants, and say so.

### D53. Frame generation through NGX, presented by the engine (2026-12)
**Decision:** DLSS Frame Generation runs through NGX like the rest of DLSS. The engine draws into its
own images and a thread with a second queue presents rendered and generated frames, evenly spaced
(`FramePresenter`). Reflex uses the Vulkan extension (`VK_NV_low_latency2`) directly.
**Alternatives:** NVIDIA Streamline, which paces and presents by itself but wraps the whole Vulkan
loader and swapchain and brings its own libraries; generating frames on the main thread (the game
would wait for each one to be shown).
**Why:** one SDK, already in the build, and the same code path headless, so a test can read the
generated frame. On GPUs without it nothing changes: frames go straight to the swapchain as before.
**Cost:** the pacing is ours: a sleep and a short spin per shown frame on the presenting thread. AMD's
frame generation isn't covered.

### D54. Play is in the editor's view, standalone is a choice (2026-12)
**Decision:** Play (F2) runs the game in the editor's view. Play standalone (Shift+F2) runs it in
`veplayer`, as Play did before. Changes the default of D45.
**Alternatives:** the separate process by default (a second window, the scene loaded again, twice the
GPU memory, no looking at the running game's objects); one Play command with a switch for where.
**Why:** it is what one does most, so it should be the quickest, and two commands show what will
happen without remembering a switch.
**Cost:** a crash the guards can't catch (heap corruption, `abort()`, an endless loop) now takes the
editor with it unless one plays standalone; the recovery file has the unsaved work, at most a minute old.

### D55. Moods, ambience and a game's data are assets of registered types (2027-01)
**Decision:** a plain struct registered with `TypeBuilder::asset` is a kind of file: reflection gives the editor its New
menu entry, its tile and its form, and `assetData<T>` reads it. Music moods and ambient layers are the
first two; a scene has one `MusicPlayer` and one `AmbiencePlayer` that list files.
**Alternatives:** moods as objects (as before: every scene had its own copies, and "change the music" meant finding
an object by name); an asset base class with virtual load and save; a JSON schema beside the code.
**Why:** scenes share the sounds, a game changes the mood through one component, and a game's items or
weapons need no editor code.
**Cost:** the system behind `audio().music()` had to give its name to the component; old scenes need a script.

### D56. A sub-biome is a list of overrides, not a second kind of biome (2027-01)
Extends D36. **Decision:** a `.subbiome` says what is different (plants one by one or all of them, the ground,
both optional) over whatever biome it lies in, or over its `parent` only. It is laid by areas and water, or by the
placement rules biomes have. Ground look and placement are the same structs as a biome's.
**Alternatives:** make every such place a biome (an oasis then repeats its desert, and a clearing needs one for each
biome it is in); biomes that inherit from a parent (the overlay blends at run time anyway, and weights would
no longer say "desert" in the oasis, which ambience and plants go by); more fixed factors like grass height.
**Why:** most such places keep nearly everything of the biome, and a change to the biome should reach them.
**Cost:** one more thing that decides what grows at a point, so the editor shows the result on the ground. Each sub-biome
with its own ground is another splat layer: a vertex still blends three.

### D57. Levels of detail and impostors belong to the model (2027-01)
**Decision:** a model's `.model` file says which levels are generated, whether it has an impostor and at what size on the
screen each takes over. Plants, grass and things along splines have no such fields.
**Alternatives:** both places, the plant's winning (as before: nobody could tell which counted); only the plant's (then
cooking can't know about the impostor, and a model used twice is described twice).
**Why:** how soon a mesh can be swapped for a coarser one depends on the mesh, and sizes on the screen already account
for plants of different scale.
**Cost:** one model can't change levels differently in two layers; that takes a copy of it, or `RendererSettings::lodBias`
for all.
### D58. Effects are edited in a program of their own (2027-01)
Extends D49. **Decision:** `vfxeditor` edits effect files on a stage that it makes in code. It has no scene editor
(`ve_editor`) in it, so no scene is open that could be saved or changed by mistake. The editor starts it, once for each
project, and only places effects.
**Alternatives:** panels in the editor (as before: they crowd it, and an effect is judged in whatever light the open scene
has); a second scene in the editor's process (plants, shadows, decals, physics and the shaders' globals belong to the one
scene that is drawn).
**Why:** an effect is work of its own, like a model. Separate processes need nothing new from the engine: files that
change on disk are read again anyway.
**Cost:** a second process with its own memory on the graphics card. It can't build a project's code, so that is done in
the editor first.

### D59. The editor for AI agents: a small MCP server beside it, general tools (2026-12)
**Decision:** `vemcp`, an MCP server on standard input and output, is started by the agent's program and passes
calls over a local pipe to the project's open editor, or starts one (also without a window). 28 general tools: they
look up what there is in the lists the editor itself uses (commands, panels, the type registry) instead of naming each
feature. Off until the user turns it on (`veditor --mcp on`). A check fails when something in the editor isn't
reachable. [33-ai-agents.md](33-ai-agents.md).
**Alternatives:** an HTTP server in the editor (a port that web pages and other users can try, so Origin checks
and a token become the only wall; gone whenever the editor is, and the client has to be told the port); the editor
itself as the server on standard input (each agent a new editor, never the one the user has open); a tool for each
command and component (hundreds, too much for an agent to read at every start, and each new feature forgotten until
somebody writes its tool); only simulated clicks (slow, breaks with every layout change); an MCP library (the part
needed is some 300 lines, and JSON is there already).
**Why:** a pipe only this user can open leaves the network and browsers out by construction, and the token keeps
out programs that can't read the project. The server outlives the editor, so an agent can restart it. Generic tools are the only
way "future functionality too" holds without somebody remembering.
**Cost:** an agent has to look things up before it acts. Work without a tool of its own goes through panels, control by control.
Handlers share the editor's thread, so a slow one holds a frame. Video is Motion JPEG: large files, but no encoder to
ship. Whoever is let in can run code, by the nature of a game editor.
