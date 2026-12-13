# Changelog

What changed in each tagged version of vulkan-engine, for people building a
game on it. The rules for what may change between versions are in
[docs/09-api-stability.md](docs/09-api-stability.md).

Every breaking change to a stable API gets an entry under **Breaking**, with
what to change in game code. Games should pin a version (a tag) and update on
purpose: see "Pin an engine version" in [templates/game/README.md](templates/game/README.md).

## [Unreleased]

### Breaking
- **Mesh pipelines have a third colour target, SceneAlbedo** (RGBA8 sRGB:
  base colour, metallic). Custom opaque shaders should write
  `layout(location = 2) out vec4 outAlbedo = veGBufferAlbedo(albedo, metallic)`
  (DLSS Ray Reconstruction reads it; without it those pixels are smeared
  there), and custom passes that draw scene materials must bind
  `Renderer::sceneAlbedo()` as a third colour attachment.
- **`RendererSettings::dlssQuality` is now `upscaleQuality`** (it applies to
  DLSS, FSR and XeSS), and `DlssQuality` is an alias of the new
  `UpscaleQuality`, whose `Dlaa` is now `Native`. `Dlss::defaultScale` moved
  to `VendorUpscaler::defaultScale`, and `Dlss::Inputs` / `ImageRef` are
  aliases of `UpscaleInputs` / `UpscaleImage`. `VE_DLSS_QUALITY` still works;
  `VE_UPSCALE_QUALITY` is the new name.
- **Custom shadow vertex shaders used with cutout materials** must also write
  `layout(location = 2) flat out uint` = `veShadowLayerSeed(model)` (see
  `shadow.vert`): the cutout shadow fragments read it for translucent leaves.
- **`Renderer::renderExtent()` is now the scene's render size**, which is
  smaller than the window while upscaling. Code that wants the window / photo
  size (UI layout, photo resolutions) calls the new `Renderer::outputExtent()`.
  The two are the same unless `RendererSettings::upscaler` is set.
- **Network protocol changed** (player ids in the hello, snapshots, replies):
  hosts and clients must run the same engine version. `Transport::Stats`
  byte counts are now real totals per connection (ENet's reset every second).
- **`ve::Inventory` is gone from the engine.** Inventories are game rules
  (slots, stacking, what an item is), and the engine shouldn't decide them.
  The same class lives on in the sandbox as `savanna::ItemStacks`
  (`sandbox/src/ItemStacks.*`). Migration: copy those two files into your
  game (or write your own), and drop `#include <ve/gameplay/Inventory.hpp>`.
- **Material extra slots end at params 10 / textures 14.** The standard
  layout now uses params[11] and textures[15] for translucency, so a material
  file's `"params"` / `"textures"` entries for those slots are ignored (with
  a warning) and `MaterialAsset::apply` no longer clears them. Migration: move
  a custom shader's inputs from slot 11 / 15 to a free one (4-10 / 5-14).
- **`AssetManager::loadTexture(path)` takes only the path.** How an image
  loads (colour / data / normal map, mips, compression, sampler) is now decided
  by the image: a settings file next to it (`rock.png.texture`) or its name
  (`*_normal` -> normal map, `*_rough` / `*_ao` / `*_orm` / `*_mask`... -> data,
  else colour). Migration: drop the extra arguments; images you loaded with
  `srgb = false` whose names don't say so need a `.texture` file
  (`{"type": "Data"}`, or `"Normal"`). Material files' extra textures lose
  their `"srgb"` field for the same reason.
- **Normal maps: use `veUnpackNormal(texel)`** in custom shaders instead of
  `texel.xyz * 2 - 1`. Cooked normal maps are BC5 (X and Y only); the helper
  rebuilds Z and gives the same result for uncooked maps.

### Changed
- **Roads that follow the ground read it after water carving**, so a road
  across a river dips into the riverbed (a ford). Scenes without rivers or
  lakes are unchanged.
- **Road surfaces blend into the terrain.** `TerrainSpline::edgeFade` (1 m)
  fades the surface mesh's vertex alpha to 0 beyond the road's edge (and the
  ruts' outer edges); with a `Transparent` material and `vertexColorWeight` 1
  it fades out instead of ending in a hard line. Road surfaces are now one
  `MeshRenderer` (not an instance group), so transparent materials work. The
  Savanna's dirt road and two-track use the "Camp" soil (new
  `textures/ground/*_albedo_rgb.png`: the ground colours without the blend
  height in alpha) instead of the sand texture.
- GCC / Clang now warn about a local hiding another local (`-Wshadow=local`,
  `-Wshadow-uncaptured-local`), as MSVC's /W4 does (C4456): first-party code
  built with `ve_set_warnings` (games too) may see new warnings.
- Cooked terrain sector files are now zstd-compressed (format version 2:
  existing ones recook once). Savanna: 35 MB -> 9.4 MB.
- Fixed: textured ground of odd-numbered biomes (Savanna's Swamp, Jungle,
  Rocky) disappeared in terrain LOD nodes that blend fewer than three layers,
  showing as flat-coloured squares from afar: the vertex shader decoded the
  node's packed layer indices with `+ 0.5`, which above 2^23 rounds to even
  and turned layer 3 into 4. Nodes covering more than three textured layers
  now also give the ones they can't blend their texture's average colour
  (`TerrainMaterial::farColor`) instead of the plain biome colour.
- Fixed: after a brush edit, single untouched sample tiles of a cooked
  sector the edit touched were carried over while the new snapshot could
  read that sector from its file, mixing generated and cooked samples in one
  sector (millimetres to centimetres apart); foliage cooked from them kept
  current-looking stamps. Whole sectors carry over now, and cooked foliage
  is format version 2 (cooked cells from before recook once). Cooked
  foliage instances also take their height from the ground when they load
  (the placement decisions are cooked; the ground may be read live in one
  snapshot and from its cooked sector in another, which differ by the
  samples' rounding).
- Fixed: a brush edit under a road that follows the ground changes the road's
  height profile along its whole length, but only the brushed area was
  refreshed (sample tiles, LOD, colliders, vegetation, environment maps):
  the refresh now covers those roads (`TerrainData::editReach`). Incremental
  environment maps are no longer written to the cooked file.
- Fixed: terrain LOD could stop refining for good in wide views (many nodes
  wanted at once): a node built before its siblings wasn't counted as in use,
  so the mesh budget evicted it and the four were never ready together; a
  loading screen waiting on the terrain there would never finish.
- **Static batches are drawn nearest first, among the other opaque draws.**
  `StaticBatcher` splits its groups by 64 m region and keeps their bounds
  (`InstanceGroup::setBounds`); views that can't see a group skip it on the
  CPU, and `Renderer::drawOpaque` merges instance batches with per-item draws
  by distance band. 3,000-piece stress test: static batching used to make the
  GPU frame 1.7x slower than drawing each piece (overdraw); now the same.
- **Parallel scene gather and shadow recording.** Draw items are built and
  culled on the job pool in chunks; shadow views are recorded in parallel
  into secondary command buffers (`RendererSettings::parallelRecording`,
  `VE_PARALLEL_RECORDING=0`). `Renderer::beginSecondary`, `drawItem`,
  `DrawState`, `Shader::readyPipeline` for passes that want to do the same.
  The F1 / `VE_BENCH` CPU table now lists each pass's recording time.
- **Clouds and fog accumulate over frames.** `AtmospherePass::temporalClouds`
  (14 steps per frame instead of 40) and `VolumetricFogPass::temporal` (12
  instead of 24, per-frame jitter, a sharper bilinear upsample instead of the
  4x4 blur) average their noise with a `TemporalAccumulator`, which now also
  reprojects sky pixels / distant things by view direction
  (`TemporalAccumulator::reprojection`) and drops its history after a camera
  jump (`cutDistance`). Savanna at sunset: sky pass -26%, fog pass -38% GPU
  time, the same picture. Turn them off to get the old look (sandbox:
  `SAVANNA_TEMPORAL=0`).
- **World edits rebuild after the drag, not during it.** Dragging a stamp,
  mask, road, exclusion or a field in the editor no longer rebuilds terrain,
  foliage and grass every few frames: they rebuild once it's released (plus
  `Engine::editSettleSeconds`, 0.35 s). New `Engine::setInteractiveEdit()` /
  `worldEditsHeld()`. Moving a `TerrainStamp` now rebuilds only the land
  around it (it used to rebuild the whole terrain and all foliage), and
  terrain collider tiles are re-sampled on the job pool instead of the main
  thread (a 100-250 ms hitch per edit before).
