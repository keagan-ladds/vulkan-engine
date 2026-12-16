# Militia outpost: art direction

An addendum to `../homestead/ART_DIRECTION.md`, not a replacement. Everything that bible says about
real scale, the five weathering layers, red dust, orientation, roughness, albedo discipline and
per-piece variation (its section 3.1) applies here unchanged, and so do its material sections for
the surfaces the two sets share: structural timber and gum pole (3.4), deck boards (3.5),
corrugated iron (3.9), stone (3.11), drums (3.13), ground (3.16) and dry grass (3.17). This file
only adds what a militia post has that a farmstead does not. Same sun, same sky, same grade, same
pipeline (`../homestead/PIPELINE_NOTES.md`): the outpost must sit in the homestead's world.

All content is invented: the faction, its emblem, its unit codes and every word painted on
anything. No real flag, army, insignia, brand or place.

## 1. Who built it

A volunteer militia, the "Ridge Volunteers", holds the road through the valley. They have no
engineers and no budget: everything is built from what a farm, a roadside and a dead truck can
give. Gum poles cut in the valley, corrugated sheets taken off barns (every state of 3.9, mixed on
one roof), drums, sand and red earth in hessian and plastic bags, wire. It has been held for about
two years: the first sandbags have rotted and been patched, the paint on the boom is chalked, the
tower has been re-braced once. Built quickly, kept up badly, nothing square.

The read from a distance must be **improvised military**, not ruin and not army issue: hard
horizontal sandbag courses, dark firing slots, a tower against the sky, a striped boom across the
road. Up close, every piece tells how it was scrounged.

## 2. The assets

Dimensions are in `blueprint.py`, the single source of truth (metres, Z up, the road runs along
X, the post's front faces the road at -Y, like the homestead's front).

| Asset | What it is | Key numbers |
|---|---|---|
| **Watchtower** | Four battered gum-pole legs with two tiers of X-bracing, a boarded platform, a parapet of mismatched corrugated sheets on a rail with a course of sandbags inside, a shed roof of corrugated iron, a pole ladder to a hatch | platform deck +4.25, parapet rail +1.05 above it, roof eave +1.95 / +2.25 above it, legs 2.9 m apart at the ground, 2.1 m at the deck |
| **Checkpoint guard post** | A sandbag-walled pit beside the road: walls two bags thick, a corrugated roof on four gum poles weighed down with sandbags and a tyre, a dark viewing slot all round, an entrance with a sandbag baffle at the back | walls 3.6 x 3.0 m outside, 1.35 m high, floor dug 0.25 m, roof +2.05 to +2.25 |
| **Boom gate and chicane** (part of the checkpoint) | A gum-pole boom pivoting on a concrete-filled drum with a counterweight of lashed sandbags, resting in a forked post; a painted board sign; drums filled with sand staggered on the road to make traffic weave | boom 5.0 m long at +1.0, road 4.0 m wide |
| **Store** | A 20 ft steel container, faded oxide red with rust at the rails and dents, on timber sleepers; doors at the east end (one swung flat against the side), RV-7 / STORE 2 sprayed by stencil, a sandbag wall along its south side | 6.06 x 2.44 x 2.59 m, floor +0.16 |
| **Utility room** | Hollow concrete blocks with flaking limewash on the sunny faces, a green steel door ajar, a barred window boarded inside, a sheet roof on gum purlins weighed with a tyre and loose blocks; a generator, diesel drum and cans under a lean-to on the east; a guyed radio mast on the west | 3.2 x 2.6 m, walls +2.40 / +2.20, mast 8.5 m |
| **Garage** | An open-fronted gum-pole shed on a concrete slab: three bays, knee-braced front, back and west side clad in mismatched sheet, the emblem on the west side; a vehicle under a tarp, an engine on an A-frame hoist, a bench with a vice, tyres and drums | 7.2 x 5.8 m on posts, roof +3.45 falling to +2.75 |
| **Perimeter fence** | Gum posts every ~2.6 m, strainers with stays at corners and the gate, five barbed strands stapled on the outside; a pole-and-wire field gate open over the garage track; concertina razor wire on the road verge, pegged with steel rods; a hand-stencilled tin plate (RV-7 / KEEP OUT) | 1.55 m posts; 33.7 x 14.75 m plus the road side; coils 0.84 m across |
| **Patrol vehicle** | An invented open-top 4x4 (no real make): slab tub with angular wheel cut-outs, flat wings proud of a narrow bonnet with a raised spine and louvres, square lamp boxes, a six-bar recessed grille, split fold-down screen, roll bar with a radio whip, bull bar, spare and jerrycans on the tail; ladder chassis, leaf springs | wheelbase 2.30 m, track 1.40 m, 3.9 x 1.65 m |

