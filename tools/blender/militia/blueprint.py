#!/usr/bin/env python3
"""Militia outpost blueprint: every dimension and position of the outpost assets.

Plain Python, standard library only, no bpy (like ../homestead/layout.py). Import it from any
builder::

    import blueprint as M
    M.WT.deck_z, M.GP.wall_courses, M.tower_leg(0, z), M.CAMERAS["hero"] ...

Run it to print the key numbers and check that the parts fit together::

    python3 blueprint.py          # exit code 1 on any failure

CONVENTIONS (as the homestead)
    Metres, Z up. The road runs along X. Its north side is +Y. The guard post's front faces the
    road at -Y; +X is to the right when you face the front. The origin is on the ground under the
    middle of the guard post. The ground is level (Z 0) inside the outpost; the road is a shallow
    dish 40 mm deep at its middle. Sun, sky and grade are the homestead's (layout.SUN_*).
"""
from __future__ import annotations

import math
import sys
from dataclasses import dataclass, field
from typing import Dict, List, Tuple

Vec2 = Tuple[float, float]
Vec3 = Tuple[float, float, float]

# ---------------------------------------------------------------------------------------- the site
ROAD_Y = -4.2                    # centre line of the track
ROAD_HALF_WIDTH = 2.0            # wheel-worn width 4 m
ROAD_DISH = 0.04                 # m deep at the centre line


def ground_z(x: float, y: float) -> float:
    """Ground level at plan (x, y): 0, except the road's shallow dish."""
    d = abs(y - ROAD_Y) / ROAD_HALF_WIDTH
    return -ROAD_DISH * max(0.0, 1.0 - d * d)


# ---------------------------------------------------------------------------------------- sandbags
BAG_LENGTH = 0.50                # filled, laid flat
BAG_WIDTH = 0.30
BAG_HEIGHT = 0.14                # nominal; a course is COURSE_HEIGHT once bags slump on each other
COURSE_HEIGHT = 0.15
BATTER = 0.015                   # each course steps in this much on a wall's outer face


# ---------------------------------------------------------------------------------- the guard post
@dataclass(frozen=True)
class GuardPost:
    """The sandbagged checkpoint post (ART_DIRECTION 2). All coordinates are world (its middle is 0, 0)."""
    centre: Vec2 = (0.0, 0.0)
    out_x: float = 1.8                     # half extent of the walls' outer faces at the ground
    out_y: float = 1.5
    wall_t: float = 0.60                   # two bags across (header / stretcher courses)
    courses: int = 9                       # 9 x 0.15 = 1.35 m
    floor_z: float = -0.25                 # the pit's floor
    entrance_x: Tuple[float, float] = (-1.25, -0.35)   # gap in the back wall (+Y)
    baffle_y: float = 2.10                 # middle line of the baffle wall outside the entrance
    baffle_x: Tuple[float, float] = (-1.65, 0.05)
    baffle_courses: int = 7
    post_xy: Tuple[Vec2, ...] = ((-1.05, -0.75), (1.05, -0.75), (1.05, 0.75), (-1.05, 0.75))
    post_dia: float = 0.14
    post_bury: float = 0.55                # below the pit floor
    beam_w: float = 0.10                   # sawn beams along Y on each pair of posts (width, depth)
    beam_d: float = 0.20
    beam_y: Tuple[float, float] = (-1.80, 1.70)   # the beams' ends: they carry the front cantilever
    purlin_dia: float = 0.09               # gum-pole purlins along X on the beams; their tops are the sheet plane
    roof_front_y: float = -1.85            # top edge of the sheet plane (the roof rises to the road)
    roof_back_y: float = 1.80              # eave
    roof_half_x: float = 2.15
    roof_front_z: float = 2.25             # sheet plane (underside of the sheets)
    roof_pitch_deg: float = 5.0

    @property
    def wall_top(self) -> float:
        return self.courses * COURSE_HEIGHT

    def roof_z(self, y: float) -> float:
        """Sheet-plane height at plan y."""
        return self.roof_front_z - (y - self.roof_front_y) * math.tan(math.radians(self.roof_pitch_deg))

    @property
    def roof_slope_length(self) -> float:
        return (self.roof_back_y - self.roof_front_y) / math.cos(math.radians(self.roof_pitch_deg))

    @property
    def purlin_y(self) -> Tuple[float, ...]:
        """Plan y of the purlins the sheets rest on (front edge, over the posts, middle, eave)."""
        return (-1.74, self.post_xy[0][1], 0.0, self.post_xy[2][1], 1.66)


