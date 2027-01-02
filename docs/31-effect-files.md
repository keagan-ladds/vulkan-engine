# Effect files and the effect editor

An **effect** is fire, smoke, sparks, debris, light, marks and sound that play together: an explosion, a bullet hit, a
splash of blood, a leaking pipe. It is a file, `assets/effects/<name>.effect`, made in the effect editor and used by any number of scenes and by code.
The plan behind it is [30-effects.md](30-effects.md).

## 1. Making one

Effects are made in the **effect editor**, a window of its own. In the editor, **Assets > New > Effects > Effect** makes a
file, and a double-click on one opens it there. It can also be started by itself:

```
vfxeditor <project folder> effects/fire.effect
```

Without a file it opens empty (**File > New effect**, **Open effect**), without a project it asks for one. Each project has
one such window: another file opened from the editor shows up in it. Saved changes reach the editor by themselves.

- **The view**: the effect on a small stage, in a loop. Drag to turn round it, drag with the middle button to push the view
  aside, the wheel comes closer, **F** or **Reset view** goes back. Over it: **Day**, **Evening** or **Night**, a **Ground**
  with a line each metre, a **Wall** behind the effect, **Water** at its feet. The stage is remembered for next time and is
  no part of the effect; there is no scene to save, and nothing but effect files is ever written.
- **The timeline**, below: the layers, one under the other, and when each plays. Drag a bar to move it, its
  right end to change its length; a faint tail shows how long its particles live on. The eye switches a layer off (in the
  game too), **S** shows it alone (only here), dragging a name reorders. A right click renames, duplicates and deletes.
- **The values**, on the right: the selected layer's, its modules, then the effect's length, loop and controls.

An empty effect offers the **examples** that come with the editor; choosing one makes a copy to change. Single layers of
them are under **+ Add layer > From ...**. The files are in `effects/examples/effects`.

**Space** holds the effect and plays it on. Click or drag on the ruler to hold a moment; edits show at that moment. Next to
the time stands what lives and what it costs the graphics card.

A project's own kinds of layers (section 3) come from its code, which the editor builds: open the project there once. The
effect editor uses the newest build, also one made while it is open, and says so when there is none; a layer of an unknown
kind is kept as it is and doesn't play.

In the values:

- *from / to* pairs: each particle gets one somewhere between.
- **Curves** run over a particle's life or a layer's length: drag the points, double-click to add or remove one.
- **Gradients**: drag the marks, double-click to add or remove one. *bright* above 1 glows.

### Layers

| Layer | What it does |
|---|---|
| **Sprites** | Particles: how many, where from, how they fly, how they look. *Glow* gives off light, *Lit* takes the scene's light, sun shadow included, *Liquid* is wet and glossy |
| **Volume** | Simulated smoke and fire in a box: fireballs, flames, smoke columns, gas. It throws shadows and hides what is behind it |
| **Debris** | Chunks, splinters, plates, or the parts of a model, that fly, bounce and come to rest. For show: nothing touches them |
| **Trail** | A band, or puffs, left behind by points it throws out (streamers), by the effect as it is moved (a rocket, a blade), or by a Debris layer's pieces |
| **Light** | A lamp that flares, fades or flickers |
| **Mark** | A picture on the surface it finds: a hole, a scorch, a puddle that grows. It follows what it is on |
| **Sound** | One of several sounds, once or for the layer's length |
| **Shake** | The camera trembles, the less the further off it is. `vfx::setShakeAmount()` is for a game's settings |
| **Event** | Tells the game's code that a moment has come (`EffectPlayer::onEvent`) |
| **Effect file** | Another effect, as part of this one |
| **Splash** | Pushes the water it is over, once or again and again: rings, ripples, foam |

**Volumes: recorded or live.** The first effect with a given Volume layer simulates it while it plays and records it on
the graphics card; every later one plays the recording, which costs next to nothing to keep going. So a volume looks the
same each time and knows nothing of wind. With **reacts** on it is simulated anew each time and takes the wind and the
effect's own movement along; the qualities *Fine* and *VeryFine* always are. A repeating effect burns in, then goes round
a few seconds that fade into each other.

