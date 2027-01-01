# Effects: simulated smoke and fire, and the plan for an effects editor

Only the trial (stage 0 of the plan below) exists. The effect files, layers and editor the plan describes don't yet.

## The trial: one simulated fireball

`vfx::FluidVolume` ([FluidVolume.hpp](../effects/src/vfx/FluidVolume.hpp)) is an object's fireball: a box of 96^3 cells
in which compute shaders (`effects/shaders/fluid_*.comp`) move smoke, heat and fuel every frame, and a ray per pixel at
half resolution draws them (`volume_march.frag`), lit by the sun, the sky and the fire itself. One volume at a time, set
up in code, and not among the default effects:

```cpp
renderer.graph().addPass<vfx::FluidVolumePass>();       // once
auto& fireball = object.addComponent<vfx::FluidVolume>();
fireball.restart();                                     // bang
```

To look at it: `testbed --test render.fireball --fx --size 2560x1440 --shots <dir>`. Switches for measuring:
`TESTBED_FLUID_NEAR=1` (it fills the picture), `TESTBED_FLUID_PAN=1` (the camera walks past), `TESTBED_FLUID_CELLS=64..160`.

**Cost**, RTX 5070 Ti Laptop, 2560x1440, 60 steps a second, GPU ms of its two passes together, the fireball filling the
picture. A run's dearest frame varies by about 0.4 ms:

| | dearest frame | average over 6 s |
|---|---|---|
| 96 cells, native | 2.8 - 3.2 | 1.9 - 2.1 |
| 96 cells, DLSS Quality | 1.8 - 2.1 | 1.2 - 1.4 |
| 128 cells, native | 3.6 | 2.7 |

The simulation alone takes at most about 0.2 ms at 64 cells, 0.5 - 0.8 at 96, 1.2 - 1.5 at 128 and 2.8 at 160. Textures:
about 55 MB at 96 cells, 130 MB at 128.

**What it showed**
- Simulating live is affordable: one fireball at 96 cells costs less to simulate than to draw. Recording them is for
  having many at once.
- The target of 2.5 ms for a close explosion is met with DLSS Quality and missed by 0.3 - 0.7 ms at native resolution.
  Drawing is what to make cheaper.
- 64 cells already look close to 128: the fine detail comes from noise when drawing.
- With real DLSS and a moving camera there are no ghost trails. Dark smoke gets slightly streaky along the camera's
  movement, as DLSS is told how the scene behind the smoke moves, not the smoke: to fix in stage 2.

**Not there yet**: smoke casts no shadow on the ground, the light on the surroundings is an ordinary point light the
test moves, more than one volume, wind, objects in the smoke's way, recording.

---

## The plan

**Status:** agreed 2027-01-01 as far as stage 0 (the trial above). Nothing else here is built.

Costs marked *measured* were measured on the RTX 5070 Ti Laptop. Everything else is an estimate or a target, and says so.

### 1. Recommendation

- **An effect is a file** (`.effect`) made of **layers** on a timeline: fire and smoke, sparks, debris, light, scorch mark, sound, water. Each layer has a few main controls and optional **modules** (wind, drag, turbulence, collision).
- **Layers and a timeline, no node graph.** A graph can express more, but every effect on the list fits layers, and layers are far quicker to learn.
- **Smoke and fire are real 3D volumes** from a fluid simulation on the GPU. While you edit, it runs live. On save, one-off effects such as explosions are **recorded**, so a game can play many at once for the cost of drawing them.
- **Particles move to the GPU.** The CPU keeps timing, lights, sounds, decals and physical debris.
- **Engine, effects and editor stay generic.** They get mechanisms; what happens in a particular game's world (what can burn, how fire spreads, what is saved) is that game's data and code.
- **New layer and module types register like components do today**, from the engine or a game's `code/`, and the editor builds their controls by itself.

### 2. What exists, and what limits it

