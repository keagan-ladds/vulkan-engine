# Wildlife: shoals and flocks

Fish that swim along a river and birds that pass overhead are not particles:
seen close they need a real model, a tail that beats and a will of their own.
`ve::Flock` (`engine/src/ve/world/Flock.hpp`) is one object that simulates
and draws a whole shoal or flock. Insects that are only specks stay particles.

## 1. Use one

An object of type `Flock` in a scene (or `scene.spawn<ve::Flock>()`):

```json
{"type": "Flock", "name": "Tigerfish", "fields": {
    "model": "models/wildlife/tigerfish.gltf", "habitat": 0, "count": 46,
    "route": "River", "routeFrom": 75, "routeTo": 108, "routeSpeed": 0.22,
    "spread": 1.7, "spacing": 0.42, "cruiseSpeed": 0.55}}
```

- **Route.** They follow a point that moves along a `Spline`: that of the
  object called `route` (a `River` works), their own, or without one a circle
  of `radius` round the object. On an open route they go back and forth between
  `routeFrom` and `routeTo`; `routeSpeed` 0 makes them stay by the point.
- **Fish** (`habitat` Water) ask the terrain for its water: they keep off the
  bed, the banks and the surface (`height`), swim against the current to hold
  their place, and a resting shoal faces upstream as real ones do.
- **Birds** (`habitat` Air) fly `height` metres over the ground, climb before
  a hill, bank into turns, and flap and glide by turns (`glide`, `beatRate`).
  The fields' defaults are a small fish's. An egret: `cruiseSpeed` and
  `routeSpeed` 9, `burstSpeed` 14, `turnRate` 60, `spacing` 1.6, `sight` 8,
  `spread` 5 to 8, `beatRate` 3.5, `beatSize` 0.6.
- **Fear.** A `FlockThreat` component on anything scares them when it comes
  within `fleeDistance` (times its `size`), and one's fright spreads to the
  next. `Flock::startle(from, radius)` and `startleAll(scene, from, radius)`
  scare them from code. In the sandbox the player is a threat and every
  gunshot (`Perception::emitSound`) puts up the birds around it.

Costs: 60 fish take about 0.1 ms of CPU a frame and a few draw calls. A flock
further than half its `viewDistance` thinks ten times a second, and one beyond
it not at all.

## 2. How it works

- `FlockSim` (`FlockSim.hpp`) is the simulation alone, without a scene: boids
  (keep apart, head the same way, keep together, with the seven nearest
  neighbours found in a hashed grid) plus the route, the water or the ground,
  and fear. The same seed gives the same flock.
- Each animal is a GPU instance of a **moving** instance group
  (`InstanceGroupDesc::moving`): the group keeps last frame's transforms, so
  temporal AA and motion blur know how each one moved
  (`InstanceGroup::jump` for one that is put somewhere else).
- `creature.vert` poses the mesh from four numbers an instance (phase of the
  beat, effort, bend, brightness): a wave down a fish's body, or wings that
  swing at the shoulder, fold at the wrist on the way up and lift the body
  against them. No skeleton, no animation files. Shadows
  (`creature_shadow.vert`) and motion vectors (`velocity_creature.vert`) pose
  it the same way. Creatures are not in the ray tracing scene.

## 3. Make an animal

One mesh with levels `<name>_LOD0`, `_LOD1`..., looking down -Z (in Blender:
+Y), +Y up, at rest: a fish straight, a bird with its wings spread level along
X. Any standard material works; `Flock` draws it with `creature.vert`.

- **Scales, beetles, oil on water:** `"iridescence"` (0..1) in a `.material`
  file adds the colours of a thin film to a metal's reflection, and
  `"iridescenceThickness"` (nm) says which.
- **Wings and fins** are cutout with `"translucency"`, so they glow against a
  low sun.

`tools/blender/wildlife/` draws and builds the two here from scratch (needs
the `bpy` module; `--lookdev DIR` renders them):

| Tool | Makes |
|---|---|
| `tigerfish.py` | African tigerfish, 45 cm: 2,390 triangles down to 126. Every scale is tilted a little its own way in the normal map, so the flank breaks the sun into glints |
| `cattle_egret.py` | Cattle egret, 92 cm across: 1,728 triangles down to 56, every flight feather drawn |
| `river_scene.py` | `scenes/tigerfish_river.json`: a small clear stream with the shoal |

Look at them: `./veplayer ../../sandbox --scene scenes/tigerfish_river.json`, and to be among the
fish put before it `SAVANNA_POSE=2.1,5.15,-7.9,-30,-4` (docs/04-agent-handoff.md).

## 4. Tests

`world.flock_shoal` and `world.flock_birds` run the simulation (they stay in
the water or over the ground, keep together, face the current, flee and calm
down, and how long it takes), `render.moving_instances` checks the motion
vectors, `render.creatures` the models and that tail and wings beat. The
sandbox's `ai` suite fires a shot under a flock.