**Smoke lit by the effect's own lamps.** A Volume's **lampLight** says how much the Light layers of the same effect light
its smoke: 0 (the usual) not at all, 1 as they light other things. Smoke between the lamp and a place dims it, so thick
smoke glows round a flare and stays dark further off. It shows best in light smoke (`color` from about 0.5 on) and in the
dark: `signal_smoke.effect` is a red flare, `smoky_fire.effect` a fire under pale smoke. In a fire start low (0.3): its
smoke also takes the light of its own flames. The three lamps that light it most count; a layer of a game's own is one of
them if its `EffectRun::lamp()` returns it.

### Modules

Added to a Sprites or Trail layer with **+ Add module**:

| Module | What it does |
|---|---|
| **Wind** | The scene's wind carries them |
| **Turbulence** | Swirls push them about |
| **Collision** | They bounce, stick or die on what they hit. They hit what the camera sees, and the ground plane outside the picture. With **water** on, only the water's surface ends them |
| **Vortex**, **Attract** | Round a line, towards a point |
| **Stains** | Some leave a mark where they land |

### Controls

A control is a number that whoever places the effect can set without opening it ("amount", "force"). It multiplies the
values it lists, `Layer.field` or `Layer.Module.field`.

## 2. Using one

Drag the file into the view: it becomes an object with an **EffectPlayer**. Effects that repeat also play in Edit mode.
From code:

```cpp
#include <vfx/EffectPlayer.hpp>

vfx::play("effects/bullet_hit.effect", hit->point, {.direction = hit->normal});     // and forget

ve::ComponentRef<vfx::EffectPlayer> leak = vfx::play("effects/steam_leak.effect", at, {.follow = &pipe});
if (auto* p = leak.get()) p->stop();        // what there is fades away
```

`direction` is where the effect's "up" points. `size`, `strength`, `tint` and `controls` change it per use. The same
`seed` plays the same way each time. On a dedicated server `play()` returns null and nothing plays. What an effect means
(who bleeds, what burns) is the game's business.

**By surface.** An impacts file (**Assets > New > Effects > Impacts**) lists which effect a shot or a footfall makes on
which physics surface, and one for all others. Code then only says what was hit:

```cpp
vfx::impact("effects/bullets.impacts", *hit);
```

Its *water* line is for shots that go into a river, a lake or the sea, which physics knows nothing of:

```cpp
vfx::waterImpact("effects/bullets.impacts", muzzle, hit ? hit->point : end);
```

**Multiplayer.** `vfx::playForEveryone(file, position, options)`, called on the host, plays it there and on every client
with the same seed. Called on a client it does nothing but log: ask the host with a request of the game's own. Effects
that repeat are better an `EffectPlayer` on a replicated object, so that late joiners have them too.

**Wakes.** A hull gets a **WaterWake** component: its length and width, and an effect for the spray at its bow. The V
behind it has its true angle for its speed, foam lies along its path and drifts with the river.

**Over an area.** An object with an **AreaEffect** plays a repeating effect all over a stretch of ground that changes as it
likes: a fire front, gas, frost, a spell. The game says where, one strength (0..1) per square metre; what that means, how it
spreads and what it does is the game's.

```cpp
auto& fire = object.addComponent<vfx::AreaEffect>();
fire.effect = "effects/ground_fire.effect";
fire.area.set(vfx::Area::cellAt(position), 1.0f);      // any time; 0 takes it away again
```

- The file's **Sprites** layers are born all over it, more of them where it is stronger. The file's amounts are for one
  square of `spacing` metres. Further off they are larger and fewer, and there are never more than `most`.
- Its other layers (lights, volumes, sounds) play at the `spots` strongest places near the camera.
- `tint`, `glow` and `grass` change the ground itself: what the terrain and its grass look like there, and how high the
  grass stands. An AreaEffect without an effect file does only that: scorched ground behind a fire is a second one.
- In the editor, *Try it on* shows it on a circle or a ring, which may grow.