| Feature | Can do | Limit |
|---|---|---|
| `ParticleEmitter` | Box / sphere spawn, wind, drag, streaks, soft edges, haze by distance | Simulated and sorted on the CPU, 32,768 drawn. **Not lit** (smoke ignores sun and lamps). Three colour keys, no curves. Texture and blend mode can only be set in code |
| `Fire` | Good cheap flames, coals, heat haze | Flat additive sheets: no smoke, no light of its own, can't look like a fireball |
| `VolumetricFogPass` | Lit haze, sun shafts, temporal accumulation | Height fog only: no local volumes |
| Clouds | The lighting tricks dense smoke needs (multiple scattering, self-shadowing) | Sky only. The method carries over |
| Water simulation | Ripples, froth and foam from `WaterDisturber` and `splash()` | Foam halves in about 1.5 s; window 128 m. Waves travel at 1.2 m/s, so a fast boat's V would be far too narrow. **Rivers and lakes only:** the sea (`vfx::Water`) ignores it |
| Decals | Scorch marks, with lifetime and fade | None that matters |
| Point lights | 256, clustered, ray-traced shadows | Need a scene object each: no short-lived lights |
| Compute | Used for culling, skinning, ray tracing | One queue. No 3D textures in the render graph, no 3D storage images in shaders: both must be added |
| Foliage and grass | Plants can switch to another look by id; saved | Grass masks are baked, so a game cannot change the look of an area while it runs |
| Asset kinds | A registered struct gets a New entry, a tile and a form | Flat fields only: no lists of typed parts, curves or gradients |
| Asset preview | Models, materials, prefabs | Draws still pictures and reads them back: too slow for effects |
| Edit mode | World paused except `runInEditor` objects | Effects need their own clock |
| Multiplayer | Host decides; messages, replicated state, save state | Nothing for effects |

**Measured today:** a Savanna frame (camp, 17:36, clear, 2560x1440 requested, no upscaling, ray tracing on) takes **17.0 ms** of GPU time. Fog is 2.6 ms of that; fire and particles together 0.08 ms. So at that resolution without DLSS the game is already at about 60 fps, and effects come on top.

### 3. The effect file

```json
{ "version": 1, "duration": 6.0, "loop": false, "importance": "High",
  "controls": { "size": 1.0, "heat": 1.0 },
  "layers": [
    { "type": "Volume", "name": "Fireball", "start": 0.0, "length": 0.4,
      "fields": { "size": [6, 8, 6], "fuel": 1.0, "burst": 9.0, "soot": 0.7 },
      "modules": [ { "type": "Turbulence", "fields": { "strength": 1.2 } } ] },
    { "type": "Light", "follow": "Fireball" } ] }
```

- JSON through `DataAssets`, so it reloads live and packages like every other asset.
- Two new value kinds, usable by any registered type: a **curve** (over the particle's or effect's life) and a **colour gradient** (HDR).
- **Controls** are the few values an effect offers to whoever places it ("size", "heat"). One barrel explosion then serves small and large barrels.
- A layer type this build doesn't know keeps its data when saved, as unknown components do.

### 4. Layers, modules and adding your own

| Layer | Makes | Runs on |
|---|---|---|
| Sprites | Sparks, embers, dust, spray, droplets: lit, sorted, animated textures | GPU |
| Volume | Smoke and fire | GPU |
| Flames | Today's `Fire`, for torches and distant fires | GPU |
| Trail | Ribbons; burning streamers behind debris | GPU |
| Debris | Chunks and planks that bounce | CPU (physics) |
| Light | A short-lived light that can follow a volume's brightness | CPU |
| Mark | Scorch or wet decal on what is under it | CPU |
| Water | Splash, foam, ripples | existing simulation |
| Sound, Shake, Event | A sound; camera shake; a named moment for game code | CPU |
| Effect | Another effect file | - |

Adding a kind:

```cpp
struct Swirl { float speed = 2.0f; };
VE_REGISTER_TYPE(Swirl, "Swirl") {
    t.effectModule({.shader = "swirl.comp"});
    t.field("speed", &Swirl::speed).range(0.0f, 20.0f);
}
```

- Built-in modules are branches of one simulation shader that reads their values from a buffer: editing never compiles anything.
- A custom GPU module is a small `.comp` file run over the layer's particles after the built-in ones. It hot-reloads like other shaders. Cost: one more dispatch per layer that uses it.
- A custom layer is a C++ class with start, update and draw hooks.
- **Effects nobody has thought of yet.** Layers are named for what they do, never for one effect: there is no "blood" or "explosion" layer. Blood shows what that asks for, and each piece serves others too:

| Blood needs | Piece | Also for |
|---|---|---|
| Spray along the hit | `play()` takes a direction and a strength | Sparks, wood chips, water |
| Wet, lit drops and strings | A "liquid" look for Sprites and Trail: glossy, lit, stretched | Water, oil, mud, slime |
| Stains where drops land | Marks at landing points: the CPU follows a few chosen drops per burst with physics rays | Paint, mud, soot |
| A pool that grows, darkens and dries | Curves for a Mark's size, colour and gloss | Oil leaks, puddles |
| Stains on a moving object | Marks that follow what they hit | Bullet holes on vehicles |

Limit: marks are projected boxes, so on an animated body they can follow one bone but slide where skin bends. Proper wounds on characters would be a feature of their own. Who bleeds, and whether blood is on at all, is the game's.