GP = GuardPost()


# ------------------------------------------------------------------------------------- the boom gate
@dataclass(frozen=True)
class BoomGate:
    """Boom across the road on the guard post's right (+X), pivoting on a concrete-filled drum."""
    pivot: Vec2 = (2.70, -1.95)
    pivot_z: float = 1.00                  # boom axis height
    drum_dia: float = 0.58
    drum_h: float = 0.88
    length: float = 5.0                    # from the pivot to the tip (-Y)
    tail: float = 0.85                     # behind the pivot (+Y), carrying the counterweight
    dia_root: float = 0.11
    dia_tip: float = 0.075
    droop: float = 0.03
    rest_y: float = -6.60                  # forked rest post
    band: float = 0.50                     # painted bands
    sign_xy: Vec2 = (4.40, -1.55)          # board sign beside the gate
    sign_size: Tuple[float, float] = (1.20, 0.62)
    sign_bottom_z: float = 0.95

    @property
    def tip(self) -> Vec2:
        return (self.pivot[0], self.pivot[1] - self.length)


GATE = BoomGate()

# Drums staggered on the road beyond the gate (x, y, yaw degrees, upright?): traffic must weave.
CHICANE: Tuple[Tuple[float, float, float, bool], ...] = (
    (7.2, -2.75, 10.0, True), (7.25, -3.42, 75.0, True), (7.95, -2.95, 40.0, True),
    (10.6, -5.55, 0.0, True), (10.7, -4.88, 55.0, True), (11.35, -5.35, 20.0, False),
)
DRUM_DIA = 0.58
DRUM_H = 0.88


# ------------------------------------------------------------------------------------ the watchtower
@dataclass(frozen=True)
class Watchtower:
    """Gum-pole watchtower (ART_DIRECTION 2). Legs are named by corner 0..3 counter-clockwise from
    front-left (-X, -Y), as seen from above."""
    centre: Vec2 = (-6.0, 4.5)
    leg_half_ground: float = 1.45
    leg_half_deck: float = 1.05
    leg_dia: float = 0.20                  # at the ground; tapers to 0.16 at the top
    leg_bury: float = 0.9
    deck_z: float = 4.25                   # top of the deck boards
    deck_half: float = 1.30
    board_t: float = 0.04
    joist_d: float = 0.15                  # joists (0.05 wide) on the ring beams
    ring_z: Tuple[float, ...] = (2.15, 4.00)   # horizontal pole rings (axis heights)
    ring_dia: float = 0.12
    brace_dia: float = 0.09
    brace_z0: float = 0.35                 # lower end of the lower X-braces
    rail_h: float = 1.05                   # parapet rail top above the deck
    parapet_half: float = 1.25             # posts and cladding line
    cladding_bottom: float = -0.15         # below the deck top
    roof_post_half: float = 1.20
    roof_front_h: float = 2.25             # sheet plane above the deck at the front (-Y) edge
    roof_back_h: float = 1.95
    roof_half_x: float = 1.75
    roof_half_y: float = 1.55
    hatch: Tuple[Vec2, Vec2] = ((0.30, -0.05), (0.95, 0.60))   # deck opening, relative to the centre
    ladder_foot_y: float = 1.20            # relative to the centre, inside the leg frame
    ladder_x: float = 0.625                # middle of the ladder, relative
    ladder_w: float = 0.45
    rung_step: float = 0.30

    def leg_xy(self, corner: int, z: float) -> Vec2:
        """Plan position of a leg's axis at height z (the legs are battered: wider at the ground)."""
        sx = (-1, 1, 1, -1)[corner]
        sy = (-1, -1, 1, 1)[corner]
        t = z / self.deck_z
        h = self.leg_half_ground + (self.leg_half_deck - self.leg_half_ground) * t
        return (self.centre[0] + sx * h, self.centre[1] + sy * h)

    @property
    def leg_top(self) -> float:
        """Legs end under the deck's ring beam."""
        return self.ring_z[-1] + self.ring_dia / 2.0

    def roof_z(self, y: float) -> float:
        """Sheet-plane height at plan y (the roof falls to the back, +Y)."""
        y0 = self.centre[1] - self.roof_half_y
        k = (self.roof_front_h - self.roof_back_h) / (2 * self.roof_half_y)
        return self.deck_z + self.roof_front_h - (y - y0) * k

    @property
    def roof_pitch_deg(self) -> float:
        return math.degrees(math.atan((self.roof_front_h - self.roof_back_h) / (2 * self.roof_half_y)))

    @property
    def ladder_top(self) -> Vec3:
        return (self.centre[0] + self.ladder_x, self.centre[1] + self.hatch[0][1], self.deck_z)