- **Mesh pipelines compile in the background.** A shader's pipelines are
  built on the job pool from when it's created (`RendererSettings::
  asyncPipelines`, env `VE_ASYNC_PIPELINES=0` to turn off): no frame hitch on
  a shader's first draw, but `Shader::pipeline()` can return null and objects
  using it are skipped until it's ready. Custom passes binding
  `shader->pipeline(kind)` themselves must skip a null pipeline. Loading
  screens wait for pending compiles ("Compiling shaders").
- **Start-up and loading stay responsive.** The window appears with the first
  frame instead of sitting black while the engine starts. The loading screen
  (or the editor's progress panel) is drawn before any load step runs. Objects
  spawned while loading start within a ~50 ms budget per frame
  (`Scene::startPending(budgetMs)`), Foliage builds one layer's meshes per
  frame, and the clouds' noise is cached in `cooked/generated/`. Savanna
  (Debug, software GPU): the longest loading frame went from 4 s to under 1 s.
  Loading itself can take a little longer: the navmesh is now built with the
  vegetation already placed, rather than rebuilt after loading.

### Added
- **Impostor cache and sharper impostors.** Impostors default to 256 px per
  view (`ImpostorSettings::frameResolution`, `ModelSettings::impostorResolution`;
  was 128), sharp enough to stand in for the first simplified LOD. To keep
  that affordable, `buildLodChain` now loads impostors of code-built meshes
  from `cooked/generated/impostors/` (BC7, a quarter of the memory) and, on
  a miss, bakes, then compresses and writes the file in the background,
  swapping the compressed atlases in when done (the first run uses more
  memory and CPU until then). `vecook --world <scene>` fills the cache ahead
  of time; packages ship it. New `bakeImpostorCached()`,
  `impostorCachePath()`, `impostorCacheHits()`, `LodChainDesc::cacheImpostor`
  (on by default), `Impostor::replaceAtlases()`,
  `AssetManager::queueCookLater()` (with `queueCook()`, `CookWork` and
  `CookJobResult` now public, and `CookJobResult::then`), and
  `writeImpostorData()` / `readImpostorData()`. The savanna trees go from
  the full mesh straight to the impostor.
- **`FoliageType::meshLevels`** (1..3, default 3): with an impostor, how many
  mesh levels come before it; 1 = LOD0, then the impostor from
  `lodThresholds.x`. The savanna's glTF acacias (12k / 3.8k / 1.1k
  triangles) use 1: about 26 % less GPU time over the savanna from the camp
  (software renderer), looking the same; so do its bushes (2.4–4.4k
  triangles at LOD0: about 11 % less again; 2 was slower than 3).
- **Impostors are drawn as tight strips** instead of the whole square around
  the bounding sphere, which was mostly empty (4–9 % of it is tree from the
  ground). Baking records where each frame can be opaque (per mip); the
  vertex shaders draw 8 rows, each as wide as what the blended frames can
  show there, projected from the camera. Same picture and shadows, 56–81 %
  fewer impostor fragments on the savanna trees. New
  `Impostor::outlineFromPixels()` / `outline()`, an optional outline
  argument to `Impostor::fromAtlases()` (without one: the full card, as
  before), and `ModelImpostorData::outline`. Models are recooked
  (cooker version 4).
- **Wireframe overlay** (`RendererSettings::wireframe`; F1 overlay > Opaque,
  editor View > Wireframe, env `VE_WIREFRAME=1`): every opaque mesh's
  triangle edges drawn over the textured scene, coloured by what drew them:
  instance LOD 0 green, 1 yellow, 2 orange, 3 red, impostor cards magenta,
  other meshes white. It uses each material's own vertex shader, so swaying
  trees, skinned characters and camera-facing impostor cards line up with
  their fill. Needs the `fillModeNonSolid` GPU feature; grass isn't included.
  New `PassKind::Wireframe` (shaders get a pipeline for it on first use) and
  `isShadowPass()`.
- **Impostors keep normal maps, roughness and translucency.** Baking now
  includes the material's normal map, its roughness (metallic-roughness map
  included) and its translucency, so distant trees shade like their meshes,
  glow when backlit and let light through their shadows instead of turning
  flat and dark at the impostor switch. The normal atlas's channels changed
  (rg: normal in the frame's axes, b: roughness, a: translucency); the
  cooked model format went to version 3, so models with impostors are
  recooked once. `Impostor::Framing::translucencyColor`,
  `ModelImpostorData::translucencyColor`.
- **Editor multi-select** (docs/05-editor.md, "Selecting several objects").
  Ctrl / Shift click in the viewport and hierarchy, box select by dragging
  in the viewport, Ctrl+A. With several selected, one gizmo moves, turns and
  scales them around a pivot (toolbar: centre or the active object); the
  inspector edits the fields they share, showing values that differ in
  amber; Duplicate, Delete, Group (Ctrl+G) and Save as prefab work on the
  whole selection. Each is one undo step. The hierarchy filter also matches
  classes and components (`t:PointLight`) and can select its matches. API:
  `Editor::selection`, `isSelected`, `addToSelection`, `toggleSelection`,
  `selectMany`, `boxSelect`, `transformSelection`, `duplicateSelection`,
  `deleteSelection`, `groupSelection`, `selectAllVisible`, `pivot` /
  `setPivot`, `hierarchyFilter` / `setHierarchyFilter` /
  `matchesHierarchyFilter`. `Editor::selected()` is now the active (last
  selected) object.
- **Editor asset browser and asset picker** (View > Asset browser; see
  docs/05-editor.md). Browse folders with thumbnails, add assets to the scene
  by double-click or drag & drop, and edit `.texture` / `.model` / `.audio`
  cook settings. Inspector fields that name asset files now open a picker
  (and take dropped assets) instead of a text box, and new files are named in
  a save picker. API: `Editor::placeAsset`, `showAssetBrowser`, `browseTo`,
  `saveTextureSettings`, `saveModelSettings`, `saveAudioSettings`,
  `resetAssetSettings`, `pickAsset`, `pickSavePath`, `thumbnails()`
  (`AssetThumbnails`), `ve::AssetType`; `FieldRef::assetList` for "a; b" path
  lists (`AmbientLayer::oneShots`, `MusicMood::tracks` use it).
- `AssetManager::reloadTexture` (reloads a texture in place: every user sees
  the new image), `textureLoaded`, `forgetModel`; `Texture::swapContents`,
  `Texture::sampler()`. Textures loaded from their source image now honour
  `TextureSettings::maxSize` (as cooked ones did); `loadTextureFile` takes it.
- **NAT punch-through and relay.** `ve_rendezvous` (a new engine tool) and
  `ve::net::Rendezvous`; `Network::Config::rendezvous` / `sessionCode`
  (`VE_RENDEZVOUS`, `VE_SESSION_CODE`), `Network::joinCode()`,
  `sessionCode()`, `advertised()`, `PeerInfo::relayed`. Transport gains
  `advertise()`, `connectVia()`, `directTimeout`, `lastFailure()`,
  `Stats::relayed` and a simulated NAT (`Simulation::nat`,
  `VE_NET_SIM=nat=restricted|blocked`).
- **Dedicated servers run without a GPU.** `ve_null_vulkan` (built and
  installed beside the engine, copied next to games) is a Vulkan driver that
  draws nothing; `VE_SERVER=1` uses it automatically (opt out with
  `EngineConfig::serverGpu` / `VE_SERVER_GPU=1`, force it anywhere with
  `VE_NULL_GPU=1`). `Engine::nullGpu()` reports it. `Window` takes
  `windowless` (no SDL video, a headless Vulkan surface; `Window::windowless()`).
- **DLSS Ray Reconstruction** (`RendererSettings::dlssRayReconstruction`,
  `VE_DLSS_RR=1`; F1 > Upscaling): with DLSS and hardware ray tracing on an
  RTX GPU that has it, DLSS denoises the ray-traced reflections / GI as it
  upscales (they skip their own accumulation). New `Renderer::sceneAlbedo()`,
  `rayReconstructionActive()`, `Dlss::supportsRayReconstruction()`, and the
  guides in `UpscalePass` (`buildRayReconstructionGuides` to view them).
- **AMD FSR and Intel XeSS upscalers** (`Upscaler::Fsr`, `Upscaler::Xess`;
  `VE_UPSCALER=fsr|xess`; F1 > Upscaling; Savanna's Settings > Upscaling):
  built with `-DVE_FSR_SDK_DIR` / `-DVE_XESS_SDK_DIR`, runtimes loaded from
  next to the game; otherwise TAA upscales at the mode's size and the reason
  is logged. They share `VendorUpscaler` with DLSS; `upscaleSharpness` sets
  FSR's sharpening. New `ve::DynamicLibrary` (dlopen / LoadLibrary) and
  `DeviceOptionalExtensions::beforeDeviceCreate`.
- **Far leaves don't thin out**: alpha-tested colour textures (detected from
  their alpha, or `"alphaCutoff"` in the `.texture` file) get mips that keep
  the share of texels above the cutoff, cooked or loaded from the source
  image (`buildRgbaMipChain`, `detectAlphaCutoff`). The cooker version is
  now 2, so cooked textures are redone once. `loadTextureFile` /
  `loadTextureMemory` take an optional `alphaCutoff`.
- **Light through leaves' shadows**: translucent cutout materials
  (`setTranslucency`, glTF diffuse transmission: all the foliage) let the
  share of the sun their lit back shows through their shadow maps, so canopy
  shade isn't solid; two leaves on top of each other pass about the product.
  Off with `RendererSettings::translucency`. Ray-traced shadows stay solid.
- Wind sway in the motion vectors: still meshes and GPU instances whose StandardMaterial sways (`setWind`) get motion from the wind offset at this and last frame's time (`velocity_wind.vert/.frag`, alpha-tested; `veWindOffsetAt`; `InstanceSystem::drawWith`). Testbed `render.wind_motion_vectors` (+ `_instanced`) compare it with the sway computed on the CPU.
- Powered ragdolls and getting up: `Ragdoll::motorTorque` / `motorFrequency` / `motorDamping` drive each joint towards the pose the Animator writes (`poseError()`); `Ragdoll::deactivate(true)` moves the object under the ragdoll's hips with every joint in place; `Animator::blendFromCurrentPose(seconds)` eases from whatever pose the joints have into the animation. Testbed `physics.ragdoll_motors`, `anim.ragdoll_getup`.
- Save games keep physics motion: moving level bodies and spawned prefab roots save their velocity, spin and sleep state (`motion` in the save; older saves still load). `Rigidbody::setAwake(bool)` (before start(): the body starts asleep), `simulatedPosition()` / `simulatedRotation()`; `setAngularVelocity` before start() now applies at creation. Testbed `physics.save_motion`.
- `Ragdoll` component (Jolt `Ragdoll`): capsule limbs for a skeleton's listed bones, built from the current pose on `activate(velocity)`, swing / twist limits per bone, no parent-child collisions, interpolated onto the joint objects each frame; `addImpulse`, `addVelocity`, `atRest`, bone queries; rays and contacts on a limb report its joint object. Testbed `physics.ragdoll_collapse`, `physics.ragdoll_push`.
- Wind sway for meshes: `StandardMaterial::setWind(sway, flutter, height, windSlot)` (material param 10) bends vertices with the frame's wind (`ve_wind.glsl`, in `standard.vert` and `shadow.vert`); `FoliageType::windSway` / `windFlutter` apply it to all LODs. Savanna's trees, bushes, palms and ferns sway. Testbed `render.wind_sway` and a `tb::TextureProbe` helper (`testbed/src/tests/Probe.hpp`) that reads a render-graph texture back to the CPU.
- **Motion vectors for skinned meshes**: the skinning pass keeps last
  frame's skinned vertices (`SkinningSystem::previousBuffer()`,
  `Mesh::setPreviousVertices`), and `VelocityPass` draws deforming meshes
  with them, so TAA / DLSS no longer smear limbs of characters that animate
  in place. Testbed: `render.skinned_motion_vectors` (reads the Velocity
  texture back).
- **Root motion** (`Animator::rootMotionNode`): a clip's horizontal travel
  of that joint becomes the object's movement. The joint stays in place
  (its vertical bob is kept), `rootMotionDelta()` / `rootMotionVelocity()`
  report the travel in world space (feed a `CharacterController`), and
  `applyRootMotion` moves the Transform directly. Testbed:
  `anim.root_motion`, `anim.root_motion_character`.
- **Character improvements** (`CharacterController`): characters bump into
  each other (`collideWithCharacters`, on by default), crouch / stand with
  `setHeight()` (false when the taller capsule doesn't fit), and report
  landings with their impact speed (`onLand`, `lastLandingSpeed()`) for fall
  damage and landing sounds. Testbed: `physics.character_vs_character`,
  `_crouch`, `_landing`, `_platform`, `_pushed`, `_step_crate`.
- **Vehicles**: `ve::Vehicle` (docs/03-conventions.md "Vehicles") wraps
  Jolt's wheeled `VehicleConstraint`: suspension, tyre friction, engine,
  automatic gearbox, differentials and anti-roll bars from a few layout
  fields (or explicit `wheels`), driven by `throttle` / `steering` / `brake`
  / `handBrake`, with wheel visuals posed on named children. In scene files
  and the editor. Testbed: `physics.vehicle_drive`, `physics.vehicle_steer`.
- `Rigidbody::centerOfMassOffset`: moves a dynamic body's centre of mass
  (vehicles, things that shouldn't tip over).
- **Testbed** (`testbed/`, `testbed/README.md`): a lightweight app for
  checking engine features in a few seconds, also on a software GPU. Tests
  register with `TB_TEST`, run in sequence over a shared ground / sun /
  camera world (`./testbed --test [globs]`, exit 1 on any failure) or are
  picked in an ImGui window. Ray tracing off unless `--rt`. First tests:
  rendering smoke + screenshot, falling box, raycasts, character walk, hinge
  motor, skinned walk.
- `RendererSettings::rayTracing = false` at startup now keeps the ray
  tracing extensions off the device (`DeviceOptionalExtensions::rayTracing`);
  `VE_RAY_TRACING=1` / `0` sets it from the environment.
- `ve_setup_game(... OUTPUT_DIR <dir>)`: build a game into its own folder
  (executable, assets and a copy of the engine shaders) instead of the shared
  `bin/`.
- **Realistic foliage models** (`tools/foliage`, docs/06-world.md "Realistic
  foliage models"). A generator for acacias, fever trees, baobabs, bushes,
  jungle trees, palms and ferns as glTF (3 LODs, trunk colliders, stumps,
  leaf / bark textures with normal and roughness maps), with a Blender
  add-on. Savanna's scene uses them instead of the code-built meshes.
- **Translucency from glTF**: `KHR_materials_diffuse_transmission` on a glTF
  material sets `StandardMaterial::setTranslucency` (backlit leaves). Cooked
  models recook (model cooker version 2).
- `RendererSettings::translucency` (F1 > Settings): off lights every material
  as if it had no translucency. Savanna: Settings > "Backlit leaves"
  (`SAVANNA_BACKLIT=0/1` for tests).
- `VE_RESOLUTION=WxH` sets the window size; the CMake cache option
  `VE_SHADER_DEFINES` adds defines to every shader. Both serve the GPU perf
  tests in docs/12-perf-tests.md (`tools/perf`).
- Blender tools: `tools/blender/savanna_mountains.py` (backdrop mountains
  with LOD chains) and `tools/blender/ve_procedural_props.py` (the sandbox's
  procedural props, editable and re-exportable); see tools/blender/README.md.
- Savanna: building models (walls, door, window, foundation, corrugated
  roofs, cabin, hut) with a wall prefab, and an opt-in mountain backdrop art
  test (`SAVANNA_BACKDROP=1`).
- **VE Painted: optional Paint Mask input** (Blender node group,
  `tools/blender/ve_painted_node_group.py`). Connect a vector (x dirt, y wear,
  z wetness) to paint from textures or procedural masks instead of the vertex
  colours, e.g. for details you bake onto the mesh; unconnected, nothing
  changes. Re-run the script (or "Create / update VE nodes") in existing
  .blend files to get it. The engine still reads vertex colours, and the
  export warns while the mask is connected.
- **Things in the water** (docs/11-rivers.md, phase 6). New in
  `ve/world/WaterInteraction.hpp`:
  - `ve::WaterDisturber` (a foot, a wheel, a hull: `radius`, `strength`,
    `foam`, `offset`, `depthMarks`). The scene's `WaterSurface` tracks its
    depth and motion and raises `WaterEvent`s (enter, leave, depth past a
    mark) through `onWater` and `WaterSurface::listen`.
  - `WaterSurface::splash(pos, radius, strength)` for one-off pushes.
  - `ve::Buoyancy`, which floats a dynamic `Rigidbody`: displaced depth at
    sample points, drag towards the water's velocity, so the flow carries it.

  The effects module adds `vfx::WaterSimPass` (in `addDefaultEffects`): a
  ripple and foam simulation in nested windows around the camera, which the
  disturbers feed, carried by the rivers' flow and shown by `river.frag`. Its
  size and detail are `RendererSettings::waterSim` (`WaterSimSettings`),
  changeable at runtime in F1 > Water. Effects global slots 4-7 are now used
  by it. In Savanna, the player's wading leaves a wake and slows them down,
  thrown rocks splash, and barrels drift down the swamp river.
- **Rivers and lakes look more like water.** Looking in, you see the bed
  through the water:
  - It is bent by the ripples and darkened colour by colour with depth, and
    the water's own colour fills in.
  - Sunlit shallows get caustics: a sharp, bright, moving net of lines on
    the bed, with optional rainbow fringes.
  - New look fields:
    - `caustics` (0 = off);
    - `causticScale` (cell size);
    - `causticDispersion` (0 = white lines);
    - `refraction`.
  - `vfx::WaterRefractionPass` (added by `addDefaultEffects`) copies the scene
    for it.
- **Editing foliage no longer runs out of instance buffer.** Changing a
  `FoliageType` in the editor rebuilt the whole foliage system while the
  old one still held all its instance groups (released at the end of the
  frame), so every rebuild needed room for two. With dense model types
  that stopped with a fatal "Instance buffer full".
  - The old system now lets go of its groups first
    (`FoliageSystem::releaseInstances`), and freshly freed room is
    reclaimed at once.
  - A layer that still doesn't fit shrinks to half the room left, with a
    warning naming the settings to change, instead of the fatal error.
  - Instance groups may have capacity 0 (no room taken, nothing shown).
  - New `Renderer::instanceRoom()` and `reclaimInstanceRoom()`.
- **Roads no longer dam rivers.** Under a river or lake, a road's flattening
  can only lower the ground, never raise it, so the water flows over the
  road (a ford). Terrain cook version 3: cooked sectors recook.
- **New material mode `Ground`** (`StandardMaterial::Mode::Ground`): blended
  like `Transparent`, but drawn with the opaque scene so water covers it.
  Use it for road and track meshes. Savanna's `dirt_road` and `tire_track`
  use it.

  Ripples from things in the water are finer (512² windows by default) and
  show at once: a bow ahead of a moving disturber and a trough behind it.
- **Rivers and lakes** (docs/11-rivers.md, phase 1: carving and the water
  query). `ve::River` (an open Spline, source to mouth: `width`, `depth`,
  `bankFalloff`, `bankShape`, `edgeNoise`, `freeboard`, `flowSpeed`,
  `smoothing`) and `ve::Lake` (a closed Spline at its object's height:
  `carve`, `depth`, `shelf`, `bedNoise`...) in `ve/world/WaterBody.hpp`, Create >
  Water in the editor. The terrain carves them after brush edits and before
  roads; a river's water surface follows the smoothed ground and never rises
  downstream, rivers ending in other rivers, lakes or the sea end at their
  height, and locked points ("lock" channel) hold their own. Banks become mud
  near the water. `Terrain::water(x, z)` / `TerrainData::water` returns a
  `WaterSample` (wet, surface, depth, flow, shore distance, body) for rivers,
  lakes and the sea (`waterLevel`). Water bodies are cooked-sector sources.
  Not drawn yet (phase 3).
- **Water edits are local** (docs/11-rivers.md, phase 5 fixes). Changing a
  river or lake rebuilds and re-cooks the land of that body, the rivers that
  depend on it and the roads across those, not of every water body (and
  every river near any of them); look fields re-shape nothing. Rivers meet
  the water they join flat (the surface takes the other's height once
  inside it) and fade out by how far inside it they are: no seam. Savanna's
  sea plane is replaced by a swamp Lake (`carve` off). New:
  `eraseWaterLookFields`.
- **River editing tools** (docs/11-rivers.md, phase 5; docs/05-editor.md
  "Rivers and lakes"). Dragging a river's first or last point onto other
  water snaps it there and sets the new `River::branchesFrom` /
  `River::joinsInto` (`ObjectRef`s the terrain's join solve prefers to
  position; `TerrainOverlays::River` gains `joinsInto` / `branchesFrom` ids).
  The River profile window (ground before carving, bed, water, rapids, deep
  cuts, draggable locks, warnings), the channel inspector (ranges, tooltips,
  several points at once with Alt+click), F1 > Water (`WaterSurface::stats()`
  / `drawStats()`), and Create > Water presets with looks and biomes. New
  API: `findWaterJoin`, `riverProfileView` / `RiverProfileView`,
  `Editor::moveSplinePoint`, `TerrainData::groundBeforeWater`, `riverIndex`,
  `waterSolveMs`.
- **Water levels of detail** (docs/11-rivers.md, phase 4). `WaterSurface`
  builds near, mid and far meshes on a worker and picks one per 256 m sector
  by distance (`nearDistance`, `farDistance`, `hysteresis`, `midStep`,
  `farStep`); `river_far.frag` draws far water cheaply and `river.frag`
  fades into its look first. `WaterMaterialFactory` takes a
  `WaterMaterialKind` (far or not, the far distance): factories written for
  phase 3 need the extra parameter. `WaterSurface::buildChunks` takes a
  `WaterDetail`. The 8 km test world has a river.
- **Rivers and lakes are drawn** (docs/11-rivers.md, phase 3).
  `ve::WaterSurface` (made by the first River or Lake) builds their surface
  in chunks of 256 m from the terrain snapshot: ribbons along rivers with
  their flow, turbulence (rapids, joins), shore distance and fades in the
  vertices, and grids over lakes. The look is a plug-in:
  `WaterSurface::setMaterialFactory`, which `vfx::registerTypes` sets to
  `vfx::riverWaterMaterial` (`river.vert` / `river.frag`: flow-mapped
  ripples, foam at the shore, rapids and joins, depth colour, sky and
  ray-traced reflections). River and Lake gain `WaterLook` fields
  (`deepColor`, `shallowColor`, `absorption`, `shoreFoam`, `rapidsFoam`,
  `flowScale`, `flowStrength`, `rippleScale`, `rippleStrength`).
  `TerrainData` gains `riverShape`, `riverHalfWidth`, `riverSpeed`,
  `riverLinks`, `lakePath`, `lakeLevel`, `lakeId`, `lakeShore`, `seaLevel`.
- **Water paints the land** (docs/11-rivers.md, phase 2). Rivers and lakes
  (`TerrainWaterPaint`) paint a `biome` on their banks (out to
  `biomeFalloff`) and a `bedBiome` under the water, lay a `bankSubBiome`
  along the shore (`bankSubBiomeWidth` either side), and keep foliage and
  grass out of the water and `shoreMargin` beyond (`clearFoliage`,
  `clearGrass`): no `FoliageExclusion` needed. Grass layers can grow in the
  water instead (`GrassLayer::inWater`, `minWaterDepth..maxWaterDepth`:
  reeds). The environmental maps count authored water for `waterDistance`
  and `moisture`, and have a new `waterDepth` map (`TerrainMap::WaterDepth`,
  m; maps format version 4, so cooked maps are made again).
  `TerrainData::waterAt(p, ground)`, `waterKeep`, `hasVegetationFactors`;
  `grassFactors(p, inWater)`.
- **Spline channels**: named per-point values (`Spline::addChannel`,
  `setPointChannel`, `SplinePath::channel(index, distance)`), interpolated
  like the width factor and kept in step when points are inserted, removed
  or reversed; saved as `{"channels": [...], "points": [[x, y, z, w, ...]]}`
  (the plain array format still loads). The editor's point inspector shows them.
- **Upscaling and DLSS.** `RendererSettings::upscaler` renders the scene
  smaller and upscales it before post-processing: `Upscaler::Temporal` (TAA
  upscales from `renderScale`) or `Upscaler::Dlss` (NVIDIA DLSS Super
  Resolution through NGX at `dlssQuality` / `dlssPreset`; build with
  `-DVE_DLSS_SDK_DIR=<NVIDIA DLSS SDK>`, needs an RTX GPU, falls back to TAA
  anywhere else). Env `VE_UPSCALER=none|temporal|dlss`, `VE_RENDER_SCALE`,
  `VE_DLSS_QUALITY`; F1 > Upscaling; Savanna's Settings > Upscaling. For
  custom passes: `GraphTextureDesc::outputSized`, `Renderer::postColor()` /
  `outputDepth()` / `outputExtent()`, `"PostColor"` as a `FullscreenPass`
  input or output, `frame.outputSize` in shaders (`frame.screenSize` is the
  render size), `Device::init` optional extensions. Post-processing passes
  that read or write SceneColor should use `postColor()`, or they work on
  the small image while upscaling.
- **Hardware ray tracing** (GPUs with `VK_KHR_ray_query`; everything else
  keeps the rasterised path). `Renderer::rayTracing()` (`RayTracingSystem`)
  keeps the scene in acceleration structures every frame: meshes, terrain,
  skinned characters and instance groups (with their own LOD). On by default
  (`RendererSettings::rayTracing`, F1 > Ray tracing; `VE_RAY_TRACING=0` at
  startup):
  - ray-traced sun shadows (`rayTracedShadows`, `sunAngularDiameter` for soft
    penumbrae, extra rays only in penumbrae so they don't flicker): exact at
    any distance, cascades only for what rays can't see;
    fog shafts and water glints trace them too;
  - ray-traced point / spot light shadows (same switch): soft by the new
    `PointLight::sourceRadius`, every shadowed light (no
    `maxShadowedPointLights` limit), instance groups cast too;
  - `vfx::Water` reflects the scene (trees, the far shore, fires at night);
  - `vfx::ScreenSpaceGIPass` and `ScreenSpaceReflectionsPass` trace rays
    against the whole scene (`rayTracing = false` keeps screen space): GI,
    AO and reflections from off-screen and hidden geometry. Grass still
    darkens the ground around it (a short depth-buffer probe per GI ray), and
    `ScreenSpaceGIPass::rtBounceScale` (0.5) tones down the traced bounce.
  Materials say how rays see them with `ShaderDesc::rayTracing`
  (`RayTracedSurface::Standard` / `Constant` / `None`); a custom shader
  receives traced shadows if its source has the `@ve-ray-tracing` marker
  (docs/03-conventions.md, "Ray tracing"; `impostor.frag` and the game
  template's toon shader have it). Vertex and index buffers get
  device addresses on ray tracing GPUs. Sandbox: `SAVANNA_RT`,
  `SAVANNA_RT_SHADOWS`, `SAVANNA_RT_FX`, `SAVANNA_RT_LOD_BIAS`,
  `SAVANNA_SUN_SIZE`; the autotest checks it.
- **Big worlds in the editor** (world cooking phase 8):
  `WorldStreamer::sectorFolder` keeps streamed objects in one scene file
  per 256 m sector, read only when a focus comes near; the editor's Edit
  mode then streams around its camera, saving writes the changed sector
  files (`WorldStreamer::writeSectorFiles`), undo and Play / Stop handle
  streamed-out objects, and background world cooks stay within
  `WorldStreamer::cookDistance` of the camera plus what edits made stale
  (`WorldStreamer::cookScope`, `WorldCookScope`). `Scene::setStoredElsewhere`,
  `SceneSerializer::serializeScene(scene, forFile)`, `WorldStreamerStats`
  `sectorFiles` / `sectorsRead` (F1 > World streaming).
- **Hand edits on procedural foliage** (world cooking phase 7):
  `FoliageEdits` (instances taken out / placed by hand, by layer name) and
  `FoliageArea` (per-layer density factors in a circle, box or spline
  corridor) components; `FoliageSystem::setEdits`, `setAreas`,
  `instancesNear`, `isLoaded`, `additionId`, `isAddition`;
  `Foliage::applyEditsNow`. Editor: **Foliage tools** (Place / Erase) in the
  Foliage inspector, one undo step per stroke.
- **Far looks** (world cooking phase 6): `FoliageRules::farDistance` /
  `farMaxInstances` draw a foliage layer on beyond its `viewDistance` from
  per-sector far lists (last LOD only, no colliders; hidden per cell while
  the near cell is loaded), and `Streaming::farDistance` draws an unloaded
  streamed object's meshes as a far proxy (`WorldStreamer::proxyOf`,
  `WorldStreamerStats::proxies`). `FoliageStats` has `farSectors`,
  `farInstances`, `farPending`; `FoliageSystem::farListErrors()` for tests.
  Savanna's big trees use far lists (cells to 600-800 m, far lists to
  2-3 km); its outposts have far proxies.
- **Wheel tracks on roads** (two-track dirt roads): `TerrainSpline::tracks`,
  `trackSpacing`, `trackWidth`, `trackDepth`, `trackEdgeNoise`, `trackSeed`
  lay the material as ruts with sunken floors and ragged edges;
  `FoliageExclusion::tracks` clears grass only in them (crown and verges
  keep theirs). `FoliageExclusionShape` lanes (`lanes`, `laneSpacing`,
  `edgeNoise`, `edgeSeed`, `laneEdge`, `laneOffset`). Grass: the mask's w is
  how much of a texel fine shapes clear, and `GrassDesc::detail` /
  `detailResolution` / `detailWindow` draw them sharply near the camera.
  Savanna: a "Two-track" east of the camp.
- **Cooked grass masks and navmesh tiles** (world cooking phase 5).
  `GrassCook.hpp`: a GrassLayer's mask is cooked per 256 m sector
  (`.vegrass`, stamped with its mask fields, terrain, maps and exclusions);
  its bake reads current sectors and evaluates the rest; stale sectors
  recook in the background; `GrassLayer::cookSectors`, `maskCook()`;
  `vecook --world` cooks them. `NavCook.hpp`: NavMeshSurface tiles are kept
  (`.venav`) by a hash of their gathered input and reused instead of
  rebuilt; `Stats::tilesCooked` / `tilesBuiltNow`.
  `FoliageExclusionShape::hash()`.
- **Streamed objects** (world cooking phase 4): `Streaming` (on a root),
  `StreamingFocus`, `WorldStreamer` (one per scene): placed objects unload
  beyond their load distance into records (JSON + Saveable state) and load
  back with the same ids; save games keep the records. `save::captureObject` /
  `applyObject`, `Scene::setUnloaded` / `isUnloaded`, F1 > World streaming.
  Savanna: three remote outposts; players are focuses; `SAVANNA_STREAMTEST=1`.
- **Environmental maps** (world cooking phase 3, D41): `TerrainMaps` /
  `Terrain::maps()`: slope, shade, flow, waterDistance and moisture, from a
  whole-terrain water pass (16 m) and a per-sector pass (4 m); cooked with the
  terrain once used. Rules: `FoliageType::environment` and
  `GrassLayer::environment` ("moisture:0.75..1, slope:0..0.3"). Terrain
  fields `mapRiverArea`, `mapWetDistance`, `mapRainfall`, `mapShadeRadius`.
  F1 > World maps shows them. `savePng`. Savanna: fever trees on wet ground
  (rivers, lakes), acacias on dry.
- **Cooked foliage** (world cooking phase 2). Each (layer, cell)'s instance
  list is cooked per 256 m sector next to the terrain's
  (`.vefoliage`), stamped with the layer's placement fields, the ground
  around the cell and the exclusions reaching it; current cells load instead
  of running the rules (10-40x less CPU per cell), others are placed live and
  recooked in the background. `vecook --world` / `<game> --cook --world`
  cook foliage after the terrain (register MeshLibrary meshes before
  `cookToolMain`). `FoliageCooking`, `FoliageSystem::setCooking` /
  `cookSectors` / `sectorCurrent` / `cellsDifferingFromLive`, new
  `FoliageStats` counters, `TerrainData::areaStamp` / `cookFolder`.
- **An 8 km test world** and a tour of it: `tools/make_test_heightmap.py`,
  `scenes/bigworld.json`, `SAVANNA_TOUR=<folder>` (screenshots of six views
  once streaming settled, with streaming stats).
- **Cooked terrain sectors** (world cooking phase 1, docs/08-world-streaming.md).
  256 m sectors of heights + biome weights in `cooked/world/<terrain id>/`,
  each stamped with what it was made from; terrain snapshots read current
  sectors instead of generating, and generate the stale ones live. The editor
  recooks in the background (`Terrain::backgroundCook`); `vecook --world
  <scene>` cooks offline and `--package` ships them (`--clean` keeps them).
  `Terrain::cookStatus()` / `cookSectors()`, `TerrainData::setCooking`,
  `TerrainSectorCache`, `TerrainHeightmap::hash`.
- **Imported terrain heightmaps.** `Terrain::heightmap` (16-bit grayscale
  PNG or raw `.r16`), `heightRange` (default 0-1000 m),
  `proceduralOnHeightmap` (procedural detail on top); stamps, roads, masks
  and brush edits apply over it; re-exports reload. `TerrainHeightmap`.
- **Prefab overrides and propagation.** Scene files store a prefab instance
  as the prefab path, its transform and its overrides (what it changes), and
  loading builds it from the prefab as it is now: editing a prefab changes
  every instance except where it overrides that. Editor inspector: override
  count, Apply (write the instance to the prefab, every instance follows),
  Revert, Unpack; instances in blue in the hierarchy; Save as prefab links
  the object. Prefab files gain part ids (`"pid"`, version 2; older files and
  scenes with full copies keep loading and are upgraded when saved).
  `prefab::overridesOf / applyOverrides / applyToPrefab / revert / unpack /
  expand`, `GameObject::prefabPart`.
- **Multiplayer mechanisms (N2 / N3, engine side).** All generic: the game
  keeps every rule (docs/decisions.md D38, conventions "Multiplayer-ready
  gameplay").
  - Stable player ids (`Network::playerId`, `PeerInfo::playerId`,
    `findPlayer`), per-player save files (`save::writePlayer` /
    `readPlayer` / `players`), player objects (`setPlayerObject`,
    `withinReach`, `viewpoint`), `kick`, `onPeersChanged`.
  - Requests with answers: `toServer(name, payload, reply)` and `reject()`
    in the host's handler (predict, undo if refused); `on(name, fn, From)`
    says who may send a message; a per-client request budget
    (`Config::maxRequestsPerSecond`).
  - Replication: dynamic bodies follow kinematically where they aren't
    owned; `NetworkAnimator` (ve/net/NetworkAnimator.hpp); any `Saveable`'s
    state with `NetworkObject::replicateSaveState` (JSON patches;
    `Saveable::saveRevision()`; Foliage and Terrain implement it).
  - Interest management (`relevanceRadius`), per-client snapshots
    delta-encoded against acknowledged poses, `Network::bandwidth()`,
    F1 > Network, lag compensation (`poseAt`, `viewTime`, `rewind`), a
    bad-network simulator (`VE_NET_SIM`, `Transport::Simulation`), dedicated
    server mode (`EngineConfig::server`, `VE_SERVER=1`, `Engine::isServer()`).
  - `Animator::looping` / `clipSpeed` / `layerWeightTarget`,
    `UiLayer::addOverlaySection`, `FoliageSystem::overrideRevision`.
- **Material translucency** (leaves, paper, cloth): `"translucency"`,
  `"translucencyColor"`, `"translucencyTexture"` in material files,
  `StandardMaterial::setTranslucency` / `setTranslucencyTexture`. Light
  reaching the back comes through (like Blender's Translucent BSDF); the front
  reflects less by the same share. In standard.frag and standard_painted.frag;
  custom shaders: `veStandardTranslucency` + `veTranslucentLighting`
  (ve_lighting.glsl). Savanna: `SAVANNA_LEAFTEST=1`.
- **Blender: "VE Standard" node group** (tools/blender/ve_painted_node_group.py,
  now the "VE materials" add-on): the standard material with the material
  file's fields as inputs, exported like VE Painted (by hand or with the glTF
  export). Panel: Mode / Cutoff per material, **Convert to VE Standard** for
  imported Principled (+ Translucent) materials; an alpha wired from a
  separate image is merged into `<albedo>_rgba.png`. Packed images (Blender's
  glTF importer packs what it loads) export as their file on disk, or are
  written to `assets/textures/` when they have none (.glb / .blend). VE
  Painted gains the translucency inputs. Tested by `tools/blender/test_ve_standard.py`.
- **Installable engine package**: `cmake --install <build> --component
  VulkanEngine --prefix <dir>` makes a relocatable package (headers, static
  libraries, vecook, compiled shaders + GLSL includes, a
  `find_package(VulkanEngine)` config with `ve_setup_game()`). The game
  template uses a package when `CMAKE_PREFIX_PATH` points at one, else builds
  the engine from `VE_ENGINE_DIR`. Engine and bundled libraries get a `d`
  suffix in Debug builds. Windows CI builds the template against MSVC and
  MinGW packages and uploads the MSVC Release package.
- **Prefab icons** (`ui::prefabIcon`, `ui/PrefabIcon.hpp`): menu pictures of
  any prefab, rendered from its meshes with their materials and textures in a
  private scene. A hand-made `<prefab>.png` wins, else the cooked icon
  (`<cache>/<prefab>.veicon`, assets/IconCook.hpp: `vecook` renders them for
  prefabs with an `"icon"` section, which also sets the view), else rendered at
  load and cached. `ui::renderIconPixels` / `iconParts` draw meshes with
  materials. Packaging ships icon prefabs and their cooked icons
  (`Cooker::shipSource`). The sandbox build menu uses them (and gains a hut
  made from the textured rondavel model).
- **`<game> --cook`**: vecook's code is now `ve::cookToolMain(argc, argv)`
  (`ve/app/CookTool.hpp`); a game's `main` can pass `--cook [options]` to it
  (the template's does), so cooking and packaging see the game's types.
  Cookers can report files they can't cook here (`Cooker::unsupportedHere`):
  vecook lists them as "left to the game". `Engine::registerTypes()` for
  tools that read scene / prefab data without an Engine.
- **Finding things near a point**: `Scene::findNearest<T>(p, maxDistance,
  filter, horizontal)`, `Scene::forEachWithin<T>(p, radius, fn)`,
  `Scene::findNearestWithTag`, `Scene::forEachActive<T>` (T: a component type
  or a GameObject class). The sandbox uses them for power: generators, lamp
  posts that need one nearby to be built, fuel barrels that fill the nearest.
- **Splines** (`ve::Spline`, `scene/Spline.hpp`): smooth curves through
  control points (centripetal Catmull-Rom) with a width factor per point;
  `path()` gives a world-space `SplinePath` (length, `at(distance)`,
  grid-accelerated `closest()`, side of the path). Editor: Create > Spline,
  point editing in the viewport (Tab; drag, Ctrl+click to add / insert,
  Delete), snap to ground, undo.
- **Fences, powerlines and props along splines** (`ve::SplineInstancer`,
  `world/SplineInstancer.hpp`): a mesh repeated along a spline (spacing or one
  per control point, dropped onto the terrain, random yaw / scale / jitter,
  LOD chain + impostor, optional box colliders), with sagging cables or
  straight rails between items. `FoliageExclusion::spline` clears a corridor of
  trees and / or grass along a spline. Editor: Create > Spline > Fence /
  Powerline.
- **Roads and paths** (`ve::TerrainSpline`, `world/TerrainSpline.hpp`): flatten
  the terrain across their width with embankments (following the smoothed
  ground or the spline's height), paint a biome, and optionally lay a surface
  mesh with a material. Editing one re-shapes only the land around it.
  `TerrainData`'s constructor takes the road splines (new trailing
  parameter). Editor: Create > Spline > Road / Path; the selected spline shows
  its road width and vegetation corridors.
- **Sub-biomes** (`TerrainSubBiome`, Terrain `subBiomes`; laid by the
  `TerrainMask` component along a spline or in a circle): variations inside
  whatever biome is there: foliage density (all layers or per layer), grass
  density and height. Foliage / grass biome rules accept sub-biome names.
  `TerrainData` gains `subBiomeWeight`, `foliageFactor`, `grassFactors`;
  `TerrainData`'s constructor takes `TerrainOverlays` (roads + sub-biome
  masks) as its last parameter. `Foliage::layerNames()`.
- **Blender: VE Painted materials export with the model.** Installed as an
  add-on, `tools/blender/ve_painted_node_group.py` writes the `.material` file
  of every VE Painted material a glTF export includes (into the `assets`
  folder the .gltf is saved under), and the VE Engine panel gains **Export all
  VE materials**.
- **Blender: exact preview of the painted overlays.** The VE Painted example
  material samples grunge / dirt / wear world-space triplanar, as the engine
  does (Box projection was wrong on rotated or joined objects); **Convert
  overlays to triplanar** rewires existing materials. Exporting from a .blend
  whose VE Painted group is older than the add-on no longer fails (missing
  inputs export their defaults, with a warning).
- **Blender: normal map fixes.** A normal-map input at strength 0 no longer
  bends the preview whatever colour its socket holds; Create / update resets
  unconnected normal inputs to flat. The export warns when a normal map's
  name (or `.texture` file) won't make the engine load it as a normal map, and
  leaves out a baked normal at strength 0.
- **Spot light cookies and chromatic aberration** (`SpotLight::cookie`,
  `cookieTexture`, `chromaticAberration`): a mask projected across the beam
  (an old, badly focused torch: rings, a bulb hole, smudges) and red / blue
  lens fringes at the cone's and the cookie's edges. They also show in
  volumetric fog. New shader helper `veSpotColor(L, l)` (vec3); `veSpotFactor`
  stays a float (now including the cookie's pattern). Editor fields on the
  SpotLight inspector. Savanna: the player's torch uses
  `textures/torch_cookie_mask.png` (`SAVANNA_TORCH_COOKIE=0`: plain cone).
- **Cooked models, LODs and impostors.** glTF models cook to `.vemodel` in
  the cook cache (no glTF parsing at load; the sandbox villager loads in
  0.7 ms). An optional `<model>.model` file asks for generated LOD levels
  (`autoLods`), a baked octahedral impostor and material remaps
  (`"materials": {"Bark": "materials/bark.material"}`); `vecook` cooks those
  on a headless renderer (a game run cooks them on first load otherwise), and
  `FoliageType` uses the cooked levels and impostor instead of baking at load.
  Packaging ships the cooked model without its `.bin` / `.model` files, and
  now includes `cooked/generated/`. New API: `ve::ModelData`, `parseGltf`,
  `buildModel`, `ModelSettings` (`assets/ModelData.hpp`), `assets/ModelCook.hpp`,
  `Model::cookedLods`, `impostorFromCooked`, `log::infoOnce`, `core/BinaryIO.hpp`.
- **Spot lights** (`ve::SpotLight`): torches, headlights, street lamps. A cone
  (`innerAngle` / `outerAngle`, degrees) along the object's forward, with
  range, intensity and optional shadows (only the cube faces the cone
  reaches); beams show in volumetric fog. Editor: Create > Light > Spot light,
  with a cone gizmo. Custom shaders with their own point-light loop should
  multiply by `veSpotFactor(L, l)` (the game template's toon shader does).
  The sandbox player has a torch (T / pad d-pad down).
- **Scene files load in the background.** `Engine::addSceneLoad(name, path,
  then)` reads and parses the file on the job pool, then creates its objects
  a time slice per frame; `then(roots)` runs before any of them start (adjust
  them, spawn what goes with them). Built on `SceneSerializer::loadAsync`
  (`SceneLoad`), `Engine::addLoadStepOverFrames` (a load step spanning frames;
  later steps wait) and `Scene::holdStarts()`. The sandbox loads its level
  this way.
- **API reference and documented headers.** Every public header declaration
  now has a doc comment (`///`, shown by IntelliSense / clangd);
  `cmake --build build --target docs` builds an HTML reference with Doxygen
  (when installed). `python3 tools/check_docs.py --changed` lists
  undocumented declarations in the headers a branch touches.
