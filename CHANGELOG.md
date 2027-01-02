# Changelog

What changed in each tagged version of vulkan-engine, for people building a
game on it. The rules for what may change between versions are in
[docs/09-api-stability.md](docs/09-api-stability.md).

Every breaking change to a stable API gets an entry under **Breaking**, with
what to change in game code. Games should pin a version (a tag) and update on
purpose: see "Pin an engine version" in [templates/game/README.md](templates/game/README.md).

## [Unreleased]

### Breaking
- **`ParticleEmitter` and the flames of `Fire` run on the GPU** with the particles of effect files. Their fields and scene files
  stay as they are. Gone: `ParticlePass` and the pass name "Particles" (`EffectSpritePass`, "Effect particles", draws them),
  `vfx::Effects::particles`, `ParticleEmitter::particles()` and `drift()` (`alive()` counts them), and
  `ParticleSettings::collisionDistance` (they collide all along their way). `maxParticles` is 65,536 at most.
  Tests: `world.scene_emitter`, `render.effects_in_view`, `effects.rain_roof`.
- **Levels of detail and impostors are settings of the model**, no longer of each plant, grass or spline that uses it. A
  `.model` file has `lodSwitches` (the screen sizes levels change at) and `meshLevels` besides `autoLods` and `impostor`.
  Gone: `FoliageType::lodMode`, `lodThresholds`, `autoLods`, `impostor`, `meshLevels`; `GrassLayer::lodDistances`;
  `SplineInstancer::impostor`; `LodVariant::impostorSettings` (now `settings`). Move a project's values into its models
  once with `python tools/convert_lods.py <project>/assets` (`--check` only says what it would do; it reports models whose
  users disagreed, and which value it took). Files with the old fields still load, without them, and the log says so.
  Plants are made anew when their model's settings are saved, and packages contain the `.model` files. In code:
  `lodChainOf()` (`LodModel.hpp`) gives a model variant's chain. Test: `world.foliage_model_lods`.
- **Terrain sectors cook again** once (the ground under roads at rivers changed: see Fixed).
- **Music moods and ambient layers are files that scenes share**, no longer components on objects. A scene has one
  `MusicPlayer` (`moods`, the `mood` it starts with) and one `AmbiencePlayer` (`layers`), which list `.mood` and `.ambience` files.
  Convert the scenes of a project once with `python tools/convert_audio.py <project>/assets` (`--check` only says what it
  would do): they sound the same. In code: `MusicMood` and `AmbientLayer` are plain structs now (the files' content;
  `MusicMoodDesc` is a deprecated name of the former), and the class behind `audio().music()` is `MusicSystem`, as `MusicPlayer` is the
  component: `auto&` needs no change. To change the music: `ve::MusicPlayer::find(scene())->setMood("Night")`, `pushMood`,
  `popMood`; `AmbiencePlayer::setLayerOn("Crickets", false)`. Tests: `audio.scene_music`, `audio.scene_ambience`.
- **Sub-biomes override a biome in general**, instead of scaling grass and trees by fixed fields. `TerrainSubBiome::foliage` and
  `grass` are lists of `SubBiomePlant` (a plant, or `"*"` for all others; its density here, or times the biome's; grass
  height), which replace `foliage`, `layers`, `grass`, `grassHeight`, `extraFoliage` and `extraGrass`. Files with those keys
  are still read, and saved in the new form; a density of `extraFoliage` is no longer added to the biome's but is the density
  there. Where sub-biomes overlap, later ones in the Terrain's list go over earlier ones. `TerrainData::foliageDensity()` and
  `grassDensity()` instead of `foliageFactor()` and `grassFactors()`; `ground(layer)` instead of `biomeTextured()` and
  `biomeMaterial()`. What a sub-biome can do now is under Added.
- **Savanna's `SAVANNA_BACKLIT` and "Backlit leaves" setting are gone**: they were a second switch for
  `RendererSettings::translucency`, which every game has in `VideoSettings` ("Light through leaves") and as `VE_TRANSLUCENCY`.
- **Biomes, sub-biomes, foliage and grass are files that scenes share**, no longer part of a scene. A Terrain lists
  `.biome` and (new) `.subbiome` files, and grows the `.foliage` and `.grass` files they list by itself. Convert the
  scenes of a project once with `python tools/convert_biomes.py <project>/assets` (`--check` only says what it would
  do): they look the same afterwards. An older scene loads without its biomes and plants, says so, and keeps the
  data. `BiomeVegetation` is gone; `Foliage`, `FoliageType` and `GrassLayer` can't be put in a scene or created in the
  editor, only by code. Use `Terrain::foliage()` for the terrain's; `FoliageEdits` belongs on the Terrain, and the
  Foliage settings are `Terrain::foliageMargin`, `foliageCellSize`, `foliageFocus` and `foliagePreload`.
  In code: `foliageToJson()`, `applyFoliageJson()`, `grassToJson()` and `applyGrassJson()` (`TerrainPlants.hpp`)
  instead of `BiomeVegetation`'s, `TypeBuilder::codeOnly()` for types a scene can't have. A sub-biome can add plants
  (`extraFoliage`, `extraGrass`). Editor: Biomes, Sub-biomes and Plants by hand in the Terrain's tools, New sub-biome
  in Assets. Tests: `world.biome_files`, `panels` in `tools/test_editor.py`.
- **Terrain maps (moisture, distance to water, flow, shade, slope, water depth) are baked in the editor**; a game
  never works them out. Open each scene whose plants have `environment` rules and press **Bake maps** (Tools panel,
  with the terrain selected), or run `vecook --world-only --world <scene>` after setting `Terrain::mapsFolder`. Until then
  those rules count as met everywhere. `Terrain::mapRiverArea`, `mapWetDistance`, `mapRainfall` and `mapShadeRadius` are
  now `"maps"` in world.json or settings.json beside the maps. `Terrain::maps()` can be null; `mapsInUse()`,
  `TerrainMaps`' constructor, `cookSector`, `sectorStamp`, `sectorCurrent`, `sectorsComputed` and `globalCooked` are gone:
  use `bakeTerrainMaps()` and `TerrainMaps::open()`. Baking land in the World Builder bakes them too, one file per 256 m
  chunk. Tests: `world.environment_maps`, `panels` in `tools/test_editor.py`.
- **`veditor` is a native desktop program now** (Qt 6.5 or later; see Added). It has everything the ImGui
  one had and takes the same arguments. Without Qt it isn't built.
- **The F2 editor panels are gone.** `ve_editor` has no hierarchy, inspector, asset browser, pickers, menus or
  World Builder window of its own any more: a program that installs it gets the gizmo, tools in the view and the
  operations, and F2 does nothing without a host. Make scenes in `veditor`, also for a game with its own `main()`.
  Removed: `Editor::showAssetBrowser`, `assetBrowserVisible`, `pickAsset`, `pickSavePath`, `pickerOpen`,
  `showRiverProfile`, `closeAsset`, `addWindow`, `showWindow`, `windowTitles`, `windowOpen` (`addDocument` has
  unsaved changes asked about), `EditorHost::fileMenu` and `menus`, `ve::worldbuilder::install`.
- **`savanna` is no longer a program.** The demo game is a project (`sandbox/`): open it with
  `veditor sandbox`, play it with `veplayer sandbox [--scene <file>]`. `VE_BUILD_SANDBOX`,
  `SAVANNA_AUTOTEST`, `SAVANNA_EDITORTEST`, `SAVANNA_STREAMTEST`, `SAVANNA_SCENE`,
  `SAVANNA_SHADOW_*` and `tools/nettest.sh` are gone. `tools/test.py` has no suites any more:
  the engine is tested in the testbed, which got the checks only savanna had (`world.*`,
  `audio.*`, `gameplay.*`, `scene.*`, `net.session`, `nav.agent`, `physics.layers`, lighting...).
- **The editor is no longer part of the engine.** It is a library of its own,
  `ve_editor` (`editor/`), so games don't carry it. `EngineConfig::enableEditor`
  is gone, and F2 does nothing in a game. Remove the setting;
  use `ve::Editor::of(engine)` where you used `engine.editor()` (which now
  returns the small `ve::EditorHook`). The installed and prebuilt engine packages
  don't have it: use the standalone editor with those.
- **Gran Turismo 7 is the standard tonemapper.** `vfx::ColorGradingSettings`
  starts with `Tonemapper::GranTurismo7` (was `AcesFitted`), so
  `ColorGradingPass` and `neutral()` look different (`sunBleached()` does not:
  it sets its own). To keep the old picture set
  `settings.tonemapper = Tonemapper::AcesFitted`. In the sandbox `SceneLook`
  grades by default with it, scenes without a `SceneLook` do too
  (`SAVANNA_GRADE=0`: plain ACES), and the scenes that used AgX or a view LUT
  moved over. Test: `render.village_bar`.
- **Grass is culled on the GPU.** `draw.custom` of a grass draw is now (tile
  size, clumps per full tile), and which clump an instance is comes from the
  visible list, two words each. Custom grass vertex programs that call
  `veGrassClump(m)` need no change; ones that worked the clump out of
  `gl_InstanceIndex` themselves call it instead.
- **`ve::Vertex` is 68 bytes** (was 64): it ends with four painted wind
  weights, `glm::u8vec4 wind`, at shader location 5, and
  `Vertex::attributes()` returns six entries. Code that builds vertices by
  member is unaffected. Shaders that read vertex buffers themselves step 17
  words a vertex (was 16 floats; the engine's `skin.comp` and
  `ve_raytracing.glsl` are updated), and anything that stored raw vertices on
  disk must be rebuilt (cooked models recook by themselves).
- **Texture slots 13 and 14 of the standard material layout are the
  retro-reflection mask and the parallax height map**, so custom material
  shaders and `.material` files get slots 5-12 for their own textures (was
  5-14). **`GpuDecal` is 144 bytes** (adds
  `parallax`); shaders that declare their own copy of the decal struct must
  add the `vec4 parallax` after the existing fields.
- **`LodModel::cooked` is a list** (one entry per model read that has cooked
  levels or an impostor), since a path can now name several models. Code that
  tested it as a pointer tests `!cooked.empty()`; `LodVariant::cooked` is
  unchanged.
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

- **`veGroundBounceVisibility(s, covered)` (ve_lighting.glsl) takes a second
  argument**: how much the surface is under a roof (1 - `veOpenAbove` of a
  point just off it; 0 = in the open or not known, which is how it behaved
  before). A custom shader that calls it itself passes that;
  `veAmbientGround(s)`, which most use, is unchanged.
- **A material has 16 `vec4` parameters, where it had 12: `GpuMaterial` is
  320 bytes (was 256).** `kMaterialParamCount` is 16 and `VeMaterial::params`
  in `ve.glsl` has 16 entries. The standard layout keeps params 12 to 15 for
  itself (12.x is the glass switch, see Added); a custom shader's own inputs
  stay in slots 4 to 10. Shaders that include `ve.glsl`, material files and
  code that goes through `Material` need no change. What must follow is
  anything that repeats the struct or its size by hand: a shader with its
  own declaration of the material buffer, a tool that reads the buffer back.
- **Set 0 has one more binding, 17: `veDirShadowDepth`** (see Added). The
  renderer makes the layout and `ve.glsl` declares the binding, so only a
  shader that declared something of its own at set 0, binding 17 has to
  move it.

### Changed
- **The editor's words and layout.** Every component, asset, panel, menu and dialog was gone over: plain names, units shown in
  the fields, a tooltip on every field, and groups that open and close, with rarely used settings under Advanced.
  How to write them, also for a game's own components: [docs/32-editor-text.md](docs/32-editor-text.md). Names in scene files
  didn't change. New: `FieldRef::label()`, `unit()`, `header(text, closed)`, `TypeBuilder::title()`, `about()`.
- **Numbers in the editor are ones people can picture.** Angles are shown in degrees, slopes as angles and noise frequencies as
  sizes in meters; a 0 that means something says so ("Off", "Automatic"); fields without effect are greyed out. What is
  stored didn't change. New: `FieldRef::radians()`, `asSlope()`, `asSize()`, `zero()`, `usableIf()`,
  `alongGround()`, `structure()`, `notSaved()`. Tests: `scene.fields_shown`,
  `panels` in `tools/test_editor.py`.
- **Changed fields have a reset button** in the inspector and the Asset panel, and a component's menu resets or removes it.
  The transform tools and snapping have a menu of their own, and there is a Help menu with every shortcut.
- **Buffer addresses are always on** (`Device::bufferAddress`; every Vulkan 1.3 device has them).
  `DeviceOptionalExtensions::bufferDeviceAddress` is gone: remove it where you set it.