WT = Watchtower()


# ------------------------------------------------------------------------------- the store (container)
@dataclass(frozen=True)
class Store:
    """A 20 ft steel container used as the store: on timber sleepers, doors at its east (+X) end,
    a short sandbag wall along its south face."""
    centre: Vec2 = (-0.4, 8.0)
    length: float = 6.06                   # along X
    width: float = 2.44
    height: float = 2.59
    sleeper_h: float = 0.16                # its floor frame stands this high on four sleepers
    side_pitch: float = 0.278              # trapezoidal corrugation of the long sides
    side_depth: float = 0.036
    roof_pitch: float = 0.228
    roof_depth: float = 0.02
    door_open_deg: Tuple[float, float] = (22.0, 265.0)   # (north leaf, south leaf) swung out from closed; 270 lies flat on the side
    bag_wall: Tuple[float, float] = (-2.0, 1.4)          # x extent (relative) of the bag wall
    bag_courses: int = 4

    @property
    def floor_z(self) -> float:
        return self.sleeper_h

    def x(self, rel: float) -> float:
        return self.centre[0] + rel


STORE = Store()


# ------------------------------------------------------------------------------- the utility room
@dataclass(frozen=True)
class Utility:
    """Hollow concrete-block room (radio, batteries, fuel cans) under a mono-pitch sheet roof falling
    to the north; the generator in a lean-to on its east side; the radio mast on its west."""
    x0: float = -11.6
    x1: float = -8.4                       # outer faces of the walls (3.2 m = 8 blocks)
    y0: float = 7.4
    y1: float = 10.0                       # 2.6 m = 6.5 blocks
    block: Tuple[float, float, float] = (0.39, 0.19, 0.19)   # length, thickness, height; 10 mm joints
    front_courses: int = 12                # south wall, 2.40 m
    back_courses: int = 11                 # north wall, 2.20 m
    door_x: Tuple[float, float] = (-10.8, -9.9)
    door_courses: int = 10                 # 2.0 m opening, a timber lintel over it
    window_y: Tuple[float, float] = (8.3, 8.9)              # in the east wall
    window_courses: Tuple[int, int] = (5, 8)
    roof_overhang: float = 0.30
    purlin_dia: float = 0.08
    gen_shelter: Tuple[float, float, float, float] = (-8.4, -6.9, 7.7, 9.5)   # x0, x1, y0, y1
    gen_shelter_z: Tuple[float, float] = (2.05, 1.85)       # its sheet plane at the wall and at the posts
    mast_xy: Vec2 = (-12.4, 8.2)
    mast_h: float = 8.5
    mast_dia: float = 0.06
    guy_radius: float = 4.0

    @property
    def course_h(self) -> float:
        return self.block[2] + 0.01

    def roof_z(self, y: float) -> float:
        """Sheet plane: on purlins on the front wall (+2.40) and the back wall (+2.20)."""
        zf = self.front_courses * self.course_h + self.purlin_dia
        zb = self.back_courses * self.course_h + self.purlin_dia
        return zf + (y - self.y0) * (zb - zf) / (self.y1 - self.y0)