## 3. Kinds of your own

A layer or module is a class. Register it, in the engine or in a project's `code/`, and the editor offers it with its
fields; neither the editor nor the file format changes.

```cpp
struct Swirl : vfx::EffectModule {
    float speed = 2.0f;
    void apply(vfx::SpriteEmitter& s, const vfx::EffectStep&) const override { s.programs.push_back({"swirl.comp", {glm::vec4(speed)}}); }
};
VE_REGISTER_TYPE(Swirl, "Swirl")
{
    t.category("Motion").kindOf<vfx::EffectModule>();
    t.field("speed", &Swirl::speed).range(0.0f, 20.0f);
}
```

`shaders/swirl.comp`, in the project, moves one particle a step:

```glsl
#version 460
#extension GL_GOOGLE_include_directive : require
#define VFX_MODULE_PARAMS vec4 params;
#include "effect_module.glsl"
void module(inout VfxSprite p, VfxSprites e, float dt) { p.velocity.y += module_.params.x * dt; }
```

A module that only changes values the simulation already has (`SpriteEmitter::gpu`) needs no shader. A layer derives
from `vfx::EffectLayer` and returns an `EffectRun`, which gets `begin()`, `update()` and `clear()` on the CPU
([Effect.hpp](../effects/src/vfx/Effect.hpp)). When code is reloaded, effects start anew with the new code. A file with
kinds the program doesn't know keeps them; they are skipped, and the log says so once.

## 4. How it works

`EffectInstance` steps the layers on the CPU (at most 1/30 s a step) and only tells the GPU how many particles are born.
`EffectSimulationPass` launches and moves them in compute after the opaque scene, whose depth they collide with.
`EffectSpritePass` culls, lights, sorts all effects together back to front and draws them in one indirect call. All of
them share room for 131,072 particles and 1,024 playing layers; GPU memory is taken when the first effect plays.

`EffectVolumeSimulationPass` simulates, records and lights the volumes (`effects/shaders/fluid_*.comp`), and draws how
much sun they leave into a map that all lit surfaces read (`Renderer::setSunFilter`). The light of an effect's lamps in
its smoke is a grid half as fine as the smoke (`volume_lamps.comp`), made only for volumes with `lampLight`. `EffectVolumePass` marches one ray
per pixel through all of them at half resolution and settles it over frames. At most 16 are shown and 8 simulated at a
time, the nearest first; recordings take up to 300 MB, then the one unused longest goes. Particles are drawn after the
volumes and take off what the smoke in front of them hides.

Debris is moved on the CPU with rays against the physics world, at most 400 pieces at a time.

`WakePass` draws the path of every hull into two maps around the camera (128 m and 768 m), anew each frame; the water
shaders add them to the ripples. Nothing of a wake is simulated.

An `Area` keeps chunks of 16 x 16 m, only where something isn't 0. `AreaEffect` plays its file three times, for near,
middle and far (from 45 m and 140 m on twice and 4.5 times as large), and picks each particle's birthplace on the CPU.
`GroundLookPass` copies the chunks that changed into a map 1024 m across around the camera, which `ve_ground.glsl` reads
in the terrain's and grass's shaders (`Renderer::setGroundLook`). Four areas at a time can change the ground.