**Considered:** generating one shader per effect. Fastest at run time, but every added module would mean a compile wait, and the driver already needs up to a minute for some pipelines.

### 5. Smoke and fire

**Simulation.** A 3D grid per volume holds velocity, smoke, heat and fuel. Each step moves them along, burns fuel into heat and soot, lifts hot gas, adds swirl and keeps the flow from compressing. Fuel, heat and soot are what make the look of picture 1: white core, orange, then dark smoke.

**Live or recorded**

| | Live | Recorded |
|---|---|---|
| For | Editing; fires that react to wind or move | Explosions, puffs, distant loops |
| Cost | Simulation + drawing | Drawing only; copies share the data |
| Memory | About 40 MB per 128³ volume, plus 40 MB shared | About 17-34 MB per effect (64³, 64 frames) |

The editor shows one tick box, "Reacts to wind and movement". Without it the effect is recorded on save.

**Lighting.** Each volume gets a small light grid: sun (with shadows) and sky through the smoke, and the fire's own glow spread through the smoke around it. Flames take their colour from heat.

**Drawing.** One half-resolution pass marches every visible volume together, so overlapping ones blend correctly. It accumulates over frames and takes the haze in front of it as particles do.

**On the surroundings.** Light layers light the scene. Smoke also dims the sun on the ground, through a small map the light visibility pass reads.

**Known limits**
- Fire won't appear in ray-traced reflections; only its light will. Picture 4's wet garage floor will have the glow, not a mirror image.
- Fast fire and temporal upscaling (DLSS) can smear. Checked in the trial.

**Considered:** filmed or pre-rendered flipbook sprites, as picture 1's tutorial uses. Cheapest, but they need an outside tool, can't be edited live and don't take the scene's light. Sprites can still play them.

### 6. Water

- **Hits.** A query finds where a path crosses a river, lake or the sea. A Water layer then calls the existing `splash()`, and Sprites make crown, spray and droplets. Bullet, rock and barrel differ by one "size" control.
- **Impact table.** An asset that maps a game's own surface names to effects, so a shot calls one function.
- **Wakes.** A new `WaterWake` component remembers the hull's path and draws it into a wake map: the spreading V at its true angle, and a strip of churned foam that lasts 10-30 s. The existing simulation keeps the detail near the hull. Spray comes from an effect driven by speed.
- **The sea** learns to show ripples, foam and wakes as rivers and lakes do.
- There is no boat in the engine or Savanna. The example is a simple driven hull, not a finished vehicle. Bigger sea waves are not part of this.

### 7. Effects over an area (and how a game spreads fire with them)

The engine, the effects module and the editor have no idea of what can burn or how fire spreads. They show an effect over an area that the game describes.

| Part | Where |
|---|---|
| **Area**: a grid of strengths (0-1) over the ground that the game fills and changes at any time, stored only where it isn't 0 | effects |
| **Area effect**: plays an effect file over it, denser where it is stronger, full detail close by and cheaper further off, within a fixed budget; lights are shared out over it | effects |
| **Ground look**: a game can also give an area a tint, a glow and a height factor, which the terrain and grass shaders apply | engine, generic |
| What burns, how fire spreads, wind and fuel, burnt grass and plants, damage, growing back, saving, sending to other players | `sandbox/`: Savanna's own code |

- The same pieces do gas, frost, mud or a spell.
- The editor previews an area effect on a shape you paint or a growing circle, so a fire front can be designed without any game rules.
- A game whose fire doesn't spread needs none of this: it places a fire effect.

### 8. Using effects

- **In a scene:** drag the file into the view. It becomes an object with an `EffectPlayer` (play on start, its controls).
- **From code:**

```cpp
auto boom = vfx::play("effects/grenade.effect", position, {.size = 1.5f});
vfx::playForEveryone("effects/grenade.effect", position);   // the host tells every player
```

- **Multiplayer:** effects are for show only. One small message carries file, place, seed and start time, so everyone sees much the same. Looping effects arrive with their object.
- Offline and on a server without graphics the same calls work; the server draws nothing.

### 9. Speed

**Targets** at 2560x1440, effects quality High (to be measured at every stage)

| Case | GPU | CPU |
|---|---|---|
| One grenade close by, at its peak | 2.5 ms | 0.2 ms |
| Ten explosions in view | 4 ms | 0.5 ms |
| Burning car | 1.5 ms | 0.1 ms |
| Boat: wake and spray | 0.7 ms | 0.1 ms |
| 300 m fire front | 3 ms | 0.5 ms |
| Nothing playing | under 0.05 ms | under 0.05 ms |