UTIL = Utility()


# ------------------------------------------------------------------------------------- the garage
@dataclass(frozen=True)
class Garage:
    """Open-fronted pole shed where the vehicles stand overnight and get repaired: a concrete slab,
    three bays, its back and west side clad in sheet, the roof falling to the back (north)."""
    x0: float = 5.6
    x1: float = 12.8
    y0: float = 4.6                        # front row of posts (open side, facing the road)
    y1: float = 10.4                       # back row
    post_x: Tuple[float, ...] = (5.7, 8.05, 10.4, 12.7)
    post_y: Tuple[float, ...] = (4.6, 7.5, 10.4)
    post_dia: float = 0.17
    post_bury: float = 0.8
    roof_front_y: float = 4.15
    roof_back_y: float = 10.8
    roof_half_over: float = 0.25           # the sheets run past the outer posts by this much
    roof_front_z: float = 3.45
    roof_pitch_deg: float = 6.0
    purlin_y: Tuple[float, ...] = (4.22, 5.15, 6.1, 7.05, 8.0, 8.95, 9.9, 10.72)
    slab: Tuple[float, float, float, float] = (5.8, 12.6, 4.3, 10.3)   # x0, x1, y0, y1
    slab_t: float = 0.12
    clad_h: float = 2.45                   # back wall and west side cladding, from the ground
    track_from: Vec2 = (5.6, -2.0)         # the vehicle track leaves the road here

    def roof_z(self, y: float) -> float:
        return self.roof_front_z - (y - self.roof_front_y) * math.tan(math.radians(self.roof_pitch_deg))

    @property
    def roof_slope_length(self) -> float:
        return (self.roof_back_y - self.roof_front_y) / math.cos(math.radians(self.roof_pitch_deg))


GARAGE = Garage()


# -------------------------------------------------------------------------------------- the fence
@dataclass(frozen=True)
class Fence:
    """Barbed-wire perimeter: gum posts, five strands, concertina razor wire along the road outside it.
    The line runs from the guard post's south-west corner round the compound to the gate posts of
    the vehicle opening, and on from the other gate post to the boom gate's drum."""
    line: Tuple[Vec2, ...] = ((-2.1, -1.75), (-17.2, -1.75), (-17.2, 13.0), (16.5, 13.0), (16.5, -1.75), (7.2, -1.75))
    stub: Tuple[Vec2, ...] = ((4.9, -1.75), (3.25, -1.75))
    post_spacing: float = 2.6
    post_dia: float = 0.11
    strainer_dia: float = 0.17             # corners and gate posts, with a diagonal stay
    post_h: float = 1.55
    post_bury: float = 0.6
    strands: Tuple[float, ...] = (0.22, 0.5, 0.78, 1.06, 1.34)
    barb_step: float = 0.125
    gate_hinge: Vec2 = (7.2, -1.75)        # a pole-and-wire field gate, swung in (north)
    gate_width: float = 1.95
    gate_open_deg: float = 98.0
    coils: Tuple[Tuple[Vec2, Vec2], ...] = (((-16.5, -2.4), (-2.7, -2.4)), ((9.0, -2.4), (16.0, -2.4)))
    coil_radius: float = 0.42
    coil_pitch: float = 0.17


FENCE = Fence()


