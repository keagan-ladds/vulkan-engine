# The militia outpost

An original checkpoint and compound of an invented militia (the "Ridge
Volunteers", unit RV-7, a buffalo-head emblem), built in Blender in the
homestead look-dev's art direction and turned into a sandbox scene with the
same pipeline and no engine changes. Far Cry 2 and recent open-world games
were the fidelity target, not a source: every building, vehicle, sign and
marking is made up. The art direction is
`tools/blender/militia/ART_DIRECTION.md`, an addendum to the homestead's.

```bash
cd build/bin
SAVANNA_SCENE=scenes/militia_outpost.json ./savanna          # starts at the look-dev's hero camera
```

## The look-dev

Everything is built procedurally from `tools/blender/militia/blueprint.py`
(every dimension, with fit checks: `python3 blueprint.py`) by the homestead's
builders (gum poles, sawn timber, corrugated sheet, drums, paint, cloth, nails
and wire), and path traced in Blender (Cycles):

| Script | What it builds |
|---|---|
| `outpost_blockout.py` | The grey blockout of every part |
| `outpost.py` | The detailed outpost and its views: `--views hero,tower,post,gate,compound,garage,store,utility,yard,fence,jeep,jeep_rear` |
| `sandbags.py`, `bags.py` | Sandbag walls as plans (courses, bonds, sag) and as geometry with hessian and polypropylene bags |
| `compound.py` | The store (a shipping container), the block-built utility room with its generator lean-to and radio mast, the open garage |
| `fence.py` | The barbed-wire perimeter with its vehicle gate and the razor wire on the verge |
| `jeep.py` | The patrol vehicle, an original open-top 4x4; `--blockout` renders a grey turnaround |
| `paint.py` | The hand-painted sign, stencils and emblem (invented text only) |

| Stage | Frame |
|---|---|
| Blockout | ![](screenshots/militia_lookdev/01_blockout.jpg) |
| Guard post, watchtower, boom gate, chicane | ![](screenshots/militia_lookdev/02_detail.jpg) |
| Compound blockout | ![](screenshots/militia_lookdev/03_compound_blockout.jpg) |
| Store, utility room, garage | ![](screenshots/militia_lookdev/04_compound_detail.jpg) |
| Perimeter fence | ![](screenshots/militia_lookdev/05_fence.jpg) |
| Patrol vehicle, blockout | ![](screenshots/militia_lookdev/06_jeep_blockout.jpg) |
| Patrol vehicle | ![](screenshots/militia_lookdev/07_jeep.jpg) |

## In the engine

The outpost is a sandbox scene made from the look-dev with the homestead's
pipeline (see [16-homestead-in-engine.md](16-homestead-in-engine.md)) and
nothing new in the engine: baked models, material files, and a scene built on
the homestead's world.

| Script (`tools/blender/militia/`) | What it writes |
|---|---|
| `game_models.py --part <part>\|all` | One model per part, `models/militia/<part>.gltf` with `_LOD0/1/2` and a `_COL` collision mesh from the part's blockout boxes (the fence: none), atlases in `models/militia/tex/`, a material file per atlas in `materials/militia/`. It builds the whole look-dev, splits it by what built each object (nails, bolts and wire, joined across the outpost, go to the part nearest them) and hands each part to the homestead's baker (`homestead/game_export.bake_model`). `--scale 0.5` for quick tests; `all` runs one process a part. The jeep is two parts of its own, built alone in `ve::Vehicle`'s frame (front towards -z, the ground under the tyres at y 0, midway between the axles): `jeep_body` without its road wheels and `jeep_wheel`, one wheel centred on its axle (x), its outer face towards +x, its occlusion baked alone so it can spin and steer |
| `game_decals.py` | The road's pothole decal: `textures/decals/pothole_{albedo,height,mask}.png` (512 px), a ragged hole of rubble and pebbles with a puddle in it, made from one height field so the three agree |
| `game_sign.py` | The retro-reflective road sign (numpy and PIL, no Blender): `models/militia/road_sign.gltf` (face, steel plate and posts, a box collider), its face albedo and retro-reflection mask in `models/militia/tex/`, and `materials/militia/militia_road_sign_{face,steel}.material` |
| `game_outpost.py` | `scenes/militia_outpost.json` and `prefabs/militia/jeep.prefab` (the drivable jeep, placed by the scene), and the `SAVANNA_POSE` / `SAVANNA_FOV` of every look-dev camera |

The eight parts took 30 minutes on four cores (the tower 7, the guard post
6, the utility room and the garage 4.5 each, the rest 1 to 2):

| Part | Atlas (px, texels per metre) | Triangles LOD0 / 1 / 2 |
|---|---|---|
| guard_post | 4096, 281 | 193,881 / 55,370 / 12,700 |
| gate (boom, sign, chicane drums) | 2048, 324 | 29,231 / 8,650 / 1,964 |
| tower | 4096, 264 | 160,994 / 41,938 / 9,568 |
| store | 2048, 131 | 65,154 / 18,823 / 3,985 |
| utility (with the generator and mast) | 4096, 266 | 86,680 / 24,083 / 5,422 |
| garage (with the covered car, hoist and bench) | 4096, 145 | 358,956 / 97,914 / 22,389 |
| fence (perimeter, gate, razor wire) | 2048, 21 | 54,946 / 19,584 / 19,584 |
| jeep_body (no road wheels) | 2048, 220 | 35,492 / 10,646 / 2,129 |
| jeep_wheel | 512, 211 | 3,278 / 968 / 152 |

108 MB of models and textures. Each part's see-through materials (stencils
and decals, cloth, glass, lamp lenses) bake into a second `<part>_alpha`
atlas, as the homestead's do.