- **Hooks for loading and compile UI.** `Engine::loadEvents()` (Began, step
  started / finished, task finished, Ended) and `Renderer::compileEvents()` /
  `compileStatus()` (pipelines and hot-reloaded shaders: started / finished /
  failed, pending counts), built on a new `ve::Event` / `ve::Subscription`
  (`core/Event.hpp`). The sandbox HUD shows a "Compiling shaders" note with
  them. `Renderer::waitForPipelines()` for screenshots and tests.
- **Release packaging and archives.** `vecook --package <dir>` writes a
  shippable folder: the game, its runtime libraries and `data.vepak` (zstd;
  assets with images / sounds as their cooked copies only, cooked files,
  shaders; no `.texture` / `.audio` / `.blend` / hidden files or
  `assets/.vepackignore` matches). `--loose` writes folders instead. The
  engine mounts `<exe>/*.vepak` at start (`EngineConfig::mountArchives`); all
  engine file reads go through the new `ve::vfs` (disk first, then archives),
  so game code reading its own files should use `vfs::read` / `vfs::open` /
  `vfs::exists` too. New: `AssetManager::loadPixels` (CPU pixels, also from a
  cooked copy), `ve::Cooker` / `registerCooker` (cooker registry used by
  vecook). `AssetManager::exists` now also counts an asset whose cooked copy
  is all that exists.