**The budget.** `RendererSettings::effectsQuality` (the player's *Effects quality*, `VE_EFFECTS_QUALITY=0..3`) says what
effects may cost a frame: 1.5, 2.5, 4 or 8 ms of GPU time from Low to Ultra. `EffectBudgetPass` measures them. While they
cost more, they give way step by step, those that look smallest first: fewer samples through smoke, recordings instead of
live simulations, fewer particles far off, fewer volumes, and at last none. It comes back slowly once there is room.
`EffectBudgetPass::budget` or `VE_EFFECTS_BUDGET=<ms>` set another budget; 0 is none.
Out of view nothing is drawn. Repeating effects without sounds or events stand still after 10 s out of view.

**`ParticleEmitter` and `Fire`** run on the same particles. **Turn into an effect file**, below their fields in the
inspector, makes a file from one and plays it there instead, to go on with in the effect editor (`effectOf()` in code).

The file is JSON: `duration`, `loop`, `controls`, and `layers` of `type`, `name`, `enabled`, `start`, `length`, `fields`
and `modules`. Fields that are left out have their usual value.

## 5. What it costs

RTX 5070 Ti Laptop, GPU ms:

| | moving | drawing |
|---|---|---|
| One example effect, 1280x720 (dearest frame) | 0.02-0.03 | 0.04-0.06 |
| 20,000 lit smoke particles with three modules, 1280x720 | 0.02 | 0.40 |
| The same, 2560x1440 | 0.02 | 1.45 |

Volumes, GPU ms of the dearest frame. "Moving" is the first time, while it is recorded:

| | moving | drawing |
|---|---|---|
| Fireball, 1280x720, whole in view | 0.38 | 0.65 |
| Fireball, 2560x1440, filling the picture | 0.45-0.47 | 1.55-1.92 |
| Burning vehicle, 2560x1440, close | 0.85 | 0.96 |
| Grenade explosion, all layers, 1280x720 | 0.38 | 0.28 |
| Barrel explosion, all layers, 1280x720 | 0.40 | 0.37 |

`lampLight` adds less than differs from run to run (signal smoke 0.53 on average without, 0.53 with; 2560x1440, all passes).

Whole effects at 2560x1440, quality High, all passes together (`effects.cost`; the 300 m front `effects.area_look`):

| | GPU ms, average / dearest frame | CPU ms, average / dearest frame | Target (GPU, CPU) |
|---|---|---|---|
| One grenade, close | 1.40 / 2.06 | 0.01 / 0.26 | 2.5, 0.2 |
| Ten grenades in view | 2.13 / 2.66 | 0.06 / 0.54 | 4, 0.5 |
| Ten barrels in view | 2.49 / 3.07 | 0.04 / 0.34 | 4, 0.5 |
| Burning vehicle, close | 1.34 / 1.79 | 0.00 / 0.02 | 1.5, 0.1 |
| Spray of a boat (its wake: 0.2 more) | 0.25 / 0.33 | 0.00 / 0.04 | 0.7, 0.1 |
| Fire front of 300 m | 0.90 / 1.63 | 0.03 / 0.09 | 3, 0.5 |
| Nothing playing | 0.00 | 0.00 | 0.05, 0.05 |

CPU is stepping the effects. The dearest frame is the one they start in. The built-in pictures are painted on other threads
and uploaded one a frame when the game starts, so the first effect doesn't stall it.

Drawing grows with the pixels covered, not with the count: big soft particles in front of the camera are what costs.
Measure an effect with `TESTBED_EFFECT=<file> testbed --fx --size 2560x1440 --shots <dir> --test effects.view`,
or many at once with `TESTBED_EFFECT_COUNT=10 TESTBED_EFFECT_NEAR=25 ... --test effects.cost`.

## 6. Limits

- Particles collide with what is in the picture, not with the physics world. Stains and marks use physics.
- Particles throw no shadows, and lit ones don't shade each other: thick smoke is for volumes.
- Smoke volumes don't flow round objects. The sun, the sky, their own fire and (`lampLight`) their effect's lamps light
  them; lamps of the scene and of other effects don't, and walls don't keep an effect's lamp off its smoke.
- Where a particle is inside smoke rather than before or behind it, how much of it shows is an estimate.
- Debris lies where it fell even if what it fell on moves away.
- Wakes change how the sea's surface is lit, not its height, and the far levels of rivers don't show them.
- Area effects lie on the terrain or, without one, on what a ray from above finds: not under roofs or bridges.
- Grass and ground shaders of a game's own show areas only if they call `veGroundAreas()` themselves.

- The budget goes by how large an effect looks, not by how much it matters to the game.

**Tests:** `testbed --test "effects.*"`, `audio.effect_sound`; `effects` in `tools/test_editor.py` (make, edit, undo, save,
reopen, place, and a project's own kinds).