**The scene** (`game_outpost.py`) is the homestead's world as
`homestead/game_scene.py` makes it: the showcase terrain and sky, the
look-dev's colour table and sun, the veld of the look-dev's tufts, the
thorn trees and the hill ridge. The outpost stands where the house stood,
turned the same way, so the look-dev's sun falls on it as in its frames
(the two look-devs share the light rig). The house's own yard goes (its
stamps, paths, hand-placed tufts and the small acacias on the site); in its
place:

- a stamp levelling the site, and the road (4.6 m of dust), the garage track
  and the trodden paths as `TerrainSpline`s painting the dust soil;
- bare earth in a round patch at each building and the vehicle (the yard
  soil, which the grass layers avoid), and `FoliageExclusion` boxes keeping
  grass and stones out of the footprints;
- `AmbientProbe`s dimming the fill light inside the guard post, the container
  and the block room.

```bash
cd build/bin
SAVANNA_SCENE=scenes/militia_outpost.json SAVANNA_POSE=-9.44,8.00,-13.03,-136.6,2.1 SAVANNA_FOV=39.8 \
VE_RAY_TRACING=0 VE_HEADLESS=1 VE_CAPTURE=hero.png VE_CAPTURE_FRAME=10 VE_BENCH=4,14 SAVANNA_HUD=0 xvfb-run -a ./savanna
```

(`xvfb-run` only on a server without a display.) Each pair below is the
look-dev frame above the sandbox's from the same camera, on a software
rasteriser with ray tracing off; all but the hero view at half size with
the temporal upscaler.

**Hero**, full size:

![hero](screenshots/militia_engine/hero.jpg)

**The compound**:

![compound](screenshots/militia_engine/compound.jpg)

**The yard**:

![yard](screenshots/militia_engine/yard.jpg)

**The jeep**:

![jeep](screenshots/militia_engine/jeep.jpg)

**The gate**, engine only (the look-dev frame of it predates the fence):

![gate](screenshots/militia_engine/gate.jpg)

### Driving the jeep

The jeep is a `ve::Vehicle` (Jolt's wheeled vehicle) in
`prefabs/militia/jeep.prefab`, parked where the look-dev has it:

![the drivable jeep, settled on its springs](screenshots/militia_engine/jeep_vehicle.jpg)


- **Chassis**: a dynamic `Rigidbody`, a 1.7 x 0.8 x 3.9 m box round the
  tub, 1200 kg, its centre of mass 0.4 m lower than the box's (about axle
  height: it leans in hard turns but stays on its wheels). The body
  model is a child; nothing else collides.
- **Wheels**: jeep.py's own layout (axles 1.15 m either side of the
  middle, 0.70 m half track, 0.385 m tyres), 4WD, 0.25 m of travel at
  1.5 Hz, 5000 N/m anti-roll bars. The suspension tops are set so the springs, sagging
  g / (2 pi f)^2 = 0.11 m under the body's weight, hold the tyres where the
  model has them. `WheelFL` / `FR` / `RL` / `RR` children carry the
  `jeep_wheel` model; the left ones turn it 180 degrees, so every wheel
  shows its outer face.
- **Driving** (sandbox, `Vehicles.hpp`): a `DriveSeat` on the jeep offers
  **[E] Drive**. In the seat, W / S give throttle and reverse (braking
  first while it still rolls the other way), A / D steer (easing to full
  lock in a third of a second, and locking no more than corners at half a g, so a hard turn at speed doesn't roll it), Space is the hand brake, the mouse swings
  the chase camera, and E gets out on the driver's side (the right; the
  left when that is blocked). The player's capsule leaves the world while
  driving (`CharacterController::setCollision(false)`), so it doesn't
  collide with the seat it sits in. Left alone, the seat holds the hand
  brake on.

Two tests cover it. The testbed's `physics.jeep_prefab` loads the prefab on
flat ground: it settles on four wheels at the model's ride height,
accelerates, takes a half-g turn without leaning and brakes. The autotest's
`vehicle` suite (`SAVANNA_AUTOTEST=vehicle`, steps 90 and 91, about 3 s without a
GPU) drops it near the camp facing the most open ground (box casts: trees
and rocks stream in around it), gets in as the player, drives, steers right,
brakes it to a stop and gets out.

### Potholes