- **Audio cooking.** WAV and FLAC sounds are cooked into Ogg Vorbis like
  textures (on demand and by `vecook`; ~10-15x smaller, lengths sample-exact
  so loops stay seamless), tuned per sound with an optional `<sound>.audio`
  file (quality, mono, sampleRate, compress). Ogg Vorbis files now play
  (miniaudio's stb_vorbis is compiled in). `AssetManager::textureStats()` is
  now `cookStats()` (textures and sounds).
- **Asset cooking (textures).** Images are cooked into GPU-ready KTX2 files
  (BC7 colour, BC5 normal maps, BC4 greyscale data, prebuilt mips) in
  `<exe>/cooked`: automatically on a worker thread the first time they load,
  used from the next run on (no decoding or mip generation at load, 4-8x less
  GPU memory). The `vecook` tool cooks everything ahead of time (releases, CI).
  `EngineConfig::cookCache` / `cookOnDemand`; env `VE_COOK=0|read|sync`,
  `VE_COOK_DIR`. Needs BC texture support (every desktop GPU); without it the
  source images are used.
- **Blender node group for the painted shader**
  (`tools/blender/ve_painted_node_group.py`): "VE Painted" reproduces
  `standard_painted.frag` in Blender so painted assets look the same while you
  paint; `tools/blender/test_ve_painted.py` checks the two agree. Its
  "Export VE material" button (Material tab > VE Engine; also installable as
  an add-on) writes the engine's `.material` file from the node.
- **Baked normal for `standard_painted.frag`**: texture slot 8 (params slot
  9: strength, UV scale) takes a per-asset normal map on the mesh's own UVs,
  whiteout-blended over the material's tiled normal map: a generic tiled
  surface plus damage baked per asset. The Blender node group has matching
  "Baked Normal" inputs and the material export writes them.
- **`standard_painted.frag`**: the standard shader plus vertex-painted dirt
  (R), wear (G) and wetness (B), with optional triplanar dirt / grunge / wear
  textures; use it from a material file (`"fragmentShader"`). A placeholder
  to copy and adapt.
- **Shared textures and material files.** Image files referenced by glTF
  models now go through the AssetManager texture cache, so models exported
  next to each other share one GPU texture per file. New `*.material` files
  (`ve::MaterialAsset`, `assets().loadMaterial`) describe a StandardMaterial
  (textures, values, optional custom shader with extra texture / parameter
  slots); a glTF material uses `materials/<its name>.material` when it exists,
  or the file its `material` custom property names. One shared Material per
  file, reloaded live; editable in the editor (Assets > Materials).
  `AssetManager::materialFolder = ""` turns name matching off.
- **Decals.** `ve::DecalProjector` (component: editor Create > Decal, scene
  files, prefabs) and `Renderer::decals()` (`ve::DecalSystem`: transient
  decals such as bullet holes, with lifetime and fade-out) project textures
  onto surfaces and change their albedo (mix or multiply), normal, roughness
  and metallic, each with its own opacity times the decal's alpha. Applied
  before lighting by `standard.frag` and `terrain.frag`; custom shaders opt in
  with `veApplyDecals` (`ve_decals.glsl`). `StandardMaterial::setDecalLayers`
  chooses which decals a material receives (`params[3].w`, previously unused).
  New descriptor binding: set 0, binding 14 (`DecalBuffer`).
- **Prebuilt-engine package.** An engine build folder now exports a CMake
  package: a game can `find_package(VulkanEngine)` with `VulkanEngine_DIR`
  pointing at it and link the compiled engine instead of building it
  (`cmake/Package.cmake`; `ve_setup_game()` copies the engine's shaders).
- **Biome files.** A terrain biome can be its own `.biome` asset file
  (`{"asset": "biomes/x.biome"}` in the terrain's list) and lists the foliage
  (`.foliage`) and grass (`.grass`) files that grow in it. The new
  `BiomeVegetation` object grows them. See docs/06-world.md.
- **`ve::DataAssets`**: cached JSON asset files, reloaded when they change on
  disk, editable live and saved on demand.
- **Editor:** a Biomes list in the terrain's inspector, an asset window for
  `.biome` / `.foliage` / `.grass` files (live edits, Save / Revert) and an
  Assets menu. JSON fields in the inspector are no longer cut at 2 KB.
- Reflection can describe plain settings structs (`TypeInfo::isData`), e.g.
  `TerrainBiome`, `TerrainMaterial`.

### Fixed
- Ray tracing crashed the savanna on Mesa's lavapipe right after loading (a
  segfault in its worker threads), for two reasons. Lavapipe encodes only the
  first "active count" leaves of a TLAS, so with inactive (zero) instances
  among the active ones, such as foliage beyond `rayTracingDistance`, a third
  of the instance leaves were garbage; the TLAS now lists every active
  instance before any inactive one (mesh instances first, then group
  instances appended by `rt_instances.comp`). And lavapipe evaluates the hit
  shading's vertex fetches for lanes whose ray missed, with garbage hit data:
  shaders now clamp the record id and the primitive
  (`GpuRtGeometry::indexCount`) before reading vertices.
- Save games stored a moving body's interpolated position (up to a physics step behind the body), so loading put it back along its path; they now store the simulated pose.
- MinGW GCC's `-Wextra` warning in `RayTracing.cpp` (enumerated and
  non-enumerated type in a conditional), which failed that CI job.
- A level loaded in the editor's Edit mode (`SAVANNA_EDITOR=1`, or reopening
  a scene) never finished loading when it had a `WorldStreamer` without sector
  files: "Streaming the world" stayed at half (the progress stuck at ~94%), so
  the game stayed paused and terrain edits didn't rebuild. Edit mode keeps
  everything loaded, so the streamer now reports itself settled there. The
  editor test checks the reopened scene finishes loading.