# ------------------------------------------------------------------------------- patrol vehicle
@dataclass(frozen=True)
class Vehicle:
    """The patrol vehicle (jeep.py) parked in the yard before the garage, nose toward the gate."""
    centre: Vec2 = (11.0, 1.6)
    yaw_deg: float = 218.0
    half_length: float = 2.1               # bull bar to spare wheel
    half_width: float = 0.9

    def corners(self):
        a = math.radians(self.yaw_deg)
        f, l = (math.cos(a), math.sin(a)), (-math.sin(a), math.cos(a))
        return [(self.centre[0] + f[0] * sf * self.half_length + l[0] * sl * self.half_width,
                 self.centre[1] + f[1] * sf * self.half_length + l[1] * sl * self.half_width)
                for sf, sl in ((1, 1), (1, -1), (-1, -1), (-1, 1))]


JEEP = Vehicle()


# ---------------------------------------------------------------------------------------- cameras
@dataclass(frozen=True)
class Camera:
    name: str
    pos: Vec3
    aim: Vec3
    focal_mm: float
    fstop: float = 0.0                     # 0: everything sharp
    focus_m: float = 0.0


CAMERAS: Dict[str, Camera] = {
    # from the road, the sun raking from camera right as in the homestead's hero frame
    "hero": Camera("hero", (-10.0, -12.6, 1.7), (-1.6, 1.4, 2.3), 28.0),
    "tower": Camera("tower", (-12.8, -4.0, 2.2), (-6.0, 4.5, 3.4), 30.0),
    "post": Camera("post", (-4.6, -7.4, 1.65), (0.2, -0.2, 0.9), 30.0),
    "gate": Camera("gate", (7.6, -9.6, 1.6), (2.4, -3.0, 1.0), 32.0),
    # the compound behind the post: garage, store and utility room
    "compound": Camera("compound", (15.0, -1.2, 2.2), (1.0, 7.8, 1.5), 24.0),
    "garage": Camera("garage", (8.0, -2.6, 1.7), (9.4, 8.0, 1.3), 26.0),
    "yard": Camera("yard", (6.5, 20.0, 2.2), (-6.5, 8.2, 1.8), 26.0),
    "store": Camera("store", (5.0, 4.0, 1.6), (1.6, 8.1, 1.2), 26.0),
    "utility": Camera("utility", (-8.7, 2.4, 1.7), (-9.9, 8.8, 1.7), 26.0),
    # the perimeter: razor wire on the verge, the vehicle gate open over the garage track
    # the patrol vehicle: front three-quarter from the track, rear three-quarter from the east
    "jeep": Camera("jeep", (8.7, -3.1, 1.5), (11.0, 1.5, 0.85), 35.0),
    "jeep_rear": Camera("jeep_rear", (15.6, -0.5, 1.9), (11.1, 1.9, 0.8), 35.0),
    "fence": Camera("fence", (15.2, -5.4, 1.45), (5.0, -1.4, 0.9), 30.0),
}


