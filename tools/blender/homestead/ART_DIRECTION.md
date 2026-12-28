# Homestead art direction

The art bible for the photoreal rural homestead (Blender, Cycles). Every modeller, material artist,
set dresser and lighter works from this document. Where it gives a number, build to that number.
Where a drawing and a number disagree, the number wins. Where this document and the concept art
disagree, this document wins; section 1.3 says why for every case.

The quality target is a current big-budget open-world game at its best: physically plausible
materials, real geometric detail, layered weathering that has a cause, believable light. The concept
art is the *design* reference (what is there, how it is composed). It is not the *rendering*
reference: it is a painted, orange-graded image with loose perspective. We keep its design and its
composition and replace its rendering with photographic behaviour.

Contents

- Amendments (read these first: they override the body, and `layout.py` holds every number)

1. Breakdown of the target
2. Blueprint (metres, 2 m grid)
3. Material and weathering bible
4. Set dressing
5. Light and camera
6. The photoreal bar (critic's checklist)

Names used throughout: bays **A, B, C** (front wall, east to west), posts **P1..P8**, wall posts
**WP**, openings **D1, W1..W6**, railing runs **R1..R8**, trees **T1, T2**, shots **S1..S5**.

---

## Amendments

Made at the blueprint stage. **These override the body of this document.** Sections 3, 4 and 6 are
unaffected; in sections 1.3, 2 and 5.3 every number listed here is superseded.

**Where the numbers live.** `layout.py`, beside this file, is the single source of truth for every
dimension and position (plain Python, no Blender needed). Build from it, not from the tables in
section 2. `python3 layout.py` prints the key numbers and checks that the parts meet;
`python3 layout.py --plot DIR` writes a plan, two elevations and a site drawing. `layout.DEVIATIONS`
lists every place it departs from this document, with the reason. Its module docstring says which
of the six modules (walls, timber, roof, openings, props, environment) builds which element.

### A1. The storey is 2.75 m, the lean-tos pitch 13 degrees (replaces ruling 8 of section 1.3)

Likeness to the concept outranks the 2.5 m kit storey. The plan and the 2 m grid do not change. The
brickwork is 2.75 m in 24 courses of 114.6 mm, and everything above the lintels rises 0.25 m:

| Level | Was | Is |
|---|---|---|
| Top of wall posts, underside of plate | +3.30 | +3.55 |
| Top of plate and tie beams | +3.45 | +3.70 |
| Main sheet plane above the wall centreline | +3.682 | +3.932 |
| Main eave edge, front / back | +3.51 / +3.39 | +3.759 / +3.643 |
| Main sheet plane at the apex / top of ridge cap | +4.84 / +4.90 | +5.087 / +5.147 |
| Lean-to pitch | 10 degrees | 13 degrees |
| Lean-to sheet plane at the wall face / over the posts / eave edge | +3.32 / +3.00 / +2.94 | +3.58 / +3.158 / +3.077 |
| Top of lean-to ledger | +3.17 | +3.42 |
| Veranda beam soffit / top (headroom over the deck) | +2.75 / +2.875 (2.00) | +2.90 / +3.025 (2.15) |
| Attic sill rail, top of the daub band | +3.75 | +4.00 |
| Flashing upstand on the east gable | +3.55 | +3.80 |
| Dish centre | (2.9, -1.9, 4.55) | (2.9, -1.9, 4.81) |
| Sun line on the front wall at the hero hour | +1.60 | +1.74 (0.94 above the floor) |
| Overall height over the ridge cap | 4.90 | 5.15 (now level with the tank rim) |

Unchanged: ground, stumps, deck +0.75, floor +0.80, rail +1.70, every sill, every head (+2.85),
lintel top (+3.00), the 0.21 m step under the main front eave, stairs, tank tower, sun, and the
hero camera.

- main roof: `Z = 3.932 + (2.0 - |Y|) * tan(30 deg)`
- front lean-to: `Z = 3.58 - (|Y| - 2.17) * tan(13 deg)`; east lean-to the same in `|X| - 3.17`
- hip from (-3.17, -2.17, 3.58) to (-5.35, -4.35, 3.077)

### A2. Corrections the blueprint needed to close

- **Grid.** Grid lines are at odd X (-5, -3, -1, +1, +3) and even Y (-4, -2, 0, +2), not "even
  integers" on both axes.
- **Ground.** The pad is level (Z 0) for X -5.6..+3.6, Y -5.6..+2.8, then falls 1:40 for 6 m.
  Everything that touches the ground takes its Z from `layout.ground_z(x, y)`.
- **Veranda posts** run through the deck and stand on the bearers (+0.593), not on the boards.
- **End rafter couples** sit in the gable frames at X = +-3.125, not at +-3.0.
- **Deck supports**: 15, not 14. The one at (-3.5, -2.5) carried nothing; (-3.0, -2.5) and
  (-3.5, -2.0) replace it.
- **Main roof side laps** vary from 1 to 3 corrugations (mean 2) so ten sheets cover 7.0 m.
  **Lean-to sheets** are 2.237 long, cut from 2.40 stock.
- **Tank tower**: braces top out at +3.35 (the legs end at +3.412); the ladder is on the west face,
  because on the south face it stood in front of S4a and S4b.
- **Moved a little**: plank table to X -3.555 (0.06 off the poster wall); blue rain drum to
  (-5.62, -0.5), under the eave drip; loose iron sheet, foot at (-5.52, 0.6); tyre planter to
  (4.55, -1.7), out of the S4b foreground; bicycle to (3.32, -3.3), where it reaches the deck edge;
  chicken basket at (-4.55, 1.65).
- **Background**: granite outcrop at (73, 35) (at (60, 40) the house hides it from the hero
  camera); the hill ridge follows `layout.HILL_RIDGE`.

### A3. Cameras (replaces rows of the table in section 5.3)

S1, S2, S3, S4a and S5 are unchanged. S1 still fits the concept's landmarks to 24 px RMS.

| Shot | Position | Aim | Why |
|---|---|---|---|
| S4b ground contact | (5.6, -0.8, 0.50) | (3.2, 0.9, 0.35) | The old position was inside the tower's south bracing. Same direction and distance. |
| S4c roof | (-9.5, -9.0, 4.45) | (-3.2, -2.4, 3.55) | Raised 0.25 with the roof. Same direction. |

Hero frame positions that moved with the roof: P1 top v 0.42 (was 0.45), gable apex v 0.15 (was
0.18), ridge west end v 0.23 (was 0.26), dish v 0.24 (was 0.27). The band "above v = 0.45" in
section 5.3 becomes "above v = 0.42". The blue rain drum is at u 0.17 (it moved 0.13 m). The trees
stand 0.15 m lower, on the fallen ground: T1 trunk / crown top v 0.79 / 0.09, T2 0.71 / 0.03.
Everything else in that table holds to within 0.01. `layout.HERO_EXPECTED` has the current values
and the self-check recomputes them.

---

## 1. Breakdown of the target

### 1.1 What the concept shows

A small single-storey house seen three-quarter from its front-left corner, camera a little above
eye level.

- **Massing.** One rectangular room-block under a gable roof, wrapped on two adjacent sides by a
  timber veranda under lower-pitched lean-to roofs. The whole thing stands about 0.7 m off the ground.
- **Walls.** Earth-rendered mud brick, ochre, between exposed weathered timber posts. The render is
  cracked everywhere and has come away in large patches (the biggest is beside the front-left house
  corner, about 1 m across), showing a greyer under-coat and brick.
- **Gable end (left in the picture).** A timber-framed triangle with a central king post, two dark
  trapezoidal attic openings either side of it, a horizontal rail under them and a pale rendered band
  between that rail and the lean-to roof below. Under the lean-to: two timber windows with a large
  poster wall between them, a plank table with blue/green clutter, benches.
- **Door side (right in the picture).** A narrow window, then a dark open doorway, both under heavy
  timber lintels wider than the openings. A chair each side of the door. Railing bays with square
  vertical balusters run post to post, including in front of the door.
- **Roof.** Corrugated iron, a patchwork of pale galvanised sheets and orange to red-brown rusted
  sheets, each sheet a different state. A rusty ridge cap with a scalloped edge. The main roof's lower
  edge is a visible step with a shadow under it; the veranda roof starts just beneath it at a lower
  pitch. A weathered dish about 1.1 m across sits near the far end of that step, with a tuft of dry
  grass (a nest) on its rim.
- **Posts.** Square, adzed, sunlit on the faces turned to the camera's right. Four along the front
  deck edge, three visible along the side. Short knee braces at the corner post.
- **Deck and steps.** Plank deck with a deep timber edge, on a fat timber stump at the corner and
  stones elsewhere, dark void beneath. Four thick plank treads with open risers on cut stringers,
  just right of the near corner, no handrail.
- **Around it.** A blue oil drum on the ground against the side veranda with a sheet of iron leaning
  beside it; two grey-rust drums low right; a dark-teal ribbed steel tank on a four-legged,
  X-braced timber tower beyond the far end of the house, tank top about level with the ridge; a big
  flat-topped acacia behind the house on the left, a second one behind the roof; spiky aloe-like
  rosettes and dry grass tufts against the deck base; red-orange dirt with pebbles and twigs; dry
  savanna, scattered small acacias, hazy rocky hills on the right; blue sky, scattered cumulus.

### 1.2 Measurements taken from the concept

Image is 1516 x 876 px. Pixel positions are (x, y) from the top-left.

| What | Pixels | Reading |
|---|---|---|
| Door void | x 1017..1075, y 432..640 (58 x 208) | the yardstick: 2.00 m leaf = 208 px, so 104 px/m at the door plane |
| Near corner post, deck to beam soffit | y 697..397 = 300 px at x 570 | 2.15 m at 139 px/m |
| Corner stump, ground to deck | 95 px | 0.68 m; with four treads this is five risers of about 0.14 m |
| Horizon | y about 475 | camera 1.6 m above the deck, 2.1 to 2.3 m above ground |
| Front posts | x 570, 915, 1140, 1310 | cross-ratio 1.35 (equal spacing gives 1.33): three equal bays |
| Gable triangle | apex (470, 168), base y about 322 | rise 1.15 to 1.35 m at 116 px/m: 30 degrees over a 4 m base |
| Side lean-to, wall to eave | 63 px drop | 0.54 m over 2.3 m: about 13 degrees |
| Tank | 125 px wide, 115 px tall at 93 px/m | diameter 1.34 m, height 1.24 m, platform about 3.9 m up |
| Dish | 110 px at about 100 px/m | 1.1 m diameter |
| Vanishing points | left (-970, 475), right (3150, 475) | lens about 48 mm on a 36 mm sensor |

Colour samples (display values, i.e. lit and graded) are listed against each material in section 3.

### 1.3 Where the concept is inconsistent or impossible, and the ruling

1. **The perspective fits no rectangular building.** Five candidate plans were fitted to the pixel
   positions of the deck corners, wall corners and apex; every one leaves 37 to 42 px RMS error.
   Ruling: the plan comes from the brief (below), the camera is fitted to the deck corners, eaves and
   apex only (section 5.2), and we accept that openings land up to 130 px from their painted position.
2. **Which side is long.** The painting gives the gable end two windows plus a poster wall (about
   525 px) and the door side only a window and a door (about 400 px), which would put the ridge
   along the short axis and make the rafters span the long way. Ruling, following the brief's
   conventions: the house is 6 m along the front and 4 m deep, the ridge runs along the long axis,
   the gable end is 4 m wide and still carries two windows and the posters.
3. **The veranda roof corner.** The two lean-to planes meet in a smear with an exposed triangle of
   timber. Ruling: a true hip at 45 degrees in plan from the house corner to the corner post, capped
   with a hand-bent strip of flat iron.
4. **Main roof to front veranda roof.** Painted as a step with a gap. Ruling: kept, as a broken-back
   roof. The lean-to sheets tuck 0.13 m under the main eave, 0.21 m below it.
5. **Side veranda runs past the back wall.** Ruling: the deck stops 0.10 m beyond the back wall line
   and is open at that end with two rough log-and-stone steps down to the back yard.
6. **Steps lead to a wall bay, and a railing blocks the door.** Ruling: steps stay near the corner
   where the composition needs them (bay A, hard against post P2); the door is 2 m to the right in
   bay B; the rail in front of the door stays because the deck is 0.75 m up.
7. **A mud-brick house cannot stand on a plank deck.** Ruling: the house has its own rubble-stone
   plinth 0.80 m high filled with rammed earth. The veranda deck is a separate light timber structure
   on stumps that butts against the plinth.
8. **Wall height.** The painted main eave reads about 3.0 m above the floor; the kit storey is 2.5 m.
   Ruling: 2.50 m of brick plus a 0.15 m plate. That forces the veranda beam soffit to 2.00 m above
   the deck (painted: 2.15 m) and the lean-to pitch to 10 degrees (painted: about 13).
9. **Sun direction.** The brief's first reading says "from the left". The pixels say otherwise: the
   posts are lit on their right-hand faces, the tank's highlight is on its right, the gable end is
   in shade, and the gable's shadow lies across the side lean-to. Ruling: the sun is to the
   camera's right and slightly behind it (section 5.1).
10. **The gable infill** reads as rendered masonry in places and boards in others. Ruling: a boarded
    timber frame, with the bottom 0.30 m daubed with earth render (that is the pale band).
11. **The dish has no mount.** Ruling: a short pipe mast on an angle-iron foot bolted through the
    sheets into the last rafter, with a rust streak below it.
12. **The tank is higher than every eave**, so the roof cannot fill it. Ruling: it is pumped from a
    borehole (pump out of frame, black pipe up a leg) and feeds one tap. Roof water goes to drums.
13. **Everything is orange, timber included.** Ruling: orange belongs to the earth, the render, the
    rust and the light. Weathered timber is grey-brown, zinc is neutral grey-blue, paint is faded
    blue and teal. The oranges need those neutrals to read as real.
14. **The two grey drums** are painted at a size that puts them 2.5 m out in the open yard. Ruling:
    they stand against the front deck edge under the eave as rain drums; they land in the same part
    of the frame.
15. **The doorway has no door.** Ruling: a plank leaf hung open inward at 75 degrees with a cloth
    hung across the opening.

### 1.4 Who lives here (the history that drives the weathering)

Built about 35 years ago by the present owner's father. Sequence: stone plinth; timber frame and
roof first, in new galvanised sheet, so the mud bricks could be laid and dried under cover; brick
infill and earth render; the front veranda at the same time; the east veranda added about ten years
later in different timber. A storm took part of the roof about 15 years ago and it was patched with
salvaged sheet, some of it painted red oxide. A borehole project brought the tank tower 12 years
ago. The dish and a small solar panel are recent. A grandmother, her daughter and two children live
here with goats, chickens and a maize field. Water is counted, nothing is thrown away, repairs are
made with wire and whatever is at hand, and the yard is swept every morning.

Compass, for the story and the sun: we are in the southern hemisphere and the front (-Y) faces
**north**, strictly about 15 degrees west of north. So +X is west, -X is east and +Y is south. This
document uses those four words as names for the four sides. Driving rain comes from the south-east,
so the back wall is the weather wall. The west gable takes the afternoon heat.

---

## 2. Blueprint

Units are metres. Axes as in the brief: Z up, the front faces -Y, +X is to the right when you face
the front, origin on the ground under the centre of the main house. Grid lines fall on even
integers.

### 2.1 Decisions at a glance

| Item | Value |
|---|---|
| Main house, wall centrelines | X -3..+3, Y -2..+2 (3 x 2 cells) |
| Front veranda (post line) | X -5..+3, Y -4..-2 (4 cells, the east one is the corner cell) |
| East veranda (post line) | X -5..-3, Y -2..+2 (2 cells) |
| Wall | 0.30 brick + 0.02 render each face = 0.34 |
| Deck top / interior floor | +0.75 / +0.80 |
| Brickwork height | 2.50 (floor +0.80 to +3.30) |
| Plate top | +3.45 |
| Main roof | gable, ridge along X at Y = 0, pitch 30 degrees, ridge cap top +4.90 |
| Lean-to roofs | pitch 10 degrees, +3.32 at the wall face, eave edge +2.94 |
| Veranda beam soffit | +2.75 (2.00 clear above the deck) |
| Door D1 | clear 0.85 x 2.00, in bay B |
| Stairs | 5 risers x 0.150, 4 treads, going 0.280, width 1.20 |
| Tank tower | centre (6.0, -2.0), platform +3.80, tank 1.50 dia x 1.30 |
| Overall | 8.85 (X) x 6.85 (Y) x 4.90 (Z) over roof edges |

### 2.2 Levels

| Z | What |
|---|---|
| -0.20 | underside of plinth footing |
| 0.00 | ground datum under the house centre; the yard falls 1:40 away from the building for 6 m |
| +0.42 | stump tops, underside of deck bearers |
| +0.75 | top of deck boards |
| +0.80 | top of stone plinth = interior floor = foot of brickwork and wall posts = door threshold |
| +0.85 | underside of bottom rail |
| +1.70 | top of rail (0.95 above the deck) |
| +1.75 | sills of W1..W4 (0.95 above the floor) |
| +2.05 | sill of W6 |
| +2.25 | sill of W5 |
| +2.75 | soffit of veranda beam, top of veranda posts |
| +2.85 | head of D1 and of every window (2.05 above the floor) |
| +2.875 | top of veranda beam |
| +2.94 | lean-to eave edge (sheet plane) |
| +3.00 | lean-to sheet plane over the post line; top of lintels |
| +3.17 | top of lean-to ledger on the wall |
| +3.30 | top of wall posts, underside of plate |
| +3.32 | lean-to sheet plane at the wall face |
| +3.39 | main eave edge at the back (Y = +2.50) |
| +3.45 | top of plate and of tie beams |
| +3.51 | main eave edge at the front (Y = -2.30) |
| +3.68 | main sheet plane above the wall centreline |
| +3.75 | sill rail of the attic openings (east gable) |
| +3.80 | tank platform |
| +4.84 | main sheet plane at the apex |
| +4.90 | top of ridge cap |
| +5.15 | tank rim (lid apex +5.27) |

"Sheet plane" means the underside of the corrugated sheets, the top of the purlins. The two roof
surfaces are defined by:

- main roof: `Z = 3.682 + (2.0 - |Y|) * tan(30 deg)`, for X in -3.50..+3.50, Y in -2.30..+2.50
- front lean-to: `Z = 3.32 - (|Y| - 2.17) * tan(10 deg)`, for Y in -4.35..-2.17, X up to +3.35
- east lean-to: `Z = 3.32 - (|X| - 3.17) * tan(10 deg)`, for X in -5.35..-3.17, Y up to +2.35
- the two lean-tos meet on the hip from (-3.17, -2.17, 3.32) to (-5.35, -4.35, 2.94)

### 2.3 Plan

Four characters per metre across, two lines per metre down. The front (north) is at the bottom.

```text
      X  -6      -4      -2       0      +2      +4      +6      +8
          |       |       |       |       |       |       |       |

Y +3.0          (_) log + stone steps
                (o)         firewood ^   ^ hearth 3 m out
Y +2.0        P.    ..O#######O##555##O#######O
              :.......4                       6
Y +1.0        :.......4 ROOM  5.66 x 3.66 m clear
              :EAST...4                       6
Y +0.0        PVER....O earth floor +0.80     O
           b  :.......3                       #
Y -1.0        :.......3 door leaf opens inward#       L-------L
              :.......3                       #       |       |
Y -2.0        P.......O###1111O#DDDDD#O#22222#O       | TANK  |
              :...............................:       |       |
Y -3.0        :deck +0.75......FRONT VERANDA..:       L-------L
              :...............................:    t tap
Y -4.0        P-------P     n-P-------P-------P
                      ======            g  g
Y -5.0                ======
                      steps: 4 treads, 5 risers
Y -6.0
```

`#` wall, `O` wall post, `P` veranda post, `n` newel, `D` door, `1`..`6` windows W1..W6, `.` deck,
`L` tower leg, `b` blue rain drum, `g` grey drums, `t` tap. Bays A, B, C are the three wall panels
of the front wall from left to right (X -3..-1, -1..+1, +1..+3).

Roof plan, same orientation:

```text
      X  -6      -4      -2       0      +2      +4      +6      +8
          |       |       |       |       |       |       |       |

Y +3.0
             .......|~~~~~~~~~~~~~~~~~~~~~~~~~~~|      back eave  Y +2.50, Z +3.39
Y +2.0       ~      |                           |
             ~      |   back slope, 30 deg, falls to +Y
Y +1.0       ~east  |                           |
             ~lean  |   ridge cap +4.90, verges at X = +-3.50
Y +0.0       ~-to   =============================      ridge      Y  0
             ~10dg  |                           |
Y -1.0       ~<- X  |   front slope, 30 deg, falls to -Y
             ~      |                           |
Y -2.0       ~      |                       (D) |      (TANK)
             ~      \---------------------------|      main eave  Y -2.30, Z +3.51
Y -3.0       ~     \                   [s]     |
             ~   \      front lean-to, 10 deg, falls to -Y
Y -4.0       ~ \ hip                           |
             \~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~|       lean-to eave Y -4.35, Z +2.94
Y -5.0
```

`(D)` dish, `[s]` solar panel. East lean-to eave at X = -5.35, its south verge at Y = +2.35. Front
lean-to west verge at X = +3.35.

### 2.4 Elevations and section

Front (north) elevation, looking +Y:

```text
     X   -6      -4      -2       0      +2      +4      +6      +8
          |       |       |       |       |       |       |       |
Z +5.0              ========================(o)==      TTTTTTT        ridge cap +4.90; tank rim +5.15
                    /////////////////////////////      TTTTTTT        main roof, front slope, 30 deg
Z +4.0              /////////////////////////////      TTTTTTT        tank base +3.85
                    -----------------------------     =========       main eave +3.51; platform +3.80
Z +3.0       %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%      |\     /|       lean-to: +3.32 at the wall, +2.94 at the eave
              |       |   1111| DDDDD | 22222 |       | \   / |       beam soffit +2.75; heads +2.85
Z +2.0        |       |   1111| DDDDD | 22222 |       |-------|       sills +1.75; tower girt +1.90
              |+++++++|     n+|+++++++|+++++++|       | \   / |       rail top +1.70
Z +1.0        |:::::::|     n:|:::::::|:::::::|       |  \ /  |       balusters
              ########======###################       |  / \  |       deck +0.75; floor +0.80
Z +0.0  ______U_______U_______U_______U_______U_______|_______|____   ground
              P1      P2      P3      P4      P5
```

East (gable) elevation, seen from the east looking +X. North, the front, is on the **right**:

```text
     Y   +4      +2       0      -2      -4      -6
          |       |       |       |       |       |
Z +5.0                   _^_                            ridge cap +4.90
                        / | \                           vertical boards, king post, barge boards
Z +4.0              /  ###|###  \                       attic openings; sill rail +3.75
                 /=================\                    tie beam +3.30..+3.45; daub band to +3.75
Z +3.0           %%%%%%%%%%%%%%%%%%%%%%%%%%%            east lean-to face-on, eave +2.94
                  | 4444  |  3333 |       |             beam soffit +2.75; W4, W3 behind
Z +2.0            | 4444pp|pp3333 |       |             posters between the windows
                  |+++++++|+++++++|+++++++|             rail top +1.70
Z +1.0            |:::::::|:::::::|:::::::|
                  ######################### ==          deck +0.75; front steps at the right
Z +0.0  __________U_______U_______U_______U___==_____   ground
                 P8      P7      P6      P1
```

Section through the door at X = 0, looking east (-X). The front is on the **left**:

```text
     Y   -6      -4      -2       0      +2      +4
          |       |       |       |       |       |
Z +5.0                            ^                     ridge cap +4.90
                                /   \                   rafters 50x125 at 1.0 m; purlins 50x75
Z +4.0                      /           \
                         /=================\            tie beam on the plates, top +3.45
Z +3.0           %%%%%%%%%#               #             lean-to: ledger +3.17, plane +3.32 -> +2.94
                  |       D               5             beam soffit +2.75; lintel +2.85..+3.00; W5 in the back wall
Z +2.0            |       D   R O O M     #
                  +       D               #             rail top +1.70
Z +1.0            |       D               #
               -- =======@@@@@@@@@@@@@@@@@@@            deck +0.75 | rammed earth in stone plinth, floor +0.80
Z +0.0  _____--___U_____U@@@@@@@@@@@@@@@@@@@_________   ground; plinth footing to -0.20
           steps  post  stump
```

### 2.5 Structure

**Plinth.** Rubble fieldstone in mud mortar, 0.40 thick, centred on the wall centrelines (outer face
at |X| = 3.20, |Y| = 2.20), from -0.20 to +0.80, filled with rammed earth. Exposed for its full
0.80 m on the south and west sides; on the north and east only its top 50 mm shows above the deck.

**Wall posts (WP).** Ten adzed hardwood posts, 150 x 150, at (+-3, +-2), (+-1, +-2) and (+-3, 0),
standing on the plinth from +0.80 to +3.30. Their outer faces are flush with the outer render face
(|X| = 3.17, |Y| = 2.17), so every post shows on the outside as a vertical timber 150 wide.

**Walls.** Mud brick 300 x 140 x 100, 15 mm mud joints, laid one brick thick in alternating header
and stretcher courses: 22 courses in 2.50 m. Brick faces at 0.15 either side of the centreline;
20 mm earth render on both faces. Clear room 5.66 x 3.66 m. The brick laps behind the posts as a
150 mm skin.

**Plate and ties.** 150 x 150 plate on the posts all round, outer face flush with the posts, top
+3.45. Tie beams 150 x 150 across the house at X = -3, -1, +1, +3, lapped over the plates. Poles
laid across the two eastern ties make a storage loft over X -3..-1; the rest of the room is open to
the rafters.

**Main roof.** Rafter couples 50 x 125 at 1.0 m centres (X = -3..+3), birdsmouthed 25 mm onto the
plate, plus barge rafters at X = +-3.45 carried on the purlin ends. Ridge board 38 x 175. Purlins
50 x 75 laid flat at 0.10, 0.90 and 1.72 m down the slope from the ridge (the last of these sits
under the end lap of the sheets) and one at the eave: at 2.45 m on the front, over the wall face,
and at 2.75 m on the back, on the rafter ends. On the back the rafter tails run out to Y = +2.45
and are left bare: no fascia, no gutter. On the front the rafters are cut plumb at the wall face
and the sheets overhang 0.13 m.

**Lean-tos.** A 50 x 125 ledger spiked to the outer faces of the wall posts, top +3.17. Rafters
50 x 100 at 1.0 m centres from the ledger to the veranda beam, birdsmouthed 25 mm. Purlins 50 x 50
in four lines. Veranda beam 100 x 125 on the post tops, soffit +2.75, spliced with a half-lap over
every second post. A hip rafter 50 x 125 from the house corner post to P1. Knee braces 50 x 75,
0.45 m long at 45 degrees: two at P1, one each at P2 and P5.

**Veranda posts.**

| Post | Position (X, Y) | Section | Note |
|---|---|---|---|
| P1 | (-5, -4) | 150 x 150 | the hero post; leans 1.2 degrees outward to the north-east |
| P2 | (-3, -4) | 125 x 125 | head of the steps; hand-polished from 1.0 to 1.4 m above the deck |
| P3 | (-1, -4) | 125 x 125 | |
| P4 | (+1, -4) | 125 x 125 | |
| P5 | (+3, -4) | 125 x 125 | most sun-bleached |
| P6 | (-5, -2) | 125 x 125 | |
| P7 | (-5, 0) | round pole, 115 dia | a later replacement, bark remnants, wired to the beam |
| P8 | (-5, +2) | 125 x 125 | |
| n | (-1.62, -4) | 75 x 75, top +1.75 | newel at the stair opening |

All run from the deck (+0.75) to the beam soffit (+2.75) and stand on the bearers directly over a
stump.

**Stumps and piers.** Fourteen, tops at +0.42, each set at least 50 mm into the soil.

| Line | Positions (X, Y) | Type |
|---|---|---|
| Outer, under posts | P1, P2, P4, P6, P7 | hardwood log, 230 dia (260 at P1), bark gone, top split |
| Outer, under posts | P3, P5, P8 | dry-stacked stone pier, 2 or 3 flat stones, timber packer on top |
| Inner | (-3.5, -2.5), (-1, -2.5), (+1, -2.5), (-3.5, 0) | hardwood log, 230 dia |
| Inner | (+3, -2.5), (-3.5, +2) | stone pier |

**Deck.** Bearers 75 x 175 on the stumps at every post line, perpendicular to the wall. Joists
50 x 125 at 0.5 m centres parallel to the wall. Boards 32 x 140 perpendicular to the wall, so they
run along Y on the front veranda and the corner cell and along X on the east veranda, with a butt
joint line at Y = -2.0. Gaps 3 to 12 mm, mean 6. Edge at Y = -4.10 and X = -5.10 (and X = +3.10,
Y = +2.10 at the ends), board ends overhang the edge joist by 20 to 40 mm. About 56 boards on the
front, 28 on the east. The boards stop 20 mm short of the plinth. Visible edge build-up from the
top: board 32, edge joist 125, bearer ends 175, stump 420.

**Railing.** Top rail 50 x 100 laid flat, top at +1.70. Bottom rail 50 x 75, soffit +0.85. Balusters
38 x 38 at 0.20 centres, eight to a full bay, nailed to the rail faces.

| Run | From, to | State |
|---|---|---|
| R1 | P1 to P2 | complete |
| R2 | newel to P3 (0.55 m) | two balusters |
| R3 | P3 to P4 | complete; in front of the door |
| R4 | P4 to P5 | one baluster replaced by a peeled branch |
| R5 | P5 to the house corner, along X = +3 | damaged: four of nine balusters gone, bottom rail snapped at mid-span |
| R6 | P1 to P6 | complete |
| R7 | P6 to P7 | top rail lashed to the round pole with wire |
| R8 | P7 to P8 | complete |

Open: the stair gap in bay A (X -2.90..-1.70) and the whole south end of the east veranda.

**Stairs.** In bay A, X -2.90..-1.70, hard against P2. Five risers of 0.150, four treads, going
0.280. Tread top and nosing: +0.60 at Y = -4.41, +0.45 at -4.69, +0.30 at -4.97, +0.15 at -5.25.
Each tread is two 45 x 145 boards with a 10 mm gap, 1.20 long, open riser. Two cut stringers
50 x 250 at X = -2.75 and -1.85, slope 28 degrees, feet on flat stones at Y = -5.30. No handrail.
At the south end of the east veranda: a log round 0.45 dia standing 0.50 high at (-4.1, +2.45) and a
flat stone with its top at +0.25 at (-4.1, +2.95).

### 2.6 Openings

Structural openings in the brickwork. X or Y gives the extent along the wall; Z is absolute.

| ID | Wall | Along the wall | Sill Z | Head Z | Size (w x h) | What |
|---|---|---|---|---|---|---|
| D1 | front, bay B | X -0.55..+0.40 | +0.80 | +2.85 | 0.95 x 2.05 | door, clear 0.85 x 2.00 in a 50 mm frame |
| W1 | front, bay A | X -1.90..-1.30 | +1.75 | +2.85 | 0.60 x 1.10 | narrow window, one leaf, 2 x 3 panes |
| W2 | front, bay C | X +1.55..+2.45 | +1.75 | +2.85 | 0.90 x 1.10 | two leaves, 6 panes |
| W3 | east | Y -1.50..-0.70 | +1.75 | +2.85 | 0.80 x 1.10 | two leaves, 6 panes |
| W4 | east | Y +0.70..+1.50 | +1.75 | +2.85 | 0.80 x 1.10 | two leaves, 6 panes; north leaf stands open 40 degrees |
| W5 | back | X -0.30..+0.30 | +2.25 | +2.85 | 0.60 x 0.60 | no glass, three vertical 12 mm steel bars, plank shutter inside |
| W6 | west | Y +0.70..+1.30 | +2.05 | +2.85 | 0.60 x 0.80 | bricked up with newer, unrendered mud brick |

Every opening has a timber lintel 150 high (two 100 x 150 timbers side by side), Z +2.85..+3.00,
running 0.20 m past each jamb, its face flush with the wall posts. Window frames are 50 x 100, set
60 mm back from the outer render face, with a 40 mm sill board projecting 60 mm. Glazing bars 22 mm.
Of the 24 panes: 15 intact and dusty (3 cracked), 4 missing, 3 replaced (one corrugated cardboard,
one flattened tin, one blue plastic sheet), 2 broken with shards left in the rebate.

**D1 leaf.** Ledged and braced: five boards 170 x 25, three ledges, Z-brace. Two 300 mm strap hinges
on the west jamb. Hangs open inward at 75 degrees. Hasp, staple and an open padlock. Threshold a
hardwood sill, top +0.80, worn 15 mm hollow in the middle.

**East gable triangle.** King post 150 wide at Y = 0. Sill rail 50 x 100 with its top at +3.75.
Two unglazed openings, Y -0.85..-0.10 and +0.10..+0.85, each a trapezoid 0.75 wide, 0.78 high at
the king post falling to 0.34 at the outer stud, the head following the rafter. Rough-sawn vertical
boards 20 x 150 elsewhere, with 5 to 15 mm gaps. Below the sill rail, from the plate (+3.45) to
+3.75, the board feet are daubed with earth render. A flat-iron flashing strip covers the junction
with the lean-to, standing up to +3.55. Barge boards 25 x 150. The north opening has a top-hung
plank flap propped open on a stick; the south one has lost its flap and shows one hinge.

**West gable triangle.** Boarded right across. One 0.30 x 0.30 slatted vent under the apex. Two
boards have dropped 60 mm and one is missing its bottom 0.4 m; the gap is dark, never sky.

### 2.7 Roof sheeting

Corrugated iron, 76 mm pitch, 18 mm deep, 0.5 mm steel (model the edge 2 mm thick, never more than
3). Sheet 0.836 m wide overall (11 crests). Side laps alternate one and two corrugations, so the
cover width varies between 0.68 and 0.76.

| Plane | Slope length | Columns | Rows |
|---|---|---|---|
| Main, front | 2.66 | 10 | 1.80 upper + 1.00 lower, end lap 0.15; three columns are single 2.70 sheets |
| Main, back | 2.89 | 10 | 1.80 upper + 1.25 lower, end lap 0.16; two columns have a third patch piece |
| Front lean-to | 2.21 | 12 (three cut by the hip) | single 2.40 sheets, top end tucked under the main eave |
| East lean-to | 2.21 | 9 (three cut by the hip) | single 2.40 sheets; two columns made of two shorter pieces |

Ridge cap: galvanised roll-top, 0.40 girth, in 1.8 m lengths lapped 0.15, nailed through every
second crest. One length is a flat strip beaten from a drum. Hip cap: a 0.30 strip of flat sheet
bent over the hip. Fixings: roofing nails with 25 mm washers through the crests on every purlin
line, every second or third crest, so the nail heads read as four horizontal dotted lines per slope.

Sheet states are defined in section 3.9. Starting pattern for the planes the hero camera sees,
listed east to west (the east lean-to south to north), with G1 newer zinc, G2 old zinc, R1 rust
bloom, R2 heavy rust, PX red-oxide paint:

| Plane | Row | Columns 1..10 (or 1..12) |
|---|---|---|
| Main, front | upper | G1 G2 R1 R1 PX G2 R2 G1 R1 G2 |
| Main, front | lower | G2 G1 R1 R2 R1 PX G2 R1 G1 G1 |
| Front lean-to | single | (hip) G2 G1 G1 R1 R2 R1 G2 PX R1 G2 G1 G1 |
| East lean-to | single | G1 G2 G2 R1 G2 R2 (hip) G1 G2 R1 |

Rule for the rest: never more than two neighbours in the same state; the pale sheets gather at the
ends and the rust in the middle third; the back slope is one step rustier throughout.

### 2.8 Tank tower, dish, panel

**Tower.** Centre (6.0, -2.0), in the cell X 5..7, Y -3..-1. Four legs of 150 dia gum pole, 1.80
apart at the ground, 1.50 apart under the platform, set 0.8 m into the ground. Two bearers 75 x 200
and five joists 50 x 150 carry 38 mm boards; platform top +3.80, 1.9 x 1.9. A horizontal girt
50 x 100 on all four faces at +1.90. Two tiers of X-bracing 38 x 100 on every face, +0.20..+1.90
and +1.90..+3.50, bolted where they cross. A pole ladder on the south face. The tower leans 0.6
degrees to the west.

**Tank.** Rolled steel, 1.50 diameter, 1.30 high, three swaged ribs, shallow conical lid (0.12 rise)
with a 0.40 hatch. Base +3.85, rim +5.15. About 2300 litres. A 32 mm black plastic pipe comes out
of the ground, runs up the south-west leg in wire ties and over the rim. A 25 mm galvanised pipe
drops down the north-east leg to a brass tap at +0.60 on a short post at (4.3, -3.4).

**Dish.** 1.10 m pressed steel, prime focus, three feed struts, 0.16 deep. Angle-iron foot bolted
through the sheets into the rafter at X = +2.9 on the front slope, 48 mm pipe mast 0.8 m long
leaning 2 degrees, dish centre (2.9, -1.9, 4.55). It looks north-north-east and up: face normal
(-0.55, -0.75, 0.37). Black coax from the feed, cable-tied down a strut and the mast, sagging
across the lean-to to W2.

**Solar panel.** 0.67 x 0.54 m, 50 W, lying on the front lean-to at (1.6, -3.3), held by two stones
and a twist of wire. Twin cable over the eave and in through a missing pane of W2.

### 2.9 Imperfection budget

Nothing on this building is straight, plumb, level or repeated. Build these deviations into the
geometry, seeded and deterministic.

| Element | Deviation |
|---|---|
| Wall faces | +-8 mm undulation at 0.6..1.2 m wavelength, plus +-2 mm trowel marks at 80..150 mm; out of plumb up to 12 mm in 2.5 m |
| Brick courses | wander +-8 mm over 2 m; bricks vary +-8 mm in every dimension; arrises eroded to a 5..15 mm radius |
| Wall posts, veranda posts | bow 6..15 mm over their length; twist up to 4 degrees; each veranda post leans 0.3..1.2 degrees in its own direction |
| Timber arrises | sawn: 2..4 mm bevel; adzed: 6..12 mm irregular roundover; all wider where hands or feet pass |
| Veranda beam | sags 10 mm in each 2 m bay; steps 5 mm at splices |
| Ridge | sags 35 mm at mid-length; humps 10 mm over each tie beam |
| Roof sheets | lift 3..10 mm at laps; eave ends stagger +-20 mm (one or two by 40); at least five corners curl up 10..25 mm; shallow dents 150..300 mm wide, 5..10 mm deep, along the purlin lines |
| Deck boards | 0..4 mm step between neighbours; 2 mm cupping; width 140 +-10; ends +-20 |
| Railing | top rail bows 8 mm; balusters rotated +-4 degrees, spacing 0.20 +-0.02; two lean out of line |
| Stairs | treads dished 6 mm and tilted +-1 degree; east stringer foot sunk 15 mm |
| Render edges at openings | hand-formed 15..25 mm radius, never a crisp corner |
| Stones | no planar facets, no hard edges, every stone seated into the soil |

---

## 3. Material and weathering bible

### 3.1 Rules that apply to every surface

1. **Real scale.** Every feature size below is in millimetres on the real object. Texture mapping
   must hit those sizes. Minimum texel density 1000 px/m on anything the S3 or S4 cameras see, and
   no surface shows more than two repeats of a tile without a large-scale mask breaking it.
2. **Geometry for relief over 5 mm**: render lost to brick (20 mm step), board gaps, brick joints,
   corrugations, cracks wider than 3 mm, curled sheet corners. Displacement or bump only below that.
3. **Five layers in this order**: base material, wear (edges, traffic, abrasion), deposit (red dust,
   splash), water (streaks, stains, rust runs), life (lichen, termite tubes, wasp nests, cobweb,
   bird lime) and people (polish, soot, paint, repairs). Each layer has a mask with a physical cause.
   A noise texture on its own is never a mask.
4. **Red dust unifies everything.** The bottom 0.45 m of anything standing on or near the ground is
   splash-stained toward the ground colour, strongest at the bottom, with a ragged top edge. Every
   up-facing surface under cover (rails, sills, bottom rails, ledges, the tops of stored objects)
   carries a pale film of settled dust. Vertical faces in the rain are cleaner.
5. **Orientation matters.**
   - North, the front: sun all day. Timber bleached silver, paint chalked, render sheltered by the
     veranda and therefore the best preserved.
   - East gable: sheltered by the veranda, morning sun only. The dustiest side: more cobweb, more
     hand marks, more stored things.
   - South, the back: the weather wall. Driving rain, slow to dry. About 40% of the render lost,
     rain rills, basal erosion, a green-black algae film on the bottom 0.3 m of the plinth (the only
     green on the building), tree litter on the roof, the rustiest sheets.
   - West gable: baked every afternoon. Widest shrinkage cracks, render crazed and curling at
     flake edges but not washed away, timber checked deepest.
6. **Roughness is never uniform.** Each material carries at least three roughness values with
   visible boundaries: dusty (high), bare (mid), polished or wet or metallic (low).
7. **Albedo discipline.** No base colour darker than sRGB #2a2826 or lighter than #d9d2c4. The hex
   values below are albedo targets. The concept's sunlit samples are display values and include
   the light and the grade; they are given as "ref" so you can see what the surface should resolve
   to in the final frame, at about 80% of that chroma.
8. **Per-piece variation is built in.** Every board, sheet, brick, baluster and stone gets its own
   seeded offset: hue +-3%, value +-12%, roughness +-0.08, texture offset and rotation, and one
   piece in ten is an outlier (a newer board, another species, a different sheet).

Albedo and luminance table (Y is linear luminance of the albedo):

| Surface | Albedo sRGB | Y | | Surface | Albedo sRGB | Y |
|---|---|---|---|---|---|---|
| Render, finish coat | #b5814f | 0.26 | | Zinc, newer | #a9adaf | 0.41 |
| Render, scratch coat | #a08562 | 0.25 | | Zinc, old | #8b8d8c | 0.26 |
| Render, repair coat | #a8683f | 0.19 | | White rust | #c9ccc9 | 0.60 |
| Render, damp base | #7c5536 | 0.11 | | Rust bloom | #a8612f | 0.17 |
| Mud brick | #96613a | 0.15 | | Rust, mid | #8a4a27 | 0.10 |
| Mud mortar | #a67650 | 0.22 | | Rust, heavy | #5f3421 | 0.05 |
| Timber, sheltered | #7d5a3c | 0.12 | | Red-oxide paint | #8a4a3a | 0.11 |
| Timber, weathered | #958a7b | 0.26 | | Tar patch | #2a2826 | 0.02 |
| Timber, bleached top | #aaa192 | 0.36 | | Stone | #8d8177 | 0.23 |
| Timber, ground contact | #4c3b2d | 0.05 | | Stone, iron-stained | #9a7050 | 0.19 |
| Timber, hand-polished | #5e4029 | 0.06 | | Tank paint | #2f4b4c | 0.06 |
| Paint remnant, teal | #5a9790 | 0.26 | | Tank paint, faded | #56706d | 0.15 |
| Ground, compacted | #a0683f | 0.18 | | Drum blue | #1f4f86 | 0.08 |
| Ground, loose dust | #b88357 | 0.27 | | Drum blue, chalked | #4a6e97 | 0.15 |
| Ground, damp | #6b4129 | 0.07 | | Dish | #b9b1a1 | 0.44 |
| Ground, under deck | #a87b55 | 0.23 | | Paper, aged | #d6cbb2 | 0.60 |
| Dry grass, straw | #b9a066 | 0.36 | | Soot | #2e2a27 | 0.02 |
| Dry grass, green base | #7c8048 | 0.20 | | Acacia leaf | #55622f | 0.11 |

### 3.2 Earth render over mud brick

- **Base.** Clay-sand earth plaster with chopped grass and dung, 20 mm in two coats, applied by
  hand.
- **Layers.** (1) Scratch coat, 12 mm, coarse, greyer, full of fibre: #a08562. (2) Finish coat,
  8 mm, fine, ochre, hand-floated: #b5814f. (3) A thin clay slip wash that survives only in
  sheltered places, paler: #cdb38c, 15% of the veranda walls. (4) Repair patches in a redder soil,
  #a8683f, smoother and without cracks: around W2, at the foot of bay A, 12% of the front wall.
  (5) Stains: damp #7c5536, soot, hand grease, bird lime.
- **Reference.** Sunlit #d78b44 and #c48643; in veranda shade #5a2e0e; flaked area #4f331e. Real
  dry earth plaster measures 0.25 to 0.35 luminance and is far less saturated than the painting. In
  the final frame the sunlit render should sit near #d49a62 and the shaded render near #6a4526.
- **Roughness.** Finish coat 0.85. Scratch coat and brick 0.95. Slip wash 0.75. Hand-greased
  patches 0.55. Never glossy.
- **Feature scale.** Fibre impressions 1 x 10..30. Sand grain 0.5..2. Trowel and palm sweeps
  150..300 wide, 1..2 deep. Map cracking in the finish coat: cells 60..150, cracks 0.3..1.5 wide.
  Delamination step 8. Loss-to-brick step 20, with the upper edge undercut and casting a shadow.
- **Where and why it fails.**
  - Vertical cracks 2..5 wide down both sides of every wall post and along every lintel, edges
    lifted 2..4: earth shrinks away from timber.
  - Diagonal cracks 2..6 wide, 0.4..0.9 long, running up and out from the top corners of every
    opening and down from the sill corners.
  - One stepped settlement crack on the back wall from the top-east corner of W5 to the plate.
  - Finish coat delaminated in plates 0.2..0.6 across: 15% of the front and east walls, 30% of the
    west, 25% of what remains on the back.
  - Lost to brick: the hero patch in bay A (X -2.95..-2.0, Z +1.0..+2.4, ragged, about 1.1 x 1.4,
    showing nine or ten courses); a tongue 0.3..0.5 long under each end of every sill, where
    water runs off; a band up to 0.25 high along the foot of the front and east walls, from
    brooms, chairs and feet; both door jambs between 0.6 and 1.4 m above the floor, from carried
    loads; 40% of the back wall, worst in the bottom metre and below W5; the bottom 0.3 m of the
    west and back walls above the plinth, eroded back 10..30 as a cove.
  - Rain rills on the back wall: vertical grooves 10..30 wide, 3..8 deep, 0.3..1.5 long, starting
    below the plate where the eave drip is blown in.
  - Soot: a brown-black plume above the head of D1, 0.5 high, darkest on the lintel; fainter above
    W1 and W5; black on the head trim of both attic openings and 0.3 up the boards above them. They
    cook inside when it rains and the smoke leaves by the door top and the loft.
  - Hand polish and grease: a darker, smoother patch on the east jamb of D1 at +1.9..+2.2 and on
    the wall beside the bench.
  - Charcoal tally marks and a child's drawing on bay A at +1.4..+1.9.
  - Mud-dauber wasp nests (ribbed mud lumps 30..60) under the plate on the east wall, five of them.
  - Termite tubes: branching earth-coloured veins 8..12 wide climbing 0.9 m up the plinth and wall
    at the south-west corner, and up the back of P8.
- **Never.** A uniform crack pattern; cracks that ignore openings and posts; loss patches with soft
  blended edges; the same wear on all four walls.

### 3.3 Exposed mud brick

- **Base.** Sun-dried brick 300 x 140 x 100, hand-moulded, with grass fibre and small stones.
  #96613a, joints #a67650. Roughness 0.95.
- **Layers.** Eroded faces, mortar weathered back, dust in the joints, render remnants clinging in
  the joints and at the patch edges.
- **Feature scale.** Joints 10..20 wide, recessed 5..20. Brick faces eroded 3..15 with rounded
  arrises, pitted 2..8 where stones have fallen out. Fibre ends 1 x 15. Two bricks in the hero patch
  are split; one is missing a corner and the hole is packed with mud.
- **Story.** Where the brick has been bare longest (the back wall) the faces are cupped and the
  mortar stands proud. The bricked-up W6 is newer brick: sharper, redder (#a56a45), with no render,
  its mortar smeared over the old render at the edges.
- **Reference.** The close-up panel on the sheet shows red clay crazed into polygons of 40..80 mm;
  use that for brick faces and for bare-eroded render, not for sound render.

### 3.4 Structural timber: posts, beams, rafters, tower

- **Base.** Local hardwood, adzed or rough sawn; the round members are gum pole.
- **States.**
  - Sheltered (under the veranda roof, inside): warm brown #7d5a3c, dusty, saw and adze marks
    still sharp. Roughness 0.75.
  - Weathered (outer faces of veranda posts, beam, fascia, barge boards, rafter tails, the whole
    tower): silver grey-brown #958a7b, latewood standing 0.5..1 proud, checks 2..6 wide and up to
    1 m long, splinters lifting at the arrises. Roughness 0.85. Bleached further to #aaa192 on
    up-facing and north-facing surfaces.
  - Ground contact (the bottom 0.4 m of stumps, tower legs, stair stringers): dark #4c3b2d, splash
    stained, soft and fibrous at the soil line, end grain at stump tops radially cracked and rotted
    10..30 deep.
  - Hand-polished: #5e4029, roughness 0.35, slightly greasy; see 3.6.
  - Sooted: rafters, purlins and the lintel over D1, roughness 0.9, toward #2e2a27.
- **Reference.** Sunlit post face #c78e57, shaded #472e1e. That orange is the painting's grade.
  Sunlit weathered timber in the final frame should sit near #c9a57a, shaded near #4a3524.
- **Fixings.** Nail heads 8..10 across with a rust halo, and on weathered faces a rust weep 30..80
  long below each. Twisted 3 mm wire lashings at the knee braces, at R7 and on the tower pipe. Square
  washers and bolt heads at the bearers and tower braces. A few bent-over nails.
- **Story.** P7 is a round pole put in when the old post rotted: paler, bark strips still on it, a
  different diameter. The east veranda beam is a different timber from the front one, redder and
  less checked, because it is ten years younger. Half-lap splices are open 3..8 mm. Knee braces
  have shrunk and show a gap at one end.

### 3.5 Deck boards and steps

- **Base.** 32 x 140 hardwood boards; 45 mm stair treads.
- **Layers.** Weathered grey at the exposed outer 0.5 m and on every board end; warm brown under
  the roof; a traffic lane; dust; stains.
- **Traffic lane.** 0.8 m wide from the stair head to D1 and on along the wall to the east veranda
  table. Inside it the boards are 2..4 mm dished, their edges rounded to a 5..8 mm radius, the
  surface closed and smooth, colour #8a6a48, roughness 0.45 falling to 0.35 at the door, nail heads
  bright. Outside it: open grain, dust film, roughness 0.8.
- **Feature scale.** Gaps 3..12 packed with red dust and litter for the inner 1.2 m and open at the
  edge. Nail pairs at every joist line, some proud by 2..3. Knots 15..40. End splits 50..200 long.
- **Story.** One board in bay C is a recent replacement: yellower (#a5844f), 120 wide, sharp-edged.
  One board near P4 has a 250 mm piece broken out, showing black beneath. Pale rectangles where a
  crate and a drum used to stand. A dark ring stain under the basin. Candle wax by the door. Wet
  footprints do not exist; it has not rained for months.
- **Steps.** Nosings worn to a 15 mm radius in the middle 0.6 m and still square at the ends.
  Treads greyest of all the timber (#a19788). The riser gaps show the dark under-stair with dry
  grass coming through. Stringer feet stained red to 0.3 m.

### 3.6 Railing

- **Base.** As 3.4, weathered state on everything outside the drip line, sheltered state on the
  inner faces.
- **Hand polish.** The top rail is polished on its top and inner edge for 0.6 m either side of the
  stair opening, at P2, and along R3 where people lean: colour #5e4029, roughness 0.35, grain
  filled, edges rounded to 10 mm. Away from those places the rail top is the most bleached timber
  on the building (#aaa192) and carries bird lime (white streaks, 3 or 4 places).
- **Deposit.** Dust on the top of the bottom rail. Cobweb between balusters at the east end.
- **Story.** The R4 branch baluster. The R5 damage. A length of sisal string knotted round R6 where
  washing was tied. Balusters split at their nails.

### 3.7 Door and window joinery

- **Base.** Sawn softwood, once painted.
- **Layers.** (1) Timber, sheltered state. (2) One coat of teal paint, #5a9790, now chalky
  (roughness 0.7), surviving on 25% of the door leaf (the top half, the recesses between boards,
  under the ledges) and 35% of the window frames. Flake size 5..20, edges lifted. (3) Bare polished
  wood round the latch and along the leaf edge at 0.9..1.3 m. (4) Dust on every glazing bar and
  sill. (5) Putty: cracked and missing on 60% of the panes; where present, a hard grey bead.
- **Hardware.** Strap hinges and hasp in rusted steel (rust mid #8a4a27, roughness 0.8) with rust
  weeping onto the boards below. A bent nail as a turn latch. Window stays of twisted wire.
- **Story.** The bottom 0.3 m of the leaf is kicked and scuffed bare, with a dog-scratched patch.
  The threshold is the smoothest timber on the building. W4's open leaf has dropped on its hinges
  and rests on the sill. W1's sill has a row of things on it: a tin, a candle stub, a bar of soap.

### 3.8 Glass

- **Base.** Old 3 mm float glass, IOR 1.52, slightly wavy (normal distortion at 80..150 mm scale,
  enough to bend reflections of the posts).
- **Layers.** Dust film #b08a62 over the whole pane at 50% coverage, heavier in the bottom third
  and the corners, with a wiped arc on two panes; fly spots; rain-run streaks through the dust on
  the north windows only; paint smears at the edges.
- **Roughness.** Clean glass 0.03, dusty 0.5, mixed by the dust mask.
- **Behaviour.** From the hero camera the panes reflect sky and veranda soffit, not a black void.
  Where the reflection is dark you see a curtain 0.1 m behind the glass: faded cotton in W2, a lace
  remnant in W3.
- **Damage.** Three panes cracked corner to corner with one clean line each. Two broken, shards
  left in the rebate. Replacements as in 2.6.

### 3.9 Corrugated iron

One base, five states. Metallic 1.0 where zinc or bare steel shows, 0.0 where it is rust or paint,
switched by the mask with a 1..3 mm transition, never a 50% blend.

| State | Share | Look | Albedo | Roughness |
|---|---|---|---|---|
| G1, newer zinc (5 years) | 20% | dull grey, faint spangle 10..25, white-rust bloom in patches | #a9adaf, bloom #c9ccc9 | 0.40, bloom 0.65 |
| G2, old zinc (15..20 years) | 35% | zinc worn from the crests, grey-brown mottle, rust freckles 1..5 over 30% | #8b8d8c | 0.55 |
| R1, rust bloom (30 years) | 25% | even orange-brown, darker in the valleys, zinc surviving only under laps | #a8612f to #8a4a27 | 0.85 |
| R2, heavy rust | 12% | dark red-brown, pitted 1..3, flaking, edges eaten into scallops, holes 5..40 along the eave end and nail lines | #5f3421 | 0.92 |
| PX, old red-oxide paint | 8% | chalky pink-brown, crazed, rust breaking through at crests and nails | #8a4a3a | 0.75 |

- **Reference.** Sunlit zinc #b5adab and #9e9196, sunlit rust #c28e69, dark rust #b1684e; zinc in
  the gable's shadow #373132. Real aged zinc in sun is a pale neutral that takes the sky's blue;
  real rust has a luminance of 0.05 to 0.17 and is much darker than the painting. Final frame
  targets: sunlit zinc #b8b6b6, sunlit rust bloom #b9805a, sunlit heavy rust #8a5540.
- **Where rust starts, in order.** Cut ends and the last 100..150 mm at the eave (always the
  rustiest part of any sheet); end laps and side laps, as a band 30..60 wide where water is held;
  round every nail, as a 20..40 mm halo; the crests, where the zinc is abraded; under anything that
  sits on the roof (stones, tyre, litter, the dish foot); under the ridge and hip caps.
- **Water.** Streaks run straight down the valleys from every nail row and every lap: 15..30 wide,
  0.3..1.2 long, orange on zinc and dark brown on rust. A wide stain fans down from the dish foot.
  White bird lime on the ridge cap.
- **Deposit.** Red dust lies in the valleys of the 10 degree lean-tos (not on the 30 degree
  slopes). Dry acacia leaflets and pods collect in the valleys of the back slope and along the back
  lap line.
- **Repairs.** One tar patch 0.3 x 0.4 on the front lower row, column 4. A tin patch (a flattened
  oil can) nailed over a hole on the east lean-to. Four stones and a tyre holding sheets down.
- **Underside.** Zinc grey with white-rust blotches, cobweb in the corners, the same holes showing
  as pinpoints of light, soot-browned above D1.
- **Never.** Rust as a uniform noise over a grey sheet; rust that crosses from one sheet to the
  next without a break at the lap; sheets that are coplanar; a ruler-straight eave.

### 3.10 Ridge cap, hip cap, flashings

- **Base.** Galvanised, in state G2 to R1; the drum-steel length is R2 with traces of blue paint
  (#1f4f86) on 10% of it.
- **Detail.** Wings scalloped over the crests by hammering, with dark gaps under them at the
  valleys. One length lifted 25 mm at its west end, nail pulled. The hip cap is creased, not rolled,
  and has two visible hammer dents every 0.3 m. The flashing against the east gable is nailed at
  0.25 m centres and has rust tears below each nail on the daub.

### 3.11 Stone: piers, plinth, loose stones

- **Base.** Granite and dolerite fieldstone, 150..400 mm, sub-rounded. #8d8177, with iron-stained
  faces #9a7050 on 30%. Roughness 0.8, with quartz glints at 0.4.
- **Layers.** Red dust in every crevice and over the bottom third. Pale grey-green crustose lichen
  (#b4b79a, discs 10..40) on the tops and south faces of the plinth stones and the stair-foot
  stones, 10% cover. Algae film on the back plinth foot.
- **Plinth.** Mud mortar eroded 10..30 deep. Stones 200..450 long, roughly coursed, the biggest at
  the corners. Splash-stained to 0.45 m.
- **Story.** Pier packers are offcuts and one folded piece of tin. The pier under P5 has a newer
  stone wedged in. Loose stones sit 20..50 mm into the soil with a dust fillet round them.

### 3.12 Tank steel

- **Base.** Rolled steel plate, dark teal paint #2f4b4c, roughness 0.5.
- **Layers.** Paint chalked and faded to #56706d on the north and west (sun) half, roughness 0.7.
  Rust at the base ring (the bottom 80 mm, R1 to R2), along the underside of each rib, round the
  hatch and the pipe entry. A white mineral run 60 wide down the east side from the overflow.
  Dust-streaked lid.
- **Reference.** Body #1e2426, highlight #666353. Keep it the darkest large object after the
  openings; its job in the frame is a cool dark against the warm sky.

### 3.13 Drums

- **Base.** 200 litre steel drum, 0.585 diameter, 0.88 high, two rolling hoops, top and bottom
  chime.
- **Blue rain drum.** Paint #1f4f86, roughness 0.45; chalked to #4a6e97, roughness 0.7, on its sun
  side and top third. Scratched to bare steel on the hoops. Rust blooming from three dents and all
  round the bottom chime (bottom 80 mm). Splash-stained to 0.4 m. Open top, water 0.12 below the
  rim: dark, still, reflecting sky, with a few floating leaflets and a dust scum at the edge. A
  faded stencil of invented letters and numbers, no real brand.
- **Grey drums.** Bare steel gone to G2-like grey (#6a6d6c) with R1 patches over 40%, remnants of
  a green paint (#4d6b4a) on one. One has a wooden lid held by a stone; one has its top cut out with
  a ragged chisel edge.
- **Reference.** Blue drum in shade #112434; grey drums #3a342d with sunlit rust at #9b7760.

### 3.14 Dish

- **Base.** Pressed steel, cream powder coat #b9b1a1, roughness 0.6, chalky.
- **Layers.** Rust at the rim (a 10..20 band, broken), at every bolt, and in a run from the lowest
  point of the rim. Dust settled in the lower third of the bowl. Feed struts and mast in galvanised
  G2. The feed horn's plastic cap sun-yellowed and cracked.
- **Story.** A wad of dry grass (a sparrow's nest) jammed between the back of the dish and the
  mast, with straws hanging. Nobody has re-aimed it in years.
- **Reference.** #a8866c, which is cream under dust in warm light.

### 3.15 Paper posters

- **Base.** 80..120 gsm paper pasted with flour paste straight onto the render; aged paper #d6cbb2,
  roughness 0.7, translucent enough that the render's dark cracks ghost through.
- **Content.** Invented and generic only: no real people, parties, brands or logos. Four sheets on
  the east wall between W3 and W4, bottoms at about +1.6:
  1. a hand-washing health chart, 0.42 x 0.59, at Y -0.55..-0.13;
  2. a seed-maize advertisement with a painted cob, 0.50 x 0.70, at Y +0.12..+0.62, the newest;
  3. the top half of an old calendar, 0.30 x 0.21, overlapping the corner of 2;
  4. a torn remnant, only colour blocks left, 0.4 x 0.3, low on the centre post side.
- **Weathering.** Real print fades magenta and yellow first, so old posters go pale blue-green and
  cream (#8fb0b4, #d6cbb2); only sheet 2 keeps red #b9665a, green #8a9f73 and yellow #d8c37a.
  Corners curled 10..40 off the wall, casting shadows. Tears following the render cracks beneath.
  Brown tide lines from damp. Paste shine (roughness 0.4) at the edges. Paper lost wherever the
  render under it has flaked. Nail holes and one rusty drawing pin.
- **Reference.** #524123 in shade, with green, red and yellow bands.

### 3.16 Ground

- **Base.** Red lateritic sandy soil, compacted: #a0683f, roughness 0.9.
- **Layers.** Loose fine dust in the traffic lanes and broom arcs (#b88357, roughness 0.95).
  Pebbles 5..30 (quartz #cfc2b0, ironstone #4a3a33): 50 per square metre along the drip lines where
  the fines have washed out, 10 elsewhere. Stones 80..250, one per 4 square metres, half buried.
  Litter: twigs 2..8 x 100..400, acacia pods, dry leaflets, goat pellets in clusters of 20..40,
  feathers. Under the deck: pale, powder-dry, never rained on (#a87b55), with small dust craters
  under the board gaps.
- **Reference.** #af703c, #ae6941. Real dry red soil has a luminance of 0.15 to 0.25. Final frame,
  sunlit: #b77c4c.
- **Marks people and water have made.**
  - Swept yard: a bare apron from the deck edge out 6 m at the front, with broom arcs of 0.6 m
    radius, 2 mm deep, overlapping.
  - Paths, 0.5 m wide, compacted and paler: stair foot north-east toward the hero camera; stair foot
    along the deck edge to the tap; the east veranda's log steps to the hearth and on to the south.
  - Drip trenches: under the lean-to eaves 0.25 m outside the deck edge, and under the back eave
    0.33 m from the wall. 60..100 wide, 30 deep, pebble-floored, with a splash fan either side.
  - Tap: a damp patch 1.5 m across, #6b4129, roughness 0.5 at its wet centre, with dried mud curls
    (plates 30..80, edges lifted 5) round its rim.
  - A single bicycle tyre track curving in to the west end of the deck.
  - Build-up: a fillet of dust and litter 30..60 high against every stump, stringer foot, drum,
    tower leg and stone, and a windrow of leaflets along the deck's east edge.
  - Chicken dust-bath hollows, 0.3 across, under the deck edge by P6.

### 3.17 Dry grass and other vegetation

- **Grass.** Tufted bunch grass 0.3..0.9 tall, tuft base 0.15..0.30 across. 70% dead straw #b9a066,
  30% grey-green at the base #7c8048, seed heads #c8a560. Roughness 0.5 with a waxy sheen;
  translucency is essential (subsurface or translucent mix of at least 0.4) so blades glow when
  the sun is behind them. Reference: #765223 median, #c1965f at the lit tips.
- **Where.** None on the swept apron or the paths. Tufts hug everything a broom and a goat cannot
  reach: along the foot of the deck edge (one every 0.4..0.8 m, thickest at the stumps), both
  sides of the stair stringers, round the drums and tower legs, along the back wall drip trench.
  Beyond 8 m, 25% cover; beyond 15 m, 60% cover and up to 1.0 m tall.
- **Green.** Only where there is water: broadleaf weeds and a mat of green grass (#5f7a34) over
  1 square metre at the tap and 0.5 at the rain drum's overflow.
- **Aloes.** Three rosettes 0.5..0.7 across with a few dead brown lower leaves: (-5.6, -4.9),
  (-3.5, -5.0), (3.9, -4.6).
- **Trees.** Umbrella thorn: flat-topped, layered, fine bipinnate foliage #55622f with roughness
  0.5 and translucency, dark fissured bark #6b5a48, thorns visible in S3. See 4.3.

---

## 4. Set dressing

Everything placed here answers "who lives here". Priority 0 is needed for the hero frame to read as
the reference. Priority 1 makes it a place. Priority 2 is for when the rest is right. Every prop
obeys section 3: dust on its top, a mark where it stands, a reason to be there.

### 4.1 Priority 0

| # | Prop | Position (X, Y) | Notes and story |
|---|---|---|---|
| 1 | Blue rain drum | (-5.75, -0.5) on the ground | under a 1.2 m hand-bent tin gutter wired to the east lean-to's purlin ends; enamel mug hooked on the rim. Water is caught, not wasted. |
| 2 | Loose sheet of old iron | leaning on the deck edge at (-5.3, 0.5) | 0.84 x 1.2, state R1; the next roof patch |
| 3 | Two grey drums | (1.5, -4.65), (2.25, -4.75) | against the front deck edge under the eave; a V-chute of bent tin from the eave to the first |
| 4 | Plank table | centre (-3.68, 0.0), 1.5 x 0.65 x 0.76, long axis Y | against the poster wall. On it: blue plastic basin 0.42 across, enamel kettle, three enamel mugs, two plates, a folded teal tarpaulin, a battery radio, a 2 litre bottle, a paraffin lamp |
| 5 | Bench, stool | bench centre (-4.3, 0.0), 1.4 x 0.28 x 0.44; stool (-3.9, -1.0) | seat tops polished |
| 6 | Under the table | | three yellow 20 litre cooking-oil cans reused for water (#c9a227, scuffed), a crate, a woven sack of maize meal leaning on the wall, a pair of sandals |
| 7 | Chair left of D1 | (-0.95, -2.65), turned 15 degrees | plain wooden chair, one rung wired |
| 8 | Chair right of D1 | (0.9, -2.7) | white moulded plastic chair, sun-yellowed, one leg cracked and splinted with wire |
| 9 | Low bench under W2 | (2.0, -2.55), 1.2 long | folded grey blanket, enamel basin |
| 10 | Door cloth | in D1 | printed cotton, faded red-orange #a9574a, hung on a string across the head of the doorway, reaching to 0.2 m above the threshold, drawn to the hinge side and looped on a nail at mid-height so it veils the west half of the opening; translucent |
| 11 | Broom | leaning in the corner at (0.55, -2.3) | grass-head broom; it is why the yard has arcs in it |
| 12 | Posters | east wall | section 3.15 |
| 13 | Dish, cable, nest | roof | section 2.8, 3.14 |
| 14 | Tank tower, pipes, tap | (6.0, -2.0); tap (4.3, -3.4) | dented bucket, enamel basin on a flat stone, blue soap, 2 m of black hose |
| 15 | Maize bundles | hung from the veranda beam: two in bay C, one between P6 and P7 | 8..12 cobs each, tied by their husks on sisal, hanging 0.35..0.5 below the beam; kernels #c9a24a, husks #cdbb8c. Next season's seed |
| 16 | Base vegetation and stones | section 3.17 | tufts, aloes, ten loose stones round the stair foot and deck edge |

### 4.2 Priority 1

| # | Prop | Position | Notes and story |
|---|---|---|---|
| 17 | Path edging | both sides of the path from the stair foot (-2.3, -5.4) toward (-7.5, -13) | fist-to-head-sized stones at 0.4 m, once whitewashed, 20% of the white left, several kicked out of line. House-proud |
| 18 | Firewood stack | against the back wall, X -2.4..-0.8, Y 2.3..2.7, 0.6 high | split hardwood, bark, cut ends; chopping block and axe at (0.5, 4.0) with chips |
| 19 | Three-stone hearth | (1.0, 5.2) | fire-blackened stones, sooted pot, ash circle 1.2 across, charred log ends |
| 20 | Solar panel and cable | section 2.8 | |
| 21 | Roof weights | four stones 150..250 on the east lean-to's south end and the back slope; one tyre on the front lean-to near the west verge | rust ring under each |
| 22 | Washing line | wire from the tower's south-west leg (6.9, -1.1) at +1.9 to a forked pole at (10.5, 1.5) | three faded garments and a towel, pegged, translucent, hanging still |
| 23 | Hoe and spade | leaning on the west wall at (3.3, 1.7) | handles polished, blades earth-stained |
| 24 | Wire toy car | on the deck at (-2.0, -3.4) | bent from fence wire with bottle-top wheels and a long steering wire. Children live here |
| 25 | Tyre planter | (4.6, -0.6), by the tower | half-buried tyre with a geranium-like plant, the only tended plant |
| 26 | Pawpaw tree | (4.6, -4.3), 3.2 m tall | thin trunk, crown of big lobed leaves, greener because it drinks the tap's run-off |
| 27 | Stored under the deck | by P3..P4 | old planks, a rusted wheel rim, bottles, a cracked basin, visible only as shapes in the dark |
| 28 | Chicken basket | south end of the east veranda | upturned woven dome 0.6 across, feathers, droppings |
| 29 | Weaver nests | in T1, 10..14 on the outer north-west twigs | grass balls 0.12 across, hanging |

### 4.3 Trees, mid-ground, background

| Item | Position | Size |
|---|---|---|
| T1, umbrella thorn | (-2.5, 8.0) | 7.0 tall, crown 9 across and 2 deep, trunk 0.45 forking at 2.2 |
| T2, umbrella thorn | (10, 15) | 10.5 tall, crown 9 across |
| Small acacias and shrubs | twelve between 30 and 200 m; three must show in the hero frame's left tenth and four in its right tenth | 2.5..6 tall |
| Granite outcrop | one cluster of boulders at about (60, 40) | 3..6 m high |
| Hill ridge | 700..1100 m away, wrapping from due +X round to the +X +Y diagonal | 170 m at its highest (toward +X), falling to 60 m; rocky, sparse scrub |
| Savanna floor | flat to +-0.5 m, to the horizon | dry grass, colour shifting to #94642f then into the haze |

### 4.4 Priority 2

An old black roadster bicycle leaning on the west end of the deck at (3.7, -3.3). A thorn-branch
goat pen 40 m to the south-east. A small grain store on stilts with a thatch cap 20 m to the west.
Cobwebs in the veranda roof corners. A calendar and a framed photograph just visible inside.

### 4.5 Interior, as seen from outside

The interior is never an empty shell and never black. Earth floor, dark and polished by feet near
the door. Walls rendered, lime-washed below 1.5 m in a faded blue-green distemper (#7fa39a) and
soot-browned above. Visible through D1 past the cloth: a table edge with an enamel basin catching
the window light, a shelf with plates, a jacket on a nail. Through W2: the curtain, then the foot of
a steel bed with a blanket. Through W3 and W4: the back of the door leaf, the loft ladder. Through
the attic openings: sacks, a rolled mat, maize cobs hanging from the rafters, daylight pinholes in
the roof. In the look-dev nothing in the house is lit by a lamp; all light inside is daylight through
the openings. (The game's room is furnished further and has three lamps: `interior.py`.)

### 4.6 Asset sourcing

Poly Haven (CC0) names from the catalogue dump that match this list. Look at each before using it,
re-material it to section 3, and scale it to real size.

- Models: `Barrel_01`, `Barrel_02`, `barrel_03`, `old_tyre`, `rusted_wheel_rim_01`,
  `metal_jerrycan`, `plastic_jerrycan`, `pot_enamel_01`, `wooden_stool_01`, `wooden_stool_02`,
  `WoodenTable_01`, `painted_wooden_bench`, `WoodenChair_01`, `plastic_monobloc_chair_01`,
  `wooden_broom`, `wooden_axe`, `rusted_spade_01`, `wicker_basket_01`, `vintage_oil_lamp`,
  `old_bed_frame`, `wooden_ladder`, `can_rusted`, `plastic_crate_01`, `wooden_crate_01`,
  `tree_stump_01`, `dry_branches_medium_01`, `grass_medium_01`, `grass_medium_02`, `shrub_01`..`04`,
  `weed_plant_02`, `wild_rooibos_bush`, `namaqualand_boulder_02`..`06`, `namaqualand_stones_01`,
  `stone_fire_pit`.
- Textures: `red_laterite_soil_stones`, `red_dirt_mud_01`, `red_mud_stones`, `terrain_red_01`,
  `cracked_red_ground`, `dry_ground_01`, `dry_ground_rocks`, `clay_plaster`, `brown_mud_dry`,
  `mud_cracked_dry_03`, `worn_cracked_plaster`, `damaged_plaster`, `excavated_soil_wall`,
  `corrugated_iron`, `corrugated_iron_02`, `corrugated_iron_03`, `rusty_corrugated_iron`,
  `worn_corrugated_iron`, `rusty_metal_sheet`, `rust_coarse_01`, `weathered_planks`,
  `weathered_brown_planks`, `wood_planks_grey`, `old_planks_02`, `worn_planks`, `rough_wood`,
  `bark_brown_02`, `fever_tree_bark`, `rustic_stone_wall`, `stacked_stone_wall`, `lichen_rock`,
  `withered_grass`, `hessian_230`, `rough_linen`, `blue_metal_plate`, `rusty_painted_metal`.
- Not in the catalogue, so built here: the umbrella thorns, the aloes, the pawpaw, the dish, the
  tank, the bicycle, the wire car, the maize bundles, the posters.

---

## 5. Light and camera

### 5.1 Sun, sky, atmosphere

**Sun.** Elevation 28 degrees. In plan it stands 30 degrees west of the front wall's normal: the
unit vector from the scene to the sun is **(0.441, -0.765, 0.469)**. A Blender sun lamp with
`rotation_euler = (62 deg, 0, 30 deg)` shines along the opposite of that vector. Check before
anything else: a 1.00 m vertical pole throws a 1.88 m shadow pointing toward (-0.50, +0.87).
Angular diameter 0.8 degrees (a hazy dry-season sun), so shadow edges are sharp at contact and
about 40 mm soft 3 m from the caster.

How this was read from the concept: post faces turned toward -Y are lit and faces turned toward -X
are dark; the tank cylinder's highlight is on its right; the east gable triangle is in shade; the
gable casts a shadow about 1.5 m wide across the east lean-to; under the front veranda sunlight
reaches about a metre up the wall. A 28 degree sun at this azimuth reproduces all five.

What that light does to our building:

| Surface | Cosine of incidence | Reads as |
|---|---|---|
| Front wall and all north faces | 0.76 | lit, but shaded by the veranda above +1.60 |
| Main roof, front slope | 0.79 | the brightest large surface |
| Front lean-to | 0.60 | bright |
| Ground | 0.47 | bright, long shadows |
| West gable | 0.44 | raking light: every crack and flake edge shows |
| East lean-to | 0.39 | half in the gable's shadow |
| East gable, back wall, back slope | 0.00 | open shade, sky and bounce only |

The whole depth of the front deck is sunlit, and the sun climbs 0.80 m up the front wall to
Z = +1.60. Above that line the veranda is in shade lit by warm bounce from the deck and the yard.
This band of low sun under the veranda is the most important lighting event in the hero frame:
it lights the foot of the wall, the chair legs, the threshold and the lower half of the door cloth.

**Sky.** Late dry season. Clear blue above (final frame #6c8fb5 at the top), paling to a warm
grey-white haze at the horizon (#b0b3b6). Fair-weather cumulus over about three-eighths of the sky,
flat grey bases, sides lit warm from the right, more of them on the right half of the hero frame
and crowding toward the horizon; the upper left stays clear. First choice is a photographed sky
from Poly Haven with the sun at 25 to 32 degrees and that cloud cover, rotated so its sun matches
our vector, used for the sky and fill, with the sun lamp above providing the direct light. Query the
HDRI catalogue for "partly cloudy" entries and read their sun elevation; do not trust a name from
memory. Fallback: Blender's physical sky at 28 degrees with high aerosol density, plus cloud cards.
The horizon and everything below it comes from our own terrain, not from the HDRI.

**Atmosphere.** Dust and smoke haze. At 1 km the hills keep about half their contrast and drift to
#94807a; at 200 m trees lose 10% of their contrast; nothing nearer than 60 m is affected. Haze is
warmer and brighter toward the sun's side (the right of the hero frame). Do it with a mist pass or a
distance mix in the far materials. No scene-wide volume.

**Ratios.** Sunlit to open-shade on the same material 2.5 to 3.2 stops. Under the veranda above the
sun line, a further stop down. Room interior through the door, a further 2.5 stops below that.

### 5.2 Exposure and grade

Expose and grade to these display values, measured as the median of a 20 px patch in the final
frame, not to a lamp wattage:

| Patch | Target sRGB | Concept sample |
|---|---|---|
| Sunlit render (foot of the front wall) | #d49a62 | #d78b44 |
| Render in veranda shade | #6a4526 | #5a2e0e |
| Sunlit weathered post face | #c9a57a | #c78e57 |
| Timber in shade | #4a3524 | #472e1e |
| Sunlit zinc | #b8b6b6 | #b5adab |
| Sunlit rust bloom | #b9805a | #c28e69 |
| Sunlit ground | #b77c4c | #af703c |
| Lit grass tips | #c3a566 | #c1965f |
| Sky, top of frame | #6c8fb5 | #6a8db2 |
| Sky at the horizon | #b0b3b6 | #aaabaf |
| Lit cloud | #d6cbc4 | #d9c7bd |
| Hills | #94807a | #907b74 |
| Blue drum in shade | #17304a | #112434 |
| Tank body | #222b2d | #1e2426 |
| Doorway interior | #1c120c | #1d0b03 |
| Attic opening | #0d0906 | #0a0402 |

White balance 5600 K against a sun near 5000 K, which gives the warm cast honestly. Use the
filmic-style view transform this Blender ships with (check its name by introspection) with a
medium-high contrast look. Then, in this order: saturation +8%, a slight warm lift in the shadows,
no vignette stronger than 0.15 stop, no bloom except a faint glow on specular glints, no lens
dirt. Less than 0.5% of pixels clipped white (zinc and glass glints only); less than 1% below 0.01.
Do not chase the concept's saturation: its shaded render is 85% saturated, a photograph's is 60%.

### 5.3 Shots

All cameras: 36 mm sensor width, 1920 x 1080. "Aim" is the point the optical axis passes through.

| Shot | Position | Aim | Lens | Aperture, focus | Blender `rotation_euler` (deg) |
|---|---|---|---|---|---|
| **S1 hero** | (-13.5, -15.0, 2.10) | (0, 0, 2.63) | 50 mm | f/8, 16 m | (91.5, 0, -42.0) |
| S2 west three-quarter | (13.5, -11.5, 1.70) | (1.0, -1.5, 2.3) | 40 mm | f/8, 14 m | (92.2, 0, 51.3) |
| S3 walk-up | (-4.4, -9.0, 1.65) | (-1.3, -2.6, 1.35) | 24 mm | f/5.6, 6 m | (87.6, 0, -25.8) |
| S4a wall close-up | (6.7, -1.0, 1.60) | (3.17, 0.55, 1.72) | 85 mm | f/4, 3.9 m | (91.8, 0, 66.3) |
| S4b ground contact | (5.6, -1.1, 0.50) | (3.2, 0.6, 0.35) | 35 mm | f/4, 2.9 m | (87.0, 0, 54.7) |
| S4c roof | (-9.5, -9.0, 4.20) | (-3.2, -2.4, 3.3) | 50 mm | f/5.6, 9 m | (84.4, 0, -43.7) |
| S5 back three-quarter | (10.5, 13.0, 1.70) | (0, 0.5, 2.2) | 40 mm | f/8, 16 m | (91.8, 0, 140.0) |

**S1, the hero.** It reproduces the concept: camera north-east of the house looking south-west,
2.1 m up, 20.2 m from the house centre, looking 48 degrees round from +X and 1.5 degrees up. Fitted
to the concept's deck corners, eaves and apex with 24 px RMS error at the concept's size. The sun is
108 degrees round to the right of the view. What must be where, as a fraction of frame width and
height from the top-left:

| Feature | u | v | | Feature | u | v |
|---|---|---|---|---|---|---|
| P1 base / top | 0.40 | 0.81 / 0.45 | | Tank centre | 0.85 | 0.30 |
| Ground under P1 | 0.40 | 0.94 | | Tower foot | 0.86 | 0.79 |
| Gable apex | 0.30 | 0.18 | | Dish | 0.73 | 0.27 |
| Ridge, west end | 0.66 | 0.26 | | Blue rain drum | 0.15 | 0.82 |
| P5 base | 0.86 | 0.74 | | Grey drums | 0.85 | 0.79 |
| P8 base | 0.12 | 0.75 | | T1 trunk / crown top | 0.09 | 0.78 / 0.07 |
| Stair head / foot | 0.59 / 0.67 | 0.78 / 0.92 | | T2 trunk / crown top | 0.41 | 0.70 / 0.02 |
| D1 centre | 0.61 | 0.61 | | Horizon | | 0.56 |
| W1 / W2 centre | 0.52 / 0.71 | 0.54 | | W3 / W4 centre | 0.37 / 0.27 | 0.54 |

The frame reads in three bands: sky, clouds, tree crowns and the patchwork roof above v = 0.45;
the shaded veranda with its sunlit foot between 0.45 and 0.80; deck edge, stumps, steps, grass and
red dirt below. The hills fill the right 40% of the horizon. Foreground, lower right: path stones,
pebbles, twigs, two grass tufts, the stair foot.

**S2, west three-quarter.** From the north-west: the tank tower stands tall in the right
foreground (foot at u 0.76, v 0.86), the house runs from u 0.14 to 0.70, the dish is against the
sky, the tap, pawpaw, washing line and drums fill the middle. Both visible faces are sunlit; this is
the flattest light and the hardest test of the materials.

**S3, eye-level walk-up.** A person's view from 7 m, on the path. The steps fill the lower centre,
P1 stands at the left edge, D1 with its cloth is at u 0.58, the low sun band crosses the deck.
This shot judges the deck, steps, railing, door, joinery, glass and the interior.

**S4a, b, c, material close-ups.** (a) The west gable in raking light: the centre wall post at the
left of frame with its shrinkage cracks, a delaminated patch and a loss-to-brick patch in the
middle, the sill of the bricked-up W6 top right. (b) The foot of the west wall from 0.5 m high:
plinth stones, splash zone, basal erosion, drip trench, pebbles, a grass tuft, a termite tube.
(c) The hip, the lean-to eave and the step under the main eave from ladder height. If only one
close-up is rendered, it is S4a.

**S5, back three-quarter.** From the south-west. The quality-control view of the weather wall, the
plinth, the bare rafter tails, the firewood and the hearth, side-lit with the sun ahead and to the
left. Not a beauty shot.

**Render settings to start from.** Cycles, CPU. Previews 960 x 540 at 64 samples, denoised. Finals
1920 x 1080 at 384 samples with adaptive sampling, denoised with the albedo and normal passes;
confirm at 100% that the denoiser has not smeared wood grain, render fibre or grass. Bounces:
diffuse 4, glossy 4, transmission 8, transparent 12. Clamp indirect at 10.

---

## 6. The photoreal bar

A critic ticks these against the rendered frames. S1 is judged at full frame and at 100% crop; S3
and S4 at 100%. Any unticked box in 6.1 fails the frame outright.

### 6.1 Instant fails (the dated look)

- [ ] No wall, roof plane or deck reads as one flat, evenly coloured surface.
- [ ] No building edge over 1 m long is ruler-straight, and no corner is razor sharp.
- [ ] No texture repeat is visible anywhere.
- [ ] No two neighbouring boards, sheets, bricks or balusters are identical.
- [ ] Nothing floats, and nothing meets the ground along a clean hard line.
- [ ] No opening shows sky, an empty shell or pure black.
- [ ] The surroundings are not empty: there is something to look at in the foreground, middle
      distance and far distance.
- [ ] The picture is not orange all over: zinc, bleached timber, stone and sky read neutral or cool.
- [ ] Nothing looks like plastic: no surface has one uniform roughness.
- [ ] Rust, dirt and cracks are not an even noise; each has a visible cause.

### 6.2 Silhouette and line

- [ ] The ridge visibly sags (35 mm) and is not parallel to the eave.
- [ ] The eave ends of the sheets step in and out; at least three curled corners are visible in S1.
- [ ] The corrugation profile is visible in silhouette along every eave and verge in S1, with a
      dark gap at the laps.
- [ ] The step under the main eave casts a continuous shadow on the lean-to, with rafter ends in it.
- [ ] The eave shows its layers: sheet edge, purlin, rafter, beam, each with its own shadow line.
- [ ] Each veranda post leans its own way; P1's lean is noticeable against the wall post behind it.
- [ ] The railing's top rail bows; at least two balusters are out of line; R5 is visibly broken.
- [ ] The hip reads as a creased metal strip, not a perfect line.
- [ ] The dish, tank, tower bracing and both tree crowns are clean, recognisable silhouettes
      against the sky.

### 6.3 Edges and thickness

- [ ] Every timber arris in S3 catches a highlight along a bevel or roundover; none is a
      one-pixel line.
- [ ] Render returns into openings are soft hand-formed curves; the window frames sit visibly
      back from the wall face and cast a shadow on themselves.
- [ ] Render loss has real depth: an 8 mm step where the finish coat has gone, 20 mm to brick,
      upper edges undercut and shadowed.
- [ ] Sheet metal shows its thinness at every edge; boards show their thickness at the deck edge
      and stair nosings.
- [ ] Worn edges are worn where something touches them (stair nosings in the middle, rail by the
      steps, door edge at hand height) and sharp where nothing does.

### 6.4 Variation

- [ ] The roof reads as at least four distinct sheet states in S1, in the pattern of 2.7, with no
      rust crossing a lap unchanged.
- [ ] Deck boards differ in width, tone and wear; the replacement board and the broken board are
      findable in S3.
- [ ] Bricks in the hero patch differ in size and tone; two are split.
- [ ] P7 is obviously a different, newer pole; the east veranda beam is a different timber.
- [ ] The four walls weather differently, as 3.1 rule 5 describes; S1, S2 and S5 together prove it.

### 6.5 Layering and roughness

- [ ] On every material a viewer can point to the base, the wear and the deposit.
- [ ] A raking highlight across the deck in S3 shows the polished traffic lane against dusty
      margins.
- [ ] Zinc and rust separate in the reflections: zinc mirrors the sky softly, rust does not.
- [ ] Glass reflects sky and soffit, shows a dust film with a wiped arc, and bends its reflections.
- [ ] Up-facing surfaces under cover carry pale dust; the same surfaces in the rain do not.
- [ ] The bottom 0.45 m of stumps, stringers, drums, tower legs and plinth is splash-stained with
      a ragged upper edge.
- [ ] Water has left tracks: rust streaks down the valleys from nail rows, tongues under sill
      ends, rills on the back wall, a mineral run on the tank.
- [ ] Soot is where smoke leaves: above D1 and above the attic openings.

### 6.6 Contact and grounding

- [ ] Every stump, stone, stringer foot, drum and tower leg has a soil fillet, a contact shadow
      and litter or grass at its foot.
- [ ] Drip trenches run under every eave without a gutter, with pebbles in them.
- [ ] Grass and weeds grow where brooms and goats cannot reach and are absent from the paths.
- [ ] The yard shows broom arcs, a compacted path to the steps and one bicycle track.
- [ ] Things on the deck have left marks: pale patches, ring stains, scuffs under chair legs.
- [ ] The space under the deck is dark, dry and occupied, not a void.
- [ ] Roof weights have rust rings; the dish foot has a stain below it.

### 6.7 Detail at three distances

- [ ] At 20 m (S1 full frame): three clear value bands; the roof patchwork, the sunlit foot of the
      veranda and the steps read at a glance; the building's story is legible as a thumbnail.
- [ ] At 5 m (S3): board gaps, nail rows, the crack network, lifted render edges, wire lashings,
      hinges, folds in the door cloth, curled poster corners.
- [ ] At 0.5 m (S4): raised grain, fibre in the render, zinc spangle, rust pitting, sand grains,
      paper fibre, lichen discs, a cobweb.
- [ ] Zooming from 20 m to 0.5 m never reveals a blurred or stretched texture.

### 6.8 Light

- [ ] A 1 m pole test confirms the sun vector; the gable's shadow lies across the east lean-to.
- [ ] The sun band reaches 0.80 m up the front wall and lights the door cloth's lower half.
- [ ] Shade is not flat: lower walls and the soffit take warm bounce from the deck and yard, upper
      surfaces take cool sky.
- [ ] Shadows are sharp at contact and soften with distance; post shadows cross the deck boards
      and bend over the gaps.
- [ ] Grass, leaves, the door cloth, the washing and the poster edges glow where the sun is behind
      them.
- [ ] The patch values of 5.2 are met within 8% in each channel.
- [ ] Haze separates the house from the trees, the trees from the hills and the hills from the sky.
- [ ] The interior holds at least two identifiable shapes through each opening.

### 6.9 Story and scale

- [ ] Water: rain drums, gutter and chute, tank, tap, yellow cans are all present and connected.
- [ ] Repair: wire lashings, the replaced post, the patched roof, the bricked-up window, roof
      weights.
- [ ] The outside world: dish, panel, radio, posters.
- [ ] Fire and food: soot, firewood, maize bundles, pots.
- [ ] Children and animals: wire car, charcoal drawing, feathers, goat pellets, weaver nests.
- [ ] Care: swept yard, edged path, a tended plant.
- [ ] No real brand, logo, slogan or person appears anywhere.
- [ ] Scale checks pass: door leaf 2.00 m, riser 0.150, rail 0.95, corrugation pitch 76 mm, brick
      300 x 100 on face, drum 0.88 m, and a 1.75 m figure proxy looks right in the doorway.

### 6.10 Technical

- [ ] No z-fighting, light leaks, interpenetration without a cause, UV stretching or visible seams.
- [ ] No fireflies; no denoiser smear on fine texture at 100%.
- [ ] A re-run with the same seed reproduces the building exactly.