- `FoliageSystem::instance`: MSVC warning C4701 (potentially uninitialised local).
- Road surface meshes (`TerrainSpline::material`) faced down and were culled:
  only the painted biome showed. They now face up (Savanna's dirt road shows
  its surface).
- Enum fields in data files (material `"mode"`, ...) read their names
  (`"Cutout"`, any case) as well as numbers; a name used to be ignored
  silently (the material stayed Opaque).
- **"Instance buffer full" after many rebuilds.** Freed instance ranges were
  never merged with their neighbours, so repeated foliage / grass rebuilds
  fragmented the buffer until no run was big enough. They're merged now, and
  the error says how much is free and the largest free run.
- **Blue, prop-shaped "shadows" on walls next to props** (and a blue rim along
  the bottom edge of objects). The ambient ground-bounce check (`veAmbient`)
  read the sun shadow at one point 2 m out along the normal, so a crate's sun
  shadow in that spot removed the warm bounce and printed the crate's outline
  in sky blue on the wall, and downward faces sampled underground. It now
  averages four lookups 1.5 m above the surface, around a point 2.5 m out
  horizontally: props under ~1.5 m can't affect it, and the shade of terrain,
  huts and trees still removes the bounce, as a soft gradient. Savanna:
  `SAVANNA_BOUNCETEST=1` (wall + cubes).