- **Everything the build downloads is pinned to exact content**: libraries by SHA-256 or commit, GitHub actions by commit,
  the Windows build's Vulkan SDK and `aqtinstall` by SHA-256. A download that differs stops the build. The engine package
  has a `SHA256SUMS`, and the build's summary gives the download's SHA-256. The Windows build uses Vulkan SDK 1.4.363.1
  (1.3.296.0 can't be downloaded any more). Check: `tools/check_pins.py`.
- **Particles and fires out of the camera's view aren't drawn**: they no longer cost sorting and vertex work, or take the place of
  nearer ones once there are more than `ParticlePass::kMaxInstances`. New: `ParticlePass::drawn()`, `FirePass::drawn()`. Test:
  `render.effects_in_view`.
- **The tests no longer read the demo game.** The testbed and `tools/test_editor.py` make the worlds, models and sounds
  they need; the editor's `savanna` check is now `project`, on a new project. Gone, unused: `AudioBus::appliedLowpass`
  (internal). Tests: `render.creatures`, `worldgen.*`, `project` and `panels` in `tools/test_editor.py`.
- **The sandbox's jungle plants are lighter** ([docs/20-jungle-foliage.md](docs/20-jungle-foliage.md)): level 1 has 31
  to 81 % fewer triangles and level 2 up to 78 % fewer (the two palms' a little more), with the same silhouettes (`Level` in
  `tools/blender/jungle/plants.py`), leaf cards follow their leaf's outline, the three leaf atlases are one
  (`jungle_leaves`, 42 % fewer texels at the same detail, `pack.py`), and tree impostors take a quarter of the memory. At 1080p on
  an RTX 5070 Ti Laptop the jungle takes 9 to 17 % less GPU time and 0.25 to 0.5 GB less video memory. The jungle
  tree, palm and fern of `tools/foliage` got the same, for River Basin's jungle (7 to 8 % less GPU time).
- **Dense vegetation draws much faster**, with and without ray tracing (docs/01-architecture.md 5.6, 5.6a, 5.6b):
  - Impostors, and the game's own fragment programs in `.material` files and grass, go through the depth pre-pass. The game's own need
    the marker `// @ve-light-visibility`, which says they drop the pixels the built-in program drops; the log names a
    grass without it. If yours has the marker and discards more than that, take it out. Test: `render.depth_prepass`.
  - `RendererSettings::rayTracingMicromaps`: opacity micromaps let rays pass the holes of leaves without a shader, on GPUs that have them.
    Env `VE_OPACITY_MICROMAPS`. Test: `render.ray_traced_micromaps`.
  - `RendererSettings::shadowFarInterval`: far shadow cascades are drawn every second frame, in turn, the sky
    visibility map every fourth; 1 draws all of them every frame. `RenderStats::shadowViewsKept`. Test: `render.far_shadow_interval`.
  - Motion vectors skip hidden pixels before their shader runs.
  - `RendererSettings::shadowViewOnly`: without ray tracing, the near shadow cascades hold only what can fall into the
    view. Shaders of your own that look the sun's shadow up far outside the view (`veDirectionalShadow` on points that
    aren't on screen) find it dark there: switch it off, or use the cascades from `shadow.w` on. Env `VE_SHADOW_VIEW_ONLY`.
    Test: `render.shadow_view_only`.
  - Ray-traced sun shadows share their rays between neighbouring pixels (`veRtDirectionalShadowShared`).
  - Shadow casters with translucent leaves read fewer textures: `veStandardShadowCaster` does what `veStandardCutout` and
    `veStandardShadowTransmission` do together. A shadow shader of your own that calls both still works; calling it instead is faster.
  - `Renderer::FullscreenPipelineDesc::vertex` and `depthWrite`: passes that cover part of their target, or write depth.
- **Other looks of a plant (`FoliageType::states`) get no impostor** from the type's `impostor`: they are drawn as meshes at every
  distance. Each took as much video memory as the plant's own. A model whose `.model` file has `"impostor": true` keeps it.
  Test: `world.foliage_model_lods`.
- `VE_BENCH` prints the triangles instances draw, per LOD and in shadow maps (`InstanceStats::trianglesLod`, `trianglesShadow`).
- **Play (F2) in `veditor` plays in the editor's view**; **Play standalone** (Shift+F2, Game menu, toolbar) runs the
  game in a window and process of its own, as Play did before. A game's own Quit (`Engine::quit()`) now only stops
  playing instead of closing the editor and losing unsaved work, and Stop puts `Time::timeScale` back. New:
  `Engine::onQuitRequested`, `Editor::exitProgram()`. Tests: `edit`, `panels` and `savanna` in `tools/test_editor.py`.
- **Ray-traced light sees materials as they are**: shadow rays pass through translucent leaves (their share of the light, as
  shadow maps do), metals and the ground's textures have their colours in reflections and bounced light
  (`RayTracedSurface::Terrain`). Test: `render.reflected_materials`.
- **Screen-space and ray-traced reflections are as strong and as coloured as the surface mirrors**: gold mirrors golden and
  nearly fully; before, every surface mirrored like plastic. Scenes with metal look different with `ScreenSpaceReflectionsPass`.
- **DLSS and FSR sample textures one mip sharper** (`upscaleTextureBias`, -1), as their makers ask; 0 is what it was.
- **A changed heightmap or biome map outdates only the cooked sectors it reaches**, not every sector of the world:
  a sector's stamp counts the samples under it plus a margin, and those along the rivers and roads that reach it.
  Every sector of a terrain with a heightmap or biome map cooks once more after this update. `TerrainHeightmap::areaHash`,
  `sampleHash` are new, and a `TerrainHeightmap` can't be copied any more; code that fills `TerrainData::Cooking` itself
  no longer puts those images in `shapeHash`. Baking a world over an older bake keeps heights that are one 16-bit step
  from the old ones, so ground that only rounds differently isn't cooked again. Tests: `world.image_sectors`,
  `worldgen.rebake`.
- **Music only plays in the game**, not in the editor's Edit mode; ambience and placed sounds play in both. The editor
  is silent while the game runs in its own window. New: `MusicPlayer::setHeld`, `reset`, `AudioSystem::setPaused`,
  `restart`, `kToolBus`, `AmbientLayer::playing`. Test: `edit` in `tools/test_editor.py`.
- `FieldInfo::assetList` is replaced by `FieldInfo::list` (`FieldRef::assetList` works as before).
- CI runs for pull requests only, not for pushes to a branch as well.
- **No shore foam unless a water body asks for it.** `WaterLook::shoreFoam`
  defaults to 0 (was 0.5): still and slow fresh water has no foam at its
  edge. Bodies saved in a scene keep their value; one that relied on the
  default sets `shoreFoam` (1 = a plain line). What it draws changed too:
  thin foam from the sheet, mostly where the water is fast.
- **Splashes and wakes foam differently.** `WaterSurface::splash` reaches
  full froth at strength 0.25 (was 0.5), a moving `WaterDisturber` leaves half
  the foam it did, and `WaterSimPass::foamDecay` is 0.45 /s (was 0.35).
- **Caustic lines keep a white core.** The colour split of the caustics
  (`WaterLook::causticDispersion`) is limited to a fraction of a line's
  width, so deep water no longer shows three separate red, green and blue
  lines: a line is white with a warm edge on one side and a blue one on the
  other. Looks that relied on wide rainbow bands will read whiter.
- **The cloud layer draws separate, lumpy cumulus instead of soft round
  blobs.** `clouds.frag` carves the layer's shape deep between round lumps
  (which the light march sees, so they shade each other), makes the density
  full a little way inside the surface, and steps finely inside a cloud
  (coarse steps only through clear air). The same `coverage` now leaves more
  blue between the clouds (0.4 was close to overcast towards the horizon), and
  their bases are greyer; `detailStrength` scales how deep the lumps are
  carved (0.35 as before is the default look). Nothing to change in game code;
  a scene tuned to the old look may want a little more `coverage`.
- **Screen-space bounce and occlusion tell "met it" from "passed behind
  it".** `vfx::ScreenSpaceGIPass` marches its rays through the depth buffer,
  which says what is nearest the camera at a pixel and not how far back it
  reaches. A ray that was behind that surface by anything up to its own
  length (2.5 m) counted as having met it, and took its lit colour as
  bounce if the surface faced back along the ray. Two things follow from
  that, and both are changed (screen-space only: with hardware ray tracing
  the pass's hits are real ones):
  - *A surface lights only what lies in front of it.* A ray that rises just
    behind a sunlit board never met the board's lit face, but the board
    faces back along it all the same, so the ground under a deck glowed
    with the light of the deck's own front edge, and the shade a railing
    casts on a floor was filled by the balusters' lit sides. The bounce now
    also asks that the receiving point lie in front of the surface it comes
    from.
  - *Things are as thick as `ScreenSpaceGIPass::thickness` says* (new,
    0.5 m), measured along their normal. Deeper behind a surface than that,
    a ray passed behind something thin and goes on to what lies beyond: a
    wall 1.4 m behind a railing lost a third of its fill light to the bars
    and keeps it now. Measured along the normal, because along the view ray
    ground seen at a low angle is metres "behind" itself a hand's breadth
    down: such ground is still met (and was missed before, where the
    distance came to more than the ray's length).

  What changes in a scene: shade behind and under thin sunlit things is
  darker and no longer takes their colour; walls, floors and ground seen
  through railings, posts, fences, branches and grass keep more of their
  fill light. Bounce between surfaces that face each other (a floor and a
  wall, ground and a crate) is as before. To get the old occlusion back,
  set `thickness` to `radius`; below the longest step of a ray (about
  `radius / steps * 2`) rays start to slip through solid things. Cost: a
  normal lookup and a position for every ray sample that is behind the
  depth buffer, where a ray used to need them once, at its hit, and rays
  that go on past thin things take more samples. Single frames of the
  homestead scene on a software rasteriser took 90 ms before and 131 ms
  after at full size and 18 to 31 ms before and 27 ms after at half size,
  so the difference is within what such frames vary by; it is unmeasured on
  a GPU. `SAVANNA_AUTOTEST` has a picture check for each: a board with a
  glowing face a forearm above a floor (the floor behind it, seen under it,
  gets 0.2 % of the bounce the floor in front gets; 60 % without the new
  test), and a wall behind a row of bars (56 % brighter than with the
  thickness at the rays' length).
- **The thin G-buffer's roughness can be negative.** `SceneNormal.w` was the
  roughness, with 0 for a pixel nothing wrote. A surface drawn with
  `veGBuffer(N, roughness, true)` (the standard material with vertex
  occlusion, see Added) now stores it negative, which tells the passes that
  add bounce light and occlusion to leave the pixel alone. A custom pass
  that reads the roughness takes `abs(w)`; one that tests `w == 0.0` for
  "nothing drawn" needs no change, and nothing is negative in a scene that
  doesn't use the option.
- **`VeSurface` (ve_lighting.glsl) has a new member, `microShadow`.** Shaders
  that start from `veDefaultSurface()` need no change. A shader that declares
  a `VeSurface` and fills it member by member should add
  `s.microShadow = 0.0;` (0 = the lighting as before).
- **The terrain's parallax relief reaches further through a long lens.** It
  used to fade out between 10 and 18 m whatever the field of view, so ground
  seen through a scope or a telephoto camera was flat however large it was on
  screen. The distances now grow with the magnification past a 60 degree
  field of view (51 m at 23 degrees); at 60 degrees or wider nothing changes.
- **The sandbox draws the sun's contact shadows** (`vfx::ContactShadowsPass`,
  see Added) in every scene: grass, stones and posts are darker where they
  meet the ground. `SAVANNA_CONTACT_SHADOWS=0` or a scene's
  `SceneLook.contactShadows` 0 gives the old picture.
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

- **A render pass can be removed and added again.** Its textures' names stayed taken, which ended the program with
  "texture already exists": on entering photo mode a second time without a depth of field pass, and on reloading
  game code that makes graph textures. Test: `render.pass_added_again`.
- **Images named `*_nor_gl` load as normal maps** (also with a size after it, as
  Poly Haven names them); they used to load as colour, with a warning, and bent
  every normal. A project that worked around it with a `.texture` file keeps it.

### Added
- **AI agents can work the editor**: `vemcp`, an MCP server next to `veditor`, gives an agent such as Claude Code everything
  the editor does: scenes, components, assets, terrain, the World Builder, code builds, Play and packaging, with undo, and pictures
  and videos of the scene and the running game; also without a window. Off until `veditor --mcp on`; only programs of your own
  account can connect, and nothing of it is in packaged games. New commands, panels, types and fields are there by themselves.
  [docs/33-ai-agents.md](docs/33-ai-agents.md). Tests: `agents`, `mcp`, `mcp_allowed` in `tools/test_editor.py`.
- `Renderer::readFrame()` gives the next frame's pixels to a function, `PhotoCaptureSettings::done` a photo's; `log::history()` has the
  newest log lines; `Engine::setFixedFrameTime()` makes every frame take the same game time. Tests: `render.read_frame`, `core.log_history`.
- `Editor` for programs: `beginGroup()` / `endGroup()` / `cancelGroup()` make several changes one undo step, `view()` / `setView()` /
  `frameSelection()`, `pickObject()`, `brushTerrain()`, `placePlants()`, `erasePlants()`. Tests: `editor.scripted*`.
- **Grass mixes several meshes**: every model in `GrassLayer::mesh` ("a.gltf | b.gltf", or the variants in one file) stands
  in the field equally often, where only the first one did. The tallest is as tall as the heights say, the others in
  proportion. A grass whose file holds several variants shows them all now. In code: `GrassLod::variant`,
  `GrassPass::variantCount()`. Test: `render.grass_variants`.
- **Effect files and an effect editor**: sparks, dust, splashes, lights, marks and sounds that play together, made
  without code in `vfxeditor`, a window of its own: a timeline, the values, and the effect playing on a small stage by day,
  evening or night, with a wall or water if wanted. The editor opens it for an effect file. Place one by dragging it into the scene
  (`vfx::EffectPlayer`) or play it with `vfx::play(file, position, {.direction = normal})`. Particles live, collide and are
  sorted on the GPU, glow, take the scene's light or look wet, and can leave stains. Six examples to start from. A game adds
  its own layers and modules by registering a class: [docs/31-effect-files.md](docs/31-effect-files.md). Tests: `effects.*`,
  `audio.effect_sound`, `effects` in `tools/test_editor.py`.
- **Curves and gradients as fields** (`ve::Curve`, `ve::Gradient`), drawn in the editor; `FieldRef::fromTo()` for ranges;
  `TypeBuilder::kindOf<Base>()` with `TypeRegistry::kindsOf<Base>()` and `makeKind<Base>()`; `TypeRegistry::version()`.
  Test: `effects.curves`.
- **Data files can be dragged into the view** if their type names a component (`AssetTypeInfo::component`, `field`).
- **Decals can follow an object and change**: `DecalSystem::follow()`, `setLook()`. Test: `effects.layers`.
- **Smoke and fire volumes in effect files**: the Volume layer, simulated on the GPU, recorded the first time and played
  from then on, or simulated live with wind. They throw shadows (`Renderer::setSunFilter`, for any pass that dims the sun)
  and have motion vectors. Tests: `effects.volume*`.
- **Smoke that an effect's own lamps light**: `lampLight` of a Volume layer (0, the usual, is off), for a flare in its smoke
  or a fire under pale smoke (`signal_smoke.effect`, `smoky_fire.effect`). In code: `EffectRun::lamp()`,
  `EffectInstance::lamps()`. Test: `effects.volume_lamps`.
- **Explosions**: effect layers for debris, trails, camera shake, events and other effects, and examples of a grenade and a
  barrel. Tests: `effects.debris`, `effects.trail`, `effects.moments`.
- **`vfx::impact()`** plays what an impacts file (`.impacts`) says for the surface that was hit, and
  **`vfx::playForEveryone()`** plays an effect for every player. Tests: `effects.impacts`, `net.session`.
- **Water in effects**: the Splash layer, particles that end on water, `vfx::waterImpact()` for shots into it, and
  **`vfx::WaterWake`**, the wake and spray of a hull. The sea (`vfx::Water`) has ripples, foam and wakes like rivers and
  lakes. `ve::waterAt()` and `ve::waterCrossing()` know it too. Shaders have 16 global parameters (were 8).
  Tests: `effects.water_hits`, `effects.wake`.
- **Effects over an area**: `vfx::AreaEffect` plays an effect file all over ground that a game marks in its `vfx::Area`, and
  tints it, makes it glow or lays its grass low (`Renderer::setGroundLook`, `ve_ground.glsl`). Particles can face
  *Upright*, and there is a *Flame* picture. Tests: `effects.area`, `effects.area_plays`, `effects.area_ground`.
- **Effects quality**: `RendererSettings::effectsQuality`, a choice in `VideoSettings`, sets what effects may cost the graphics
  card. Over it, `vfx::EffectBudgetPass` makes the smallest give way first. Test: `effects.budget`.
- **Convert to effect file**, a button below a `ParticleEmitter` or `Fire` in the inspector (`vfx::effectOf()` in code).
  Test: `effects` in `tools/test_editor.py`.
- **Savanna's grass burns**: light it with G. The fire follows fuel, wind and slope, stops at bare ground and water, hurts, and
  leaves black ground that grows back; it is saved and the same for all players.
- **`Camera::viewOffset`, `viewTurn`**: move the view without moving the camera's object. Test: `effects.moments`.
- **3D textures in the render graph** (`GraphTextureDesc::depth`), and `ve_storage.glsl` to write to storage images from
  compute shaders by bindless index. Test: `effects.volume`.
- **Preview window** in the editor: one model, plant, grass, prefab or material on its own (**Preview** in the Assets panel). Turn
  it, move it away and see which level or impostor the game draws there, where each level ends and what it costs, or look
  at any level closely, with its triangles' edges if you like (**Wireframe**). In code: `ve::ui::PartsRenderer`. Tests: `render.parts_preview`, `panels` in `tools/test_editor.py`.
- **Listen in the Assets panel is a player**: pause, stop, and a slider to any place in the sound. It never plays twice at
  once, and ends when another file is selected. In code: `ve::ClipPlayer`. Tests: `audio.clip_player`, `panels` in
  `tools/test_editor.py`.
- **A button in each field that names an asset goes to it**: shown in the Assets panel, and opened if it is a file edited in
  the editor. Also in lists, and for biomes and sub-biomes by name (`FieldChoice::asset` for choices of your own).
- **A `TerrainMask` can lay a biome** (`biome`), not only a sub-biome: a patch of jungle in the savanna. **Lay** next to each
  biome in the terrain's Tools makes one. Test: `world.biome_mask`.
- **Roads take on the land's colour**: `TerrainSpline::landTint` (0..1) tints the road's material towards the ground beside
  it, so one dirt road looks different in the jungle and in the savanna. The material needs `vertexColorWeight` 1. In code:
  `TerrainData::landColor()`, `AssetManager::averageColor()`. Test: `world.road_tint`.
- **Kinds of assets of a game's own**: `TypeBuilder::asset({.extension = ".weapon", .title = "Weapon"})` makes a registered struct a
  kind of data file. The editor lists, makes and edits its files, also for types in a project's `code/`, and
  `ve::assetData<Weapon>(path)` reads one (docs/03-conventions.md). Tests: `assets.data_types`, `code` in `tools/test_editor.py`.
- **Sub-biomes: a ground, a place and a parent of their own.** `ownGround` gives one its own colours and ground material;
  `parent` keeps it inside one biome; with a `coverage` it lies by itself, by height, slope and patches. It can replace
  all of the biome's foliage or grass (a clearing) or change single plants. Editor: a form for it, and **Lay** in the
  terrain's Tools makes an area. Test: `world.sub_biomes`.
- **Show where it grows**: the terrain's Tools colour the ground by where a biome, a sub-biome, a plant or a grass is
  expected, by all its rules. In code: `Terrain::spread()`, `Terrain::setOverlay()` (any picture over the ground),
  `FoliageSystem::expected()`. Tests: `world.sub_biomes`, `panels` in `tools/test_editor.py`.
- **`environment` rules of plants can be turned round**: `"!moisture:0.7..1"` keeps a plant off wet ground. The editor has a row for
  each rule (within / not within, from, to, softness) instead of a line of text; your own fields get that with
  `FieldRef::ranges()`. Test: `world.environment_maps`.
- **New assets by category**: right-click in the Assets panel, or Assets > New, has a submenu for each category.
- **Meshes as decals**: materials in Ground mode have a depth bias, so a mesh may lie exactly in the surface it marks.
  `ShaderDesc::depthBias` and `PipelineBuilder::depthBias()` for shaders of your own. Test: `render.mesh_decal`.
- Savanna's river basin: two patrols and two travellers walk its roads (`Squad`, `Route`), and egrets and other birds fly over (`Flock`).
- **HDR output**: `RendererSettings::hdrOutput` shows the picture in HDR on displays in HDR mode (HDR10, or scRGB where that
  is all there is): lamps, fire and the sun go past white up to the display's peak, the rest stays as bright as in SDR.
  Off by default, and the SDR picture wherever it can't run (`Renderer::hdrActive()`, `hdrStatus()`): it follows the
  system's switch when the window gets the keyboard back. `hdrPeak` (0 = what Windows says of the display),
  `hdrSceneWhite`, `hdrInterfaceWhite`. Every tonemapper, LUT and view LUT works with it; Gran Turismo 7 natively. DLSS
  Frame Generation runs on HDR10. Photos stay SDR pictures. Shaders: `ve_display.glsl`, `frame.display`. Env `VE_HDR`,
  `VE_HDR_PEAK`. In video settings and Savanna's settings. Custom passes that draw into `Renderer::backbuffer()` with a
  pipeline of their own: its format is `backbufferFormat()`, no longer the swapchain's, and changes when HDR goes on or off
  (`FullscreenPass` sees to it). Tests: `render.hdr_output`, `render.frame_generation_hdr`.
- **DLSS Frame Generation**: `RendererSettings::frameGeneration` frames made up between every two rendered ones (RTX 40: one,
  RTX 50: several), shown evenly spaced. Off by default and wherever it can't run. Needs `nvngx_dlssg` next to the
  program (copied with `VE_DLSS_SDK_DIR`). Env `VE_FRAME_GENERATION`. Test: `render.frame_generation`.
- **Low latency**: `RendererSettings::lowLatency` (Off, On, Boost): NVIDIA Reflex, or on other GPUs a wait for the frame
  before. A program with a frame loop of its own calls `Renderer::beginInput()` before it reads the input. Env `VE_LOW_LATENCY`.
- **`Upscaler::Auto`** takes the best upscaler a computer runs (DLSS, FSR, XeSS, else temporal). Test: `render.upscaler_auto`.
- `RendererSettings::dlssRayReconstructionPreset`, `upscaleTextureBias`. In video settings: "auto", `frameGeneration`, `lowLatency`.
  Savanna's settings have ray tracing, Ray Reconstruction, frame generation, low latency, DLAA and Ultra Performance.
- **Layers in the World Builder**: a world's hills, erosion, dunes, rock hills and deltas are listed, added, reordered,
  switched off and changed there, with the biomes, features, heights and slopes each keeps to. Saving changes only those
  layers in `world.json`. In code: `LandEditor::setLayers()` and `addLayer()`, `ve/worldgen/RecipeLayers.hpp`.
  Tests: `worldgen.layers`, `panels` in `tools/test_editor.py`.
- **New worlds in the World Builder**: **New...** asks for a name, size and biomes, makes the world and, if wanted, bakes it
  and gives it to the open scene's terrain; **Use in the open scene** does that for a world there is. In code:
  `worldgen::createWorld()` (`NewWorld.hpp`). Tests: `worldgen.new_world`, `panels` in `tools/test_editor.py`.
- **Set up streaming in the World Builder**: lists the scene's objects that can stream, and splits the scene into one file
  per 256 m around them in one undo step (docs/05-editor.md, "Big worlds"). In code: `Editor::streamingCandidates()`,
  `setUpStreaming()`.
- **Lists and names in the editor.** Fields that hold several things ("a; b", "Savannah:1, Swamp:0.5") have a row
  for each, with files and names chosen from what there is, reordering and drops from the Assets panel. Fields that
  name a biome, a music mood, a bus, an object, a clip, a joint... are drop-downs. Scene files are unchanged. For
  your own components: `FieldRef::list`, `weights`, `texts`, `choices`, `choicesOf`, `objectChoices<T>()`,
  `biomeChoices()` (docs/29-game-projects.md, 6a). Tests: `scene.field_lists`, `panels` in `tools/test_editor.py`.
- **Game projects: larger games.** `"code"` in `game.veproject` names the folder with the
  project's sources (default `code`); `GameModule::registerContent()` registers what a game
  makes in code before a scene loads or is cooked, `startScene()` picks the scene to start in;
  `maxInstances` and `maxVisibleInstances` ("Memory limits") are project settings, used
  when packaging too. Heightmaps, biome maps and stamp images that scenes and prefabs name are
  packaged with them.
- The editor draws at most 30 frames a second while the game runs beside it, so the game gets
  the graphics card, and a scene without a camera opens above its ground, not at the origin.
- **The editor as a native desktop program** (`veditor`, Qt 6;
  docs/29-game-projects.md, 6a). Dockable and floating panels, menus, a toolbar and
  a remembered layout around the live view, with native panels: hierarchy, inspector,
  assets (pictures, search, import settings, drag into the view or onto a field), code
  (problems, build and game output), project settings, the asset editor (materials,
  biomes, plants), the World Builder, and the terrain, foliage, spline, river and
  probe tools.
  Built when Qt 6.5+ is found. Neither the engine nor a game uses Qt.
  New for programs that embed the engine: `ve::WindowHost` and
  `EngineConfig::windowHost` (draw into a window of theirs), `Engine::step()` and
  `finish()` (run it from their own loop), `Input::setCaptureHandler`, and
  `EditorHost::askUnsaved`, `askScenePath` with public editing operations
  (`Editor::beginChange`, `endChange`, `moveUnder`, `addComponent`, `createPreset`,
  `savePrefab`, `assetFiles`, `pointUnder`, `tools`...), and `AssetThumbnails::onPixels`. Headless captures
  follow the window's size. Test: `tools/test_editor.py panels`.
- **Game projects and a standalone editor** (docs/29-game-projects.md).
  A game is a folder with `game.veproject`, `assets/`, `code/` and `shaders/`:
  no `main()`, no CMake files. The editor builds the C++ in `code/` when you save
  and loads it into the running scene (registered fields are kept), lists compile
  errors, catches most crashes in game code, plays the game in its own process
  (`veplayer`), and packages one optimised program. Live code needs an MSVC build.
  New for games: `ve::GameModule` and `VE_GAME_MODULE`, `ve::GameProject`,
  `ve::runGame`, `ve::Process`, `Scene::setHookGuard`, `Engine::betweenFrames`,
  `RenderGraph::removePass`. Scenes keep the data of types no code registers
  (`ve/scene/MissingType.hpp`) instead of dropping it. Games with their own `main()`
  need no change. Tests: `project.*`, `core.process`, `tools/test_editor.py`.
- **A scene's own sky, clouds and fog**: `vfx::SceneEnvironment` (type `SceneEnvironment`), edited in the
  inspector and saved with the scene; in the editor, Scene > Environment. Fog density 0 now skips the fog pass.
- **Project settings** (the editor, Game > Project settings): effect passes, renderer options and the window, in
  `game.veproject`. `GameProject::renderer` replaces its `vsync` and `rayTracing`; new `passes`, `windowMode`;
  `vfx::addProjectEffects`, `vfx::projectPasses`. Older project files open unchanged.
- **Resolution and fullscreen while running**: `Window::setDisplay`, `display`, `resolutions`,
  `desktopResolution`, `displayNames`; `EngineConfig::windowMode`, `display`, and width / height 0 = the
  display's. `ve/app/VideoSettings.hpp` lists the renderer's options and saves a player's choices
  (`saveVideoSettings`, `loadVideoSettings`; `ve::runGame` loads them). Tests: `project.video_settings`,
  `tools/test_editor.py settings`. Fields can have a heading in the inspector (`FieldRef::header`).
- **Interface scale.** The editor and all ImGui windows follow the display's scaling with sharp text
  (`EngineConfig::uiScale`, `VE_UI_SCALE`, `UiLayer::setScale`; 0 = automatic). ImGui coordinates are
  interface units: convert window positions with `UiLayer::fromWindow()`. Test: `editor.ui_scale`.
- **Biome maps**: `Terrain::biomeMap` (with `biomeMapNames`, `biomeMapBlend`) places biomes from a painted
  image, one pixel value per biome, instead of by their rules. Terrains without one are unchanged.
  Test: `world.biome_map`.
- **World builder, first part** (`worldgen/`, `VE_BUILD_WORLDGEN`): `veworld bake <world folder>` turns a
  layout and a recipe (`world.json`) into an eroded heightmap for `Terrain::heightmap`, 8 km at 2 m, with
  dunes, kopjes and deltas, and a biome map for `Terrain::biomeMap`, in 5 to 8 seconds; `veworld preview` writes a shaded map. Library `ve_worldgen` (`ve::worldgen`); games
  don't link it. Example worlds and scenes: `river_basin`, `erosion_example`. Tests: `worldgen.*`.
- **World builder: the land is described, not painted**: `layout/land.json` lists terrain features (`valley`,
  `plain`, `hill`, `plateau`, `mountains`, `lake`, `area`) and biome regions with names and metres; masks can
  name a feature. Painted images still work. `veworld check` finds ways out of the map and biomes that are too small.
- **World Builder in the editor** (Window > World Builder): draw terrain features and biome regions on a map of
  the world, with the scene's rivers, roads and buildings on it; see the eroded ground a few seconds later; Bake, and
  the open scene takes it over. Library `ve_worldbuilder` (`ve::worldbuilder::WorldMap`).
  `LandEditor` and `Land::save` edit `land.json` from code. Tests: `worldgen.land_file`, `worldgen.land_editor`,
  `editor.world_builder`.
- **World builder: a first draft of rivers, roads and sites** (optional, `"network": true`), sketched in
  `layout/network.json`, fitted to the ground and written as one prefab to unpack into the scene. `veworld check`
  finds its steep roads, uneven sites and missing bridges.
- **Generated prefabs**: `prefab::reloadChanged(scene)` rebuilds the instances of prefab files that changed on
  disk, keeping their overrides (the editor does it once a second); `"generated": true` in a file makes `save`
  and Apply refuse it (`prefab::isGenerated`). Test: `scene.generated_prefab`.
  Guide: docs/28-world-builder.md.
- **Image stamps**: `TerrainStampShape::Mode::Image` adds the heights of a
  grayscale image to the ground (`image`, `imageSize`, `height`), turned with
  its object and reloaded when the file changes, so a sculpted landform can be
  set into any terrain ([docs/06-world.md](docs/06-world.md)). Test:
  `world.image_stamp`.
- **The savanna vista** (sandbox; [docs/21-savanna-foliage.md](docs/21-savanna-foliage.md)
  "The vista"): `scenes/savanna_vista.json`, a sunset composed to set the
  standard for the biome, with its land, written by
  `tools/blender/savanna/vista.py`.
- **Rivers and lakes are lit once per pixel** (`RendererSettings::surfacePass`,
  on by default; `VE_SURFACE_PASS=0`: off), instead of once for every small
  triangle of their tessellated surface that touches the pixel, and with one set
  of shadow rays instead of two. The same picture; at 1600x900 on an RTX 5070 Ti
  Laptop the tigerfish river goes from about 11 to 4.6 ms of GPU time and the
  savanna's from about 15 to 7 ms. Any transparent shader can take part with
  `ShaderDesc::surfaceFragment` / `surfaceShade`
  (docs/01-architecture.md 5.6a). `veEvaluateMatte` (ve_lighting.glsl) lights a
  rough surface for every albedo at once.
- **Depth pre-pass and light visibility pass** (`RendererSettings::depthPrepass`,
  on by default; `VE_DEPTH_PREPASS=0`: off). The depth of opaque meshes,
  terrain and grass is drawn first; `LightVisibilityPass` then works out the
  sun's, the lamps', the sky's and the ground bounce's visibility once per
  pixel, and the materials read it instead of tracing or sampling it for every
  triangle that touches the pixel. A shader takes part with
  `ShaderDesc::depthFragment` and the marker `// @ve-light-visibility`
  (docs/01-architecture.md, "Depth pre-pass and light visibility"). The
  homestead's hero view at 1600x900 on an RTX 5070 Ti Laptop: 75 ms of GPU
  time before, 9.7 ms with this and the next two entries. The visibility is
  that of the geometric normal: under a roof, a strongly normal-mapped surface
  (corrugated iron) gets a little less of the ground's bounce, and more evenly.
- **GPU culling of grass clumps** (`grass_cull.comp`): only clumps in view are
  drawn, and into each shadow cascade only those whose shadow falls into view.
  `InstanceSystem::addDraw` / `addCull` / `drawAdded` do the same for other
  generated geometry.
- Screen-space GI reads the surfaces' reflectance from a pass of its own
  (`lit_reflectance.frag`), which makes the ray-traced trace cheaper; contact
  shadows skip pixels the sun does not reach.
- **Shoals and flocks** ([docs/26-wildlife.md](docs/26-wildlife.md)):
  `ve::Flock` simulates (boids) and draws fish that follow a river or birds
  that fly along a spline, `ve::FlockThreat` and `Flock::startleAll` scare
  them. Tails and wings move in the vertex shader (`creature.vert`), without
  a skeleton. Sandbox: a tigerfish, a cattle egret and
  `scenes/tigerfish_river.json`; the player and gunshots scare them.
- **Moving instance groups** (`InstanceGroupDesc::moving`): instances that
  move every frame have motion vectors; `InstanceGroup::jump` places one
  without. Costs a second transform an instance.
- **Iridescence** in the standard material (`StandardMaterial::setIridescence`,
  `"iridescence"` / `"iridescenceThickness"` in `.material` files): thin-film
  colours in a metal's reflection.
- **`vfx::ParticleEmitter` is a scene type**: emitters can be placed in scene
  files and the editor. `ParticleSettings::sprite` (`Soft`, `Smoke`) picks a
  built-in picture, `ParticleSettings::prewarm` has smoke standing when the
  scene starts.
- **`GrassLayer::backlight`** (`GrassDesc::backlight`): how strongly grass
  glows against a low sun. 1 is the look it had.
- **`GrassLayer::bladeLight`** (`GrassDesc::bladeLight`): 1 lights grass as
  upright blades, which a low sun strikes square and shines through, instead
  of as the ground under it. 0, the default, is the look it had.
- **`GrassLayer::shadowLod`** (`GrassDesc::shadowLod`): grass casts its
  shadows from a simpler level of detail than the one seen, which makes tufts
  of real blades affordable in the shadow map.
- **`vfx::AtmospherePass::cloudOffset`** moves the clouds a sky starts with,
  and **`cloudWisps`** frays their edges (0, the default: crisp cumulus).
- **`vfx::AtmospherePass::sunClearing`** keeps the cloud layer off the sun: the
  degrees from the edge of its disc over which clouds draw back, so a low sun
  stays round in any weather. 0, the default, is the look it had. The sandbox's
  `SceneLook` has it.
- **`models/savanna/camp_thorn.gltf`** for the sandbox: a big old thorn tree
  to stand under, with a fluted trunk, heavy bent limbs shaped by hand and
  separate pads of leaves. It stands over the title scene's camp.
- **`vfx::VolumetricFogPass::surfaceDistance`**: how far off the haze in
  front of the land still grows, apart from the sky's `maxDistance`; 0, the
  default, is that. With several km each range of hills stands paler behind
  the last. The sandbox's `SceneLook` has it as `fogDistance`, and the haze's
  own colour as `fogTint`.
- **Flames and particles are drawn after the volumetric fog** and hazed by
  their own distance. Before, a pixel's haze went by the solid surface behind
  it, so smoke vanished in front of far hills and showed again over the sky.
  `FirePass` and `ParticlePass` moved to orders 52 and 53 of the Transparent
  stage. A pass of your own that draws see-through things there does the same
  with `VolumetricFogPass::front()` and `vfxFogInFront()` (`vfx_fog.glsl`).
- **`models/savanna/thicket.gltf`** for the sandbox: a closed evergreen
  clump, solid at every distance, for scrub seen from afar. The title
  scene's valley is grown over with it, rolls, and has five ranges of hills
  behind it.
- **Grass tufts of real blades** for the sandbox, `models/savanna/blades_red_oat`,
  `blades_thatch` and `blades_tussock.gltf` (`tools/blender/savanna/blades.py`):
  folded, drooping blades with vertex colours and no texture, four levels of
  detail. The title scene uses them.
- **A title scene for the sandbox** ([docs/27-menu-scene.md](docs/27-menu-scene.md)):
  the main menu stands over `scenes/menu_valley.json`, a camp on a hill above
  the homestead at sunset, and loads the world when a game starts. New
  autotest suite `menu`. The man's clothes and rucksack are simulated cloth
  with straps, buckles, flaps and seams, and three lights without shadows fill
  the shaded side of the camp and the yard.
- **Reflection probes, phase 1** ([docs/24-reflection-probes.md](docs/24-reflection-probes.md)
  section 10). A `ve::ReflectionProbe` component (or a `REFLECTION` marker
  node in a model) is a box whose inside reflects the room: chrome, glass,
  wet floors and polished wood mirror the window and the far wall instead of
  the sky or an `AmbientProbe`'s one colour. The engine captures the room
  once from the probe's point (base colour, normal, emitted light, distance:
  `PassKind::Capture`, one cube face a frame) and keeps lighting that cube
  with the current sun and sky, so the reflection follows the time of day
  without drawing the scene again; surfaces look it up box-projected
  (`veReflectionProbes`, called by `veAmbient`), blurred by roughness. The 16
  probes nearest the camera are kept (`RendererSettings::reflectionProbes`).
  The standard shaders and the terrain are captured; a custom shader opts in
  with `ShaderDesc::probeCapture`, `veViewProj()` and `veCaptureColor()`
  (docs/03-conventions.md). Lamps in the cube, ray-traced shadows for it,
  cooking, the open-world camera probe and diffuse light from probes are the
  later phases. `FrameGlobals` grew by the probe table.
- **Reflection probes, phase 2** ([docs/24-reflection-probes.md](docs/24-reflection-probes.md)
  section 10): lamps light the cubes (the 16 brightest for each probe, with
  their shadows, also when they reach nothing in view), the sun's shadow in a
  cube comes from the shadow cascades or from rays, metals are lit and reflected
  as metal, and a sealed room lets no sky in. `FrameData::probeLights` counts the
  lights gathered for probes too; the view's own come first and are counted as
  before. Testbed `render.probe_lighting`.
- **A furnished room in the homestead** (sandbox;
  [docs/16-homestead-in-engine.md](docs/16-homestead-in-engine.md) "The room"):
  `tools/blender/homestead/interior.py` adds scanned furniture, draped cloth,
  three lamps and the room's `ReflectionProbe` to `scenes/homestead_hero.json`;
  `scenes/homestead_interior.json` starts inside it.
- **The Gran Turismo 7 tonemapper** (`ColorGradingSettings::Tonemapper::GranTurismo7`,
  `gt7_tonemap.glsl`; `SceneLook.tonemapper` 8): the operator Polyphony Digital
  published at SIGGRAPH 2025, for SDR displays. Colours show as they are up to
  the highlights, and bright ones keep their hue before they burn out to white.
  Scenes keep their exposure. Test: `render.gt7_tonemap`.
- **`DayNightCycle::sunPathYaw`** turns where the sun and moon rise and set.
  Test: `render.sun_path`. `SceneLook` (sandbox) has `sunDiskSize` and
  `sunDiskBrightness`, and `scenes/homestead_sunset.json` shows all of it
  ([docs/16-homestead-in-engine.md](docs/16-homestead-in-engine.md) "The sunset").
  `SAVANNA_TONEMAPPERS=7,2,8` saves one frame through several tonemappers and
  `SAVANNA_TIME_TO` records a time lapse.
- **Haze that dims with the hills' shadow** (`vfx::TerrainShade`): the fog beyond
  the sun's shadow cascades knows how high the terrain's shadow stands over every
  spot, so it fades from the ground up as the sun sets. It used to take the
  camera's surroundings for the whole valley and go out within moments.
- **Sunset without a jump**: the sun's light fades out as it goes under the
  horizon (`AtmospherePass::sunTransmittance`), where it used to go out in one
  frame, and clouds stay lit a little longer than the ground.
- **A homestead from shared textures** (`scenes/homestead_village.json`,
  `tools/blender/village/homestead.py`): the baked house's shapes and wear on the
  village kit's textures: 4 MB of textures of its own in place of 447 MB
  ([docs/25-village-kit.md](docs/25-village-kit.md), "The homestead"). The kit
  gains iron with rust under it, four wall colours and four timber tones.
  Its brick is now one of large handmade bricks, its plaster less stained.
- **The homestead scenes and the Dusty Heron use the Gran Turismo 7
  tonemapper**, with a grade fitted to how they looked through the look-dev's
  view LUT ([docs/16-homestead-in-engine.md](docs/16-homestead-in-engine.md)
  "The tonemapper"). `game_scene.py --lookdev-view --out FILE` writes a scene
  with the old view.
- **The village kit and the Dusty Heron, a roadside bar**
  (`scenes/dusty_heron.json`): buildings that share eleven textures (about
  53 MB) instead of an atlas each: plaster a material tints to any colour,
  brick below it, a trim sheet for timber, concrete and steel
  ([docs/25-village-kit.md](docs/25-village-kit.md)). Test:
  `render.village_bar`.
- **`standard_building.frag`: buildings from shared textures.** A tiling or
  trim sheet surface that comes off where vertex paint and a mask say and
  shows a second full surface below it, with the first one's thickness and the
  second one's relief in parallax; painted dirt, wetness and occlusion, slow
  colour variation, decals on top. For many different houses without an atlas
  each ([docs/03-conventions.md](docs/03-conventions.md)). Test:
  `render.building_shader`.
- **Parallax occlusion fades out with distance** on standard materials: a
  relief less than 2.5 pixels deep on screen flattens, under one pixel it costs
  nothing, and reflection probe captures skip it (`veParallaxDetail`,
  `ve_parallax.glsl`). Test: `render.parallax`.
- **The homestead's outer walls have depth**: a height map baked from the
  look-dev's displacement gives the exposed brick parallax occlusion with its
  own shadow. The walls' texture coordinates are no longer squashed 15 to 1,
  so brick and render are sharp both ways
  ([docs/16-homestead-in-engine.md](docs/16-homestead-in-engine.md)).
- **Homestead room**: the lintel plank of the bricked-up west window no longer
  shows through the inside render, and the calendar in the room and the four
  sheets by the veranda table are no longer mirror images.
- **Reflection probes light their rooms (phase 5)**
  ([docs/24-reflection-probes.md](docs/24-reflection-probes.md) section 10,
  "Room light"): inside a `ReflectionProbe`'s box the ambient light is what its
  walls, sun patches, lamps and windows shed on each surface, in place of the
  sky's or an `AmbientProbe`'s one colour. On by default;
  `ReflectionProbe::diffuse` 0 or `ReflectionProbeSettings::diffuse` (env
  `VE_PROBE_DIFFUSE=0`) keeps rooms as they were. Cloth lit from behind and what
  rays hit take the indoor light too. A probe fades in once lit. The shared
  shader functions moved to `ve_indoors.glsl` (`ve_lighting.glsl` includes it).
  Test: `render.probe_diffuse`.
- **Reflection probes, phase 3** ([docs/24-reflection-probes.md](docs/24-reflection-probes.md)
  section 10): what a probe captured is kept in the cook cache
  (`cooked/world/probes/`, 20 to 250 KB each) and loaded on worker threads, so
  a probe is captured once and a packaged game captures nothing.
  `vecook --world <scene>` writes them all (new: `--world-only` skips the
  assets); development runs write what is
  missing or whose surroundings changed; Edit mode captures again by itself.
  `ReflectionProbeSettings::resolution` (32 / 64 / 128 texels a face,
  `VE_PROBE_RESOLUTION`) makes mirrors sharper. `ve::ReflectionProbeGrid`
  places probes over a house or a village and fits their boxes. The editor
  draws a probe's box and capture point, warns when the point is inside
  something, shows mirror balls (View > Show reflection probes) and captures
  on demand. `ReflectionProbePass::kFaceSize` is gone (`faceSize()`), and
  `ready()` is false while a probe is being captured again. Tests:
  `render.probe_files`, `world.probe_grid`. The homestead mirror no longer
  shows its reflection in squares (its normal map stepped between JPEG blocks).
- **The camera probe** ([docs/24-reflection-probes.md](docs/24-reflection-probes.md)
  section 10): a reflection probe that follows the camera, for everything
  outside the probe boxes. Surfaces within
  `ReflectionProbeSettings::cameraProbeRange` (40 m) of the camera reflect
  what stands around it (trees, walls, the lit ground) in front of the sky,
  and rivers and lakes reflect their far shore at any distance, where they
  reflected sky alone once the screen-space reflection ran out. It is
  captured again as the camera moves (six frames into a spare cube, then
  faded in), with trees, impostors and the terrain in it. On by default
  (`cameraProbe`; `VE_CAMERA_PROBE=0` switches it off for a comparison);
  custom shaders with their own reflection use `veCameraProbe(R, roughness)`.
- **Sandbox: `SAVANNA_SHADOW_CASCADES` and `SAVANNA_SHADOW_DISTANCE`** set the
  sun's cascades (default 4) and how far they reach (default 180 m), for
  quick frames of heavy scenes on a software renderer
  (docs/04-agent-handoff.md).
- **Foam that looks like foam** ([docs/11-rivers.md](docs/11-rivers.md)
  section 16). The water's foam is drawn from a sheet of packed bubbles
  (`vfx::foamSheet`, cooked with the game's generated data) instead of a
  thresholded noise: thin foam is lone bubbles, clusters and strands with open
  water between them, and it fills in bubble by bubble. It is lit with the
  bubbles' own normals (matte, no sky mirror where it lies, sun glints on the
  big domes). A splash is *froth* first (white all through, the water around
  it pale with air) and leaves foam that is gone in seconds:
  `WaterSimPass::frothDecay` and `breakSpeed` (the surface speed from which
  moving water foams) are new, next to `foamDecay`. Testbed:
  `render.water_foam`.
- **Under water: `vfx::UnderwaterPass`** (`vfx::Effects::underwater`;
  [docs/11-rivers.md](docs/11-rivers.md) section 15). With the camera in a
  river, a lake or a `vfx::Water` plane the picture below the water line is
  drawn from in the water, styled by that body: fog in its `deepColor` that
  takes red away first (`absorption` × the new `underwaterFog`), its
  `caustics` on everything under the surface, and shafts of sunlight (the new
  `godRays`, 0 = none). With the camera half under, the picture above the
  line is untouched and the two halves are separated by a meniscus: a band
  that bends the view, dark with a bright rim (`meniscusWidth`,
  `meniscusStrength`). Water pulls the colours apart (`chromaticAberration`):
  fringes in the meniscus, towards the edges of the view under water, and
  at the rim of the window to the sky seen from below. The line is where a small dome around the camera meets
  the water, so it bows, follows ripples and waves and wanders a little even
  on still water, and the water shaders end the surface at the same dome.
  From below, `river.frag` and `water.frag` draw the surface's underside:
  Snell's window to the sky, a mirror of the water around it, sun glints.
  `UnderwaterPass::state()` tells the game what the camera is in and how
  deep. `WaterSurface::look(body)` returns a body's look.
- **The water surface is tessellated near the camera**
  ([docs/11-rivers.md](docs/11-rivers.md) section 14): the full water shader
  splits the mesh by distance (`RendererSettings::waterTessellation`: edge
  length in pixels, finest edge, range, on/off) and moves the vertices by the
  ripple simulation's height and the wind's waves (the new
  `WaterLook::waveHeight`, metres, 0 = flat), so wakes, splash rings and
  waves are geometry around legs, hulls and banks. Devices without
  tessellation shaders, and `VE_TESSELLATION=0`, draw the plain mesh.
- **Tessellation stages for mesh shaders**: `ShaderDesc::tessControl` /
  `tessEvaluation` (`.tesc` / `.tese`, compiled with
  `VE_TESSELLATION_STAGE`), `PipelineBuilder::tessellation`,
  `DeviceFeatures::tessellation`. Forward and wireframe passes only; ignored
  where the device has none, so the vertex shader still writes `gl_Position`
  ([docs/03-conventions.md](docs/03-conventions.md), custom shader recipe).
- **Storm cells: cumulonimbus on top of the cloud layer**
  (`vfx::AtmospherePass::storms`, 0..1; [docs/01-architecture.md](docs/01-architecture.md),
  "AtmospherePass"). Towers with cauliflower turrets rise from the cloud base
  to `stormTop` (11.5 km) and the full-grown ones spread an anvil; `storms`
  0.2-0.4 stands a few on the horizon, 1 brings a storm overhead, and a slow
  change builds them up (turrets, full height, then the anvil). `stormScale`
  sets their size and spacing, `stormOffset` moves them, `stormSteps` the
  cost. `Weather` drives it: the presets carry their own (overcast 0.2, rain
  0.5, thunderstorm 1) and `Weather::storms` is a scene's baseline for every
  weather. Their plan is a cooked map (`vfx::generateStormMap`), so the shape
  work is done offline. Testbed `render.storm_clouds`.
- **Generated data is cooked** (`ve/assets/GeneratedData.hpp`):
  `ve::registerGeneratedData({name, bytes, generate})` names a block of bytes
  that only its generator decides, `ve::loadGeneratedData(cacheDir, name)`
  reads it from `<cache>/generated/<name>.bin` (computing and writing it when
  it is missing), and `vecook` / `<game> --cook` computes every registered
  block ahead of time (`--check` reports the missing ones; `--package` ships
  them). The effects module registers the clouds' noise volume and the storm
  map with `vfx::registerGeneratedData()`: call it in `main` before
  `ve::cookToolMain` (the game template and the sandbox do), so a cooked game
  computes neither at start.
- **Painted wind weights for foliage** (`Vertex::wind`, a glTF's `_WIND`
  attribute; [docs/06-world.md](docs/06-world.md)): a mesh can say per vertex
  how far it rides its branch's own sway, how much it flutters, and which
  branch it belongs to, so trunks hold still, leaves stay on their stalks
  while their tips move, and branches and fronds swing out of step.
  `StandardMaterial::setWindBranch` and `FoliageType::windBranch` set the
  branch sway; shadows and motion vectors follow. Meshes without weights
  move as before. The jungle plants are exported with them
  (`tools/blender/jungle/plants.py` writes them as it builds each stalk, twig
  and limb), and `treegen.Gltf` writes a `_WIND` accessor for any mesh buffer
  that has a `w` list.
- **`SAVANNA_SHADOW_RES`**: the sandbox's sun shadow cascades at another size
  (default 2048 px a side), for forest runs on a software renderer where the
  shadow pass is most of the frame. The jungle scene's understory layers no
  longer bake impostors (1.7 GB less video memory), and its cost note in
  [docs/20-jungle-foliage.md](docs/20-jungle-foliage.md) is re-measured.
- **Savanna foliage: 22 plants and 7 grasses, in Blender and in the sandbox**
  (`tools/blender/savanna/`, [docs/21-savanna-foliage.md](docs/21-savanna-foliage.md)):
  the research (which savanna, its structure, the plant list) and then the set
  itself. Umbrella thorn, stink-bark acacia, fever tree, desert date, sausage
  tree, sycamore fig, candelabra euphorbia, dead tree, small thorn tree (leafy
  and bare), corkwood (leafy and bare), whistling thorn; sicklebush, croton,
  guarri, raisin bush; thorn sapling, dwarf shrub, aloe, wild sisal, termite
  mound: game meshes with three levels of detail and two or three variants,
  from three shared 2048 px atlases of drawn, scanned and baked sprays. Lawn,
  dry tussock, red oat, spear, wire, dropseed and thatching grass as
  `GrassLayer` tufts: cut-out cards near by (32-40 and 6-8 triangles), and past
  26 m a few broad opaque blades with no texture (21, then 12 triangles), so
  far grass does not break up in the alpha cut-out. Four tall grasses on a
  second atlas: golden bristle grass and yellow thatching grass (to 3 m) on the
  plain, guinea grass and elephant grass (to 3.4 m) by the river, where a
  `Floodplain` biome also turns the ground and the grasses green
  (`GrassLayer::tintBiomes`). `scenes/savanna_foliage.json`
  puts them on a square kilometre with a dry river and a track; the testbed's
  `render.savanna_plants` checks every model's levels, budgets, leaves,
  colliders and wind.
- **Jungle grass**: four forest grasses in `scenes/jungle.json` (basket grass,
  forest sedge, broad-leaved forest grass, head-high palm grass), each a
  `GrassLayer` of cut-out cards near by and plain untextured blades past 26 m.
  Made by the savanna's grass tools (`tools/blender/savanna`, `forest` atlas);
  [docs/20-jungle-foliage.md](docs/20-jungle-foliage.md), "Grass".
- **Swamp biome** (sandbox): the plants of an Okavango-type swamp and a scene
  of them, `scenes/swamp_foliage.json`. Seven grass tufts that grow in water by
  depth (papyrus, reed, bulrush, swamp grass, sedge, floating hippo grass,
  water lilies) and eleven plants in `models/swamp`: fan palm (pleated leaf
  geometry) and its young thicket, wild date palm, and jackalberry, water
  berry, water fig and drowned tree cut down from two scanned Poly Haven trees
  (`tools/blender/swamp/scans.py`: the scanned trunk with its own bark
  photograph, twigs as tubes, and a card per branch unit photographed from the
  scan); papyrus, reeds, bulrush and lilies also as whole plants for near the
  camera; papyrus heads and the papyrus wall's tufts are ray geometry at every
  level (thin ribbons near by, fewer and wider untextured rays far off), since
  rays cut out of cards fill in to leaves at a distance;
  a generated delta heightmap (`terrain/swamp_delta.png`) of channels, lagoons,
  floodplain and islands under one non-carving `Lake`. No engine change: grass
  in water roots on the bed, so the lily's pads sit 0.5 m above its root and
  the lagoons have a shelf at that depth. The testbed's `render.swamp_plants`
  checks the models, the lily, the heightmap's zones and the scene.
  [docs/23-swamp-foliage.md](docs/23-swamp-foliage.md),
  `tools/blender/swamp`.
- **Grass tint by biome** (`GrassLayer::tintBiomes`, `tintColor`;
  `GrassDesc::tinted`, `tintColor`): a grass layer can be tinted by the weight
  of one or more biomes, with rules like `biomes` ("Floodplain:1"), so grass
  turns greener towards a river, paler on sand, and so on, following the
  biome's painted falloff. The tint shares the grass mask's colour channel
  with the colorA / colorB noise mix (`ve::grassColorMix`), so it costs no
  texture; a layer without `tintBiomes` draws as before.
  `GrassLayer::maskFunction()` returns the mask a layer bakes, for tools and
  tests. `render.grass_biome_tint` checks it.
- **Namib desert, stage 1: ground, dunes and light** (`tools/blender/desert`,
  [docs/22-desert-foliage.md](docs/22-desert-foliage.md)): a new sandbox scene,
  `scenes/desert_foliage.json`, modelled on the Sossusvlei, on a generated
  1537 x 1537 heightmap (1 m a sample). It has a sand sea of linear and star
  dunes up to 110 m, with slip faces where the sand has slid to its angle of
  repose. A dry river runs into a white clay pan with dead trees, and a granite
  inselberg stands on a gravel plain. There are seven ground materials from
  Poly Haven scans, among them rippled sand for the gentle slopes. The light is
  a clear late afternoon. A first pass of plants uses the savanna's models:
  camel thorns, bushes and tall grass along the river, corkwoods, euphorbias
  and aloes among boulder heaps at the foot of the granite, pale tufts and low
  bushes on the plain, clumps of dune grass on some lower dune flanks.
  `render.desert_ground` checks the landscape, the maps and the layers.
- **Savanna grade** (`tools/blender/savanna/game_scene.py`,
  [docs/21-savanna-foliage.md](docs/21-savanna-foliage.md)):
  `scenes/savanna_foliage.json` is graded washed out and warm (AgX, lower
  saturation and contrast, a straw-tinted sun, light ground fog) and starts in
  `Hazy` weather. Rocks: open-bottomed scans are capped and the game meshes keep
  hard edges past 60 degrees.
- **Savanna rocks** (`tools/blender/savanna/rocks.py`,
  [docs/21-savanna-foliage.md](docs/21-savanna-foliage.md)): five kinds of
  granite from Poly Haven's Namaqualand scans, 16 variants: large boulders
  (2,500 triangles), boulders (1,500), rocks (600), small rocks (300) and
  stones (120), three levels each, normal maps baked from the full scans onto
  the game meshes, colliders down to the rocks. Six foliage layers in
  `scenes/savanna_foliage.json` share one patch noise, so they gather into
  kopjes; `render.savanna_plants` checks them, their tangents included.
  `treegen.Gltf` writes a `TANGENT` accessor for any mesh buffer that has a
  `t` list.
- **Jungle plant tools take a plant set** (`tools/blender/jungle/`): `leaves.SET`
  names every texture, material and folder, so the savanna reuses the leaf
  atlas, plant builder, bake and exporter. Exports are now reproducible (the
  leaf ripple used Python's per-run string hash: arrowroot, swamp arum and
  wild banana changed from run to run); exporting a few species keeps the
  others in the report; `NO_STUMP` skips a stump; a flat leaf card stays one
  column wide at the lower levels.
- **Jungle foliage: twelve rainforest plants, in Blender and in the sandbox**
  (`tools/blender/jungle/`, [docs/20-jungle-foliage.md](docs/20-jungle-foliage.md)):
  arrowroot, swamp arum, sword fern, wild ginger, shade shrub, wild banana,
  oil palm, raffia palm, dragon tree, umbrella tree, limbali and kapok, built
  from Poly Haven leaf and bark scans on three shared 2048 px atlases.
  `models/jungle/<name>.gltf` carries variants with three levels of detail
  (560 to 9,900 triangles at the first), a collider and a stump for the ones
  with a trunk; leaves are alpha-tested and translucent. The new scene
  `scenes/jungle.json` (`SAVANNA_SCENE=scenes/jungle.json`) grows a forest of
  them, one `FoliageType` layer per plant, along a foot trail. The main
  world's "Jungle" biome still uses the old procedural trees.
- **A navmesh for vehicles next to the walkers' one**
  (`NavMeshSurface::find(scene, agentRadius)`): a scene can have a second
  surface with a wider `settings.agentRadius` (1.2 m for a jeep), and
  `find(scene, 1.2f)` picks the narrowest surface at least that wide (else the
  widest), so a car's paths keep clear of walls and gaps it can't fit through.
  `find(scene)` gives the narrowest (the walkers'); with one surface nothing
  changes. The savanna and the militia outpost have a "Vehicle navigation"
  surface (1.2 m, 0.4 m cells), which the sandbox's drivers use. Testbed
  `nav.vehicle_surface`.
- **Roads, turning round, sites changing hands and waypoint actions**
  (sandbox, docs/19-npc-architecture.md): drivers plan over a road network
  (`RoadNetwork`: every TerrainSpline 2.5 m wide or more, joined where roads
  meet at a T or cross; the shortest way over them, so a trip can use several
  roads); where a U-turn won't fit (off a road's edge, or off the vehicles'
  navmesh) a driver turns round in three points (`DriverMover::turnMargin`);
  a site with none of its garrison alive on its ground goes over to an armed
  hostile squad that holds it for `Site::captureTime`, and that squad becomes its
  garrison (`Squad::takePost`); routes carry waypoint actions
  (`Route::actions`: `wait`, `look` a compass heading, and `dismount`, where
  a vehicle patrol gets out, looks round and gets back in). Autotest `ai`
  step 99.
- **Retro-reflective materials** (road signs, number plates, safety tape;
  docs/03-conventions.md "Road signs"): `StandardMaterial::setRetroReflection(gain,
  spreadDegrees, rainbow)` sends light straight back where it came from, so a
  surface blazes with a torch or headlights at the eye or the sun behind the
  viewer, and looks ordinary from anywhere else; every light counts, with its
  shadow and fall-off, a spot's cone and its cookie. Optional colour splitting in the lobe's halo, as on
  prismatic sheeting, and `setRetroReflectionMask` (R strength, G a hue offset
  per cell) for the hexagonal prism-cell pattern. `.material` fields
  `retroReflection`, `retroSpread`, `retroRainbow`, `retroMask`,
  `retroMaskTiling`. A few instructions per light inside the existing light
  loop, nothing for other materials. Testbed test `render.retro_reflection`
  (sun, a torch at the eye and aside, a torch with a cookie, the rainbow and
  a hexagonal mask).
- **Parallax occlusion mapping for standard materials and decals**
  (docs/03-conventions.md "Fake depth"): a height map (R: 1 = the surface,
  0 = `depth` below) and a depth in metres make flat surfaces look carved in,
  with the near rim hiding the hollow and shading it from the sun.
  `StandardMaterial::setHeightTexture` / `setParallax(depth, selfShadow)`;
  `.material` fields `height`, `parallaxDepth`, `parallaxShadow`; the same
  three on `ve::Decal` and `DecalProjector`. Everything the surface does
  comes from its textures: a puddle is a flat plateau in the height map with
  low roughness in the mask, not a water setting. Without a normal map the
  normal is derived from the height map. Testbed test `render.parallax`
  (a material plane and a decal: the floor sinks, the rim hides it, the rim
  shades it).
- **Watch the NPCs as a top-down video** (sandbox, docs/19-npc-architecture.md,
  "Watching it"): `SAVANNA_AI_TRACE=<file>` records every NPC, vehicle, site,
  shot and log line, headless and with no GPU, and `tools/ai_replay.py` turns
  the recording into an MP4 (the navmesh as the map; goals, health and the
  log in a side panel). Autotest `ai` step 96 checks a recording.
- **Squad tactics: suppression, falling back, calling for help, running
  away** (sandbox, docs/19-npc-architecture.md section 5 and the goals
  table): rounds, the player's too, pin down the NPCs they hit or pass close
  to (`suppressAlong`, `Npc::suppression`; two rifles do it, one can't), and
  a pinned-down NPC keeps to cover and holds fire; a squad member with an
  attack token keeps firing at where its target ducked out of sight while the
  others close in (`EngageGoal::suppressTime`); a squad down to half and
  outnumbered falls back and regroups (`RetreatGoal`, `Squad::retreatBelow`),
  and an outnumbered squad calls its faction's nearest site, which sends its
  reserves to the squad (`Squad::callForHelp`); civilians run from armed
  enemies and gunfire, and a badly hurt loner runs too (`FleeGoal`; a new
  unarmed `villager` archetype). Squad members hand back an attack token they
  can't use (`Squad::returnToken`), and a hit from one's own side is an
  accident, not a grudge. Sounds carry `Stimulus::gunshot`
  (`Perception::gunshot()`). Autotest `ai` step 98 and two step-93 checks.
- **Off-screen squads go by road and navmesh, take vehicles, go home and
  stream with the world** (sandbox, docs/19-npc-architecture.md, "Off-screen
  simulation"): a riding token follows the road the way a driver would
  (`planRoadPath`, shared with `DriverMover`), a token on foot a navmesh path;
  a sleeping squad on foot with a long trip walks to its own or a free vehicle
  and gets in; a squad that carried out an order without a route holds there
  and, after `holdTime` (30 s) of quiet, goes home (`Squad::post`/`home`), awake
  or asleep; far beyond the world's streaming range a sleeping squad's members
  are unloaded to records and loaded again with the same ids on the way back
  (`Director::unloadRange`/`loadRange`, from the `WorldStreamer` by default); a
  squad wakes only where there is navmesh under its token. A woken squad's
  leader carries on to the waypoint its token was going to (and a token starts
  from the leader's), instead of the nearest one, which could be behind it.
  The militia outpost's navmesh streams 320 m round the camera instead of a
  160 m square; the log says how many navmesh tiles are ready when loading
  ends. Autotest `ai` step 97.
- **Squads far from the player run off-screen** (sandbox,
  docs/19-npc-architecture.md step 6, "Off-screen simulation"): an `AI
  director` puts a calm squad more than 300 m from every player to sleep (its
  members hidden: no updates, senses, navmesh agent or physics body) and moves
  it as a token along its route or to its order, on foot or in its hidden
  vehicle. Hostile tokens that meet settle it by strength (Lanchester's square
  law; the losers are left dead where they met), and a squad wakes round its
  token within 220 m of a player. A scene can place its own director to set
  the ranges. The trace records the tokens and players, and the replay draws
  them with the wake and sleep ranges. `[ai]` log lines are stamped with game
  time. Autotest `ai` step 97.
- **NPCs take cover in a fight** (sandbox, docs/19-npc-architecture.md,
  "Cover"): `EngageGoal` looks within `coverRadius` (12 m) for a spot where a
  low static body blocks the line from the target at chest height but not at
  eye height, runs to it, and fires over it; the replay draws a ring round an
  NPC in cover. A squad's fire tokens now go only to members who can fire
  (in view, not running or sidestepping). Autotest `ai` step 93 (a low wall
  next to a militiaman under fire).
- **Drivers keep to the road** (sandbox): `DriverMover` drives along the
  centre line of a road (`TerrainSpline` at least `roadWidth` wide) when one
  passes within `roadReach` (25 m) of both ends of the trip, joining and
  leaving it on the navmesh; before, it took the shortest navmesh path, which
  cut across the veld after every wide turn. An NPC on a long walk checks for
  a vehicle every 2 s (one planned during a fight walked the whole way).
  Autotest `ai` step 95.
- **NPCs leave other squads' vehicles alone, and walk short trips**: a
  vehicle named by another squad (`Squad::vehicle`) is theirs while any of
  them lives, and a driver whose vehicle has stopped gets out for a short trip
  instead of driving it (seen in the first replay: a rifleman hopping in and
  out of the road patrol's jeep). Autotest `ai` step 95.
- **NPC sites** (sandbox, docs/19-npc-architecture.md step 5): a `Site` is an
  outpost or camp with a faction and a garrison of squads. Its alarm (Calm,
  Alert, Combat) follows what the garrison perceives; in Combat it tells every
  guard of the threat and sends its reserve squads, and friendly sites within
  400 m send theirs. Squads take orders (Assault, Reinforce) that the leader's
  `Order` goal carries out. A patrol that sees a hostile site compares
  strengths: it assaults if it is as strong (times its `courage`), otherwise
  it goes around and reports the site to its own side.
  - The outpost is the `Ridge outpost` site, with a gate guard (`Gate guard`,
    a reserve of two) besides its foot and jeep patrols.
  - Debug channel "AI sites"; autotest `ai` step 96.
- **NPCs drive** (sandbox, docs/19-npc-architecture.md step 4). An NPC's
  Mover is now a `Traveller` that walks short trips. For long ones (over 40 m)
  or a vehicle route it takes the squad's vehicle or a free one nearby: walk to
  the door, get in, wait for the squad, drive (`DriverMover`: a navmesh path,
  pure-pursuit steering, slowing for bends, backing up when stuck), get out and
  walk the rest. Squad members ride as passengers. In contact the jeep stops
  and everyone gets out to fight.
  - `DriveSeat` has NPC seats: `driverSeat`, `passengerSeats`, `board`, `leave`.
  - NPC capsules are on an "NPCs" collision layer, so they don't shove vehicles.
  - Faction reputation changes are saved with the game.
  - The outpost has a jeep patrol on the road (`Road patrol section`).
  - `[ai]` log lines carry the NPC's clock and every path it drives.
  - Autotest `ai` step 95.
- **NPC squads** (sandbox, docs/19-npc-architecture.md step 3): a `Squad`
  object that members join by name. The leader walks the squad's route and
  the others follow in a wedge. Sightings go out on the radio after
  `radioDelay`. Attack tokens let only `attackTokens` members fire at once,
  and the tokens go round. A search spreads members over their own sectors.
  NPCs no longer shoot friends: `Weapon::friendInLine` checks the cone of
  fire, and the shooter holds fire and steps aside. The outpost's guard is
  now a section of two (`Perimeter section`). NPC deaths log their killer.
  Autotest `ai` step 94.
- **NPCs that patrol, investigate, fight and search** (sandbox,
  `sandbox/src/ai/`, docs/19-npc-architecture.md step 2): `Npc` (archetypes
  in `ai/archetypes.json`), `Health` and a hitscan `Weapon` (every shot
  heard; hits make grudges and cost the attacker reputation), `FootMover`
  behind a `Mover` interface, and a brain that scores Patrol, Watch,
  Investigate, Search and Engage. A militiaman patrols inside the outpost's
  fence (`game_outpost.py` adds its navmesh and route). The player's
  footsteps and shots are heard and their shots hurt NPCs.
  `SAVANNA_AI_LOG=1` logs NPC decisions; debug channel "AI brains".
  Autotest step 93 in the `ai` suite.
- **NPC factions and perception in the sandbox** (game code,
  `sandbox/src/ai/`; the design for NPCs as a whole, from movement to squads,
  is docs/19-npc-architecture.md). `FactionTable` reads the factions and
  their one-way reputations from `ai/factions.json` (stances hostile, wary,
  neutral, friendly; non-combatants are never a target; `adjust` at run
  time). `Perception` gives an NPC gradual sight (a view cone, line of sight,
  awareness rising with visibility, angle and distance), hearing
  (`emitSound`), grudges from attacks and a fading memory with `bestThreat`;
  `Perceivable` marks what can be seen. The player and the villagers have
  sides. Debug draw channel "AI perception". Autotest suite `ai` (17 checks,
  3 s, no GPU).
- **A retro-reflective road sign at the militia outpost**, 22 m up the
  western approach, facing incoming traffic ("CHECKPOINT / STOP / AT THE
  BARRIER"), generated by `tools/blender/militia/game_sign.py` (no Blender:
  model, face albedo and a hexagonal prism-cell mask with the lettering,
  dust, rust and three bullet holes taken out of the sheeting). It looks
  like a painted sign by day and blazes in a torch at night. Testbed test
  `render.road_sign` (the face material carries retro-reflection; a torch
  at the eye makes the face at least 5 times brighter than one 1.5 m aside).
- **Potholes with puddles on the militia outpost's road**, generated by
  `tools/blender/militia/game_decals.py` (height, albedo, mask, coloured
  from the road's own dust) and placed by `game_outpost.py`, and a crack
  decal from the same script (a branching fissure, 4 cm deep, shallower at
  its hairline tips). Testbed test `render.road_decals` first renders a
  rocky road (Poly Haven's `red_laterite_soil_stones`, CC0, in
  `textures/outpost/laterite_road_*`) flat and with 10 cm of parallax
  occlusion from its displacement map (it must change the image, keep its
  brightness and shade some of it), then shows each decal on the outpost's
  dust road, also with parallax, from three heights in seconds (`--shots`), and checks it is darker than the road and
  in its hue: the look-dev loop for decal
  textures, which `tools/test.py` runs when the decal textures or their
  generator change.
- **Test tiers: `tools/test.py`** (docs/04-agent-handoff.md "Testing"):
  builds, runs the static checks, then only the testbed tests and autotest
  suites the changed paths touch, and exits 1 on any failure: minutes
  instead of a two-hour full autotest. `--tier 0|1|2`, `--all`, `--gpu`,
  `--suite`, `--testbed`, `--base`, `--list`, `--dry-run`.
- **Autotest suites and an exit code**: `SAVANNA_AUTOTEST=<suite>`
  (`gameplay`, `pickups`, `physics`, `vehicle`, `render`, `ui`) runs one
  stretch of the autotest from a fresh level; the GPU-free ones run with
  `VE_NULL_GPU=1` at a fixed frame time and take seconds. Every run ends
  with `[autotest] summary: N checks, F failed, K known failures` and exits
  1 if a check failed or the run stopped short (`AutoTest::report` /
  `check`, known failures listed with their reason).
- **`physics.jeep_prefab`** testbed test: the sandbox's jeep prefab settles,
  accelerates, takes a half-g turn upright and brakes on flat ground.
- **`CharacterController::setCollision(bool)`** / `collision()`: takes a
  character's capsule out of the world (rays and bodies pass through it,
  `move()` does nothing, `teleport()` still places it) and puts it back,
  for a character riding something, e.g. a vehicle's driver. Tested by
  `physics.character_collision_off`.
- **The outpost's jeep drives** (docs/17-militia-outpost.md "Driving the
  jeep"): `prefabs/militia/jeep.prefab` is a `ve::Vehicle` with the
  model's own wheel layout and separate body and wheel models
  (`game_models.py --part jeep_body|jeep_wheel`). In the sandbox a
  `DriveSeat` component offers "Drive": W / S throttle and brake, A / D
  steer, Space hand brake, a chase camera, E to get out
  (`Player::enterVehicle` / `exitVehicle`). `SAVANNA_DRIVE=<script>` (with
  `SAVANNA_RECORD=<folder>`) drives a scripted route and records it
  (docs/04-agent-handoff.md "Driving clip"). The `vehicle` autotest suite
  (steps 90-91) settles it, gets in, drives, steers, brakes and gets out.
  The driver's steering locks no more than corners at half a g (full lock
  at 10 m/s rolled it).
- **Scene: the militia outpost** (`scenes/militia_outpost.json`,
  docs/17-militia-outpost.md): a checkpoint, compound, barbed-wire perimeter
  and patrol vehicle, all original, built in Blender
  (`tools/blender/militia/`) and baked into eight models with the
  homestead's pipeline (`game_models.py`), standing in the homestead's world
  (`game_outpost.py`). Assets and a scene only: no engine changes.
- **Assets: a wooden yard fence for the spline tool**
  (`models/homestead/fence_wood.gltf`, docs/16-homestead-in-engine.md "The
  yard fence"): one post-and-rail bay in four variants for a
  `SplineInstancer` with `spacing` 2.5, made by
  `tools/blender/homestead/fence_wood.py`. The homestead's baker
  (`game_export.bake_model`) now bakes any set of look-dev objects, and
  variants of one instanced model, not only the house's parts.
- **Vertex occlusion: `StandardMaterial::setVertexOcclusion(amount)`,
  `"vertexOcclusion": 1` in a material file.** For plants with a dark
  inside: a grass tuft, a bush, a tree's crown. The vertex colour's alpha is
  then how much of the fill light reaches the vertex (1 = all of it; baked
  into the mesh, e.g. by rays over the sky against the plant itself) and no
  longer opacity. It dims the sky's and the ground's light on the surface
  and leaves the sun's and the lamps' alone, as an occlusion map does.
  Such a surface is also left alone by the passes that add bounce light and
  occlusion after the forward pass (`ScreenSpaceGIPass`, ray-traced GI): a
  back-lit blade's own light says nothing about its colour, so the pass
  took it for a white surface and gave it all the bounce of the red ground
  under it, and inside a tuft nearly every one of its rays ends on a blade.
  A custom shader opts out the same way with the new third argument of
  `veGBuffer(N, roughness, true)`. `tools/blender/homestead/game_cover.py`
  bakes the alpha for the homestead's tufts (64 rays a vertex against the
  whole scan). Costs nothing where the amount is 0. `SAVANNA_AUTOTEST`
  measures a panel with an alpha of 0.25 in fill light and under a lamp,
  and a wall in a niche with an alpha of 1, with the option and without.
- **Grass that shades itself beyond its shadows: `GrassDesc::selfShade`,
  `GrassLayer::selfShade` (`"selfShade"` in a scene).** A grass layer is
  drawn into the sun's shadow map near the camera only (`shadowDistance`, and
  no cascade coarser than `shadowMaxTexel`). Further out every clump stood in
  full sun from foot to tip, so a field turned into a flat, bright sheet
  where its shadows ended. With `selfShade` above 0 the clumps out there are
  shaded as if each stood in a pit between its neighbours: the tips stay in
  the sun, the feet lose it, more in dense patches and under a low sun, none
  at noon, and less when the sun is behind the viewer, who then sees the lit
  sides. Nothing more is drawn into the shadow map for it. 0 (the default)
  leaves a layer as it was; about 1 suits knee-high tufts. The ground between
  the clumps is not shaded. Custom grass fragment shaders get it from
  `veGrassSelfShade` (new `ve_grass_light.glsl`) and the new
  `inShade` input (location 4) of `grass_field.vert`. `SAVANNA_AUTOTEST`
  compares a frame with the level's grass layers at 1.5 against one at 0.
- **Glass: `StandardMaterial::setGlass(true)`, `"glass": true` in a material
  file.** A transparent surface is blended by its alpha, reflections and
  all: a clear pane of alpha 0.1 kept a tenth of the sky it mirrors and
  looked like a hole in the wall, and a pane given enough alpha to show its
  reflection hid the room. That stays the rule for Transparent materials,
  because a fading object, a ghost or a decal should fade whole. With the
  glass switch on (Transparent mode only) alpha is how opaque the body of
  the sheet is, its tint and the dirt on it: it weighs the diffuse colour
  alone. The reflection of the sky, the sun and the lamps is added whole,
  by the angle (4 % seen straight on for clear glass, all of it at a
  grazing angle) and for both faces of a thin sheet, and what shows through
  is dimmed by what was mirrored. A perfectly clear pane (alpha 0) is seen
  by its reflection alone. Model a pane as one face or a thin closed box,
  not as two faces drawn double sided. `standard.frag` sets two new globals
  of `ve_lighting.glsl` for it, `veDiffuseWeight` and `veSpecularWeight`
  (both 1 otherwise), which a custom shader with its own blending can set
  the same way before it calls `veEvaluateLighting`. Costs nothing where the
  switch is off. Not included: the reflection is the sky model and the
  ground's colour, as for every surface (no reflection probes, no
  screen-space reflections on transparent surfaces), so a pane does not
  show the scene in front of it. `SAVANNA_AUTOTEST` measures a clear pane's
  reflection against the same pane made opaque, fading and as glass.
- **`veSkyVisibility(P, N, R, mirrored)`** (`ve_lighting.glsl`): the sky
  visibility with a second answer for the mirrored direction `R`, which
  under a roof can differ a great deal from the wide one (see Fixed).
  `veSkyVisibility(P, N)` is unchanged.
- **`veDirShadowDepth` (set 0, binding 17) and `veTopHeight(view, layer, p,
  otherwise)`.** The directional shadow map's layers bound a second time,
  as plain depths with a nearest sampler (binding 3 can only compare), and a
  helper that reads the world height of the highest surface in a column
  from the top-down layer of the sky visibility: the ground in the open, a
  roof or a crown where there is one. For custom shaders that need to know
  where the ground is (the ground's bounce uses it, see Fixed).
- **Blender's display transform in the engine: a view LUT.**
  `vfx::ColorGradingSettings::viewLut` with `Tonemapper::ViewLut` reads the
  display colour of a scene-linear colour from a table instead of computing a
  tone curve, and `tools/blender/view_lut.py` writes that table from Blender
  itself for any view transform and look (AgX "Medium High Contrast" by
  default), with white balance if asked. An asset then shows in the engine
  as it does in Blender, and an engine frame can be compared with a Blender
  render light for light: 99 % of colours come out within a level of 255 at
  the default 48 texels an axis. The engine's own AgX is a short fit: with
  `contrast` 1.2 for the look it shows mid grey 10 levels brighter than
  Blender and dark saturated colours paler. The table is a strip like the
  grading LUT (2304 x 48), its axes the log2 of red, green and blue over
  `kViewLutMinStop` .. `kViewLutMaxStop`; exposure stays a setting, the
  look's contrast is in the table (`contrast` 1). Sandbox scenes:
  `SceneLook.viewLut`. `SAVANNA_AUTOTEST` shows a frame through a table that
  hands the channels on by one and has no curve. Ready made:
  `sandbox/assets/textures/view_agx_mhc.png` (AgX, "Medium High Contrast";
  38 KB). A script can fold a scene-linear grade of its own into a table
  (`view_lut.write(path, grade=...)`).
- **`vfx::AtmospherePass::sunTint`**: multiplies the sun's colour on
  everything the sun lights (the scene's sun light through `DayNightCycle`,
  the ground's bounce, the clouds, the fog), not the sky's. The sky model's
  air is clean; dust and smoke redden a low sun more than it does.
- **`vfx::Weather::coverageScale`**: multiplies every preset's cloud
  coverage, for a scene with fewer or more clouds than the presets' in every
  weather. (A `Weather` sets the atmosphere's coverage, cloud density and
  haze every frame, so a value written to the pass does not last.)
- **`SceneLook`** (sandbox) sets more of a scene's light:
  `multipleScattering` (`AtmospherePass::multipleScattering`: 0 is a deep
  blue sky above a pale horizon where 1 is milky), `groundAlbedo` (the colour
  of the ground's bounce), `sunTint`, and `tonemapper` 6: no tone curve, to
  read light off a frame.
- **`veEvaluateLighting(s, sun0Shadow, ambient)`** and
  **`veLitReflectance(position, normal, roughness, lit, ambientShare)`** in
  `ve_lighting.glsl`: the lighting with its fill light returned on its own,
  and how much of a lit pixel's light is fill light (1 in the shade, next to
  0 in the sun), for passes that run after the forward pass.
- **The sun's small shadows without ray tracing: `vfx::ContactShadowsPass`.**
  The cascades skip casters smaller than two shadow texels and their bias
  leaves a lit gap wherever something stands on the ground, so pebbles,
  grass tufts and posts looked pasted on. The pass marches each sunlit
  pixel a short way (`length`, 0.35 m) towards the sun through the depth
  buffer and takes the sun's share out of the lit image where something is in
  the way. Opt-in: `renderer.graph().addPass<vfx::ContactShadowsPass>()`
  (`strength`, `length`, `thickness`, `fadeStart` / `fadeEnd`, `steps`).
  It only sees what is on screen, and it leaves alone what the cascades or
  ray-traced shadows already shade (with ray tracing it adds grass, which
  rays can't see). Not yet measured on a GPU: one full-resolution pass, up
  to 16 depth lookups per sunlit pixel within 70 m. `SAVANNA_AUTOTEST`
  compares a frame with the pass against one without.
- **`vfx::Weather::setWetness(wetness)`**: sets how wet surfaces are at once
  (they dry over minutes on their own). For a level that starts after rain,
  or a test that needs dry ground now.
- **`SAVANNA_AUTOTEST_KEEP=<folder>`** keeps the frames the autotest's
  picture checks compare (`check<n>_a.png`, `_b.png` with the setting
  changed, `_c.png`). Those checks now set their own conditions (clear, dry
  weather, a low sun, the view from the level's player start) and put the
  earlier ones back: a full run reaches them in rain at noon.
  **`SAVANNA_AUTOTEST_PICTURE=<n>`** runs only the n-th of those checks
  (0 = the first): with `SAVANNA_AUTOTEST=85` one check instead of all of them.
- **`veOpenAbove(p, known)`** in `ve_lighting.glsl`: whether nothing is
  straight above a point (1) or a roof, a ledge or a canopy is (0), from the
  top-down depth map the sky visibility draws around the camera. `known`
  returns 0 where there is no map (off, or beyond
  `RendererSettings::skyVisibilityRange`); the answer is then 1.
- **A pixel's albedo for passes that have none to read:
  `veLitReflectance(position, normal, roughness, lit)`** in
  `ve_lighting.glsl`. The forward renderer keeps no albedo buffer; this gives
  it back from the pixel's lit colour (that colour over a white surface's in
  the same light, 0..1 per channel). For a pass that reads the shadow maps
  (`FullscreenPass`: `samplesShadows`; a `vfx::ScreenSpaceTracePass`:
  `Shaders::lit`).
- **Ground that shades its own pits: `TerrainMaterial::microShadow`**
  (`"microShadow"` in a layer's material, 0..1, default 0). The layer's AO
  map then shadows the sun and the lamps as well as ambient light: under a
  low sun the gaps between stones go dark, at noon nothing changes
  (`veMicroShadow` in `ve_lighting.glsl`; no extra texture fetch). It needs
  an AO map that is bright on open ground and dark only in the texture's own
  pits. `Terrain::refreshMaterials()` shows changed layer settings at once,
  without the rebuild `update()` would start. `SAVANNA_AUTOTEST` checks that
  the setting is saved and loaded and that it darkens the sunlit ground.
- **Headless captures show textures as sharp as a GPU does:
  `RendererSettings::softwareAnisotropy`** (default on; env
  `VE_SOFTWARE_ANISOTROPY=0`). Lavapipe ignores a sampler's anisotropy for
  lookups with explicit gradients, which is how terrain layers, painted
  materials, decals and impostors are sampled: seen at a low angle they came
  out up to three mip levels blurred, and ground that is gravel on a
  graphics card was smooth sand in a screenshot. On a CPU device
  (`DeviceFeatures::softwareRasterizer`) `veSampleGrad` now takes up to 8
  taps along the longer gradient itself. GPUs are not affected.
  `SAVANNA_AUTOTEST` compares the two (on lavapipe: 1.15 times the fine
  detail at the same brightness).
- **Several models as the variants of one foliage layer:
  `mesh = "rock_a.gltf | rock_b.gltf"`** (`ve::loadLodModel`: each part is
  read like a path of its own and adds its variants). `;` still means one
  file per level of detail. `SAVANNA_AUTOTEST` checks both readings.
- **`AtmospherePass::groundBounce`: how much sunlight the ground bounces into
  the fill light.** The default (pi) is what the engine always did; 1 is what
  a matte ground reflects of a sun as bright as `sunIlluminance`. Together
  with a sun light of that intensity (`DayNightCycle::sunIntensity` 9) it
  gives the outdoor balance of sunlit sides against shade, about three times
  the contrast of the defaults. The sandbox's `SceneLook` gains `groundBounce`
  and `ambient` (`AtmospherePass::ambientScale`) to set it per scene; scenes
  without the fields look as before. `SAVANNA_AUTOTEST` checks that the light
  from below follows the setting.
- **Sky visibility: ambient light blocked by what is overhead**, without ray
  tracing. The shadow pass draws one more depth map, looking straight down
  around the camera, and the sky's ambient light and reflection are dimmed
  where something covers a point: under a roof without walls, a vehicle, an
  overhang, a tree. `RendererSettings::skyVisibility` (on), `skyVisibilityRange`,
  `skyVisibilityStrength`, `skyVisibilityRadius`; custom shaders that call
  `veAmbient` / `veEvaluateLighting` get it, and `veSkyVisibility(P, N)` is
  there for others. `FrameGlobals` gained `skyVisibility` and the directional
  shadow maps one layer.
- **Terrain: texture at every distance, and relief up close.** Ground layers
  are drawn on a scale ladder (real size nearby, 5x / 25x / ... larger copies
  further away), so far hills keep texture instead of fading to a flat colour.
  `TerrainMaterial::height` (a height / displacement map) with `heightScale`
  (metres of relief) adds parallax occlusion within 18 m of the camera:
  stones stand out of the sand. Both keys work in a biome's `material` and in
  `rockMaterial`; existing scenes just get the ladder.
- **Clouds rebuilt.** The cloud layer is a shell around the planet (it sinks
  to the horizon), shapes have billows, varied height and two scales of edge
  detail, and sunlight includes an approximation of multiple scattering, so
  clouds are bright and soft inside instead of flat grey with dark bases.
  Same `AtmospherePass` fields; a little more work per sample (one more
  noise fetch on detailed samples).
- **Levels of detail and collision meshes for placed models.** A glTF node
  `<name>_LOD0` with siblings `<name>_LOD1`, `_LOD2`... is spawned as one
  object whose static `MeshRenderer` switches between them by size on screen
  (crossfaded, on the GPU, through static batching); `<name>_COL` becomes
  its collision mesh when the model is placed with static colliders. New:
  `ve::MeshLodChain`, `MeshRenderer::lods`, `Model::nodeRoles`
  (`ModelNodeRole`), `modelNodeLodLevel`, `modelNodeIsCollider`; a
  `lodScreenSize` custom property on a level's node sets where it hands
  over. Existing models whose nodes happen to be named that way now draw one
  level instead of all of them on top of each other. docs/03-conventions.md,
  "Levels of detail and collision meshes of placed models"; D44.
- **Sandbox: the showcase scene** (docs/13-showcase.md), `scenes/showcase.json`:
  a savanna waystation dressed with CC0 Poly Haven photoscans (props, rocks,
  bushes, ground materials; three LODs and a collider each, processed by
  `tools/blender/showcase/`), modelled acacias, tall grass and the outpost
  kit's buildings. A `SceneLook` object in a scene sets its fog, haze, clouds,
  bloom, grading and GI and can turn the sandbox's game props and HUD off;
  `SAVANNA_HUD=0` hides the HUD anywhere. The sandbox's grass shader now
  lights blades side-on as well, so a low sun turns a field golden instead
  of leaving it the colour of the sky.
- **Grass blades bend.** A generated blade is now a strip of
  `GrassLayer::bladeSegments` pieces (default 3; `GrassDesc::bladeSegments`)
  that tapers to its tip and arcs over by `bladeCurve` (0 = straight, the old
  look, with `bladeSegments` 1), each blade a slightly different shade and
  darker at the root. Fields read as grass rather than as rows of triangles;
  a clump costs `2 * bladeSegments - 1` triangles a blade instead of 1, so
  short undergrowth layers should set `bladeSegments` 1 or 2.
- **Sandbox: the construction kit** (docs/14-construction-kit.md): 65 modular
  building pieces on a 2 m grid (foundations, floors, framing, walls in mud
  brick / plaster / timber / corrugated iron, roofs, openings, veranda parts,
  fence), each with three levels of detail, a collider and snap markers, and
  `scenes/homestead.json`, a homestead built from them. Masonry is drawn by a
  new shader, `sandbox/shaders/masonry.frag`: blocks computed per pixel in
  world space under a coat of render that has partly fallen off, so modular
  walls continue each other without repeating.
- **Tools: the homestead look-dev** (docs/15-homestead-lookdev.md): the art
  target for the homestead, built and path-traced in Blender by the scripts in
  `tools/blender/homestead/` (blueprint, Poly Haven asset manifest, one detail
  module per part, a scene assembler). The docs show it frame by frame from
  grey blockout to final, and the finished scene from six more cameras. It is
  not loaded by the engine or the sandbox.
- **Tools: the homestead as game assets, in progress**
  (docs/16-homestead-in-engine.md): `tools/blender/homestead/game_export.py`
  bakes the look-dev house part by part into models with three levels of
  detail, texture atlases and collision meshes (window glass as a glass
  material whose alpha is the dirt on the pane, 0 where it is clean);
  `game_trees.py` turns its
  thorn trees into models (bark tubes, a card per leaf spray);
  `game_cover.py` its scanned grass tufts, weeds, twigs and stones (a tuft
  with every blade of its scan at the first level, and how shut in each
  vertex is by the tuft's own blades in the vertex colours' alpha), and
  records where the look-dev scattered them; `game_ground.py` makes the
  yard's ground (a dust scan, and a soil composed from two scans as the
  look-dev mixes them); `game_scene.py` writes `scenes/homestead_hero.json`
  with the look-dev's yard, ground cover, veld, sun and cameras (and an
  ambient probe for the room and one for the space under the deck);
  `game_view.py` writes the look-dev's grade, white balance and display
  transform as a view LUT, so the scene shows colours as the look-dev's
  render does; `game_compare.py` undoes that table on a sandbox frame and
  on the look-dev's and prints how they compare as light, region by region
  (12 of 27 regions of the hero frame are within 0.15 stops now, 3 of 26
  were before the stage that added it); `light_split.py` renders the look-dev's
  frame lit by its sun lamp alone and by its world alone, to see what a
  shaded region has from each; `game_scene.py --out FILE` writes the scene
  elsewhere, with `--set` to try a value without touching the committed
  one. The baked assets and the scene are in
  `sandbox/assets` (`models/homestead/`, `materials/homestead/`,
  `textures/homestead/`, `scenes/homestead_hero.json`; 188 MB), so
  `SAVANNA_SCENE=scenes/homestead_hero.json` runs from a checkout.
  The sandbox reads `SAVANNA_FOV` (vertical field of view in degrees) to
  match a look-dev camera.
- **Sandbox: two hero buildings in the outpost kit**, modelled part by part
  (`trading_store`, `garage` in `tools/blender/outpost_kit/make_kit.py`): masonry
  painted in bands, flaking joinery, a veranda on posts, a roller door, fitted
  interiors; six more texture sets for them. The showcase scene is built
  around them, at golden hour. `SceneLook` gains `cloudScale` / `cloudDetail`.
- **Sandbox: the outpost kit** (docs/12-outpost-kit.md): 24 buildings, fences
  and props of a roadside settlement, modelled in Blender by
  `tools/blender/outpost_kit/` with three levels of detail and a collision
  mesh each, a prefab per piece (`prefabs/outpost/`) and a test scene
  (`SAVANNA_SCENE=scenes/outpost.json`). Buildings can be entered: folded
  corrugated sheets on a timber frame, rafters, furniture. 15 shared
  materials from photographed (Poly Haven, CC0) texture sets, all VE Painted:
  dirt and wear masks and baked ambient occlusion in the vertex colours.
- **Sky environment map: directional sky light and sky reflections without
  ray tracing.** `vfx::AtmospherePass` now blurs its sky into a small
  prefiltered map every frame (`Environment::skyEnvironmentTexture`,
  `skyEnvironmentAzimuth`), and `veAmbient` (every lit shader) takes the light
  from above from it: diffuse light by the surface normal, reflections by the
  mirror direction and roughness (`veSkyEnvironment(dir, roughness)` for custom
  shaders). Metal and smooth surfaces mirror the bright horizon and the darker
  zenith instead of one flat colour. Nothing to set up; without an atmosphere
  pass (or with `driveAmbient` off) the two flat ambient colours apply as
  before. `FrameGlobals::ambientSky.w` and `builtinTextures.w` carry it.
- **`AmbientProbe`: interior ambient light** (Create > Light > Ambient probe).
  A box, optionally with a pitched top to fit under a roof, inside which
  surfaces get `tint` x `intensity` x the outdoor ambient instead of the open
  sky's light and reflections, so rooms stop being sky blue and follow the
  time of day by themselves. A stand-in for the light through a room's
  openings, not a captured reflection probe. The 16 nearest the camera apply
  (`RenderStats::ambientProbes`); a model's `PROBE` marker node becomes one
  (custom properties `intensity`, `fade`, `tint`, `roofDrop`, `roofRidge`,
  `roofAcrossX`). The outpost kit's five enterable buildings carry one each.
- **Outpost kit: galvanised iron is metal.** The scanned sets leave the ORM
  metal channel empty; `make_textures.py` now writes bare (grey) metal into it
  and lowers its roughness (option `"metal"`), rust and paint stay rough and
  non-metallic.
- **`standard_painted.frag`: vertex colour alpha = baked ambient occlusion**
  (1 = open; it multiplies the occlusion map). Alpha was unused: meshes
  painted with Blender's default alpha of 1 don't change.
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
  tests in docs/18-perf-tests.md (`tools/perf`).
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
- **Frames read without the interface on an HDR display** (`Renderer::readFrame(done, false)`, and the videos agents make with a camera
  of their own while playing) all showed the last picture that had the interface. Test: `render.read_frame`.
- **A copied or moved project** built the code of the folder it came from, as its build files still pointed there. It is now
  configured anew. Test: `code` in `tools/test_editor.py`.
- The first plants placed by hand on a terrain are saved with the scene and can be undone. Test: `editor.scripted_terrain`.
- **Opening a project with the editor of another checkout** built its code against the engine used before, and the editor crashed
  loading it ("bad function call"). Test: `code` in `tools/test_editor.py`.
- **A road that crosses a river no longer dams it**: the road goes down into the river's bed (a ford) instead of lifting the
  bed to its own height. Test: `world.road_ford`.
- A grass whose `environment` rules changed while the scene was open kept growing by the old ones.
- **Foliage layers that share a material sway by their own wind**: `FoliageType` wrote its sway, flutter, branch sway and height
  into the materials of its meshes, so of the layers using one `.material` file (or one model) the last one's counted for all:
  a palm's fronds beside knee-high herbs moved off its trunk. Each layer's wind now goes on a copy that follows the shared
  material (new: `StandardMaterial::windCopy`); variants of different height in one layer get their own too. No more draw calls.
  Editing a material file no longer stops the wind of the plants using it. A mesh placed by hand with a plant's material no
  longer sways because the plant does: use `windCopy` or `setWind`. Test: `render.wind_shared_material`.
- **Play in the editor's view showed the game from the editor's camera** in scenes without a Camera of their own, whose game makes
  one with its player: it looked as if the player couldn't be moved. The view goes to the game's camera as soon as there
  is one. The game also gets the keys and the mouse at once: before, they stayed with the toolbar Play was pressed in.
- **Stop left the scene without its sun**: it removed everything made at run time, also what was there before Play (the Sun
  and Moon of a `vfx::DayNightCycle`). Now only what the game made goes. The renderer's options, the passes that run and
  the scene's weather go back to how they were too. Tests: `edit`, `savanna` in `tools/test_editor.py`.
- **`GameModule::sceneLoaded()` got no objects** in `roots` when a game started in a scene (Play standalone, veplayer, a packaged
  game): they still waited to be added. Savanna found no `PlayerStart` and began at a fixed place, in the river basin
  in the swamp. Test: `play` in `tools/test_editor.py`. Collapsing in Savanna also wakes you at the `PlayerStart` now.
- **Shadows of translucent leaves flickered as the camera moved**: the pattern that lets their light through changed with what
  else was in view (`veShadowLayerSeed`). Now it stays with the plant.
- **Impostors baked when a scene loads are compressed and cached at last**: the job found the impostor gone and gave up, so every atlas
  took 100 MB instead of 25 and was baked again at each load. The jungle takes 2.2 GB of video memory instead of 4.6
  from its second load. Such bakes also follow the model's `impostorFrames`, `impostorResolution`, `impostorAlphaCutoff` and
  `impostorBackground` now. Test: `render.impostor_cache`.
- A marker (`// @ve-ray-tracing`, `// @ve-light-visibility`) added to a game's shader while the editor is open builds that variant with
  the next code build, not only after CMake is run again.
- `world.json` refused the smallest value of some settings (a delta's `"depth": 0.1`).
- **A scene split into sector files loses no objects any more** (`WorldStreamer::sectorFolder`). Saving deleted a
  sector file that couldn't be read, such as one with a merge conflict: now it is left alone and named in the status,
  and a save that would have to put something into it writes nothing. Changing the folder left the objects of sectors
  not read yet behind, and clearing it or deleting the WorldStreamer the unloaded ones: now all come along. **Save
  scene as** kept the folder, so that two scenes wrote to the same files: the copy gets its own. Saving in the frame an
  object was created left it out. New: `WorldStreamer::setSectorFolder()`, `freeSectorFolder()`, `releaseAll()`,
  `damagedSectorFiles()`, `Scene::pendingObjects()`. Tests: `scene.sector_files`, `panels` in `tools/test_editor.py`.
- **Ambience and other looping sounds played on after Stop** in the editor.
- **The Asset panel kept coming back in front of the Inspector** once a material, biome or plant had been opened, and
  the question about unsaved work could open again and again.
- **The music of the previous scene played on** after another one was opened. A mood that is removed now fades out
  and is no longer the base mood (`MusicPlayer::removeMood`); a track both scenes have carries on. New:
  `MusicPlayer::audibleTracks`. Test: `audio.scene_music`.
- Rivers of a world baked by a Visual Studio build (the World Builder) loaded without their course, so they
  had no bed and no water. Bake such a world again.
- **Cooked sectors along rivers that join by position were stale right after cooking**, and a brush edit under a river
  didn't outdate the sectors of those flowing into it. An edit beside a river or road no longer outdates all of it.
  Sectors along rivers and roads with brush edits cook once more. `TerrainSource::readsEdits` is gone.
  Test: `world.river_sectors`.
- Rare crash at startup in MinGW builds: threads that took the file system's lock for the first time
  together could abort (`ve::vfs`).
- Headless runs no longer take the real mouse's position when their window has the keyboard focus.
- **Ledges in the terrain's collider.** Every 128 m (64 cells) the ground a car or a character stands on had a
  flat step over the first cell where it falls towards +x or +z, high enough on a slope to throw a fast car off the
  road. `Collider::heightfield` now pads odd sample counts without collision. Test: `world.terrain_collider_edges`.
- Prefab files that leave fields out no longer make every instance store the defaults as overrides.
- **Windows: the picture is no longer stretched on a scaled display.** The window is DPI aware, so
  `VE_RESOLUTION` and `EngineConfig::width` / `height` are real pixels. At 150 % the same size now
  opens a window two thirds as wide on screen, and sharp.
- **Ray-traced and screen-space bounce light, occlusion and reflections are far less noisy.** The
  two numbers that turn the rays each frame depended on each other, so every pixel kept a grain that no
  amount of averaging removed. Shaders get an independent pair from `veFrameNoise2()` (`ve.glsl`).
  `TemporalAccumulator` averages a fresh pixel evenly, and GI and reflections keep a longer history
  (`temporal.blend` 0.04 and 0.1, `clipGamma` 2). Test: `render.trace_noise_converges`.
- **DLSS Ray Reconstruction works** (`VE_UPSCALER=dlss VE_DLSS_RR=1`): run on an RTX GPU for the first
  time. It gets full-resolution, unblurred rays (it left square blotches before), roughness without
  the G-buffer's sign, and the reflections' hit distance (`UpscalePass::specularHitDistance`). Test:
  `render.ray_reconstruction_guides`.
- A world with rivers and many grass layers took minutes to load in an MSVC Debug
  build, frozen, while the log said seconds. `SplinePath::closest` keeps its
  segments in a flat grid instead of a hash map (whose checked iterators share one
  lock), a grass layer's first bake uses every worker, and the loading times in the
  log and in `Engine::loadEvents()` are real seconds. Test: `world.spline_closest`.
- `Foliage` no longer serializes the scene's `FoliageEdits` four times a second to
  see whether they changed (a 100 ms hitch each time in Debug with the menu
  valley's 4,774 plants).
- Terrain: with a high `lodFactor` on a big world the ground dropped to a coarse
  block for some frames (a mountain vanished): the LOD meshes on the way to the
  drawn ones were freed as unused. Test: `world.terrain_lod_holds`.
- **The editor no longer freezes for a frame every 5 seconds.** The asset
  browser re-read the asset folders on the main thread (210-330 ms with 1900
  files); a worker does it now, and the last list stays up meanwhile. The asset
  pickers and file menus, which froze the same way every 3 s while open, use
  that list too. API: `Editor::refreshAssetBrowser`, `assetBrowserScanning`,
  `assetBrowserLists`, `listAssets`.
- **Sandbox: the player starts at the scene's `PlayerStart` after opening a
  scene in the editor.** They stayed where the scene before had them, under the
  ground of a higher one (the outposts). `PlayerStart::onGround` off starts
  them at the marker's own height, on a floor or a roof.
- **Reflection probe captures no longer break validation**
  (`ReflectionProbePass`): the shadow maps the capture's materials are bound
  with were still depth attachments when it drew
  (VUID-vkCmdDrawIndexed-imageLayout-00344). Testbed tests now fail on
  validation errors (`Device::validationErrors`).
- **A testbed test that times out fails**: it was reported as passed, its
  checks never run. The testbed also honours `VE_VALIDATION` now.
- **Scenes with rivers or lakes load on ray tracing GPUs** (`river.frag`):
  loading `scenes/savanna.json` without a pipeline cache looked like a hang
  after "Placing vegetation". The driver was compiling the river's ray tracing
  variant, which had the whole lighting code inlined four times (over six
  minutes on an RTX 5070 Ti Laptop, now 25 s next to the other shaders). It is
  there once now, and the water looks the same. Test: `render.shader_size`.
- **Slow pipeline compiles are named and kept**: the log says which pipeline
  loading waits for after 10 s, and `pipeline_cache.bin` is also written once
  slow background compiles are done, not only at a clean exit, so killing a run
  no longer means compiling everything again (`Device::savePipelineCache`).
- **The null GPU driver builds with MSVC** (`engine/nullgpu/NullVulkanDriver.cpp`):
  its exported entry points clashed with the prototypes in the Vulkan SDK's
  `vk_icd.h` (C2375), which stopped every MSVC build.
- **MSVC builds catch the engine's exceptions again** (`cmake/Dependencies.cmake`):
  Jolt's `_HAS_EXCEPTIONS=0` reached `ve_engine` and made `std::exception` a
  different type there than in the game, so handled errors (a texture looked up
  by file name) ended the game with "Fatal error: Asset not found".
- **Sky no longer shows below the homestead's hills** (right of the hero view):
  the ridge's near edge is closed down to the plain
  (`tools/blender/homestead/hills_skirt.py`). Test: `render.homestead_hills`.
- **Savanna river-bank trees are placed** (`tools/blender/savanna/game_scene.py`):
  the fever trees, figs, sausage trees and guarri on the banks asked for
  `Riverbank:1, *:-1`, which sums to nothing anywhere, so none grew. They now
  ask for `Riverbank:1`.
- **Games with an output directory get their changed shaders on every
  build** (`cmake/Game.cmake`): the copy was a post-build step of the
  executable, so a shader-only change never reached the game's `shaders/`.
  It is now a target the game depends on.
- **Testbed render tests wait for pipelines to finish compiling** before
  they measure (`settling()`), so a cold pipeline cache no longer fails them.
- **A reflection under a roof is no longer dimmed when it leaves under the
  roof's edge.** The sky's reflection took the surface's sky visibility,
  which says how much of the whole sky a point sees: next to none for a
  window under a veranda. But a mirror shows one direction, and seen from
  the yard that direction leaves below the roof's edge. `veSkyVisibility`
  now follows the mirrored direction to the edge (see Added) and
  `veAmbient` uses that answer for smooth surfaces, the wide one for rough
  ones, blended by roughness. What changes in a scene: glass, polished
  metal and wet surfaces under open roofs mirror the sky beyond the eave;
  rough walls there are as before. Cost: none in lookups. `SAVANNA_AUTOTEST`
  puts its glass pane under a roof for it.
- **The horizon in a smooth surface's reflection is a line, not a wide
  blur.** Where a reflection turns from the sky to the ground's colour it
  blended the two over a band of 0.03 + 0.97 x roughness in the sine of the
  elevation: 7 degrees either way at roughness 0.1, so a window that mirrors
  the low sky showed half ground. The band is twice the roughness squared
  now (at least 0.02): narrower below roughness 0.5, the same there, wider
  above.
- **The ground's bounce no longer lights a wall above its own building's
  shadow.** The bounce asked whether the sun shines at four places 1.5 m
  above a surface point. For a point high on a wall those places are above
  the shadow that the building lays on the ground in front of it, so the
  shaded side of anything taller than a hut was lit as if by sunlit ground.
  In the open each place is now 1.5 m over the ground wherever the ground
  lies below the surface point (`veTopHeight`, see Added); a place found in
  shade is asked once more 0.8 m over the ground, so the shadow that a
  roof's edge or a branch lays across mid-air does not count while the
  ground under it is lit. What changes in a scene: the upper walls of
  buildings on their shaded sides, and the crowns of trees over their own
  shadows, get less of the bounce; the ground and whatever lies level with
  it are as before. Not covered: shade less than 1.5 m deep at those
  places (a low wall, a high sun), and the places stay 2.5 m out however
  high the surface is. Cost: up to 4 more depth-map lookups per lit pixel
  within the sky visibility's range, and up to 4 more shadow lookups where
  the ground lies lower and in shade. `SAVANNA_AUTOTEST` adds a cube whose
  ground lies in a wall's shadow to its bounce check (none of the bounce);
  the cube under a slab in the same check, with the sun 9 degrees up, now
  gets three quarters of the open cube's bounce where it got 99 %, because
  the shadows of the test's other cubes cross one of its four places.
- **Screen-space occlusion no longer darkens sunlight.**
  `vfx::ScreenSpaceGIPass` multiplied the whole lit pixel by its occlusion
  (`aoStrength`, 0.7), the sun's light included, so every sunlit surface with
  something near it was dimmed as if it stood in shade: a wall behind a
  railing, posts, a deck under a roof, the ground round a tank stand. The
  occlusion now counts against the pixel's fill light only (the sky, the
  ground's bounce, probes); the sun and the lamps keep their own shadows.
  The pass works out the fill light's share of the pixel from the lighting
  itself (`veLitReflectance` with `ambientShare`, see Added), as it does the
  albedo. The same in the ray-traced version (`rt_gi.frag`; compiled, not
  seen on a GPU yet). What changes in a scene: sunlit and lamp-lit surfaces
  in corners and behind clutter are brighter, shade is as before. Cost: the
  pass's one lighting evaluation now runs for every traced pixel that found
  occlusion, not only those that got bounce. `SAVANNA_AUTOTEST` measures
  what the occlusion takes off a wall in a niche, in fill light alone and
  under a lamp.
- **Sky light no longer leaks onto a wall under a roof.** `veSkyVisibility`
  asked of eight points on a cone 35 degrees above the horizon whether they
  see the sky, and close under a roof those points lie above the roof and
  said yes: a wall under a veranda, an eave or a carport kept four fifths of
  the sky's light however far the roof reached (the self-test's wall, under
  a roof that reaches 3.3 m to every side: 83 %). An upright surface with
  cover straight above it now keeps its points level and gets a second
  estimate: where the roof ends along the wall's normal, how high the roof's
  edge is there, and from the two how much sky shows between that edge and
  the horizon (the same wall: 41 %; `skyVisibilityStrength` leaves 20 % at
  the least). Floors, walls with open sky above them and everything else
  are as before. What changes in a scene: walls under roofs and deep eaves
  are darker and less blue, most at the top. Cost: about 20 depth-map
  lookups instead of 9 on such a wall, and only there. `SAVANNA_AUTOTEST`
  compares a wall under a wide roof with the same wall in the open.
- **The sunlit ground's bounce no longer goes by the occlusion map.**
  The ambient light gave a surface none of that bounce once its occlusion
  (`VeSurface::ao`: an occlusion map, vertex alpha) fell below 0.7, and only
  part of it below 0.95. That guard is for interiors (it stops a bright band
  under every ceiling: the bounce asks about the sun 1.5 m over a point,
  which can be above the roof), but it also caught every ribbed drum, pitted
  rock or prop standing next to another, and the top and the foot of every
  wall under a veranda: they had the sky's light alone and came out dark and
  cold beside sunlit ground. Where the top-down depth map of the sky
  visibility reaches (`veOpenAbove`, see Added) occlusion now only dims the
  bounce as it dims the rest of the ambient light, and the roof is asked
  about instead (`veGroundBounceVisibility`): for a surface under cover, each
  of the bounce's four points that is under cover as well asks at two
  heights below the roof and takes the better one, 1.5 m up and level with
  the surface, or level and 1.2 m lower where the roof is lower than that.
  A closed room so gets none of the bounce, with or without an occlusion
  map, and a wall under a veranda all of it. The guard stays for surfaces
  beyond the map's range, and with `RendererSettings::skyVisibility` off
  nothing changes. Not covered: the map holds no walls, so a point past the
  wall of a room under 3.6 m across, or level with the low side of a sloping
  ceiling, counts as in the open and lets bounce in; such a room wants an
  `AmbientProbe`. What changes in a scene: things with an occlusion map are
  brighter and warmer on their shaded sides, outdoors and under open roofs,
  more so with a strong `AtmospherePass::groundBounce`. Cost: one more
  depth-map lookup per lit pixel; under cover 4 to 8 more, and up to 4 more
  shadow lookups. `SAVANNA_AUTOTEST` measures the bounce on a half-occluded
  cube in the open and under a slab, and on a plain cube in a closed shed.
- **Screen-space GI no longer makes dark things glow in the colour of the
  ground.** `vfx::ScreenSpaceGIPass` had no albedo to go by (the thin G-buffer
  holds none), so it lit every surface as one 60 % bright, in the pixel's own
  hue. A rusty drum, a dark stone or wet wood beside sunlit ground took five
  to nine times the bounce it should and turned the ground's colour (orange,
  on red earth). The pass now reads the albedo off the pixel itself: its lit
  colour over what a white surface there would show (`veLitReflectance`, see
  Added). The same in the ray-traced version (`rt_gi.frag`; compiled, not
  seen on a GPU yet). What changes in a scene: dark surfaces near bright
  ones are darker and keep their own colour, white ones take a third more
  bounce than before; `intensity` means what it did. Cost: one lighting
  evaluation per traced pixel that got any bounce (the trace runs at half
  size). `SAVANNA_AUTOTEST` puts a dark and a white cube on a glowing panel
  and checks that the bounce adds the same share of light to both.
- **Grass clumps no longer stand in rows.** A grass layer places its clumps on
  an R2 sequence, which is a lattice: dense blades hid it, but tufts standing
  half a metre and more apart (a `GrassLayer` with a `mesh`, or any layer
  thinned out by distance) lined up in diagonal rows across the whole field.
  Each clump is now also moved off its place by a hash, by up to half the
  spacing of the clumps drawn with it (`ve_grass.glsl`). Positions stay fixed
  as the camera moves; existing fields keep their density and look, with
  their clumps a little less evenly spaced.
- The showcase scene's stones, rocks, small boulders, bushes, shrubs and
  acacias listed their models with `;`, which reads as "one file per level of
  detail": every layer drew only its first model, and the others stood in for
  it in the distance. They are listed with `|` now, so each layer has all its
  variants (`scenes/showcase.json`, `scenes/homestead.json`).
- TAA: one NaN or infinite pixel in the scene colour (a degenerate normal, a
  glint straight into the sun) grew into a black square that stayed in the
  history. The resolve now ignores such pixels.
- Ambient light indoors: a bright band ran under every ceiling, where the
  ground-bounce probe (1.5 m above the surface point) came out above the
  roof into the sun. Surfaces with low occlusion (`VeSurface::ao`, e.g. baked
  into a painted mesh's vertex alpha) now get no sunlit-ground bounce.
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