# ------------------------------------------------------------------------------------- self check
def self_check(verbose: bool = True) -> List[str]:
    """Assert that the parts fit; returns the list of failures (empty when everything fits)."""
    fails: List[str] = []

    def check(cond: bool, what: str) -> None:
        if not cond:
            fails.append(what)

    g = GP
    check(g.wall_t >= BAG_LENGTH, "guard post walls are at least one bag long thick")
    for (px, py) in g.post_xy:
        check(abs(px) + g.post_dia / 2 < g.out_x - g.wall_t, "post %s stands inside the walls" % ((px, py),))
        check(abs(py) + g.post_dia / 2 < g.out_y - g.wall_t + 0.05, "post %s stands inside the walls (y)" % ((px, py),))
    check(g.roof_z(g.roof_back_y) - g.wall_top > 0.45, "a viewing slot of 0.45 m or more under the roof's eave")
    check(g.roof_front_y < -g.out_y and g.roof_back_y > g.out_y, "the roof overhangs the walls front and back")
    check(g.roof_half_x > g.out_x, "the roof overhangs the side walls")
    check(g.entrance_x[1] - g.entrance_x[0] >= 0.85, "entrance at least 0.85 wide")
    check(g.baffle_y - BAG_WIDTH > g.out_y + 0.25, "a passage between the back wall and the baffle")
    b = GATE
    check(b.pivot[0] > g.out_x + b.drum_dia / 2 + 0.2, "the gate's drum stands clear of the post")
    check(b.tip[1] < ROAD_Y - ROAD_HALF_WIDTH, "the boom spans the whole road")
    check(b.rest_y > b.tip[1], "the boom's tip lies past its rest post")
    w = WT
    check(abs(w.leg_xy(0, w.deck_z)[0] - w.centre[0] + w.leg_half_deck) < 1e-9, "leg position at deck height")
    check(w.deck_half > w.leg_half_deck + w.ring_dia, "the deck overhangs the legs")
    check(w.parapet_half < w.deck_half, "the parapet stands on the deck")
    check(w.roof_half_y > w.roof_post_half and w.roof_half_x > w.roof_post_half, "the roof overhangs its posts")
    hx0, hy0 = w.hatch[0]
    hx1, hy1 = w.hatch[1]
    check(hx1 < w.leg_half_deck - w.ring_dia / 2 and hy1 < w.leg_half_deck, "the hatch lies inside the leg frame")
    check(hx0 < w.ladder_x - w.ladder_w / 2 and w.ladder_x + w.ladder_w / 2 < hx1, "the ladder fits the hatch")
    lean = math.degrees(math.atan((w.ladder_foot_y - hy0) / w.deck_z))
    check(10.0 < lean < 20.0, "the ladder leans 10..20 degrees from vertical (%.1f)" % lean)
    foot_half = w.leg_half_ground - w.leg_dia
    check(w.ladder_foot_y < foot_half, "the ladder's foot is inside the legs")
    check(w.centre[1] - w.leg_half_ground > g.out_y + 1.0, "the tower stands behind the post")
    st, u, ga = STORE, UTIL, GARAGE
    sx0, sx1 = st.x(-st.length / 2), st.x(st.length / 2)
    sy0, sy1 = st.centre[1] - st.width / 2, st.centre[1] + st.width / 2
    check(sy0 - 0.6 > g.baffle_y + 0.6, "the store stands clear of the baffle")
    check(sx1 + 1.3 < ga.x0, "the store's doors swing open clear of the garage")
    check(u.y0 > w.centre[1] + w.roof_half_y + 0.8, "the utility room stands behind the tower, clear of its roof")
    check(u.door_x[0] > u.x0 + 0.4 and u.door_x[1] < u.x1 - 0.4, "the door sits inside the south wall")
    check(abs((u.x1 - u.x0) / (u.block[0] + 0.01) - round((u.x1 - u.x0) / (u.block[0] + 0.01))) < 1e-6,
          "the utility walls are whole blocks long")
    check(u.mast_xy[0] < u.x0 - 0.3, "the mast stands west of the room")
    check(ga.slab[0] > ga.x0 and ga.slab[1] < ga.x1 + 0.1, "the slab lies inside the posts")
    check(ga.roof_z(ga.y1) - 0.25 > ga.clad_h, "a vent gap between the back cladding and the roof")
    check(ga.roof_z(ga.roof_back_y) > 2.5, "a 2.5 m clear height at the eave")
    check(ga.post_x[0] - ga.roof_half_over < ga.x0 and ga.post_x[-1] + ga.roof_half_over > ga.x1, "the roof covers the slab")
    check(ga.track_from[1] > ROAD_Y and ga.track_from[0] > GATE.pivot[0] + 1.5, "the garage track leaves the road inside the gate")
    f = FENCE
    xs = [p[0] for p in f.line]
    ys = [p[1] for p in f.line]
    check(min(xs) < u.mast_xy[0] - u.guy_radius * 1.0 - 0.3, "the mast's guys anchor inside the fence")
    check(max(ys) > max(u.y1, ga.roof_back_y) + 1.0 and max(xs) > ga.post_x[-1] + 1.5, "the fence clears the buildings")
    gx = f.gate_hinge[0] - f.gate_width
    check(f.stub[0][0] <= gx and gx > b.sign_xy[0] + b.sign_size[0] / 2, "the vehicle opening lies east of the sign")
    tx = ga.track_from[0] + (f.line[0][1] - ga.track_from[1]) / (4.2 - ga.track_from[1]) * (9.2 - ga.track_from[0])
    check(f.stub[0][0] + 0.7 < tx < f.gate_hinge[0] - 0.7, "the garage track passes through the opening (x %.2f)" % tx)
    for (x, y, _yaw, _u) in CHICANE:
        for (a0, a1) in f.coils:
            check(not (a0[0] - 0.8 < x < a1[0] + 0.8 and abs(y - a0[1]) < f.coil_radius + DRUM_DIA / 2 + 0.05),
                  "the razor wire clears the chicane drum at %s" % ((x, y),))
    j = JEEP
    cs = j.corners()
    check(all(c[1] > f.line[0][1] + 0.5 for c in cs) and all(c[0] < f.line[3][0] - 0.5 for c in cs),
          "the vehicle stands inside the fence")
    check(all(c[1] < ga.slab[2] - 0.05 for c in cs), "the vehicle stands clear of the garage slab")
    tx0, ty0 = ga.track_from
    check(all((c[0] - tx0) * 6.2 - (c[1] - ty0) * 3.6 > 1.15 * 7.17 for c in cs), "the vehicle stands clear of the track's ruts")
    gate_tip = (f.gate_hinge[0] + f.gate_width * math.cos(math.radians(180 - f.gate_open_deg)),
                f.gate_hinge[1] + f.gate_width * math.sin(math.radians(180 - f.gate_open_deg)))
    check(min(math.hypot(c[0] - gate_tip[0], c[1] - gate_tip[1]) for c in cs) > 0.8, "the open gate clears the vehicle")
    if verbose:
        print("store: %.2f x %.2f x %.2f on %.2f sleepers at %s" % (st.length, st.width, st.height, st.sleeper_h, st.centre))
        print("utility: %.1f x %.1f m, roof %+.2f -> %+.2f; mast %.1f m" % (u.x1 - u.x0, u.y1 - u.y0, u.roof_z(u.y0),
                                                                           u.roof_z(u.y1), u.mast_h))
        print("garage: %.1f x %.1f m posts, roof %+.2f -> %+.2f (%.0f deg), slope %.2f" % (
            ga.x1 - ga.x0, ga.y1 - ga.y0, ga.roof_z(ga.roof_front_y), ga.roof_z(ga.roof_back_y), ga.roof_pitch_deg,
            ga.roof_slope_length))
        print("guard post: walls %.1f x %.1f m, %d courses = %.2f m, pit floor %+.2f, roof %+.2f -> %+.2f (%.0f deg)"
              % (2 * g.out_x, 2 * g.out_y, g.courses, g.wall_top, g.floor_z, g.roof_z(g.roof_front_y),
                 g.roof_z(g.roof_back_y), g.roof_pitch_deg))
        print("watchtower: legs %.1f m apart at the ground, %.1f at the deck; deck %+.2f; roof %+.2f -> %+.2f (%.1f deg);"
              " ladder %.1f deg from vertical" % (2 * w.leg_half_ground, 2 * w.leg_half_deck, w.deck_z,
                                                  w.roof_z(w.centre[1] - w.roof_half_y), w.roof_z(w.centre[1] + w.roof_half_y),
                                                  w.roof_pitch_deg, lean))
        print("gate: pivot %s at %+.2f, tip %s; road %.1f m wide at y %+.1f" % (b.pivot, b.pivot_z, b.tip, 2 * ROAD_HALF_WIDTH, ROAD_Y))
        print("self-check: %s" % ("OK" if not fails else "%d FAILED" % len(fails)))
        for f in fails:
            print("  FAIL", f)
    return fails


if __name__ == "__main__":
    sys.exit(1 if self_check() else 0)