- **One player setting,** "Effects quality" (Low to Ultra), which sets a GPU budget.
- Over budget, the least important and smallest on screen give way first: fewer march steps, live to recorded, fewer particles, then sprites only.
- Out of view: nothing is drawn, loops pause and catch up, one-off effects only keep time.
- Fixed pools for particles and volumes: no allocation while playing.

### 10. The editor

```
+-----------------+----------------------------------+------------------+
| Layers          |  the scene's view, effect        | Fireball         |
|  o Fireball     |  playing where you look          |  Size    6 8 6   |
|  o Sparks       |                                  |  Fuel    ----o-  |
|  o Streamers    |  1.9 ms GPU  0.1 ms CPU  38 MB   |  Soot    ---o--  |
|  o Light        |                                  |  Heat    [curve] |
|  + Add layer    |                                  |  + Add module    |
+-----------------+----------------------------------+------------------+
|  > ||  loop  speed 1x   0 s ---|---- 1 ------- 2 ------- 3 --------- |
|  Fireball  [====]                                                     |
|  Sparks    [|]                                                        |
+-----------------------------------------------------------------------+
```

- **Double-click an effect** and it plays in the open scene where you are looking: real light, grass and water. A small stage scene (ground, wall, pool, grass) comes with the editor for work outside a level.
- **Add layer** opens ready-made ones (Fireball, Smoke column, Sparks, Dust ring, Spray). New effects start from a template or empty.
- Play, pause, slow motion, loop, solo and hide a layer, jump in time. Jumping back replays from the start, since a simulation can't run backwards.
- Every change shows at once, with undo. The cost is always in view.
- Values of each layer: the main ones first, the rest folded away.

### 11. What happens to particles and `Fire`

Scenes and code that use `ParticleEmitter` and `Fire` keep working unchanged. In the last stage both run on the new system behind the same fields, the CPU particle code goes, and the editor can turn either into an effect file. Rain keeps stopping at roofs, using the top-down depth map the renderer already has.

### 12. Stages

Each is its own branch and pull request, with tests, docs and measured costs.

| # | Contents | You can then |
|---|---|---|
| **0** | Trial: one simulated fireball in the testbed, with captures and timings | See the look and the real cost before anything is built on it |
| **1** | Effect files, GPU sprites, light, mark and sound layers, the liquid look, stains where drops land, curves and gradients, `EffectPlayer`, `play()`, the editor with timeline | Make, save and place sparks, dust, bullet hits and blood splashes |
| **2** | Volumes: live, recorded, lit, with smoke shadows | Make fireballs, smoke, a wood fire and a burning car (pictures 1 and 4) |
| **3** | Debris, trails, shake, impact table, `playForEveryone` | Finish grenade and barrel explosions (picture 2) |
| **4** | Water hits, spray, wakes, the sea | Shoot the water, drive a wake (picture 3) |
| **5** | Areas, area effects and the ground look, tested on made-up areas in the testbed. Then, as a change of its own in `sandbox/`, Savanna's spreading fire | Play any effect over a changing area; set the savanna on fire |
| **6** | Budget and quality setting, old particles and fire moved over, cost report | Rely on it in a full scene |

If stage 0 misses its target (a 128³ volume simulated and drawn in 2.5 ms at 1440p), volumes become recorded-only in games and live only in the editor. The rest of the plan stands.

**Check for openness.** From stage 1 on, every stage also makes two effects that are not on the list (steam leak, falling leaves, magic, insects...) in the editor alone. Whatever can't be made that way is a gap in the layers, to fix there.

**Example effects** are generic (explosion, wood fire, splash, wake, blood) and come with the editor as files a project can copy. The testbed has its own, so no test reads `sandbox/`.

**Tests.** Testbed: spawn counts, curves, particle collision, pool limits, recorded against live, haze and light on smoke, sea ripples, wake angle, an area effect following its area as it changes, replication of `playForEveryone`. `tools/test_editor.py`: make, edit, undo, save and reopen an effect, and a project that adds its own layer and module. Captures are compared with the four pictures by eye and shown to you.

### 13. Risks

| Risk | Answer |
|---|---|
| Volumes cost too much | Stage 0 measures first; recorded playback is the fallback |
| Smearing under DLSS | Tested in stage 0 with it on and off |
| Long first pipeline compile | Few, fixed shaders; compiled behind the loading screen |
| Example effects look technical, not good | Judged against the pictures every stage, not at the end |
| Terrain, grass and light shaders change (stages 2 and 5) | Engine-level, generic inputs, costing nothing when unused |

### 14. Assumptions to correct

1. Explosions come before water and spreading fire.
2. Effects may take up to about 3 ms of GPU time at High. (Matters from stage 2.)