Two potholes on the road are decals with parallax occlusion
(docs/03-conventions.md "Fake depth"): `DecalProjector`s from
`game_outpost.py`'s `POTHOLES` table (position, size, turn and depth, 11 and
14 cm), all three textures from `game_decals.py`. The puddle is in the data
only: the height map is clamped flat at the waterline (0.2), the mask's
roughness drops to 0.06 there and the albedo darkens, so the shader draws
a still, glossy surface sunk into the hole without knowing it is water.

The pothole's colours come from the road's dust texture and tint, darker
and browner inside, with the hollow's occlusion painted into the albedo
(fake depth can't keep sky light out of the hole). To change the textures,
rerun `game_decals.py` and look at them in the testbed, in seconds:
`VE_HEADLESS=1 ./testbed --test render.road_decals --shots shots` (in
`build/testbed`) first renders a rocky road, Poly Haven's
`red_laterite_soil_stones` (`textures/outpost/laterite_road_*`, listed in
`ground.json`), flat and then with 10 cm of parallax occlusion, where its
stones stand up from the soil and shade it. Then it puts each decal on a
patch of the same dust as the outpost's road (with 10 cm of parallax from
the dust's own height map) and saves three views of each. The dust itself
reads as crisper, shaded grit rather than visible relief even at 10 cm: its
height map varies little and at a finer scale than the albedo's patches,
where the laterite's high points are the stones you see.

`game_decals.py` also makes a crack (`textures/decals/road_crack_*`, for a 1.6 m
square decal 4 cm deep): a fissure wandering across the road with branches
and hairline twigs, narrowing and getting shallower to their tips, its
edges crumbled and chipped. It isn't placed in the scene yet.

![the rocky road with parallax, the pothole and the crack in the testbed](screenshots/militia_engine/road_decals_testbed.jpg)

### Road sign

A checkpoint sign stands on the verge 22 m up the western approach, about
25 m before the gate, turned to face traffic coming in (`ROAD_SIGN` in
`game_outpost.py`). Its face is white prismatic sheeting with a red border
and band: "CHECKPOINT", "STOP", "AT THE BARRIER" and the unit's "RV-7", all
invented. The face material is retro-reflective (docs/03-conventions.md
"Road signs": gain 300, a 1° lobe, half rainbow) with a mask from
`game_sign.py`: 8 mm hexagonal cells, each with its own hue offset, and no
sheeting where the lettering is ink, where dust has settled from below,
around three bullet holes (bare steel, rust running down) and along the
cell walls. By day the antisolar point is below the horizon and it reads as
a painted sign; at night it lights up in the player's torch (T).

To change it, rerun `game_sign.py` and look in the testbed:
`VE_HEADLESS=1 ./testbed --test render.road_sign --shots shots` loads the
model with a torch 1.5 m beside the eye and then at the eye (the face must
be at least 5 times brighter).

![the road sign in the testbed: a torch aside, a torch at the eye](screenshots/militia_engine/road_sign_testbed.jpg)

### NPCs

A section of two militiamen (the `Perimeter section` squad: Rifleman Dube
leads, Rifleman Khumalo follows) patrols inside the fence on the `Perimeter
patrol` route. The road patrol (the `Road patrol section` squad: Corporal
Mokoena drives, Rifleman Sithole rides) takes the jeep out of the gate and up
and down the road on the `Road patrol` route. Two more (the `Gate guard`
squad: Riflemen Ndlovu and Zulu) stand at the gate as a reserve. All three
squads are the garrison of the `Ridge outpost` site: a fight anywhere in the
outpost raises its alarm, tells every guard and sends the gate guard. The
site has a navmesh (`Navigation`) for them all. All of it comes from
`game_outpost.py` (`garrison()`, `site()`). How NPCs work, and what comes
next (off-screen squads), is in docs/19-npc-architecture.md.

### Not there yet

- **Grass.** The veld inside and around the compound is the homestead's:
  short, sparse cards on orange soil, where the look-dev's yard has tall
  straw tufts that hide the ground. The homestead's own frames show the same
  gap; closing it is engine work (denser grass layers, taller cards).
- **Wire.** Barbed strands and the razor coil are a few millimetres thick and
  disappear at a distance and at half resolution. Thin geometry needs
  coverage-to-alpha or a line pass in the engine; until then the fence reads
  as posts only beyond a few metres.
- **Small lettering.** The jeep's "RV-7 12" stencil blurs at half size:
  its strokes are a few texels wide in the 183 px/m atlas, and the temporal
  upscaler softens them further. The fence's atlas (21 px/m) is spread over
  130 m of line, so its plate and gate are soft at any size. Decals of their
  own, or a bigger atlas, would keep them sharp.
- **Jeep windscreen.** The glass goes to the alpha atlas as a nearly clear
  pane and barely shows; the look-dev's reflection is lost with ray tracing
  off.
- **Triangles.** The garage is 359k triangles at LOD0, most of it in
  corrugated sheet and bolts; the LOD1/2 cuts take over from 25 m.
- **The ridge.** The homestead's hill ridge stands in the backdrop of some
  views, steeper and nearer than the look-dev's flat horizon. Leave
  `hills.gltf` out of `outpost()` for an open plain.