- Vulkan validation error "SPIR-V Capability DemoteToHelperInvocation":
  the device now enables `shaderDemoteToHelperInvocation` (a Vulkan 1.3 core
  feature the shaders already used).
- Under the VS Code debugger on Windows with an NVIDIA GPU, compiling a new
  pipeline (e.g. giving a grass layer a model) took minutes and the game looked
  hung: gdb caught every JIT registration of the driver's shader compiler
  (16,000 for one grass shader), stopping all threads each time. The launch
  configurations (engine and game template) now run gdb with
  `set auto-solib-add off`; one new pipeline went from 40 s to under a second.

### Changed
- `Editor::drawField` takes the owning object as a pointer (null = asset file,
  no undo). Editor-internal; no game code calls it.
- The terrain's `biomes` field is hidden in the generic inspector (the Biomes
  section replaces the raw JSON box). Scene files are unchanged.

## [0.1.0] - 2026-11-22

The first tagged version: the baseline games build against.

### What's in it
- **Core:** the main loop with a fixed physics step, input actions and axes
  (keyboard, mouse, gamepads, rebinding), CPU profiler zones, one engine job
  pool, loading screens, environment switches (`ve::env`), benchmark and
  headless capture modes.
- **Scene:** GameObjects with components (Unity-style hybrid), lifecycle hooks
  that cost nothing unless overridden, typed handles for remembered objects
  (`ObjectRef`, `ComponentRef`), reflection for the editor and scene files,
  prefabs, save games, scene files.