## 3. New materials (in the order of the five layers)

### 3.1 Sandbags

- **Base.** Hessian (`misc.burlap`, hessian_230) filled with red earth and sand. A filled bag is
  0.50 x 0.30 x 0.14 m, a pillow: domed, the corners pulled in, one tied end folded under. Five in
  six are hessian, one in six a woven polypropylene bag (faded white #c9c4b3 or olive #6f7a5c,
  sheen roughness 0.55): the modern read. Hessian albedo new #a08a63, weathered #8f7a58.
- **Laying.** Courses of 0.14 m, running bond, headers on alternate courses on walls two bags
  thick, each course stepped 15 mm in (batter). No two bags alike: length +-30 mm, fill +-15 %,
  yaw +-4 degrees, the top of every bag slumps into the joint of the two below it. Never a stack
  of identical bricks.
- **Wear.** Sun-rot on the top and the faces that see the sun: bleached toward #b7a483, the weave
  opening up, fibres standing proud. The oldest courses (the bottom three of the guard post,
  ART 1) have bags split along the seam (one in twelve) with red earth spilled down the face.
- **Deposit.** Red dust everywhere (3.1 rule 4): the bottom 0.45 m stained toward the ground
  colour, the tops of the courses carrying a film of dust in the joints.
- **Water.** Rain drives earth out of the bags: rust-brown runs below the joints of the top
  courses, darker damp bands at the base.
- **Life and people.** Grass seeding in the earth of split bags at the base; a few bags patched
  with a second bag pulled over, or tied with wire.

### 3.2 Canvas and tarp

Olive canvas (`misc.canvas`, rough_linen) dyed #6b6a4f, faded to #8a8566 on sun-facing folds,
with lighter fold lines and dark damp in the hollows. One blue plastic tarp on the tower, faded to
#4a6e97 like a chalked drum (3.13), torn at the eyelets. Fabric hangs: no flat planes, real folds
of 30..80 mm, ties of sisal or wire at every eyelet.

### 3.3 Wire

Plain and barbed wire galvanised gone dull grey #8b8d8c, rust #8a4a27 at every barb and twist.
Lashings at every pole joint of the tower (twisted 3 mm wire, as the homestead's knee braces).

### 3.4 Paint and markings

- The boom: alternating bands 0.5 m of chalked white #c9c4b3 and faded red #8a3a2e (never a
  saturated red), hand painted, brush edges, chipped to bare wood at the ends and where hands lift
  it.
- The faction mark: a buffalo head seen from the front in off-white on a dark red disc, stencilled
  0.5 m across on the guard post's roof edge sheet and the tower's parapet; overspray halo, drips,
  one half rubbed off. The unit code `RV-7` in black stencil beside it.
- The sign board: hand-lettered on planks, black and red on limewash, the words `STOP`,
  `CHECKPOINT` and `RV-7` only; letters uneven, one repainted.
- Painted drums of the chicane: the same red and white, each different and faded.

## 4. Imperfection budget (in addition to the homestead's 2.9)

| Element | Deviation |
|---|---|
| Tower legs | lean 1..3 degrees inward by design (battered), plus +-0.5 degree each; bow 15..30 mm over 4 m |
| Tower bracing | poles cut by eye: ends overrun the legs 50..150 mm, lashed and nailed; one brace replaced with a sawn plank |
| Platform | out of level 15 mm across; parapet sheets overlap 1..3 corrugations, tops ragged within +-40 mm |
| Fence | posts lean up to 3 deg and wander 50 mm off the line; one span sags 240 mm; one top strand has snapped and curled into the grass |
| Sandbag courses | each course wanders +-20 mm over 2 m; the top course of the guard post sags 40 mm at mid-wall |
| Boom | droops 30 mm at its tip; the rest fork is 40 mm off the boom's line |