- **Rendering (Vulkan 1.3):** bindless materials, a render graph, cascaded and
  point-light shadows with face caching, clustered lights, temporal AA, GPU
  instancing with LODs, impostors and occlusion culling, static renderers as
  GPU instances, GPU skinning, asynchronous buffer uploads, shader
  hot-reload, a pipeline cache.
- **Effects (optional module):** sky and volumetric clouds, volumetric fog,
  bloom, particles, fire, weather, day/night, water, colour grading,
  screen-space GI and reflections, depth of field, photo mode.
- **World:** streamed procedural terrain with biomes and stamps, foliage
  layers with promotion to interactive objects, GPU grass, LOD chain building.
- **Gameplay:** interaction ("press E"), building placement with snap points,
  placement boxes and fittings, marker nodes in imported models
  (`SNAP_*`, `BOX_*`, `EXCL_*`), inventory, proxy sets (thousands of simple
  things as data, promoted near the player).
- **Physics (Jolt):** rigid bodies, character controller, joints, collision
  layers and surfaces, raycasts and shape casts.
- **Animation:** skinned glTF, crossfades, layers, events, two-bone, foot,
  look-at and aim IK.
- **Navigation:** tiled navmesh building and agents (Recast / Detour).
- **Audio:** 3D sources, buses, zones with muffling, music moods, ambience.
- **UI:** retained-mode game UI (`ve::ui`), ImGui debug overlay.
- **Networking:** host-authoritative co-op foundation (sessions, object and
  transform replication, requests to the host).
- **Editor:** hierarchy, inspector, gizmos, undo, terrain tools, prefabs,
  Play / Stop.
- **Platforms:** Linux (GCC, Clang) and Windows (MinGW-w64 GCC, Visual
  Studio 2022), checked by CI on Windows.
- **Tooling:** `tools/check_layering.py` enforces the module layering; the
  sandbox's autotest, editor test and two-process multiplayer test.

### Known limitations
See [docs/09-api-stability.md](docs/09-api-stability.md) for the areas still
expected to change (multiplayer gameplay through the host, world streaming)
and the roadmap's known issues.
