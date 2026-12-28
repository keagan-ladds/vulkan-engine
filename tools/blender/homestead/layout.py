#!/usr/bin/env python3
"""Homestead blueprint: the single source of truth for every dimension and position.

Plain Python, standard library only, no bpy. Import it from any builder::

    import layout as L
    L.Z_DECK, L.roof_z(x, y), L.wall_runs(), L.veranda_posts(), L.CAMERAS["S1"] ...

Run it to print the key numbers and assert that the parts fit together::

    python3 layout.py                 # numbers + self-check (exit code 1 on any failure)
    python3 layout.py --plot DIR      # also writes DIR/layout_plan.png, layout_front.png,
                                      # layout_east.png and layout_site.png (needs Pillow)

CONVENTIONS
    Metres, Z up. The long front (door, veranda, steps) faces -Y. +X is to the right when you
    face the front. The origin is on the ground datum under the centre of the main house.
    Compass names used for the four sides (southern hemisphere): front = north = -Y,
    back = south = +Y (the weather wall), east = -X (the gable end the hero camera sees, with
    the side veranda), west = +X (the gable end beside the tank tower).
    The plan sits on a 2 m grid: X grid lines at -5, -3, -1, +1, +3, Y grid lines at -4, -2, 0, +2.
    "Sheet plane" always means the UNDERSIDE of the corrugated sheets = the top of the purlins.

WHAT THIS FILE HOLDS
    Nominal, straight, plumb geometry. The imperfections of ART_DIRECTION.md section 2.9 (sag,
    lean, bow, stagger) are applied by each builder on top of these numbers, seeded, and must
    stay inside the tolerance given there so that neighbouring parts still meet.

WHO BUILDS WHAT (six modules; every element has exactly one owner)
    walls        stone plinth and its rammed-earth fill, the interior earth floor, the four
                 mud-brick walls with render on both faces and the render returns into the
                 openings, the timber LINTELS, the brick infill of W6, the daub band on the east
                 gable boards.
    timber       wall posts, wall plates, tie beams, loft poles, ridge board, rafters, barge
                 rafters and barge boards, purlins, both gable frames with their boards and the
                 attic-opening trims and flap, lean-to ledgers, lean-to rafters, hip rafter,
                 veranda posts, veranda beams, knee braces, stumps and stone piers, bearers,
                 joists, deck boards, railings, newel, front stairs with their foot stones, the
                 log-and-stone back steps.
    roof         every corrugated sheet, ridge cap, hip cap, the flashing against the east
                 gable, roofing nails, the tar patch and the tin patch.
    openings     door frame, threshold, door leaf and its hardware, the door cloth, window
                 frames, sill boards, leaves, glazing bars, glass, the bars and shutter of W5,
                 the curtains behind W2 and W3.
    props        the tank tower with tank, pipes, tap and ladder; dish, mast and cables; solar
                 panel; drums, gutter and chute; furniture and everything on or under it;
                 posters; maize bundles; roof weights; firewood, hearth, washing line, tools,
                 bicycle, tyre planter, the interior dressing, the far goat pen and grain store.
    environment  terrain (it must follow ground_z()), swept yard, paths and their edging
                 stones, drip trenches, damp patch, tyre track, loose stones, grass, weeds,
                 aloes, pawpaw, both umbrella thorns and their weaver nests, the small acacias,
                 the granite outcrop, the hill ridge, the savanna floor.
    (lighting)   sun, sky and cameras are set by the lighter from SUN_* and CAMERAS.

AMENDMENTS TO ART_DIRECTION.md (ruled by the lead; also recorded at the top of that file)
    The mud-brick storey is 2.75 m, not 2.50 m, so that the veranda headroom (2.15 m) and the
    lean-to pitch (13 degrees) match the concept painting. Everything above the lintels is
    0.25 m higher than in sections 2 and 5 of the art bible; door, window heads and sills,
    deck, floor, rail and stairs are unchanged. DEVIATIONS below lists every other number
    that differs from the body of the art bible, and why.
"""
from __future__ import annotations

import math
import sys
from dataclasses import dataclass
from typing import Dict, List, Optional, Sequence, Tuple

Vec2 = Tuple[float, float]
Vec3 = Tuple[float, float, float]

WALLS = "walls"
TIMBER = "timber"
ROOF = "roof"
OPENINGS = "openings"
PROPS = "props"
ENVIRONMENT = "environment"
OWNERS = (WALLS, TIMBER, ROOF, OPENINGS, PROPS, ENVIRONMENT)


def _tan(deg: float) -> float:
    return math.tan(math.radians(deg))


def _cos(deg: float) -> float:
    return math.cos(math.radians(deg))


def _sin(deg: float) -> float:
    return math.sin(math.radians(deg))


def _v(*c: float) -> tuple:
    """Round coordinates to a tenth of a millimetre so printed and compared values are clean."""
    return tuple(round(float(x), 4) for x in c)


# =============================================================================================
# 1. GRID AND CELLS
# =============================================================================================
GRID = 2.0            # m, plan module
GRID_X0 = -3.0        # X grid lines at GRID_X0 + 2 i  (-5, -3, -1, +1, +3, +5, +7)
GRID_Y0 = -2.0        # Y grid lines at GRID_Y0 + 2 j  (-4, -2, 0, +2)


def on_grid_x(x: float, tol: float = 1e-6) -> bool:
    """True if x lies on an X grid line."""
    return abs((x - GRID_X0) / GRID - round((x - GRID_X0) / GRID)) < tol


def on_grid_y(y: float, tol: float = 1e-6) -> bool:
    """True if y lies on a Y grid line."""
    return abs((y - GRID_Y0) / GRID - round((y - GRID_Y0) / GRID)) < tol


@dataclass(frozen=True)
class Cell:
    """One 2 x 2 m plan cell, bounded by grid lines (wall centrelines / post lines)."""
    name: str
    kind: str      # house | veranda_front | veranda_corner | veranda_east | tower
    x0: float
    x1: float
    y0: float
    y1: float


# Bays A, B, C are the three wall panels of the front wall from east (-X) to west (+X).
CELLS: Tuple[Cell, ...] = (
    Cell("house_A_front", "house", -3, -1, -2, 0), Cell("house_A_back", "house", -3, -1, 0, 2),
    Cell("house_B_front", "house", -1, 1, -2, 0), Cell("house_B_back", "house", -1, 1, 0, 2),
    Cell("house_C_front", "house", 1, 3, -2, 0), Cell("house_C_back", "house", 1, 3, 0, 2),
    Cell("veranda_corner", "veranda_corner", -5, -3, -4, -2),
    Cell("veranda_front_A", "veranda_front", -3, -1, -4, -2),
    Cell("veranda_front_B", "veranda_front", -1, 1, -4, -2),
    Cell("veranda_front_C", "veranda_front", 1, 3, -4, -2),
    Cell("veranda_east_1", "veranda_east", -5, -3, -2, 0),
    Cell("veranda_east_2", "veranda_east", -5, -3, 0, 2),
    # The tower cell is on the X grid and is centred on the Y = -2 grid line.
    Cell("tower", "tower", 5, 7, -3, -1),
)

# =============================================================================================
# 2. LEVELS (absolute Z)
# =============================================================================================
Z_FOOTING = -0.20            # underside of the plinth footing
Z_GROUND = 0.00              # datum; the real ground is ground_z(x, y)
Z_DECK = 0.75                # top of the veranda deck boards
Z_FLOOR = 0.80               # top of plinth = interior floor = foot of brickwork and wall posts
BRICK_HEIGHT = 2.75          # AMENDED (art bible: 2.50)
BRICK_COURSES = 24           # 100 mm brick + 14.6 mm joint = 114.6 mm per course
BRICK_COURSE = BRICK_HEIGHT / BRICK_COURSES
Z_BRICK_TOP = Z_FLOOR + BRICK_HEIGHT          # +3.55: top of walls and wall posts, plate soffit
PLATE_SIZE = 0.15
Z_PLATE_TOP = Z_BRICK_TOP + PLATE_SIZE        # +3.70: top of plates and tie beams
Z_RAIL_TOP = 1.70            # top of the top rail, 0.95 above the deck
Z_BOTTOM_RAIL_SOFFIT = 0.85
Z_SILL = 1.75                # sills of W1..W4, 0.95 above the floor
Z_HEAD = 2.85                # head of D1 and of every window, 2.05 above the floor
LINTEL_HEIGHT = 0.15
Z_LINTEL_TOP = Z_HEAD + LINTEL_HEIGHT         # +3.00
VERANDA_HEADROOM = 2.15      # AMENDED (art bible: 2.00), deck to beam soffit
Z_BEAM_SOFFIT = Z_DECK + VERANDA_HEADROOM     # +2.90: top of veranda posts
BEAM_W, BEAM_D = 0.100, 0.125
Z_BEAM_TOP = Z_BEAM_SOFFIT + BEAM_D           # +3.025

# =============================================================================================
# 3. GROUND
# =============================================================================================
# The yard is level (Z 0.00) on a pad round the building, then falls 1:40 for 6 m and stays at
# -0.15 beyond. EVERYTHING that touches the ground takes its level from ground_z(): the terrain
# mesh (environment), stumps, stair foot stones, tower legs, drums, plants, camera heights.
PAD_X0, PAD_Y0, PAD_X1, PAD_Y1 = -5.60, -5.60, 3.60, 2.80
YARD_FALL = 1.0 / 40.0
YARD_FALL_RUN = 6.0
Z_YARD_FAR = -YARD_FALL * YARD_FALL_RUN       # -0.15


def ground_z(x: float, y: float) -> float:
    """Ground level at plan position (x, y): 0 on the pad, falling 1:40 for 6 m, then -0.15.

    The environment builder may add relief of +-10 mm inside 12 m of the origin (broom arcs,
    trenches, fillets against objects) and +-0.5 m beyond 30 m, nothing more.
    """
    dx = max(PAD_X0 - x, 0.0, x - PAD_X1)
    dy = max(PAD_Y0 - y, 0.0, y - PAD_Y1)
    return -YARD_FALL * min(math.hypot(dx, dy), YARD_FALL_RUN)


GROUND_DETAIL_RADIUS = 30.0     # m: dense yard mesh, real pebbles and litter
GROUND_MID_RADIUS = 250.0       # m: scattered grass and trees
GROUND_FAR_RADIUS = 1500.0      # m: savanna floor out past the hill ridge, flat to +-0.5 m

# =============================================================================================
# 4. HOUSE PLAN, PLINTH, FLOOR
# =============================================================================================
HOUSE_HALF_X = 3.0           # wall centrelines at X = +-3
HOUSE_HALF_Y = 2.0           # wall centrelines at Y = +-2
RENDER_T = 0.02
BRICK_T = 0.30
WALL_T = BRICK_T + 2 * RENDER_T               # 0.34
FACE_OUT_X = HOUSE_HALF_X + WALL_T / 2        # 3.17: outer render face of the gable walls
FACE_OUT_Y = HOUSE_HALF_Y + WALL_T / 2        # 2.17: outer render face of the long walls
FACE_IN_X = HOUSE_HALF_X - WALL_T / 2         # 2.83: inner render face (room is 5.66 clear)
FACE_IN_Y = HOUSE_HALF_Y - WALL_T / 2         # 1.83: inner render face (room is 3.66 clear)
BRICK_SIZE = (0.30, 0.14, 0.10)               # length, width, height of one mud brick

PLINTH_T = 0.40
PLINTH_OUT_X = HOUSE_HALF_X + PLINTH_T / 2    # 3.20
PLINTH_OUT_Y = HOUSE_HALF_Y + PLINTH_T / 2    # 2.20
PLINTH_IN_X = HOUSE_HALF_X - PLINTH_T / 2     # 2.80
PLINTH_IN_Y = HOUSE_HALF_Y - PLINTH_T / 2     # 1.80


def plinth() -> dict:
    """Stone plinth, its fill and the floor. Owner: walls.

    A ring of rubble fieldstone 0.40 thick centred on the wall centrelines, Z -0.20..+0.80,
    filled with rammed earth. It projects 30 mm beyond the render face all round. The floor is
    the top of the fill, an earth floor at +0.80 from render face to render face. On the front
    and east sides only the top 50 mm of the plinth shows above the deck; the deck boards stop
    20 mm short of it (the deck is a separate structure, owner timber).
    """
    return {
        "owner": WALLS,
        "outer": (-PLINTH_OUT_X, -PLINTH_OUT_Y, PLINTH_OUT_X, PLINTH_OUT_Y),
        "inner": (-PLINTH_IN_X, -PLINTH_IN_Y, PLINTH_IN_X, PLINTH_IN_Y),
        "z_base": Z_FOOTING, "z_top": Z_FLOOR,
        "floor_rect": (-FACE_IN_X, -FACE_IN_Y, FACE_IN_X, FACE_IN_Y), "floor_z": Z_FLOOR,
        "stone_size": (0.20, 0.45),
    }


# =============================================================================================
# 5. ROOF SURFACES (the master geometry for roof, timber and props)
# =============================================================================================
CORRUGATION_PITCH = 0.076
CORRUGATION_DEPTH = 0.018
SHEET_THICKNESS = 0.002          # modelled edge thickness (real 0.5 mm; never more than 3 mm)
SHEET_WIDTH = 0.836              # overall, 11 crests

MAIN_PITCH = 30.0                # degrees
MAIN_Z_AT_CENTRELINE = Z_PLATE_TOP + 0.232    # +3.932: sheet plane above the wall centreline
MAIN_VERGE_X = 3.50              # sheet edges at X = +-3.50 (0.33 past the gable face)
MAIN_EAVE_FRONT_Y = -2.30        # 0.13 past the front wall face
MAIN_EAVE_BACK_Y = 2.50          # 0.33 past the back wall face

LEANTO_PITCH = 13.0              # AMENDED (art bible: 10)
LEANTO_Z_AT_WALL = 3.58          # sheet plane where it meets the wall face
LEANTO_RUN_TO_POSTS = 1.83       # plan distance wall face -> post line
LEANTO_EAVE_PAST_POSTS = 0.35
LEANTO_RUN = LEANTO_RUN_TO_POSTS + LEANTO_EAVE_PAST_POSTS      # 2.18 wall face -> eave edge
FRONT_LEANTO_EAVE_Y = -(FACE_OUT_Y + LEANTO_RUN)               # -4.35
EAST_LEANTO_EAVE_X = -(FACE_OUT_X + LEANTO_RUN)                # -5.35
FRONT_LEANTO_VERGE_X = 3.35      # west verge of the front lean-to
EAST_LEANTO_VERGE_Y = 2.35       # south verge of the east lean-to


def main_roof_z(y: float) -> float:
    """Sheet plane of the main gable roof at plan Y (valid for -2.30 <= y <= 2.50, any |x| <= 3.5)."""
    return MAIN_Z_AT_CENTRELINE + (HOUSE_HALF_Y - abs(y)) * _tan(MAIN_PITCH)


def leanto_z(t: float) -> float:
    """Sheet plane of either lean-to at plan distance t from the wall face (0 <= t <= 2.18)."""
    return LEANTO_Z_AT_WALL - t * _tan(LEANTO_PITCH)


def front_leanto_z(y: float) -> float:
    """Sheet plane of the front lean-to at plan Y (-4.35 <= y <= -2.17)."""
    return leanto_z(-y - FACE_OUT_Y)


def east_leanto_z(x: float) -> float:
    """Sheet plane of the east lean-to at plan X (-5.35 <= x <= -3.17)."""
    return leanto_z(-x - FACE_OUT_X)


Z_RIDGE_APEX = main_roof_z(0.0)                  # +5.087 sheet plane at the ridge line
RIDGE_CAP_RISE = 0.06
Z_RIDGE_CAP_TOP = Z_RIDGE_APEX + RIDGE_CAP_RISE  # +5.147: highest point of the building
Z_MAIN_EAVE_FRONT = main_roof_z(MAIN_EAVE_FRONT_Y)   # +3.759
Z_MAIN_EAVE_BACK = main_roof_z(MAIN_EAVE_BACK_Y)     # +3.643
Z_LEANTO_AT_POSTS = leanto_z(LEANTO_RUN_TO_POSTS)    # +3.158
Z_LEANTO_EAVE = leanto_z(LEANTO_RUN)                 # +3.077
HIP_TOP: Vec3 = _v(-FACE_OUT_X, -FACE_OUT_Y, LEANTO_Z_AT_WALL)          # (-3.17, -2.17, 3.58)
HIP_FOOT: Vec3 = _v(EAST_LEANTO_EAVE_X, FRONT_LEANTO_EAVE_Y, Z_LEANTO_EAVE)  # (-5.35, -4.35, 3.077)


def which_roof(x: float, y: float) -> Optional[str]:
    """Name of the roof plane that is uppermost at plan (x, y), or None outside every roof."""
    if abs(x) <= MAIN_VERGE_X and MAIN_EAVE_FRONT_Y <= y <= MAIN_EAVE_BACK_Y:
        return "main_front" if y < 0 else "main_back"
    if FRONT_LEANTO_EAVE_Y <= y <= -FACE_OUT_Y and y - 1.0 <= x <= FRONT_LEANTO_VERGE_X:
        return "front_leanto"
    if EAST_LEANTO_EAVE_X <= x <= -FACE_OUT_X and x + 1.0 <= y <= EAST_LEANTO_VERGE_Y:
        return "east_leanto"
    return None


def roof_z(x: float, y: float) -> Optional[float]:
    """Sheet-plane height of the uppermost roof at plan (x, y), or None outside every roof.

    The crest tops of the sheets are CORRUGATION_DEPTH + SHEET_THICKNESS above this.
    """
    name = which_roof(x, y)
    if name is None:
        return None
    if name.startswith("main"):
        return main_roof_z(y)
    return front_leanto_z(y) if name == "front_leanto" else east_leanto_z(x)


@dataclass(frozen=True)
class RoofPlane:
    """One roof plane, as the polygon of its sheet plane. Owner of the sheets: roof.

    corners      sheet plane (underside of the sheets), counter-clockwise seen from above; the
                 first edge is the top edge
    fall         unit plan vector pointing down the slope; the corrugations run this way
    normal       unit normal of the plane, pointing up and out
    slope_length top edge to eave edge, measured on the slope
    rows         for each row of sheets (s0, s1): distance down the slope from the top edge
    side_laps    side lap between neighbouring sheets, in corrugations, in laying order
    laid_from    (coordinate, direction): the first sheet's outer edge and which way columns go
                 along the eave axis; with columns_reversed the LAST laid sheet is column 1
    overhangs    name -> metres, for the record (already contained in the corners)
    """
    name: str
    corners: Tuple[Vec3, ...]
    pitch_deg: float
    fall: Vec2
    normal: Vec3
    slope_length: float
    eave_axis: str
    rows: Tuple[Tuple[float, float], ...]
    side_laps: Tuple[int, ...]
    laid_from: Tuple[float, int]
    columns_reversed: bool
    top_edge: str
    overhangs: Tuple[Tuple[str, float], ...]
    owner: str = ROOF


RIDGE_GAP = 0.010                # sheets start this far down the slope from the ridge line
MAIN_FRONT_SLOPE = abs(MAIN_EAVE_FRONT_Y) / _cos(MAIN_PITCH)        # 2.656
MAIN_BACK_SLOPE = MAIN_EAVE_BACK_Y / _cos(MAIN_PITCH)               # 2.887
LEANTO_SLOPE = LEANTO_RUN / _cos(LEANTO_PITCH)                      # 2.237
MAIN_UPPER_SHEET = 1.80
MAIN_FRONT_LOWER_SHEET = 1.00
MAIN_BACK_LOWER_SHEET = 1.25


def _normal(fall: Vec2, pitch: float) -> Vec3:
    return _v(fall[0] * _sin(pitch), fall[1] * _sin(pitch), _cos(pitch))


def roof_planes() -> Dict[str, RoofPlane]:
    """The four roof planes. Owner of the sheets: roof.

    main_front / main_back meet on the ridge line Y = 0, Z_RIDGE_APEX. The front lean-to's top
    edge lies on the front wall face (Y = -2.17) at +3.58, tucked 0.13 m in plan and 0.21 m in
    height under the main front eave (the broken-back step); the sheet ends butt the outer face
    of the wall plate there. The east lean-to's top edge butts the east gable at X = -3.17 and
    is covered by the flashing. The two lean-tos meet on the hip HIP_TOP -> HIP_FOOT, which
    runs at 45 degrees in plan (x - y = -1).

    Main-roof columns are numbered 1..10 from the east verge. Front lean-to columns are 1..12
    from the hip (east) to the west verge; they are laid starting at the west verge, so the
    east-most sheet is the one trimmed. East lean-to columns are 1..9 from the south verge to
    the hip. Sheets that cross the hip are cut along it; clip every sheet to `corners`.
    """
    z_e, z_w = Z_LEANTO_EAVE, LEANTO_Z_AT_WALL
    vx, vy = FRONT_LEANTO_VERGE_X, EAST_LEANTO_VERGE_Y
    front_rows = ((RIDGE_GAP, RIDGE_GAP + MAIN_UPPER_SHEET),
                  (MAIN_FRONT_SLOPE - MAIN_FRONT_LOWER_SHEET, MAIN_FRONT_SLOPE))
    back_rows = ((RIDGE_GAP, RIDGE_GAP + MAIN_UPPER_SHEET),
                 (MAIN_BACK_SLOPE - MAIN_BACK_LOWER_SHEET, MAIN_BACK_SLOPE))
    main_w = 10 * SHEET_WIDTH - 18 * CORRUGATION_PITCH
    return {
        "main_front": RoofPlane(
            "main_front",
            (_v(MAIN_VERGE_X, 0, Z_RIDGE_APEX), _v(-MAIN_VERGE_X, 0, Z_RIDGE_APEX),
             _v(-MAIN_VERGE_X, MAIN_EAVE_FRONT_Y, Z_MAIN_EAVE_FRONT),
             _v(MAIN_VERGE_X, MAIN_EAVE_FRONT_Y, Z_MAIN_EAVE_FRONT)),
            MAIN_PITCH, (0.0, -1.0), _normal((0, -1), MAIN_PITCH), MAIN_FRONT_SLOPE, "x",
            (_v(*front_rows[0]), _v(*front_rows[1])),
            (2, 2, 1, 3, 2, 2, 3, 1, 2), (-main_w / 2, +1), False, "ridge",
            (("eave past wall face", 0.13), ("verge past gable face", 0.33))),
        "main_back": RoofPlane(
            "main_back",
            (_v(-MAIN_VERGE_X, 0, Z_RIDGE_APEX), _v(MAIN_VERGE_X, 0, Z_RIDGE_APEX),
             _v(MAIN_VERGE_X, MAIN_EAVE_BACK_Y, Z_MAIN_EAVE_BACK),
             _v(-MAIN_VERGE_X, MAIN_EAVE_BACK_Y, Z_MAIN_EAVE_BACK)),
            MAIN_PITCH, (0.0, 1.0), _normal((0, 1), MAIN_PITCH), MAIN_BACK_SLOPE, "x",
            (_v(*back_rows[0]), _v(*back_rows[1])),
            (2, 1, 3, 2, 2, 2, 3, 1, 2), (-main_w / 2, +1), False, "ridge",
            (("eave past wall face", 0.33), ("verge past gable face", 0.33))),
        "front_leanto": RoofPlane(
            "front_leanto",
            (_v(vx, -FACE_OUT_Y, z_w), HIP_TOP, HIP_FOOT, _v(vx, FRONT_LEANTO_EAVE_Y, z_e)),
            LEANTO_PITCH, (0.0, -1.0), _normal((0, -1), LEANTO_PITCH), LEANTO_SLOPE, "x",
            ((0.0, round(LEANTO_SLOPE, 4)),),
            (1, 2, 1, 2, 2, 1, 2, 1, 2, 1, 2), (vx, -1), True, "front wall face, under the main eave",
            (("eave past post line", 0.35), ("eave past deck edge", 0.25),
             ("west verge past post P5", 0.35))),
        "east_leanto": RoofPlane(
            "east_leanto",
            (HIP_TOP, _v(-FACE_OUT_X, vy, z_w), _v(EAST_LEANTO_EAVE_X, vy, z_e), HIP_FOOT),
            LEANTO_PITCH, (-1.0, 0.0), _normal((-1, 0), LEANTO_PITCH), LEANTO_SLOPE, "y",
            ((0.0, round(LEANTO_SLOPE, 4)),),
            (1, 2, 1, 1, 2, 1, 1, 1), (vy, -1), False, "east gable face, under the flashing",
            (("eave past post line", 0.35), ("eave past deck edge", 0.25),
             ("south verge past post P8", 0.35))),
    }


# Sheet states (ART_DIRECTION.md 3.9): share of all sheets, for the record.
SHEET_STATE_SHARE = {"G1": 0.20, "G2": 0.35, "R1": 0.25, "R2": 0.12, "PX": 0.08}
# State per column, in column order (see roof_planes), one tuple per row from the top.
SHEET_STATES: Dict[str, Tuple[Tuple[str, ...], ...]] = {
    "main_front": (("G1", "G2", "R1", "R1", "PX", "G2", "R2", "G1", "R1", "G2"),
                   ("G2", "G1", "R1", "R2", "R1", "PX", "G2", "R1", "G1", "G1")),
    "main_back": (("G2", "R1", "R2", "R1", "R1", "R2", "PX", "R1", "G2", "G2"),
                  ("R1", "G2", "R1", "R2", "R2", "R1", "R2", "R1", "R1", "G2")),
    "front_leanto": (("G2", "G1", "G1", "R1", "R2", "R1", "G2", "PX", "R1", "G2", "G1", "G1"),),
    "east_leanto": (("G1", "G2", "G2", "R1", "G2", "R2", "G1", "G2", "R1"),),
}
# Columns that are one full-length sheet instead of an upper and a lower one (main roof), that
# carry a third patch piece over the lap, or that are made of two shorter pieces (lean-to).
SHEET_SPECIALS = {
    "main_front": {"single_sheet_columns": (1, 3, 10), "tar_patch": {"column": 4, "row": 2, "size": (0.30, 0.40)}},
    "main_back": {"patch_piece_columns": (4, 7), "patch_piece_rows": (1.05, 1.65)},
    "east_leanto": {"two_piece_columns": (2, 5), "two_piece_split": 1.20,
                    "tin_patch": {"at": (-4.20, 0.60), "size": (0.25, 0.30)}},
    "front_leanto": {},
}


@dataclass(frozen=True)
class SheetColumn:
    """One column of sheets on a roof plane. Owner: roof.

    lo, hi  overall extent of the sheet along the eave axis (world X or Y), before clipping to
            the plane polygon; neighbours overlap by the side lap
    rows    (s0, s1, state) for each sheet in the column, distances down the slope
    """
    plane: str
    index: int
    lo: float
    hi: float
    rows: Tuple[Tuple[float, float, str], ...]


def sheet_columns(plane_name: str) -> List[SheetColumn]:
    """Every sheet column of a roof plane, in column order (see roof_planes). Owner: roof."""
    return columns_for(roof_planes()[plane_name], SHEET_STATES[plane_name], SHEET_SPECIALS[plane_name])


def columns_for(plane: RoofPlane, states: Tuple[Tuple[str, ...], ...], special: dict) -> List[SheetColumn]:
    """The sheet columns of any roof plane (this house's or another building's).

    states   one tuple per row of ``plane.rows``, one state per column (ART_DIRECTION.md 3.9)
    special  ``single_sheet_columns`` / ``two_piece_columns`` + ``two_piece_split``, as SHEET_SPECIALS
    """
    plane_name = plane.name
    n = len(plane.side_laps) + 1
    pos, direction = plane.laid_from
    extents = []
    for i in range(n):
        a, b = pos, pos + direction * SHEET_WIDTH
        extents.append((min(a, b), max(a, b)))
        if i < n - 1:
            pos += direction * (SHEET_WIDTH - plane.side_laps[i] * CORRUGATION_PITCH)
    if plane.columns_reversed:
        extents.reverse()
    out = []
    for i, (lo, hi) in enumerate(extents):
        col = i + 1
        rows = [(r[0], r[1], states[k][i]) for k, r in enumerate(plane.rows)]
        if col in special.get("single_sheet_columns", ()):
            rows = [(plane.rows[0][0], plane.rows[-1][1], states[0][i])]
        if col in special.get("two_piece_columns", ()):
            split = special["two_piece_split"]
            rows = [(0.0, split + 0.15, states[0][i]), (split, plane.rows[0][1], states[0][i])]
        out.append(SheetColumn(plane_name, col, round(lo, 4), round(hi, 4),
                               tuple((round(a, 4), round(b, 4), s) for a, b, s in rows)))
    return out


def ridge_and_hip() -> dict:
    """Ridge cap, hip cap and the east-gable flashing as lines on the sheet planes. Owner: roof.

    ridge   galvanised roll-top cap, 0.40 girth, in 1.8 m lengths lapped 0.15, top at
            Z_RIDGE_CAP_TOP, from verge to verge; the fourth length from the east is the flat
            strip beaten from a drum
    hip     0.30 strip of flat sheet creased over the hip line
    flashing  flat-iron strip against the east gable over the top edge of the east lean-to:
            upstand to +3.80 on the daub band, apron 0.10 onto the sheets
    """
    return {
        "owner": ROOF,
        "ridge_line": (_v(-MAIN_VERGE_X, 0, Z_RIDGE_APEX), _v(MAIN_VERGE_X, 0, Z_RIDGE_APEX)),
        "ridge_cap_top_z": round(Z_RIDGE_CAP_TOP, 4), "ridge_cap_girth": 0.40,
        "ridge_cap_length": 1.80, "ridge_cap_lap": 0.15, "ridge_cap_drum_strip_index": 4,
        "hip_line": (HIP_TOP, HIP_FOOT), "hip_cap_girth": 0.30,
        "flashing_line": (_v(-FACE_OUT_X, -FACE_OUT_Y, LEANTO_Z_AT_WALL),
                          _v(-FACE_OUT_X, EAST_LEANTO_VERGE_Y, LEANTO_Z_AT_WALL)),
        "flashing_upstand_top_z": 3.80, "flashing_apron": 0.10,
    }


# =============================================================================================
# 6. TIMBER MEMBERS: common record
# =============================================================================================
@dataclass(frozen=True)
class Member:
    """A straight timber, given by the axis through the centre of its section.

    a, b       ends of the centroid axis; for sloping members these are the plan positions of
               plumb end cuts
    width      section size measured horizontally, across the member
    depth      section size measured along depth_dir
    depth_dir  unit vector of the depth direction: (0, 0, 1) for level members standing on
               edge, the roof normal for rafters and purlins, (0, 1, 0) for vertical members
               (then width is along X and depth along Y)
    round      True for poles: width == depth == diameter
    """
    name: str
    kind: str
    a: Vec3
    b: Vec3
    width: float
    depth: float
    depth_dir: Vec3 = (0.0, 0.0, 1.0)
    round: bool = False
    owner: str = TIMBER
    note: str = ""

    @property
    def length(self) -> float:
        return math.dist(self.a, self.b)


@dataclass(frozen=True)
class Post:
    """A vertical post. sx, sy are the section sizes along X and Y (the diameter if round).

    z_foot is the true foot of the timber, z_top its top. grid is the grid node it belongs to.
    """
    name: str
    x: float
    y: float
    sx: float
    sy: float
    z_foot: float
    z_top: float
    grid: Vec2
    round: bool = False
    owner: str = TIMBER
    note: str = ""

    def span_x(self) -> Vec2:
        return (round(self.x - self.sx / 2, 4), round(self.x + self.sx / 2, 4))

    def span_y(self) -> Vec2:
        return (round(self.y - self.sy / 2, 4), round(self.y + self.sy / 2, 4))


# Sections (width x depth, metres)
SEC_WALL_POST = (0.150, 0.150)
SEC_PLATE = (0.150, 0.150)
SEC_TIE = (0.150, 0.150)
SEC_MAIN_RAFTER = (0.050, 0.125)
SEC_RIDGE_BOARD = (0.038, 0.175)
SEC_MAIN_PURLIN = (0.075, 0.050)      # laid flat: 75 along the slope, 50 thick
SEC_BARGE_BOARD = (0.025, 0.150)
SEC_LEDGER = (0.050, 0.125)
SEC_LEANTO_RAFTER = (0.050, 0.100)
SEC_LEANTO_PURLIN = (0.050, 0.050)
SEC_HIP_RAFTER = (0.050, 0.125)
SEC_KNEE_BRACE = (0.050, 0.075)
SEC_VERANDA_POST = (0.125, 0.125)
SEC_CORNER_POST = (0.150, 0.150)
ROUND_POST_DIA = 0.115
SEC_NEWEL = (0.075, 0.075)
SEC_BEARER = (0.075, 0.175)
SEC_JOIST = (0.050, 0.125)
SEC_DECK_BOARD = (0.140, 0.032)
SEC_TOP_RAIL = (0.100, 0.050)         # laid flat
SEC_BOTTOM_RAIL = (0.050, 0.075)      # on edge
SEC_BALUSTER = (0.038, 0.038)
SEC_STRINGER = (0.050, 0.250)
SEC_TREAD_BOARD = (0.145, 0.045)
SEC_GABLE_STUD = (0.050, 0.075)
SEC_GABLE_BOARD = (0.150, 0.020)
LOFT_POLE_DIA = 0.080

# =============================================================================================
# 7. WALL POSTS, PLATES, TIES (owner: timber)
# =============================================================================================
WALL_POST_CENTRE_X = FACE_OUT_X - SEC_WALL_POST[0] / 2      # 3.095
WALL_POST_CENTRE_Y = FACE_OUT_Y - SEC_WALL_POST[1] / 2      # 2.095


def wall_posts() -> List[Post]:
    """The ten exposed wall posts WP. Owner: timber.

    150 x 150, standing on the plinth (+0.80) and carrying the plate (+3.55). Each belongs to a
    grid node but is pushed outward so its outer face is flush with the outer render face: the
    four corner posts fill the outer corners, the mid posts on the long walls are centred on
    X = +-1, the mid posts on the gables on Y = 0. The brick wall runs behind them as a skin
    0.17 thick (owner walls); the render stops against their sides.
    """
    s = SEC_WALL_POST[0]
    cx, cy = WALL_POST_CENTRE_X, WALL_POST_CENTRE_Y
    out = []
    for gx, gy, x, y in (
            (-3, -2, -cx, -cy), (-1, -2, -1.0, -cy), (1, -2, 1.0, -cy), (3, -2, cx, -cy),
            (-3, 2, -cx, cy), (-1, 2, -1.0, cy), (1, 2, 1.0, cy), (3, 2, cx, cy),
            (-3, 0, -cx, 0.0), (3, 0, cx, 0.0)):
        out.append(Post(f"WP({gx},{gy})", x, y, s, s, Z_FLOOR, Z_BRICK_TOP, (gx, gy)))
    return out


def plates_and_ties() -> List[Member]:
    """Wall plates, the two inner tie beams and the loft poles. Owner: timber.

    Plates 150 x 150 on the wall posts all round, outer faces flush with the posts (so flush
    with the render face), Z +3.55..+3.70. The long plates run the full length; the gable
    plates sit between them and double as the end ties. Inner ties at X = -1 and X = +1 run
    from face to face, half-lapped over the long plates, tops flush with them. Loft poles
    (80 mm) lie on the east gable plate and the tie at X = -1 and floor the loft over bay A.
    """
    zc = Z_BRICK_TOP + PLATE_SIZE / 2
    cx, cy = WALL_POST_CENTRE_X, WALL_POST_CENTRE_Y
    w, d = SEC_PLATE
    inner = FACE_OUT_Y - w
    out = [
        Member("plate_front", "plate", _v(-FACE_OUT_X, -cy, zc), _v(FACE_OUT_X, -cy, zc), w, d),
        Member("plate_back", "plate", _v(-FACE_OUT_X, cy, zc), _v(FACE_OUT_X, cy, zc), w, d),
        Member("plate_east", "plate", _v(-cx, -inner, zc), _v(-cx, inner, zc), w, d,
               note="gable plate = end tie"),
        Member("plate_west", "plate", _v(cx, -inner, zc), _v(cx, inner, zc), w, d,
               note="gable plate = end tie"),
        Member("tie_X-1", "tie", _v(-1.0, -FACE_OUT_Y, zc), _v(-1.0, FACE_OUT_Y, zc), *SEC_TIE),
        Member("tie_X+1", "tie", _v(1.0, -FACE_OUT_Y, zc), _v(1.0, FACE_OUT_Y, zc), *SEC_TIE),
    ]
    zp = Z_PLATE_TOP + LOFT_POLE_DIA / 2
    n = 25
    for i in range(n):
        y = -1.80 + i * 0.15
        out.append(Member(f"loft_pole_{i + 1:02d}", "loft_pole", _v(-FACE_OUT_X + 0.02, y, zp),
                          _v(-0.90, y, zp), LOFT_POLE_DIA, LOFT_POLE_DIA, round=True))
    return out


# =============================================================================================
# 8. WALLS, OPENINGS, LINTELS
# =============================================================================================
FRAME_SETBACK = 0.06       # outer face of every door/window frame behind the outer render face
FRAME_FACE = 0.05          # frame width seen from outside
FRAME_DEPTH = 0.10         # frame size through the wall
SILL_BOARD_T = 0.04
SILL_BOARD_PROJECTION = 0.06
GLAZING_BAR = 0.022
LINTEL_BEARING = 0.20      # lintel runs this far past each jamb
LINTEL_DEPTH = 0.20        # two 100 x 150 timbers side by side, outer face flush with the posts
MIN_MASONRY = 0.20         # least width of brickwork between a jamb and a post


@dataclass(frozen=True)
class Opening:
    """A structural opening in the brickwork.

    u0, u1     extent along the wall in world coordinates (X for front/back, Y for east/west)
    sill_z, head_z   absolute levels of the structural opening
    leaves     number of hinged leaves (door 1, casements 1 or 2)
    panes      (columns, rows) of glass panes over the whole opening
    hinge_u    world coordinate along the wall of the jamb each leaf is hung on
    swing      "in" (into the room) or "out"; open_deg is the angle each leaf stands open
    The frame, leaves, glass, bars, shutter, curtain and cloth belong to openings; the lintel,
    the render returns and the brick infill of a bricked-up opening belong to walls.
    """
    id: str
    wall: str
    kind: str                      # door | window | bricked
    u0: float
    u1: float
    sill_z: float
    head_z: float
    leaves: int = 0
    panes: Tuple[int, int] = (0, 0)
    glazed: bool = False
    hinge_u: Tuple[float, ...] = ()
    swing: str = ""
    open_deg: Tuple[float, ...] = ()
    shutter: str = ""
    bars: int = 0
    bricked_up: bool = False
    curtain: str = ""
    note: str = ""

    @property
    def width(self) -> float:
        return round(self.u1 - self.u0, 4)

    @property
    def height(self) -> float:
        return round(self.head_z - self.sill_z, 4)

    @property
    def lintel(self) -> dict:
        """The lintel over this opening. Owner: walls.

        Two timbers 100 x 150 side by side, Z +2.85..+3.00, running LINTEL_BEARING past each
        jamb, occupying the outer 0.20 of the wall with the exposed face flush with the wall
        posts (= the outer render face). Behind them a 140 x 50 plank at the head carries the
        inner 0.14 of brickwork and the inner render; a bricked-up opening has none (None): its
        brickwork carries that and the inner render runs across.
        """
        return {"owner": WALLS, "u0": round(self.u0 - LINTEL_BEARING, 4),
                "u1": round(self.u1 + LINTEL_BEARING, 4), "z0": self.head_z,
                "z1": round(self.head_z + LINTEL_HEIGHT, 4), "depth_from_outer_face": LINTEL_DEPTH,
                "timbers": ((0.100, 0.150), (0.100, 0.150)),
                "inner_plank": None if self.bricked_up else (0.140, 0.050)}


@dataclass(frozen=True)
class WallRun:
    """One of the four mud-brick walls. Owner: walls.

    axis        "x": the wall runs along X (front, back); "y": along Y (east, west)
    centre      coordinate of the wall centreline on the other axis (a grid line)
    normal      outward unit normal in plan
    face_out    REFERENCE PLANE: coordinate of the outer render face; wall posts, plates,
                lintels and gable boards are flush with it
    face_in     coordinate of the inner render face
    grid_u0/1   centreline-to-centreline extent along the axis (grid lines)
    brick_u0/1  extent of this wall's brickwork along the axis: the long walls run through the
                corners, the gable walls fit between them
    layers      (name, thickness) from the outer face inward
    post_spans  along-wall extents of the exposed wall posts on the outer face
    """
    name: str
    axis: str
    centre: float
    normal: Vec2
    face_out: float
    face_in: float
    grid_u0: float
    grid_u1: float
    brick_u0: float
    brick_u1: float
    z_base: float
    z_top: float
    layers: Tuple[Tuple[str, float], ...]
    post_spans: Tuple[Vec2, ...]
    openings: Tuple[Opening, ...]
    owner: str = WALLS


WALL_LAYERS = (("earth render", RENDER_T), ("mud brick", BRICK_T), ("earth render", RENDER_T))

OPENINGS_BY_ID: Dict[str, Opening] = {o.id: o for o in (
    Opening("D1", "front", "door", -0.55, 0.40, Z_FLOOR, Z_HEAD, leaves=1,
            hinge_u=(0.35,), swing="in", open_deg=(75.0,),
            note="clear 0.85 x 2.00 inside a 50 mm frame; ledged and braced plank leaf hung on "
                 "the west jamb, standing open inward at 75 degrees; hardwood threshold, top +0.80"),
    Opening("W1", "front", "window", -1.90, -1.30, Z_SILL, Z_HEAD, leaves=1, panes=(2, 3),
            glazed=True, hinge_u=(-1.85,), swing="out", open_deg=(0.0,),
            note="narrow window, one leaf, 2 x 3 panes"),
    Opening("W2", "front", "window", 1.55, 2.45, Z_SILL, Z_HEAD, leaves=2, panes=(2, 3),
            glazed=True, hinge_u=(1.60, 2.40), swing="out", open_deg=(0.0, 0.0),
            curtain="faded cotton, 0.10 behind the glass", note="two leaves, 6 panes"),
    Opening("W3", "east", "window", -1.50, -0.70, Z_SILL, Z_HEAD, leaves=2, panes=(2, 3),
            glazed=True, hinge_u=(-1.45, -0.75), swing="out", open_deg=(0.0, 0.0),
            curtain="lace remnant, 0.10 behind the glass", note="two leaves, 6 panes"),
    Opening("W4", "east", "window", 0.70, 1.50, Z_SILL, Z_HEAD, leaves=2, panes=(2, 3),
            glazed=True, hinge_u=(0.75, 1.45), swing="out", open_deg=(40.0, 0.0),
            note="two leaves, 6 panes; the north leaf (hung at Y +0.75) stands open 40 degrees "
                 "outward, dropped on its hinges, resting on the sill board"),
    Opening("W5", "back", "window", -0.30, 0.30, 2.25, Z_HEAD, bars=3,
            shutter="plank shutter on the inside, hung on the east jamb, open 60 degrees",
            note="no glass; three vertical 12 mm steel bars"),
    Opening("W6", "west", "bricked", 0.70, 1.30, 2.05, Z_HEAD, bricked_up=True,
            note="bricked up with newer mud brick, no render outside: the infill face is 20 mm "
                 "behind the render face (X +3.15); the lintel stays; rendered over inside"),
)}


def _post_spans(wall: str) -> Tuple[Vec2, ...]:
    spans = []
    for p in wall_posts():
        gx, gy = p.grid
        if wall == "front" and gy == -2 or wall == "back" and gy == 2:
            spans.append(p.span_x())
        if wall == "east" and gx == -3 or wall == "west" and gx == 3:
            spans.append(p.span_y())
    return tuple(sorted(spans))


def wall_runs() -> Dict[str, WallRun]:
    """The four walls with their openings. Owner: walls.

    Each wall is 0.02 render + 0.30 mud brick + 0.02 render on a grid centreline, from the
    plinth top (+0.80) to the plate soffit (+3.55), 24 courses. The wall head is flat at +3.55
    over the full thickness: the plate (owner timber) covers its outer 0.15, the inner 0.19 is
    an open ledge under the rafters (open eaves, no beam filling). The outer render stops
    against the sides of the wall posts and lintels; the inner render is continuous.
    """
    bx = HOUSE_HALF_X + BRICK_T / 2
    by = HOUSE_HALF_Y - BRICK_T / 2
    o = OPENINGS_BY_ID

    def run(name, axis, centre, normal, face_out, face_in, g, b, ids):
        return WallRun(name, axis, centre, normal, face_out, face_in, -g, g, -b, b, Z_FLOOR,
                       Z_BRICK_TOP, WALL_LAYERS, _post_spans(name), tuple(o[i] for i in ids))
    return {
        "front": run("front", "x", -HOUSE_HALF_Y, (0, -1), -FACE_OUT_Y, -FACE_IN_Y, 3.0, bx,
                     ("W1", "D1", "W2")),
        "back": run("back", "x", HOUSE_HALF_Y, (0, 1), FACE_OUT_Y, FACE_IN_Y, 3.0, bx, ("W5",)),
        "east": run("east", "y", -HOUSE_HALF_X, (-1, 0), -FACE_OUT_X, -FACE_IN_X, 2.0, by,
                    ("W3", "W4")),
        "west": run("west", "y", HOUSE_HALF_X, (1, 0), FACE_OUT_X, FACE_IN_X, 2.0, by, ("W6",)),
    }


def door_details() -> dict:
    """Door D1: frame, leaf, hinge axis, threshold and the door cloth. Owner: openings."""
    d = OPENINGS_BY_ID["D1"]
    y_frame_out = -FACE_OUT_Y + FRAME_SETBACK
    y_frame_in = y_frame_out + FRAME_DEPTH
    return {
        "owner": OPENINGS,
        "clear_u": (round(d.u0 + FRAME_FACE, 4), round(d.u1 - FRAME_FACE, 4)),   # X -0.50..+0.35
        "clear_z": (Z_FLOOR, round(Z_HEAD - FRAME_FACE, 4)),                     # +0.80..+2.80
        "frame_y": (round(y_frame_out, 4), round(y_frame_in, 4)),                # -2.11..-2.01
        "hinge_axis_xy": (0.35, round(y_frame_in, 4)),
        "leaf": {"width": 0.85, "height": 2.00, "boards": (5, 0.170, 0.025), "ledges": 3,
                 "open_deg": 75.0, "swings_toward": "+Y (into the room), free edge moves to +Y"},
        "threshold": {"top_z": Z_FLOOR, "worn_hollow": 0.015,
                      "y": (-PLINTH_OUT_Y, round(y_frame_in, 4))},
        "cloth": {"string": (_v(-0.50, y_frame_out + 0.03, 2.78), _v(0.35, y_frame_out + 0.03, 2.78)),
                  "bottom_z": 1.00, "looped_on_nail_at": _v(0.35, y_frame_out + 0.03, 1.80),
                  "veils": "the west half of the opening"},
    }


GABLE_FRAME_X = FACE_OUT_X - SEC_GABLE_BOARD[1] - 0.025     # 3.125: centre plane of both gable frames
ATTIC_SILL_Z = Z_PLATE_TOP + 0.30                           # +4.00: top of the attic sill rail
MAIN_PURLIN_T = SEC_MAIN_PURLIN[1]
MAIN_RAFTER_DROP = (MAIN_PURLIN_T + SEC_MAIN_RAFTER[1]) / _cos(MAIN_PITCH)   # sheet plane -> rafter soffit


def gables() -> dict:
    """Both gable triangles above the plate. Owners as stated per item.

    Frame (timber): 50 thick, in the plane X = +-3.125 (X 3.10..3.15), made of the end rafter
    couple, a king post 150 wide on Y = 0 from the plate to the rafters, and studs. Boards
    (timber): rough-sawn vertical 20 x 150 with 5..15 mm gaps on the outside of the frame,
    outer face flush with the render face (X = +-3.17), from the plate top (+3.70) up to the
    rafter top line, across Y -2.17..+2.17. Barge boards (timber) are in rafters_main().

    East gable: sill rail 50 x 100 with its top at +4.00; two unglazed attic openings, each a
    trapezoid 0.75 wide whose head follows the rafter 50 mm below its soffit (0.78 high at the
    king post, 0.34 at the outer stud). The north opening has a top-hung plank flap propped
    open on a stick, the south one has lost its flap (timber). Below the sill rail the board
    feet are daubed with 20 mm of earth render, Z +3.70..+4.00, outer face X = -3.19 (walls).
    The flashing (roof) covers the bottom of that band up to +3.80.

    West gable: boarded right across; one 0.30 x 0.30 slatted vent under the apex (timber).
    """
    def head(y):
        return round(main_roof_z(y) - MAIN_RAFTER_DROP - 0.05, 4)

    def attic(y_in, y_out):
        return (_v(-FACE_OUT_X, y_in, ATTIC_SILL_Z), _v(-FACE_OUT_X, y_out, ATTIC_SILL_Z),
                _v(-FACE_OUT_X, y_out, head(y_out)), _v(-FACE_OUT_X, y_in, head(y_in)))
    return {
        "frame_plane_x": GABLE_FRAME_X, "frame_thickness": 0.05,
        "board_outer_face_x": FACE_OUT_X, "board_z0": Z_PLATE_TOP,
        "board_top_below_sheet_plane": round(MAIN_PURLIN_T / _cos(MAIN_PITCH), 4),
        "board_y": (-FACE_OUT_Y, FACE_OUT_Y),
        "king_post": {"owner": TIMBER, "y": (-0.075, 0.075), "z0": Z_PLATE_TOP,
                      "z1": round(main_roof_z(0.075) - MAIN_RAFTER_DROP, 4)},
        "east": {
            "sill_rail": {"owner": TIMBER, "section": (0.050, 0.100), "top_z": ATTIC_SILL_Z,
                          "y": (-1.53, 1.53)},
            "studs_y": (-1.50, -0.875, 0.875, 1.50),
            "attic_openings": {"owner": TIMBER, "north": attic(-0.10, -0.85), "south": attic(0.10, 0.85),
                               "north_flap": "top-hung plank flap propped open 35 degrees on a stick",
                               "south_flap": "missing; one hinge left"},
            "daub_band": {"owner": WALLS, "z": (Z_PLATE_TOP, ATTIC_SILL_Z), "thickness": RENDER_T,
                          "outer_face_x": -(FACE_OUT_X + RENDER_T)},
        },
        "west": {
            "studs_y": (-1.40, -0.70, 0.70, 1.40),
            "vent": {"owner": TIMBER, "y": (-0.15, 0.15), "z": (4.35, 4.65)},
        },
    }


# =============================================================================================
# 9. MAIN ROOF TIMBER (owner: timber)
# =============================================================================================
MAIN_RAFTER_X = (-GABLE_FRAME_X, -2.0, -1.0, 0.0, 1.0, 2.0, GABLE_FRAME_X)
BARGE_RAFTER_X = 3.45
MAIN_PURLIN_S_FRONT = (0.10, 0.90, 1.72, 2.45)     # centre, metres down the slope from the ridge
MAIN_PURLIN_S_BACK = (0.10, 0.90, 1.72, 2.75)
MAIN_RAFTER_END_FRONT_Y = -FACE_OUT_Y               # cut plumb at the wall face
MAIN_RAFTER_END_BACK_Y = 2.45                       # bare tails, no fascia, no gutter


def _main_line(x: float, y: float, below_plane: float) -> Vec3:
    """Point at plan (x, y), `below_plane` metres below the main sheet plane along its normal."""
    return _v(x, y, main_roof_z(y) - below_plane / _cos(MAIN_PITCH))


def rafters_main() -> List[Member]:
    """Ridge board, rafter couples, barge rafters and barge boards of the main roof. Owner: timber.

    Seven couples 50 x 125: five at X = -2..+2 at 1.0 m centres and one in each gable frame at
    X = +-3.125 (the art bible's X = +-3 couples, moved into the gable frame). Their top edge is
    one purlin thickness (50 mm) under the sheet plane. They butt the ridge board and are
    birdsmouthed 25 mm onto the plate (seat cut level with the plate top, see
    main_birdsmouth()). Front: cut plumb at the wall face, Y = -2.17. Back: tails run out bare
    to Y = +2.45. Barge rafters 50 x 125 at X = +-3.45 hang on the purlin ends; barge boards
    25 x 150 cover them, outer face on the verge X = +-3.50, top edge on the sheet plane.
    """
    w, d = SEC_MAIN_RAFTER
    half = SEC_RIDGE_BOARD[0] / 2
    t = MAIN_PURLIN_T
    out = []
    ridge_top = main_roof_z(half) - t / _cos(MAIN_PITCH)
    zc = ridge_top - SEC_RIDGE_BOARD[1] / 2
    out.append(Member("ridge_board", "ridge_board", _v(-3.475, 0, zc), _v(3.475, 0, zc),
                      *SEC_RIDGE_BOARD))
    for side, y_end, sgn in (("front", MAIN_RAFTER_END_FRONT_Y, -1), ("back", MAIN_RAFTER_END_BACK_Y, 1)):
        n = _normal((0, sgn), MAIN_PITCH)
        for x in MAIN_RAFTER_X + (-BARGE_RAFTER_X, BARGE_RAFTER_X):
            barge = abs(x) == BARGE_RAFTER_X
            kind = "barge_rafter" if barge else "rafter"
            out.append(Member(f"{kind}_{side}_X{x:+.3f}", kind, _main_line(x, sgn * half, t + d / 2),
                              _main_line(x, y_end, t + d / 2), w, d, n))
        y_eave = MAIN_EAVE_FRONT_Y if sgn < 0 else MAIN_EAVE_BACK_Y
        bw, bd = SEC_BARGE_BOARD
        for xs in (-1, 1):
            x = xs * (MAIN_VERGE_X - bw / 2)
            out.append(Member(f"barge_board_{side}_{'W' if xs > 0 else 'E'}", "barge_board",
                              _main_line(x, 0.0, bd / 2), _main_line(x, y_eave, bd / 2), bw, bd, n))
    return out


def purlins_main() -> List[Member]:
    """Main-roof purlins. Owner: timber.

    50 x 75 laid flat on the rafters (75 along the slope, 50 thick), tops on the sheet plane,
    from barge rafter to barge rafter (X -3.475..+3.475). Four lines per slope at
    MAIN_PURLIN_S_* metres down the slope from the ridge: the third lies under the end lap of
    the sheets, the fourth is the eave purlin (front: over the wall face; back: on the tails).
    """
    w, d = SEC_MAIN_PURLIN
    out = []
    for side, ss, sgn in (("front", MAIN_PURLIN_S_FRONT, -1), ("back", MAIN_PURLIN_S_BACK, 1)):
        n = _normal((0, sgn), MAIN_PITCH)
        for i, s in enumerate(ss):
            y = sgn * s * _cos(MAIN_PITCH)
            out.append(Member(f"purlin_{side}_{i + 1}", "purlin", _main_line(-3.475, y, d / 2),
                              _main_line(3.475, y, d / 2), w, d, n))
    return out


def main_birdsmouth() -> float:
    """Depth of the rafter seat on the plate, measured vertically at the plate centreline."""
    soffit = main_roof_z(WALL_POST_CENTRE_Y) - MAIN_RAFTER_DROP
    return round(Z_PLATE_TOP - soffit, 4)


# =============================================================================================
# 10. VERANDA: POSTS, BEAMS, LEAN-TO TIMBER (owner: timber)
# =============================================================================================
VERANDA_POST_LINE_Y = -4.0
VERANDA_POST_LINE_X = -5.0
LEANTO_PURLIN_T = SEC_LEANTO_PURLIN[1]
LEANTO_RAFTER_DROP = (LEANTO_PURLIN_T + SEC_LEANTO_RAFTER[1]) / _cos(LEANTO_PITCH)
LEDGER_CENTRE_T = SEC_LEDGER[0] / 2                    # ledger centre, 25 mm off the wall face
Z_LEDGER_TOP = round(leanto_z(LEDGER_CENTRE_T) - LEANTO_RAFTER_DROP, 3)   # +3.420
LEANTO_PURLIN_T_POS = (0.10, 0.75, 1.40, 2.10)        # plan distance of each purlin line from the wall face
LEANTO_RAFTER_END_T = 2.13                             # rafter tails stop 50 mm short of the sheet edge
Z_DECK_JOIST_TOP = Z_DECK - SEC_DECK_BOARD[1]          # +0.718
Z_BEARER_TOP = Z_DECK_JOIST_TOP - SEC_JOIST[1]         # +0.593: joist soffit, foot of veranda posts
Z_STUMP_TOP = Z_BEARER_TOP - SEC_BEARER[1]             # +0.418: bearer soffit, top of stumps and piers
NEWEL_XY = (-1.62, -4.0)
NEWEL_TOP_Z = 1.75


def veranda_posts() -> List[Post]:
    """Veranda posts P1..P8 and the stair newel. Owner: timber.

    Every post is one timber from the top of its bearer (+0.593, directly over a stump or
    pier) up through the deck to the beam soffit (+2.90); the deck boards are notched round
    it, so the visible post starts at the deck (+0.75) and shows 2.15 m. P1 is the 150 x 150
    hero corner post, P7 a round 115 mm pole (a later replacement), the rest 125 x 125. The
    newel (75 x 75, top +1.75) stands on the rim-joist line at the west side of the stair
    opening, foot at +0.593, with the rim joist cut round it.
    """
    s = SEC_VERANDA_POST[0]
    c = SEC_CORNER_POST[0]
    zf, zt = Z_BEARER_TOP, Z_BEAM_SOFFIT
    return [
        Post("P1", -5, -4, c, c, zf, zt, (-5, -4), note="hero corner post; leans 1.2 deg outward to the north-east"),
        Post("P2", -3, -4, s, s, zf, zt, (-3, -4), note="head of the steps; hand-polished 1.0..1.4 above the deck"),
        Post("P3", -1, -4, s, s, zf, zt, (-1, -4)),
        Post("P4", 1, -4, s, s, zf, zt, (1, -4)),
        Post("P5", 3, -4, s, s, zf, zt, (3, -4), note="most sun-bleached"),
        Post("P6", -5, -2, s, s, zf, zt, (-5, -2)),
        Post("P7", -5, 0, ROUND_POST_DIA, ROUND_POST_DIA, zf, zt, (-5, 0), round=True,
             note="round pole, bark remnants, wired to the beam"),
        Post("P8", -5, 2, s, s, zf, zt, (-5, 2)),
        Post("newel", NEWEL_XY[0], NEWEL_XY[1], SEC_NEWEL[0], SEC_NEWEL[1], zf, NEWEL_TOP_Z, (-1, -4),
             note="not on a grid node; 0.62 east of P3"),
    ]


def veranda_beams() -> List[Member]:
    """The two veranda beams and the four knee braces. Owner: timber.

    100 x 125 on the post tops, soffit +2.90, top +3.025. The front beam runs along Y = -4 from
    the outer face of P1 to 0.15 past P5; the east beam along X = -5 from the outer face of P1
    to 0.15 past P8; they are half-lapped over P1. Half-lap splices over P3 (front) and P7
    (east). The east beam is a different, redder timber. Knee braces 50 x 75, 0.45 long at 45
    degrees: two at P1 (one under each beam), one at P2 pointing east, one at P5 pointing east.
    """
    zc = Z_BEAM_SOFFIT + BEAM_D / 2
    px, py = VERANDA_POST_LINE_X, VERANDA_POST_LINE_Y
    out = [
        Member("beam_front", "veranda_beam", _v(px - 0.075, py, zc), _v(3.15, py, zc), BEAM_W, BEAM_D,
               note="splice over P3"),
        Member("beam_east", "veranda_beam", _v(px, py - 0.075, zc), _v(px, 2.15, zc), BEAM_W, BEAM_D,
               note="splice over P7; younger, redder timber"),
    ]
    leg = 0.45 * _cos(45)
    w, d = SEC_KNEE_BRACE
    r2 = math.sqrt(0.5)

    def brace(name, post_xy, half, direction):
        dx, dy = direction
        a = _v(post_xy[0] + dx * half, post_xy[1] + dy * half, Z_BEAM_SOFFIT - leg)
        b = _v(post_xy[0] + dx * (half + leg), post_xy[1] + dy * (half + leg), Z_BEAM_SOFFIT)
        return Member(name, "knee_brace", a, b, w, d, _v(-dx * r2, -dy * r2, r2))
    out += [
        brace("brace_P1_front", (-5, -4), 0.075, (1, 0)),
        brace("brace_P1_east", (-5, -4), 0.075, (0, 1)),
        brace("brace_P2", (-3, -4), 0.0625, (-1, 0)),
        brace("brace_P5", (3, -4), 0.0625, (-1, 0)),
    ]
    return out


def _front_lt(x: float, t: float, below: float) -> Vec3:
    """Front lean-to: point at X, plan distance t from the wall face, `below` under the sheet plane."""
    return _v(x, -(FACE_OUT_Y + t), leanto_z(t) - below / _cos(LEANTO_PITCH))


def _east_lt(y: float, t: float, below: float) -> Vec3:
    """East lean-to: point at Y, plan distance t from the wall face, `below` under the sheet plane."""
    return _v(-(FACE_OUT_X + t), y, leanto_z(t) - below / _cos(LEANTO_PITCH))


def leanto_timber() -> List[Member]:
    """Ledgers, rafters, hip rafter and purlins of both lean-tos. Owner: timber.

    Ledgers 50 x 125 spiked to the outer faces of the wall posts (and to the render between
    them), top +3.420. Rafters 50 x 100 at 1.0 m centres sit on the ledger without a notch,
    are birdsmouthed about 21 mm onto the veranda beam and run on as tails to 50 mm short of
    the sheet edge. Front: X = -3..+3 (seven), plus a jack at X = -4 from the hip. East:
    Y = -2..+2 (five), plus a jack at Y = -3 from the hip. Hip rafter 50 x 125 from the house
    corner post over P1 to the eave corner, its top one purlin thickness under the hip line.
    Purlins 50 x 50 in four lines per lean-to, tops on the sheet plane, from the hip to 20 mm
    short of the verge; the lean-to has no barge and no fascia: bare purlin ends.
    """
    out = []
    lw, ld = SEC_LEDGER
    zl = Z_LEDGER_TOP - ld / 2
    out.append(Member("ledger_front", "ledger", _v(-FACE_OUT_X - lw, -FACE_OUT_Y - lw / 2, zl),
                      _v(FACE_OUT_X, -FACE_OUT_Y - lw / 2, zl), lw, ld))
    out.append(Member("ledger_east", "ledger", _v(-FACE_OUT_X - lw / 2, -FACE_OUT_Y - lw, zl),
                      _v(-FACE_OUT_X - lw / 2, FACE_OUT_Y, zl), lw, ld))
    w, d = SEC_LEANTO_RAFTER
    t_p = LEANTO_PURLIN_T
    nf, ne = _normal((0, -1), LEANTO_PITCH), _normal((-1, 0), LEANTO_PITCH)
    te = LEANTO_RAFTER_END_T
    for x in (-3, -2, -1, 0, 1, 2, 3):
        out.append(Member(f"lt_rafter_front_X{x:+d}", "leanto_rafter", _front_lt(x, 0.0, t_p + d / 2),
                          _front_lt(x, te, t_p + d / 2), w, d, nf))
    out.append(Member("lt_jack_front_X-4", "leanto_rafter", _front_lt(-4, 0.83, t_p + d / 2),
                      _front_lt(-4, te, t_p + d / 2), w, d, nf, note="jack rafter, top end on the hip rafter"))
    for y in (-2, -1, 0, 1, 2):
        out.append(Member(f"lt_rafter_east_Y{y:+d}", "leanto_rafter", _east_lt(y, 0.0, t_p + d / 2),
                          _east_lt(y, te, t_p + d / 2), w, d, ne))
    out.append(Member("lt_jack_east_Y-3", "leanto_rafter", _east_lt(-3, 0.83, t_p + d / 2),
                      _east_lt(-3, te, t_p + d / 2), w, d, ne, note="jack rafter, top end on the hip rafter"))
    # Hip rafter: plan diagonal x - y = -1; its top is one purlin thickness below the hip line.
    hw, hd = SEC_HIP_RAFTER
    hip_pitch = math.degrees(math.atan(_tan(LEANTO_PITCH) / math.sqrt(2)))
    drop = (t_p / _cos(LEANTO_PITCH)) + (hd / 2) / _cos(hip_pitch)
    r2 = math.sqrt(0.5)
    hn = _v(-r2 * _sin(hip_pitch), -r2 * _sin(hip_pitch), _cos(hip_pitch))
    t0, t1 = 0.03, LEANTO_RAFTER_END_T
    out.append(Member("hip_rafter", "hip_rafter",
                      _v(-(FACE_OUT_X + t0), -(FACE_OUT_Y + t0), leanto_z(t0) - drop),
                      _v(-(FACE_OUT_X + t1), -(FACE_OUT_Y + t1), leanto_z(t1) - drop), hw, hd, hn))
    pw, pd = SEC_LEANTO_PURLIN
    for i, t in enumerate(LEANTO_PURLIN_T_POS):
        out.append(Member(f"lt_purlin_front_{i + 1}", "leanto_purlin", _front_lt(-(FACE_OUT_X + t), t, pd / 2),
                          _front_lt(FRONT_LEANTO_VERGE_X - 0.02, t, pd / 2), pw, pd, nf))
        out.append(Member(f"lt_purlin_east_{i + 1}", "leanto_purlin", _east_lt(-(FACE_OUT_Y + t), t, pd / 2),
                          _east_lt(EAST_LEANTO_VERGE_Y - 0.02, t, pd / 2), pw, pd, ne))
    return out


def leanto_birdsmouth() -> float:
    """Depth of the lean-to rafter seat on the veranda beam, vertical, at the beam centreline."""
    soffit = leanto_z(LEANTO_RUN_TO_POSTS) - LEANTO_RAFTER_DROP
    return round(Z_BEAM_TOP - soffit, 4)


# =============================================================================================
# 11. DECK: STUMPS, BEARERS, JOISTS, BOARDS (owner: timber)
# =============================================================================================
DECK_EDGE_FRONT_Y = -4.10        # board ends, 0.10 outside the post line
DECK_EDGE_EAST_X = -5.10
DECK_EDGE_WEST_X = 3.10
DECK_EDGE_SOUTH_Y = 2.10
DECK_PLINTH_GAP = 0.02           # boards stop this far short of the plinth
DECK_BUTT_Y = -2.00              # butt joint between the front boards and the east boards
DECK_INNER_FRONT_Y = -(PLINTH_OUT_Y + DECK_PLINTH_GAP)     # -2.22
DECK_INNER_EAST_X = -(PLINTH_OUT_X + DECK_PLINTH_GAP)      # -3.22
RIM_INSET = 0.03                 # rim joist outer face behind the board ends (boards overhang 30)
DECK_BOARD_GAP = (0.003, 0.012, 0.006)                      # min, max, mean


@dataclass(frozen=True)
class Stump:
    """A deck support. kind "log": hardwood log on end; "pier": dry-stacked flat stones with a
    timber packer. size is the diameter (log) or the plan side (pier). carries names the
    bearers that rest on it. Top at Z_STUMP_TOP; logs are set 0.30 into the soil, pier stones
    0.05. Owner: timber."""
    name: str
    x: float
    y: float
    kind: str
    size: float
    carries: Tuple[str, ...]
    z_top: float = Z_STUMP_TOP
    owner: str = TIMBER

    @property
    def z_base(self) -> float:
        return round(ground_z(self.x, self.y) - (0.30 if self.kind == "log" else 0.05), 4)


def stumps() -> List[Stump]:
    """All fifteen deck supports. Owner: timber.

    One under every veranda post (outer end of a bearer) and one under the inner end of every
    bearer, 0.3..0.5 m clear of the plinth. The art bible lists fourteen; its inner support at
    (-3.5, -2.5) sat under no bearer and is replaced by (-3.0, -2.5) and (-3.5, -2.0).
    """
    return [
        Stump("S_P1", -5, -4, "log", 0.26, ("bearer_X-5",)), Stump("S_P2", -3, -4, "log", 0.23, ("bearer_X-3",)),
        Stump("S_P3", -1, -4, "pier", 0.40, ("bearer_X-1",)), Stump("S_P4", 1, -4, "log", 0.23, ("bearer_X+1",)),
        Stump("S_P5", 3, -4, "pier", 0.40, ("bearer_X+3",)),
        Stump("S_P6", -5, -2, "log", 0.23, ("bearer_Y-2", "bearer_X-5")),
        Stump("S_P7", -5, 0, "log", 0.23, ("bearer_Y+0",)), Stump("S_P8", -5, 2, "pier", 0.40, ("bearer_Y+2",)),
        Stump("S_in_X-3", -3, -2.5, "log", 0.23, ("bearer_X-3",)), Stump("S_in_X-1", -1, -2.5, "log", 0.23, ("bearer_X-1",)),
        Stump("S_in_X+1", 1, -2.5, "log", 0.23, ("bearer_X+1",)), Stump("S_in_X+3", 3, -2.5, "pier", 0.40, ("bearer_X+3",)),
        Stump("S_in_Y-2", -3.5, -2, "log", 0.23, ("bearer_Y-2",)), Stump("S_in_Y+0", -3.5, 0, "log", 0.23, ("bearer_Y+0",)),
        Stump("S_in_Y+2", -3.5, 2, "pier", 0.40, ("bearer_Y+2",)),
    ]


def deck_frame() -> List[Member]:
    """Bearers, joists and rim joists of the deck. Owner: timber.

    Bearers 75 x 175 on the stumps, Z +0.418..+0.593, on every post line and perpendicular to
    the wall they serve: along Y at X = -5, -3, -1, +1, +3 under the front veranda and corner
    cell; along X at Y = -2, 0, +2 under the east veranda. Their outer ends are flush with the
    rim joist face and show under it at every post.
    Joists 50 x 125 on the bearers, Z +0.593..+0.718, parallel to the wall at about 0.5 m
    centres: along X under the front veranda and corner cell, along Y under the east veranda.
    Rim joists (same section) run round the whole free edge with their outer face 30 mm inside
    the board ends; they are cut where a post or the newel stands on their line and are nailed
    to it. The west and south rims lie along the last bearer and are spiked to the joist ends.
    A trimmer joist runs 25 mm off the plinth; a joist on the Y = -2 bearer carries the butt
    line between the two board fields.
    """
    out = []
    bw, bd = SEC_BEARER
    zb = Z_STUMP_TOP + bd / 2
    rim_f = DECK_EDGE_FRONT_Y + RIM_INSET        # -4.07 outer face of the front rim
    rim_e = DECK_EDGE_EAST_X + RIM_INSET         # -5.07
    rim_w = DECK_EDGE_WEST_X - RIM_INSET         # +3.07
    rim_s = DECK_EDGE_SOUTH_Y - RIM_INSET        # +2.07
    out.append(Member("bearer_X-5", "bearer", _v(-5, rim_f, zb), _v(-5, DECK_BUTT_Y - bw / 2, zb), bw, bd,
                      note="butts the Y = -2 bearer under P6"))
    for x in (-3, -1, 1, 3):
        out.append(Member(f"bearer_X{x:+d}", "bearer", _v(x, rim_f, zb), _v(x, DECK_INNER_FRONT_Y, zb), bw, bd))
    for y in (-2, 0, 2):
        out.append(Member(f"bearer_Y{y:+d}", "bearer", _v(rim_e, y, zb), _v(DECK_INNER_EAST_X, y, zb), bw, bd))
    jw, jd = SEC_JOIST
    zj = Z_BEARER_TOP + jd / 2
    # front veranda and corner cell: joists along X
    out.append(Member("rim_front", "rim_joist", _v(rim_e, rim_f + jw / 2, zj), _v(rim_w, rim_f + jw / 2, zj), jw, jd))
    for y in (-3.5, -3.0, -2.5):
        out.append(Member(f"joist_front_Y{y:+.2f}", "joist", _v(rim_e + jw, y, zj), _v(rim_w - jw, y, zj), jw, jd))
    out.append(Member("trimmer_front", "joist", _v(DECK_INNER_EAST_X, DECK_INNER_FRONT_Y - jw / 2, zj),
                      _v(rim_w - jw, DECK_INNER_FRONT_Y - jw / 2, zj), jw, jd, note="25 mm off the plinth"))
    out.append(Member("joist_butt", "joist", _v(rim_e + jw, DECK_BUTT_Y, zj), _v(DECK_INNER_EAST_X, DECK_BUTT_Y, zj), jw, jd,
                      note="lies on the Y = -2 bearer under the butt line; carries the ends of the "
                           "corner-cell boards and the edge of the first east board"))
    out.append(Member("rim_west", "rim_joist", _v(rim_w - jw / 2, rim_f, zj), _v(rim_w - jw / 2, DECK_INNER_FRONT_Y, zj), jw, jd))
    # east veranda: joists along Y
    y0 = DECK_BUTT_Y + jw / 2                    # east joists butt the joist under the butt line
    out.append(Member("rim_east", "rim_joist", _v(rim_e + jw / 2, rim_f, zj), _v(rim_e + jw / 2, rim_s, zj), jw, jd,
                      note="runs the whole east edge, corner cell included"))
    for x in (-4.5, -4.0, -3.5):
        out.append(Member(f"joist_east_X{x:+.2f}", "joist", _v(x, y0, zj), _v(x, rim_s - jw, zj), jw, jd))
    out.append(Member("trimmer_east", "joist", _v(DECK_INNER_EAST_X - jw / 2, y0, zj),
                      _v(DECK_INNER_EAST_X - jw / 2, rim_s - jw, zj), jw, jd, note="25 mm off the plinth"))
    out.append(Member("rim_south", "rim_joist", _v(rim_e + jw, rim_s - jw / 2, zj), _v(DECK_INNER_EAST_X, rim_s - jw / 2, zj), jw, jd))
    return out


@dataclass(frozen=True)
class DeckZone:
    """A field of deck boards. polygon: board-end outline in plan (counter-clockwise);
    board_dir: unit plan vector the boards run along. Boards 32 x 140 (+-10), top at Z_DECK,
    gaps 3..12 mm (mean 6), ends overhanging the rim joist by 30 mm. Owner: timber."""
    name: str
    polygon: Tuple[Vec2, ...]
    board_dir: Vec2
    board_count: int
    owner: str = TIMBER


def deck_zones() -> List[DeckZone]:
    """The two fields of deck boards; together they are the whole walking surface. Owner: timber.

    front: the front veranda and the corner cell, boards along Y (perpendicular to the front
    wall), scribed round the plinth corner and notched round the posts and newel.
    east: the east veranda from the butt line Y = -2.0 to the open south end, boards along X.
    """
    e, w, f, s = DECK_EDGE_EAST_X, DECK_EDGE_WEST_X, DECK_EDGE_FRONT_Y, DECK_EDGE_SOUTH_Y
    ie, i_f, b = DECK_INNER_EAST_X, DECK_INNER_FRONT_Y, DECK_BUTT_Y
    pitch = SEC_DECK_BOARD[0] + DECK_BOARD_GAP[2]
    return [
        DeckZone("front", ((e, f), (w, f), (w, i_f), (ie, i_f), (ie, b), (e, b)), (0.0, 1.0),
                 round((w - e) / pitch)),
        DeckZone("east", ((e, b), (ie, b), (ie, s), (e, s)), (1.0, 0.0), round((s - b) / pitch)),
    ]


def on_deck(x: float, y: float, margin: float = 0.0) -> bool:
    """True if plan point (x, y) is on the deck surface, at least `margin` inside its outline."""
    e, w, f, s = DECK_EDGE_EAST_X + margin, DECK_EDGE_WEST_X - margin, DECK_EDGE_FRONT_Y + margin, DECK_EDGE_SOUTH_Y - margin
    if e <= x <= w and f <= y <= DECK_INNER_FRONT_Y - margin:
        return True
    return e <= x <= DECK_INNER_EAST_X - margin and f <= y <= s


# =============================================================================================
# 12. RAILING AND STAIRS (owner: timber)
# =============================================================================================
BALUSTER_PITCH_TARGET = 0.20
STAIR_X0, STAIR_X1 = -2.90, -1.70
STAIR_RISERS = 5
STAIR_RISE = 0.150
STAIR_GOING = 0.280
STAIR_TREAD_DEPTH = 2 * SEC_TREAD_BOARD[0] + 0.010       # two boards and a 10 mm gap = 0.30
STAIR_FIRST_NOSING_Y = -4.41
STAIR_STRINGER_X = (-2.75, -1.85)
STAIR_FOOT_Y = -5.30


@dataclass(frozen=True)
class RailBay:
    """One railing bay between two supports. Owner: timber.

    a, b        plan points on the rail centreline at the faces of the two supports
    Top rail 50 x 100 laid flat, top at +1.70; bottom rail 50 x 75 on edge, soffit +0.85, top
    +0.925; balusters 38 x 38 between the two rails, n of them at `pitch` centres, the first
    one `pitch` from the face of the `frm` support. missing: 1-based indices that are gone.
    """
    name: str
    frm: str
    to: str
    a: Vec2
    b: Vec2
    balusters: int
    pitch: float
    state: str
    missing: Tuple[int, ...] = ()
    top_z: float = Z_RAIL_TOP
    bottom_rail_soffit_z: float = Z_BOTTOM_RAIL_SOFFIT
    owner: str = TIMBER

    @property
    def span(self) -> float:
        return round(math.dist(self.a, self.b), 4)


def _bay(name, frm, to, a, b, state, n=None, missing=()):
    span = math.dist(a, b)
    if n is None:
        n = max(round(span / BALUSTER_PITCH_TARGET) - 1, 0)
    return RailBay(name, frm, to, _v(*a), _v(*b), n, round(span / (n + 1), 4), state, tuple(missing))


def rail_bays() -> List[RailBay]:
    """Railing bays R1..R8. Owner: timber.

    Front edge, east to west: R1 (P1-P2), the stair opening (P2 to the newel, no rail), R2
    (newel-P3), R3 (P3-P4, in front of the door), R4 (P4-P5). West end: R5 from P5 along
    X = +3 to the front wall. East edge, north to south: R6 (P1-P6), R7 (P6-P7), R8 (P7-P8).
    The south end of the east veranda is open (log-and-stone steps).
    """
    y, x = VERANDA_POST_LINE_Y, VERANDA_POST_LINE_X
    h, hc, hr, hn = SEC_VERANDA_POST[0] / 2, SEC_CORNER_POST[0] / 2, ROUND_POST_DIA / 2, SEC_NEWEL[0] / 2
    nx = NEWEL_XY[0]
    return [
        _bay("R1", "P1", "P2", (-5 + hc, y), (-3 - h, y), "complete"),
        _bay("R2", "newel", "P3", (nx + hn, y), (-1 - h, y), "two balusters"),
        _bay("R3", "P3", "P4", (-1 + h, y), (1 - h, y), "complete; in front of the door"),
        _bay("R4", "P4", "P5", (1 + h, y), (3 - h, y), "one baluster replaced by a peeled branch"),
        _bay("R5", "P5", "front wall", (3, y + h), (3, -FACE_OUT_Y),
             "damaged: four of nine balusters gone, bottom rail snapped at mid-span", n=9, missing=(3, 4, 6, 8)),
        _bay("R6", "P1", "P6", (x, -4 + hc), (x, -2 - h), "complete"),
        _bay("R7", "P6", "P7", (x, -2 + h), (x, 0 - hr), "top rail lashed to the round pole with wire"),
        _bay("R8", "P7", "P8", (x, 0 + hr), (x, 2 - h), "complete"),
    ]


def deck_edge_runs() -> Dict[str, List[Tuple[str, str, float, float]]]:
    """How posts, railing bays and openings tile each free deck edge. Owner: timber.

    For every edge a list of (kind, name, u0, u1) in order along the edge; kind is post,
    newel, bay or open; u is world X on the front edge and world Y on the others.
    """
    posts = {p.name: p for p in veranda_posts()}
    bays = {b.name: b for b in rail_bays()}

    def px(n):
        return ("newel" if n == "newel" else "post", n) + posts[n].span_x()

    def py(n):
        return ("post", n) + posts[n].span_y()

    def bx(n):
        return ("bay", n, bays[n].a[0], bays[n].b[0])

    def by(n):
        return ("bay", n, bays[n].a[1], bays[n].b[1])
    return {
        "front": [px("P1"), bx("R1"), px("P2"),
                  ("open", "stair opening", posts["P2"].span_x()[1], posts["newel"].span_x()[0]),
                  px("newel"), bx("R2"), px("P3"), bx("R3"), px("P4"), bx("R4"), px("P5")],
        "west_end": [py("P5"), by("R5")],
        "east": [py("P1"), by("R6"), py("P6"), by("R7"), py("P7"), by("R8"), py("P8"),
                 ("open", "south end", posts["P8"].span_y()[1], DECK_EDGE_SOUTH_Y)],
    }


def stairs() -> dict:
    """The front stairs and the back steps. Owner: timber.

    Front: in bay A hard against P2, X -2.90..-1.70. Five risers of 0.150 from the ground
    (Z 0.00 on the pad) to the deck (+0.75), four treads with open risers. Each tread is two
    45 x 145 boards with a 10 mm gap (0.30 deep), 1.20 long; `treads` gives (top Z, nosing Y,
    back Y). The nosings are 0.280 apart; the top tread's back edge sits 10 mm outside the
    deck board ends. Two cut stringers 50 x 250 at X = -2.75 and -1.85: the uncut top edge is
    the pitch line through the nosings, the treads sit in sawtooth notches, the top end is cut
    plumb against the rim joist (Y = -4.07) and the foot is cut level at Z 0.00 on a flat stone
    (0.30 x 0.45, top flush with the ground, centred at Y = -5.20). No handrail.

    Back steps, at the open south end of the east veranda: a log round 0.45 dia standing 0.50
    high at (-4.10, 2.45) and a flat stone 0.50 x 0.40 with its top at +0.25 at (-4.10, 2.95).
    """
    treads = []
    for i in range(1, STAIR_RISERS):
        nose = STAIR_FIRST_NOSING_Y - (i - 1) * STAIR_GOING
        treads.append((round(Z_DECK - i * STAIR_RISE, 4), round(nose, 4), round(nose + STAIR_TREAD_DEPTH, 4)))
    slope = STAIR_RISE / STAIR_GOING
    pitch = math.degrees(math.atan(slope))

    def pitch_z(y):
        return treads[0][0] + (y - treads[0][1]) * slope
    w, d = SEC_STRINGER
    drop = (d / 2) / _cos(pitch)
    y_top = DECK_EDGE_FRONT_Y + RIM_INSET
    n = _v(0, -_sin(pitch), _cos(pitch))
    stringers = [Member(f"stringer_X{x:+.2f}", "stringer", _v(x, y_top, pitch_z(y_top) - drop),
                        _v(x, STAIR_FOOT_Y, pitch_z(STAIR_FOOT_Y) - drop), w, d, n,
                        note="uncut board; notch for the treads, cut the foot level at ground_z")
                 for x in STAIR_STRINGER_X]
    return {
        "owner": TIMBER, "x": (STAIR_X0, STAIR_X1), "risers": STAIR_RISERS, "rise": STAIR_RISE,
        "going": STAIR_GOING, "pitch_deg": round(pitch, 2), "treads": tuple(treads),
        "tread_thickness": SEC_TREAD_BOARD[1], "tread_depth": STAIR_TREAD_DEPTH,
        "stringers": stringers,
        "foot_stones": tuple({"centre": _v(x, -5.20, 0.0), "size": (0.30, 0.45, 0.10)} for x in STAIR_STRINGER_X),
        "back_steps": ({"what": "log round", "centre": (-4.10, 2.45), "dia": 0.45, "top_z": 0.50},
                       {"what": "flat stone", "centre": (-4.10, 2.95), "size": (0.50, 0.40), "top_z": 0.25}),
    }


# =============================================================================================
# 13. TANK TOWER, DISH, SOLAR PANEL (owner: props)
# =============================================================================================
TOWER_CENTRE = (6.0, -2.0)
TOWER_HALF_BASE = 0.90        # legs 1.80 apart at Z 0
TOWER_HALF_TOP = 0.75         # legs 1.50 apart under the bearers
TOWER_PLATFORM_Z = 3.95
TOWER_LEG_DIA = 0.15
TOWER_LEG_TOP_Z = TOWER_PLATFORM_Z - 0.038 - 0.150 - 0.200      # +3.412
TOWER_LEG_EMBED = 0.80
TOWER_GIRT_Z = 1.90
TOWER_LEAN_DEG = 0.6          # whole tower leans this much to the west (+X), about its foot centre
TANK_DIA = 1.30
TANK_HEIGHT = 1.15
TANK_BASE_Z = TOWER_PLATFORM_Z + 0.05
TANK_RIM_Z = TANK_BASE_Z + TANK_HEIGHT        # +5.15
TANK_LID_RISE = 0.12


def tower_half(z: float) -> float:
    """Half the leg spacing of the tank tower at height z (legs taper inward going up)."""
    return TOWER_HALF_BASE - (TOWER_HALF_BASE - TOWER_HALF_TOP) * z / TOWER_LEG_TOP_Z


def tank_tower() -> dict:
    """The tank tower and everything fixed to it. Owner: props.

    Four gum-pole legs (150 dia), set 0.8 m into the ground, tapering inward. Leg names by
    compass: NE (-X, -Y) is nearest the tap, SW (+X, +Y) carries the supply pipe and the
    washing line. Two bearers 75 x 200 along Y on the leg tops, five joists 50 x 150 along X,
    38 mm boards along Y: platform 1.9 x 1.9, top +3.95. Girts 50 x 100 on the outer face of
    the legs on all four sides at +1.90. Two tiers of X-braces 38 x 100 on every face, bolted
    to the outer faces of the legs and to each other where they cross. Tank: rolled steel,
    1.50 dia x 1.30, three swaged ribs, conical lid, on two 50 mm timbers. A pole ladder
    leans on the WEST face (moved from the south face, where it stood in front of the S4a and
    S4b cameras). Build it plumb, then lean the whole tower 0.6 degrees to the west.
    """
    cx, cy = TOWER_CENTRE
    legs = []
    for name, sx, sy in (("NE", -1, -1), ("NW", 1, -1), ("SE", -1, 1), ("SW", 1, 1)):
        hb, ht = tower_half(-TOWER_LEG_EMBED), TOWER_HALF_TOP
        legs.append(Member(f"leg_{name}", "tower_leg", _v(cx + sx * hb, cy + sy * hb, -TOWER_LEG_EMBED),
                           _v(cx + sx * ht, cy + sy * ht, TOWER_LEG_TOP_Z), TOWER_LEG_DIA, TOWER_LEG_DIA,
                           round=True, owner=PROPS))
    zb = TOWER_LEG_TOP_Z + 0.10
    zj = TOWER_LEG_TOP_Z + 0.20 + 0.075
    bearers = [Member(f"tower_bearer_{'E' if s < 0 else 'W'}", "tower_bearer", _v(cx + s * 0.75, cy - 0.95, zb),
                      _v(cx + s * 0.75, cy + 0.95, zb), 0.075, 0.200, owner=PROPS) for s in (-1, 1)]
    joists = [Member(f"tower_joist_{i + 1}", "tower_joist", _v(cx - 0.95, cy - 0.90 + i * 0.45, zj),
                     _v(cx + 0.95, cy - 0.90 + i * 0.45, zj), 0.050, 0.150, owner=PROPS) for i in range(5)]
    girts, braces = [], []
    off = TOWER_LEG_DIA / 2
    for face, axis, sgn in (("north", "x", -1), ("south", "x", 1), ("east", "y", -1), ("west", "y", 1)):
        def pt(u, z, extra, _axis=axis, _sgn=sgn):
            hh = tower_half(z)
            o = _sgn * (hh + off + extra)
            return _v(cx + u * hh, cy + o, z) if _axis == "x" else _v(cx + o, cy + u * hh, z)
        girts.append(Member(f"girt_{face}", "tower_girt", pt(-1, TOWER_GIRT_Z, 0.025), pt(1, TOWER_GIRT_Z, 0.025),
                            0.050, 0.100, owner=PROPS))
        for tier, (z0, z1) in enumerate(((0.20, TOWER_GIRT_Z), (TOWER_GIRT_Z, 3.35))):
            braces.append(Member(f"brace_{face}_{tier + 1}a", "tower_brace", pt(-1, z0, 0.019), pt(1, z1, 0.019),
                                 0.038, 0.100, owner=PROPS))
            braces.append(Member(f"brace_{face}_{tier + 1}b", "tower_brace", pt(1, z0, 0.057), pt(-1, z1, 0.057),
                                 0.038, 0.100, owner=PROPS))
    ne = (cx - TOWER_HALF_BASE, cy - TOWER_HALF_BASE)
    sw = (cx + TOWER_HALF_BASE, cy + TOWER_HALF_BASE)
    tap = (4.30, -3.40)
    return {
        "owner": PROPS, "centre": TOWER_CENTRE, "legs": legs, "bearers": bearers, "joists": joists,
        "girts": girts, "braces": braces,
        "platform": {"rect": (cx - 0.95, cy - 0.95, cx + 0.95, cy + 0.95), "top_z": TOWER_PLATFORM_Z,
                     "board_thickness": 0.038, "boards_run": "y"},
        "tank": {"centre": TOWER_CENTRE, "dia": TANK_DIA, "base_z": TANK_BASE_Z, "rim_z": TANK_RIM_Z,
                 "lid_apex_z": round(TANK_RIM_Z + TANK_LID_RISE, 4), "hatch_dia": 0.40,
                 "rib_z": tuple(round(TANK_BASE_Z + f * TANK_HEIGHT, 3) for f in (0.25, 0.50, 0.75))},
        "supply_pipe": {"dia": 0.032, "up_leg": "SW", "from_ground_at": sw, "over_rim_at": _v(cx + 0.53, cy + 0.53, TANK_RIM_Z)},
        "outlet_pipe": {"dia": 0.025, "down_leg": "NE", "to_ground_at": ne, "to_tap": tap},
        "tap": {"post_xy": tap, "post_section": (0.075, 0.075), "post_height": 0.75, "tap_height": 0.60},
        "ladder": {"face": "west", "foot": _v(7.75, -2.30, ground_z(7.75, -2.30)),
                   "top": _v(cx + 0.97, -2.30, TOWER_PLATFORM_Z + 0.05), "width": 0.40, "rungs": 11},
        "lean_deg_to_west": TOWER_LEAN_DEG,
    }


DISH_FOOT_XY = (2.90, -1.90)
DISH_MAST = 0.55
DISH_DIA = 1.50
DISH_DEPTH = 0.22
DISH_NORMAL = (-0.55, -0.75, 0.37)
SOLAR_PANEL_XY = (1.60, -3.30)
SOLAR_PANEL_SIZE = (0.67, 0.54, 0.035)


def dish_and_panel() -> dict:
    """Satellite dish with mast and coax, and the solar panel with its cable. Owner: props.

    Dish: an angle-iron foot 0.40 long lies along X on the front slope of the main roof at
    Y = -1.90, X 2.75..3.15, bolted through the sheets into the end rafter at X = +3.125; a
    48 mm pipe mast 0.80 long stands on it at X = +2.90 leaning 2 degrees; 1.10 m pressed
    steel prime-focus dish, 0.16 deep, three feed struts, face normal DISH_NORMAL (it looks
    north-north-east and up). Waypoints are given for the coax and for the panel's twin cable.
    Panel: 0.67 x 0.54 m lying on the front lean-to, long side along X, held by two stones.
    """
    fx, fy = DISH_FOOT_XY
    zf = main_roof_z(fy) + CORRUGATION_DEPTH + SHEET_THICKNESS
    centre = _v(fx, fy, zf + DISH_MAST)
    px, py = SOLAR_PANEL_XY
    zp = front_leanto_z(py) + CORRUGATION_DEPTH + SHEET_THICKNESS
    w2 = OPENINGS_BY_ID["W2"]
    crest = CORRUGATION_DEPTH + SHEET_THICKNESS
    return {
        "owner": PROPS,
        "dish": {"foot": _v(fx, fy, zf), "foot_angle_iron_x": (2.75, 3.15), "bolted_to_rafter_x": GABLE_FRAME_X,
                 "mast_dia": 0.048, "mast_length": DISH_MAST, "mast_lean_deg": 2.0, "centre": centre,
                 "dia": DISH_DIA, "depth": DISH_DEPTH, "normal": DISH_NORMAL, "feed_struts": 3,
                 "nest": "wad of dry grass between the back of the dish and the mast"},
        "coax": (centre, _v(fx, fy, zf), _v(fx, MAIN_EAVE_FRONT_Y, Z_MAIN_EAVE_FRONT + crest),
                 _v(3.20, -2.60, front_leanto_z(-2.60) + crest),
                 _v(FRONT_LEANTO_VERGE_X, -2.90, front_leanto_z(-2.90) + crest),
                 _v(3.05, -2.60, 3.30), _v(w2.u1 - 0.08, -FACE_OUT_Y + FRAME_SETBACK, Z_HEAD - 0.12)),
        "panel": {"centre": _v(px, py, zp), "size": SOLAR_PANEL_SIZE, "on": "front_leanto",
                  "long_side": "x", "held_by": "two stones and a twist of wire"},
        "panel_cable": (_v(px, py, zp), _v(1.75, FRONT_LEANTO_EAVE_Y, Z_LEANTO_EAVE + crest),
                        _v(1.80, -4.28, Z_LEANTO_EAVE - 0.06), _v(2.00, -2.25, Z_LEDGER_TOP - 0.02),
                        _v(w2.u0 + 0.12, -FACE_OUT_Y + FRAME_SETBACK, Z_HEAD - 0.15)),
    }


# =============================================================================================
# 14. PROPS: ANCHORS AND FOOTPRINTS
# =============================================================================================
@dataclass(frozen=True)
class Prop:
    """Anchor and footprint of one prop or plant.

    pos       anchor: the centre of the footprint, at the level the object stands on
    size      bounding box (dx, dy, dz) BEFORE yaw; round things have dx == dy == diameter
    yaw_deg   rotation about Z, counter-clockwise seen from above
    rests_on  ground | deck | floor | under_deck | roof:<plane> | wall:<name> | hang | on:<key>
    leaning   True if the object leans on a neighbour: pos and size then give only the foot that
              touches the ground or deck (and the height); the note says where the top rests
    number    row in ART_DIRECTION.md section 4 (0 if it has none)
    """
    key: str
    pos: Vec3
    size: Vec3
    rests_on: str = "ground"
    yaw_deg: float = 0.0
    round: bool = False
    leaning: bool = False
    owner: str = PROPS
    number: int = 0
    note: str = ""

    @property
    def radius(self) -> float:
        """Radius of the circle that bounds the footprint."""
        return self.size[0] / 2 if self.round else math.hypot(self.size[0], self.size[1]) / 2

    def aabb(self) -> Tuple[float, float, float, float]:
        """Plan bounding box (x0, y0, x1, y1) of the footprint after yaw."""
        if self.round:
            r = self.size[0] / 2
            return (self.pos[0] - r, self.pos[1] - r, self.pos[0] + r, self.pos[1] + r)
        c, s = abs(_cos(self.yaw_deg)), abs(_sin(self.yaw_deg))
        hx = (self.size[0] * c + self.size[1] * s) / 2
        hy = (self.size[0] * s + self.size[1] * c) / 2
        return (self.pos[0] - hx, self.pos[1] - hy, self.pos[0] + hx, self.pos[1] + hy)


DRUM_DIA, DRUM_HEIGHT = 0.585, 0.88
BLUE_DRUM_XY = (-5.62, -0.50)
TABLE_SIZE = (0.65, 1.50, 0.76)
_CREST = CORRUGATION_DEPTH + SHEET_THICKNESS


def _on_ground(key, x, y, size, **kw) -> Prop:
    return Prop(key, _v(x, y, ground_z(x, y)), size, "ground", **kw)


def _on_deck(key, x, y, size, **kw) -> Prop:
    return Prop(key, _v(x, y, Z_DECK), size, "deck", **kw)


def _on_floor(key, x, y, size, **kw) -> Prop:
    return Prop(key, _v(x, y, Z_FLOOR), size, "floor", **kw)


def _on_roof(key, x, y, size, **kw) -> Prop:
    return Prop(key, _v(x, y, roof_z(x, y) + _CREST), size, "roof:" + which_roof(x, y), **kw)


def _on(parent: Prop, key, x, y, size, **kw) -> Prop:
    return Prop(key, _v(x, y, parent.pos[2] + parent.size[2]), size, "on:" + parent.key, **kw)


def props() -> List[Prop]:
    """Every prop of ART_DIRECTION.md section 4, with anchor, footprint and owner.

    Owner is props unless the record says otherwise. Positions are final: where the art bible's
    position collided with the structure or floated, it was moved (see DEVIATIONS). Things with
    their own detailed record are only anchored here: the tank tower (tank_tower()), dish and
    panel (dish_and_panel()), posters (posters()), plants and stones (environment section).
    """
    table_x = -(FACE_OUT_X + 0.06 + TABLE_SIZE[0] / 2)        # -3.555: 60 mm off the poster wall, legs on the boards
    table = _on_deck("table", table_x, 0.0, TABLE_SIZE, number=4, note="plank table, long axis Y, against the poster wall")
    low_bench = _on_deck("low_bench", 2.00, -2.55, (1.20, 0.28, 0.40), number=9, note="under W2")
    flat_stone = _on_ground("tap_flat_stone", 3.98, -3.72, (0.45, 0.40, 0.10), number=14)
    chop = _on_ground("chopping_block", 0.50, 4.00, (0.40, 0.40, 0.45), round=True, number=18)
    under = dict(number=6, note="under the table")
    tz = Z_DECK
    p = [
        # --- priority 0 -------------------------------------------------------------------
        _on_ground("blue_rain_drum", BLUE_DRUM_XY[0], BLUE_DRUM_XY[1], (DRUM_DIA, DRUM_DIA, DRUM_HEIGHT), round=True, number=1,
                   note="open top, water 0.12 below the rim; enamel mug hooked on the rim"),
        Prop("tin_gutter", _v(-5.40, 0.10, 3.01), (0.12, 1.20, 0.06), "hang", number=1,
             note="hand-bent, wired to the purlin ends under the east lean-to eave; falls from "
                  "(-5.40, 0.70, 3.04) to (-5.40, -0.50, 2.98), outlet kinked out to (-5.50, -0.50)"),
        Prop("loose_iron_sheet", _v(-5.52, 0.60, ground_z(-5.52, 0.6)), (0.03, 0.84, 1.12), "ground", leaning=True,
             number=2, note="0.84 x 1.20 sheet, state R1; its foot stands here, its top edge rests at "
                            "(X -5.10, Z 1.12) against the deck edge and the balusters of R8"),
        _on_ground("grey_drum_1", 1.50, -4.65, (DRUM_DIA, DRUM_DIA, DRUM_HEIGHT), round=True, number=3,
                   note="top cut out; takes the V-chute"),
        _on_ground("grey_drum_2", 2.25, -4.75, (DRUM_DIA, DRUM_DIA, DRUM_HEIGHT), round=True, number=3,
                   note="wooden lid held by a stone"),
        Prop("v_chute", _v(1.50, -4.47, 2.90), (0.12, 0.30, 0.32), "hang", number=3,
             note="bent tin, wired under the front eave: from (1.50, -4.33, 3.05) to (1.50, -4.60, 2.75)"),
        table,
        _on(table, "basin_blue", table_x + 0.04, -0.42, (0.42, 0.42, 0.14), round=True, number=4),
        _on(table, "kettle", table_x + 0.06, 0.02, (0.20, 0.20, 0.20), round=True, number=4),
        _on(table, "mug_1", table_x - 0.20, 0.10, (0.09, 0.09, 0.08), round=True, number=4),
        _on(table, "mug_2", table_x - 0.22, 0.22, (0.09, 0.09, 0.08), round=True, number=4),
        _on(table, "mug_3", table_x - 0.10, 0.24, (0.09, 0.09, 0.08), round=True, number=4),
        _on(table, "plates", table_x - 0.14, -0.10, (0.24, 0.24, 0.04), round=True, number=4, note="two, stacked"),
        _on(table, "tarpaulin", table_x + 0.07, 0.50, (0.40, 0.30, 0.08), number=4, note="folded, teal"),
        _on(table, "radio", table_x + 0.22, 0.20, (0.08, 0.22, 0.14), number=4, note="battery radio, against the wall"),
        _on(table, "bottle", table_x + 0.22, -0.12, (0.10, 0.10, 0.32), round=True, number=4, note="2 litre"),
        _on(table, "paraffin_lamp", table_x - 0.22, 0.60, (0.16, 0.16, 0.30), round=True, number=4),
        _on_deck("bench", -4.30, 0.0, (0.28, 1.40, 0.44), number=5, note="seat top polished"),
        _on_deck("stool", -3.90, -1.00, (0.32, 0.32, 0.45), round=True, number=5),
        Prop("oil_can_1", _v(table_x + 0.14, -0.52, tz), (0.24, 0.24, 0.35), "deck", **under),
        Prop("oil_can_2", _v(table_x + 0.14, -0.26, tz), (0.24, 0.24, 0.35), "deck", **under),
        Prop("oil_can_3", _v(table_x - 0.14, -0.45, tz), (0.24, 0.24, 0.35), "deck", **under),
        Prop("crate", _v(table_x - 0.12, 0.14, tz), (0.35, 0.50, 0.30), "deck", **under),
        Prop("maize_meal_sack", _v(table_x + 0.20, 0.45, tz), (0.25, 0.45, 0.60), "deck", leaning=True, number=6,
             note="under the table, leaning on the wall"),
        Prop("sandals", _v(table_x - 0.16, 0.50, tz), (0.25, 0.20, 0.04), "deck", **under),
        _on_deck("chair_wood", -0.95, -2.65, (0.42, 0.42, 0.85), yaw_deg=15.0, number=7, note="left of D1; one rung wired"),
        _on_deck("chair_plastic", 0.90, -2.70, (0.55, 0.55, 0.80), number=8, note="right of D1; white monobloc, leg splinted"),
        low_bench,
        _on(low_bench, "blanket", 1.70, -2.55, (0.40, 0.26, 0.10), number=9, note="folded, grey"),
        _on(low_bench, "enamel_basin", 2.30, -2.55, (0.26, 0.26, 0.09), round=True, number=9),
        Prop("broom", _v(0.52, -2.32, tz), (0.25, 0.14, 1.34), "deck", leaning=True, number=11,
             note="grass-head broom, 1.35 long; foot here, top on the wall at (0.50, -2.17, 2.09)"),
        Prop("maize_bundle_C1", _v(1.60, VERANDA_POST_LINE_Y, Z_BEAM_SOFFIT), (0.22, 0.22, 0.45), "hang", round=True, number=15,
             note="hangs 0.45 below the front beam"),
        Prop("maize_bundle_C2", _v(2.50, VERANDA_POST_LINE_Y, Z_BEAM_SOFFIT), (0.22, 0.22, 0.38), "hang", round=True, number=15),
        Prop("maize_bundle_E", _v(VERANDA_POST_LINE_X, -1.20, Z_BEAM_SOFFIT), (0.22, 0.22, 0.50), "hang", round=True, number=15,
             note="on the east beam between P6 and P7"),
        _on_ground("tap_post", 4.30, -3.40, (0.075, 0.075, 0.75), number=14, note="brass tap 0.60 above the ground"),
        _on_ground("bucket", 4.50, -3.74, (0.30, 0.30, 0.30), round=True, number=14, note="dented"),
        flat_stone,
        _on(flat_stone, "tap_basin", 3.98, -3.72, (0.36, 0.36, 0.10), round=True, number=14, note="enamel basin, blue soap beside it"),
        Prop("hose", _v(4.62, -3.12, ground_z(4.62, -3.12)), (0.45, 0.45, 0.06), "ground", round=True, number=14,
             note="2 m of black hose, coiled"),
        # --- priority 1 -------------------------------------------------------------------
        _on_ground("firewood_stack", -1.60, 2.50, (1.60, 0.40, 0.60), number=18, note="against the back plinth"),
        chop,
        _on(chop, "axe", 0.50, 4.00, (0.60, 0.15, 0.30), yaw_deg=30.0, leaning=True, number=18,
            note="struck into the block, handle sticking out; chips around"),
        _on_ground("hearth", 1.00, 5.20, (0.70, 0.70, 0.25), round=True, number=19,
                   note="three fire-blackened stones, sooted pot; ash circle 1.2 across (environment marks the ground)"),
        _on_roof("roof_stone_1", -4.40, 1.90, (0.22, 0.18, 0.14), number=21),
        _on_roof("roof_stone_2", -4.90, 1.40, (0.18, 0.16, 0.12), number=21),
        _on_roof("roof_stone_3", -1.30, 2.00, (0.24, 0.20, 0.15), number=21),
        _on_roof("roof_stone_4", 2.20, 1.60, (0.20, 0.17, 0.13), number=21),
        _on_roof("roof_tyre", 2.85, -3.60, (0.62, 0.62, 0.18), round=True, number=21, note="on the front lean-to near the west verge"),
        Prop("washing_line", _v(8.66, 0.16, 1.90), (4.57, 0.02, 0.90), "hang", yaw_deg=36.1, number=22,
             note="wire from the tower's SW leg (6.82, -1.18, 1.90) to the fork of the pole; three garments and a towel"),
        _on_ground("washing_pole", 10.50, 1.50, (0.08, 0.08, 2.05), round=True, number=22, note="forked pole"),
        Prop("hoe", _v(3.55, 1.60, ground_z(3.55, 1.6)), (0.08, 0.20, 1.45), "ground", leaning=True, number=23,
             note="blade on the ground here, handle end on the west wall at (3.17, 1.60, 1.45)"),
        Prop("spade", _v(3.52, 1.82, ground_z(3.52, 1.82)), (0.08, 0.20, 1.20), "ground", leaning=True, number=23,
             note="blade on the ground here, handle end on the west wall at (3.17, 1.82, 1.20)"),
        _on_deck("wire_toy_car", -2.00, -3.40, (0.25, 0.12, 0.10), yaw_deg=40.0, number=24, note="steering wire 0.8 long lying toward +X"),
        _on_ground("tyre_planter", 4.55, -1.70, (0.65, 0.65, 0.12), round=True, number=25, note="half-buried tyre with a geranium-like plant"),
        Prop("under_deck_store", _v(0.0, -3.25, ground_z(0, -3.25)), (1.60, 1.10, 0.50), "under_deck", number=27,
             note="old planks, rusted wheel rim, bottles, cracked basin: shapes in the dark between the supports of P3 and P4"),
        _on_deck("chicken_basket", -4.55, 1.65, (0.60, 0.60, 0.35), round=True, number=28, note="upturned woven dome; feathers, droppings"),
        # --- priority 2 -------------------------------------------------------------------
        Prop("bicycle", _v(3.32, -3.30, ground_z(3.32, -3.3)), (0.06, 1.80, 1.05), "ground", leaning=True, number=30,
             note="black roadster, 1.80 long; wheels on the line X 3.32, leaning 16 degrees east so the "
                  "saddle and bar rest on the deck edge at X 3.10"),
        _on_ground("goat_pen", -28.0, 28.0, (8.0, 8.0, 1.2), round=True, number=31, note="thorn-branch ring"),
        _on_ground("grain_store", 22.0, 2.0, (2.2, 2.2, 3.0), round=True, number=32, note="on stilts, thatch cap"),
        # --- interior (seen through the openings) -----------------------------------------
        _on_floor("room_table", 0.90, 1.35, (1.20, 0.60, 0.75), number=40, note="enamel basin on it catches the light of W5; seen from S3 through D1"),
        _on_floor("bed", 2.33, -0.80, (0.90, 1.90, 0.55), number=41, note="steel bed, foot toward W2, blanket"),
        Prop("shelf", _v(1.70, FACE_IN_Y - 0.10, 2.00), (1.00, 0.20, 0.03), "wall:back", number=42, note="plank shelf with plates"),
        Prop("jacket", _v(-1.50, FACE_IN_Y - 0.05, 1.55), (0.45, 0.10, 0.75), "wall:back", number=43, note="on a nail"),
        Prop("loft_ladder", _v(-0.25, 0.95, Z_FLOOR), (0.08, 0.40, 2.95), "floor", leaning=True, number=44,
             note="feet here, top on the tie beam at (-0.93, 0.95, 3.75)"),
        Prop("loft_sacks", _v(-2.20, 0.60, Z_PLATE_TOP + LOFT_POLE_DIA), (1.20, 0.80, 0.50), "on:loft", number=45,
             note="sacks and a rolled mat on the loft poles; maize cobs hang from the rafters above"),
        Prop("calendar", _v(-0.80, FACE_IN_Y - 0.01, 2.00), (0.30, 0.01, 0.42), "wall:back", number=46, note="with a framed photograph beside it"),
    ]
    return p


def posters() -> List[dict]:
    """The four paper sheets pasted on the east wall between W3 and W4. Owner: props.

    Each is (Y extent, Z extent) on the outer render face X = -3.17; content per
    ART_DIRECTION.md 3.15 (invented, generic, no real brands or people).
    """
    return [
        {"key": "poster_1", "what": "hand-washing health chart", "y": (-0.55, -0.13), "z": (1.60, 2.19)},
        {"key": "poster_2", "what": "seed-maize advertisement, the newest", "y": (0.12, 0.62), "z": (1.60, 2.30)},
        {"key": "poster_3", "what": "top half of an old calendar, overlapping the corner of 2", "y": (0.38, 0.68), "z": (2.22, 2.43)},
        {"key": "poster_4", "what": "torn remnant, colour blocks only, low by the centre post", "y": (-0.30, 0.10), "z": (1.26, 1.56)},
    ]


# =============================================================================================
# 15. ENVIRONMENT: YARD, PATHS, PLANTS, BACKGROUND (owner: environment)
# =============================================================================================
@dataclass(frozen=True)
class Tree:
    """A tree anchor: trunk centre on the ground, overall height, crown diameter and depth."""
    key: str
    x: float
    y: float
    height: float
    crown_dia: float
    crown_depth: float
    trunk_dia: float
    fork_height: float
    kind: str = "umbrella thorn"
    owner: str = ENVIRONMENT


TREES: Tuple[Tree, ...] = (
    Tree("T1", -2.5, 8.0, 7.0, 9.0, 2.0, 0.45, 2.2),
    Tree("T2", 10.0, 15.0, 10.5, 9.0, 2.5, 0.60, 3.2),
    Tree("pawpaw", 4.6, -4.3, 3.2, 1.5, 0.9, 0.10, 2.3, kind="pawpaw"),
)

# Twelve small acacias, 30..200 m out: (x, y, height). The first three show in the left tenth
# of the hero frame, the next four in its right tenth; A8, A9 back the S2 shot, A10, A11 the S5
# shot.
SMALL_ACACIAS: Tuple[Tuple[float, float, float], ...] = (
    (17.5, 58.0, 4.5), (42.0, 110.0, 6.0), (7.5, 30.5, 3.5),
    (40.0, 17.5, 4.0), (121.0, 66.0, 6.0), (65.0, 29.0, 5.0), (33.0, 10.5, 3.0),
    (-66.0, 14.0, 5.0), (-48.0, 88.0, 5.5), (-15.0, -57.0, 4.5), (-90.5, -46.0, 6.0), (-120.0, 20.0, 4.0),
)
ALOES: Tuple[Tuple[float, float, float], ...] = ((-5.6, -4.9, 0.65), (-3.5, -5.0, 0.55), (3.9, -4.6, 0.60))   # x, y, rosette diameter
# Ten loose stones round the stair foot and the deck edge: (x, y, largest dimension).
LOOSE_STONES: Tuple[Tuple[float, float, float], ...] = (
    (-3.15, -5.45, 0.22), (-1.45, -5.50, 0.18), (-1.30, -4.60, 0.25), (-3.30, -4.45, 0.20), (-4.60, -4.40, 0.30),
    (-0.40, -4.35, 0.16), (0.70, -4.50, 0.24), (3.05, -4.55, 0.28), (-5.45, -3.10, 0.20), (-5.50, 1.55, 0.26),
)
OUTCROP = {"centre": (73.0, 35.0), "radius": 9.0, "height": (3.0, 6.0)}
# Crest of the hill ridge: (azimuth in degrees from +X toward +Y, distance from the origin, crest
# height). The hero frame sees azimuths 28..68 degrees; the crest heights between 28 and 47
# degrees are set from the concept's skyline (hills over the right 40% of the horizon).
HILL_RIDGE: Tuple[Tuple[float, float, float], ...] = (
    (-10.0, 1000.0, 100.0), (5.0, 950.0, 150.0), (18.0, 900.0, 170.0), (29.0, 850.0, 160.0), (36.0, 800.0, 120.0),
    (42.0, 780.0, 105.0), (47.0, 770.0, 95.0), (55.0, 800.0, 60.0), (62.0, 900.0, 20.0),
)


def yard() -> dict:
    """Ground areas, paths and marks. Owner: environment.

    All polygons and polylines are in plan; levels come from ground_z().
    swept_apron   bare, broom-arced earth: 6 m out from the front deck edge and 3 m out from
                  the east deck edge; no grass on it
    paths         0.5 m wide, compacted, paler; centrelines
    path_edging   stones every 0.4 m on lines 0.35 either side of the main path's centreline
    drip_trenches under every eave without a gutter: 60..100 wide, 30 deep, pebble floor
    grass         none on the apron or paths; tufts against the deck base every 0.4..0.8 m,
                  beside the stringers, round drums and tower legs, along the back trench;
                  25% cover beyond 8 m from the building, 60% beyond 15 m
    """
    e, f = DECK_EDGE_EAST_X, DECK_EDGE_FRONT_Y
    return {
        "owner": ENVIRONMENT,
        "pad": (PAD_X0, PAD_Y0, PAD_X1, PAD_Y1),
        "swept_apron": ((e - 3.0, f - 6.0), (5.0, f - 6.0), (5.0, f), (e, f), (e, DECK_EDGE_SOUTH_Y), (e - 3.0, DECK_EDGE_SOUTH_Y)),
        "back_yard_swept": {"centre": (1.0, 5.2), "radius": 2.5},
        "paths": {
            "main": ((-2.3, -5.4), (-4.0, -8.3), (-7.5, -13.0), (-11.0, -19.0)),
            "to_tap": ((-2.3, -5.4), (0.0, -5.5), (2.6, -5.4), (4.1, -4.0)),
            "back": ((-4.1, 3.3), (-2.0, 4.6), (1.0, 5.2), (2.0, 8.0), (2.5, 12.0)),
        },
        "path_width": 0.5, "path_edging": {"path": "main", "offset": 0.35, "spacing": 0.40, "stone_size": (0.08, 0.20)},
        "drip_trenches": {
            "front_leanto": ((EAST_LEANTO_EAVE_X, FRONT_LEANTO_EAVE_Y), (FRONT_LEANTO_VERGE_X, FRONT_LEANTO_EAVE_Y)),
            "east_leanto": ((EAST_LEANTO_EAVE_X, FRONT_LEANTO_EAVE_Y), (EAST_LEANTO_EAVE_X, EAST_LEANTO_VERGE_Y)),
            "back_eave": ((-MAIN_VERGE_X, MAIN_EAVE_BACK_Y), (MAIN_VERGE_X, MAIN_EAVE_BACK_Y)),
        },
        "drip_trench_size": {"width": (0.06, 0.10), "depth": 0.03},
        "tap_damp_patch": {"centre": (4.30, -3.40), "dia": 1.5},
        "green_patches": ({"centre": (4.30, -3.40), "area": 1.0}, {"centre": (-5.95, -0.75), "area": 0.5}),
        "ash_circle": {"centre": (1.0, 5.2), "dia": 1.2},
        "tyre_track": ((12.0, -9.5), (7.5, -6.5), (4.6, -5.0), (3.5, -4.3), (3.32, -3.6)),
        "dust_baths": ((-4.85, -2.45), (-4.70, -1.60)),
        "grass_rule": {"clear_radius_m": 8.0, "cover_8_to_15": 0.25, "cover_beyond_15": 0.60,
                       "tuft_height": (0.3, 0.9), "tuft_height_far": 1.0},
        "weaver_nests": {"tree": "T1", "count": (10, 14), "on": "outer north-west twigs"},
        "detail_radius": GROUND_DETAIL_RADIUS, "mid_radius": GROUND_MID_RADIUS, "far_radius": GROUND_FAR_RADIUS,
    }


# =============================================================================================
# 16. SUN
# =============================================================================================
SUN_ELEVATION = 28.0                 # degrees above the horizon
SUN_AZIMUTH_WEST_OF_FRONT = 30.0     # degrees from the front wall's normal (-Y) toward west (+X)
SUN_VECTOR: Vec3 = _v(_sin(SUN_AZIMUTH_WEST_OF_FRONT) * _cos(SUN_ELEVATION),
                      -_cos(SUN_AZIMUTH_WEST_OF_FRONT) * _cos(SUN_ELEVATION),
                      _sin(SUN_ELEVATION))          # unit vector FROM the scene TO the sun
SUN_ROTATION_EULER_DEG: Vec3 = (90.0 - SUN_ELEVATION, 0.0, SUN_AZIMUTH_WEST_OF_FRONT)   # Blender sun lamp, XYZ
SUN_ANGULAR_DIAMETER = 0.8           # degrees


def shadow_on_ground(p: Vec3) -> Vec2:
    """Plan position of the shadow that point p casts on the level ground Z = 0."""
    k = p[2] / SUN_VECTOR[2]
    return (round(p[0] - k * SUN_VECTOR[0], 4), round(p[1] - k * SUN_VECTOR[1], 4))


def sun_line_on_front_wall() -> float:
    """Z up to which direct sun reaches the front wall under the lean-to (shadow of its eave)."""
    run = (-FACE_OUT_Y - FRONT_LEANTO_EAVE_Y) / _cos(SUN_AZIMUTH_WEST_OF_FRONT)
    return round(Z_LEANTO_EAVE - run * _tan(SUN_ELEVATION), 3)


# =============================================================================================
# 17. CAMERAS
# =============================================================================================
@dataclass(frozen=True)
class Camera:
    """A camera preset. pos and aim in metres; the optical axis passes through aim.

    rotation_euler_deg is the Blender XYZ euler that gives this view; it is derived from pos
    and aim (no roll) and checked against the art bible's value in the self-check.
    """
    name: str
    title: str
    pos: Vec3
    aim: Vec3
    focal_mm: float
    fstop: float
    focus_m: float
    sensor_mm: float = 36.0
    resolution: Tuple[int, int] = (1920, 1080)

    @property
    def rotation_euler_deg(self) -> Vec3:
        d = tuple(a - p for a, p in zip(self.aim, self.pos))
        yaw = math.degrees(math.atan2(d[1], d[0]))
        pitch = math.degrees(math.atan2(d[2], math.hypot(d[0], d[1])))
        rz = (yaw - 90.0 + 180.0) % 360.0 - 180.0
        return (round(90.0 + pitch, 2), 0.0, round(rz, 2))

    def basis(self) -> Tuple[Vec3, Vec3, Vec3]:
        """(forward, right, up) unit vectors of the camera."""
        d = [a - p for a, p in zip(self.aim, self.pos)]
        n = math.sqrt(sum(c * c for c in d))
        f = tuple(c / n for c in d)
        rl = math.hypot(f[0], f[1])
        r = (f[1] / rl, -f[0] / rl, 0.0)
        u = (r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0])
        return f, r, u

    def project(self, p: Sequence[float]) -> Tuple[float, float, float]:
        """(u, v, depth) of world point p: u, v are fractions of the frame from the top-left."""
        f, r, u = self.basis()
        d = [p[i] - self.pos[i] for i in range(3)]
        depth = sum(d[i] * f[i] for i in range(3))
        x = sum(d[i] * r[i] for i in range(3)) / depth
        y = sum(d[i] * u[i] for i in range(3)) / depth
        k = self.focal_mm / self.sensor_mm
        aspect = self.resolution[0] / self.resolution[1]
        return (round(0.5 + k * x, 4), round(0.5 - k * y * aspect, 4), round(depth, 3))


CAMERAS: Dict[str, Camera] = {c.name: c for c in (
    Camera("S1", "hero", (-13.5, -15.0, 2.10), (0.0, 0.0, 2.63), 50.0, 8.0, 16.0),
    Camera("S2", "west three-quarter", (13.5, -11.5, 1.70), (1.0, -1.5, 2.3), 40.0, 8.0, 14.0),
    Camera("S3", "walk-up", (-4.4, -9.0, 1.65), (-1.3, -2.6, 1.35), 24.0, 5.6, 6.0),
    Camera("S4a", "west wall close-up", (6.7, -1.0, 1.60), (3.17, 0.55, 1.72), 85.0, 4.0, 3.9),
    Camera("S4b", "ground contact", (5.6, -0.8, 0.50), (3.2, 0.9, 0.35), 35.0, 4.0, 2.9),
    Camera("S4c", "roof", (-9.5, -9.0, 4.45), (-3.2, -2.4, 3.55), 50.0, 5.6, 9.0),
    Camera("S5", "back three-quarter", (10.5, 13.0, 1.70), (0.0, 0.5, 2.2), 40.0, 8.0, 16.0),
)}
HERO_CAMERA = CAMERAS["S1"]
# rotation_euler (degrees) as listed in ART_DIRECTION.md 5.3, for the self-check.
BIBLE_EULER = {"S1": (91.5, 0, -42.0), "S2": (92.2, 0, 51.3), "S3": (87.6, 0, -25.8), "S4a": (91.8, 0, 66.3),
               "S4b": (87.0, 0, 54.7), "S4c": (84.4, 0, -43.7), "S5": (91.8, 0, 140.0)}
# Concept-painting landmarks used to fit the hero camera: (world point, pixel in the 1516 x 876 target).
CONCEPT_SIZE = (1516, 876)


def concept_landmarks() -> Dict[str, Tuple[Vec3, Vec2]]:
    """The nine landmarks the hero camera was fitted to, with the amended heights."""
    return {
        "corner_post_base": ((-5, -4, Z_DECK), (570, 697)),
        "corner_post_top": ((-5, -4, Z_BEAM_SOFFIT), (570, 398)),
        "front_far_post_base": ((3, -4, Z_DECK), (1310, 655)),
        "front_far_post_top": ((3, -4, Z_BEAM_SOFFIT), (1310, 398)),
        "side_far_post_base": ((-5, 2, Z_DECK), (150, 645)),
        "side_far_post_top": ((-5, 2, Z_BEAM_SOFFIT), (150, 400)),
        "gable_apex": ((-3.35, 0, Z_RIDGE_APEX - 0.04), (470, 168)),
        "ridge_far": ((3.35, 0, Z_RIDGE_APEX - 0.04), (925, 222)),
        "ground_corner": ((-5, -4, 0.0), (572, 790)),
    }


def hero_fit_rms() -> float:
    """RMS distance (pixels at the concept's size) between the landmarks and their projection."""
    w, h = CONCEPT_SIZE
    err = []
    for p, (px, py) in concept_landmarks().values():
        u, v, _ = HERO_CAMERA.project(p)
        # the concept is 1516 x 876 (not 16:9): same pixel scale both ways, centred vertically
        err += [u * w - px, h / 2 + (v - 0.5) * w * 9 / 16 - py]
    return round(math.sqrt(sum(e * e for e in err) / len(err)), 1)


def hero_frame_features() -> Dict[str, Vec3]:
    """World points whose place in the hero frame the art bible tabulates (section 5.3)."""
    d = dish_and_panel()["dish"]["centre"]
    return {
        "P1 base": (-5, -4, Z_DECK), "P1 top": (-5, -4, Z_BEAM_SOFFIT), "ground under P1": (-5, -4, 0.0),
        "gable apex": (-MAIN_VERGE_X, 0, Z_RIDGE_CAP_TOP), "ridge, west end": (MAIN_VERGE_X, 0, Z_RIDGE_CAP_TOP),
        "P5 base": (3, -4, Z_DECK), "P8 base": (-5, 2, Z_DECK),
        "stair head": (-2.3, -4.1, Z_DECK), "stair foot": (-2.3, -5.3, 0.0),
        "D1 centre": (-0.075, -FACE_OUT_Y, 1.80), "W1 centre": (-1.6, -FACE_OUT_Y, 2.30), "W2 centre": (2.0, -FACE_OUT_Y, 2.30),
        "W3 centre": (-FACE_OUT_X, -1.1, 2.30), "W4 centre": (-FACE_OUT_X, 1.1, 2.30),
        "tank centre": (6, -2, (TANK_BASE_Z + TANK_RIM_Z) / 2), "tower foot": (6, -2, ground_z(6, -2)),
        "dish": d, "blue rain drum": BLUE_DRUM_XY + (0.44,), "grey drums": (1.9, -4.7, 0.44),
        "T1 trunk": (-2.5, 8.0, ground_z(-2.5, 8)), "T1 crown top": (-2.5, 8.0, 7.0 + ground_z(-2.5, 8)),
        "T2 trunk": (10, 15, ground_z(10, 15)), "T2 crown top": (10, 15, 10.5 + ground_z(10, 15)),
    }


# =============================================================================================
# 18. DEVIATIONS FROM THE BODY OF ART_DIRECTION.md
# =============================================================================================
# (what, art bible, here, why). The first block is the lead's ruling; the rest are collisions
# and gaps found while drawing the blueprint.
DEVIATIONS: Tuple[Tuple[str, str, str, str], ...] = (
    ("brick storey", "2.50 m, 22 courses", "2.75 m, 24 courses", "lead's ruling: match the concept's proportions"),
    ("plate top / main sheet plane at the centreline", "+3.45 / +3.682", "+3.70 / +3.932", "follows the storey"),
    ("ridge cap top / front eave / back eave", "+4.90 / +3.51 / +3.39", "+5.147 / +3.759 / +3.643", "follows the storey"),
    ("lean-to pitch", "10 degrees", "13 degrees", "lead's ruling: as painted"),
    ("lean-to sheet plane: wall / posts / eave", "+3.32 / +3.00 / +2.94", "+3.58 / +3.158 / +3.077", "follows pitch and storey"),
    ("veranda beam soffit, headroom", "+2.75, 2.00 m", "+2.90, 2.15 m", "lead's ruling: as painted"),
    ("ledger top", "+3.17", "+3.420", "follows the lean-to"),
    ("attic sill rail / daub band / flashing upstand", "+3.75 / to +3.75 / +3.55", "+4.00 / to +4.00 / +3.80", "follows the storey"),
    ("dish centre", "(2.9, -1.9, 4.55)", "(2.9, -1.9, 4.56)", "follows the roof; mast cut to 0.55"),
    ("dish diameter / depth", "1.10 / 0.16", "1.50 / 0.22", "blockout review: measured against the reference at the hero camera"),
    ("tank diameter x height, platform", "1.50 x 1.30, +3.80", "1.30 x 1.15, +3.95", "blockout review: the painted tank is smaller; rim stays level with the ridge"),
    ("sun line on the front wall", "+1.60", "+1.74 (0.94 above the floor)", "higher eave; the concept shows about a metre"),
    ("veranda post foot", "on the deck, +0.75", "+0.593 on the bearer, through the deck", "bible says both; one timber down to the bearer"),
    ("end rafter couples", "X = +-3.0", "X = +-3.125, in the gable frame", "one rafter instead of two 0.1 m apart"),
    ("deck supports", "14, inner one at (-3.5, -2.5)", "15: (-3.0, -2.5) and (-3.5, -2.0) instead", "the bible's sat under no bearer"),
    ("main roof side laps", "alternate 1 and 2 corrugations", "1..3, mean 2", "ten 0.836 sheets must fit 7.0 m"),
    ("lean-to sheet length", "2.40", "2.237 (cut from 2.40 stock)", "the slope is 2.237 long at 13 degrees"),
    ("tower brace top", "+3.50", "+3.35", "the legs end at +3.412"),
    ("tower ladder", "south face", "west face", "it stood in front of the S4a and S4b cameras"),
    ("plank table centre", "(-3.68, 0)", "(-3.555, 0)", "0.19 m gap to the poster wall closed to 0.06"),
    ("blue rain drum", "(-5.75, -0.5)", "(-5.62, -0.5)", "so the gutter outlet and the eave drip fall inside the rim"),
    ("loose iron sheet", "leaning at (-5.3, 0.5)", "foot at (-5.52, 0.6)", "clear of the stump under P7"),
    ("tyre planter", "(4.6, -0.6)", "(4.55, -1.7)", "it filled the foreground of S4b"),
    ("bicycle", "(3.7, -3.3)", "(3.32, -3.3)", "it has to reach the deck edge it leans on"),
    ("chicken basket", "south end of the east veranda", "(-4.55, 1.65)", "position fixed, clear of R8 and of the way to the back steps"),
    ("posters 3 and 4", "no position", "see posters()", "fitted between W3, W4, the centre post and the table top"),
    ("granite outcrop", "about (60, 40)", "(73, 35)", "at (60, 40) the house hides it from the hero camera"),
    ("hill ridge crest", "170 m toward +X falling to 60 m", "HILL_RIDGE: 160 m at azimuth 29 falling to 60 m at 55", "set from the concept's skyline in the hero frame"),
    ("camera S4b", "(5.6, -1.1, 0.50) -> (3.2, 0.6, 0.35)", "(5.6, -0.8, 0.50) -> (3.2, 0.9, 0.35)", "the old position was inside the tower's south bracing; same direction and distance"),
    ("camera S4c", "(-9.5, -9.0, 4.20) -> (-3.2, -2.4, 3.3)", "(-9.5, -9.0, 4.45) -> (-3.2, -2.4, 3.55)", "raised with the roof; same direction"),
)


# =============================================================================================
# 19. SELF-CHECK
# =============================================================================================
def _dist_point_segment(p: Vec2, a: Vec2, b: Vec2) -> float:
    ax, ay, bx, by = a[0], a[1], b[0], b[1]
    dx, dy = bx - ax, by - ay
    ll = dx * dx + dy * dy
    t = 0.0 if ll == 0 else max(0.0, min(1.0, ((p[0] - ax) * dx + (p[1] - ay) * dy) / ll))
    return math.hypot(p[0] - (ax + t * dx), p[1] - (ay + t * dy))


def _poly_area(poly: Sequence[Vec2]) -> float:
    return 0.5 * sum(poly[i][0] * poly[(i + 1) % len(poly)][1] - poly[(i + 1) % len(poly)][0] * poly[i][1]
                     for i in range(len(poly)))


def _plane_z(plane: RoofPlane, x: float, y: float) -> float:
    """Z of a roof plane's infinite plane at plan (x, y), from its first corner and normal."""
    c, n = plane.corners[0], plane.normal
    return c[2] - (n[0] * (x - c[0]) + n[1] * (y - c[1])) / n[2]


def _overlap(a: Tuple[float, float, float, float], b: Tuple[float, float, float, float], tol: float = 0.005) -> bool:
    return a[0] < b[2] - tol and b[0] < a[2] - tol and a[1] < b[3] - tol and b[1] < a[3] - tol


def self_check(verbose: bool = True) -> List[str]:
    """Assert that the blueprint is consistent. Returns the list of failures (empty if sound)."""
    fails: List[str] = []
    passed = [0]

    def check(ok: bool, what: str) -> None:
        if ok:
            passed[0] += 1
        else:
            fails.append(what)

    def near(a: float, b: float, tol: float = 1e-3) -> bool:
        return abs(a - b) <= tol

    planes = roof_planes()
    walls = wall_runs()
    wposts = wall_posts()
    vposts = {p.name: p for p in veranda_posts()}
    beams = {m.name: m for m in veranda_beams()}
    frame = {m.name: m for m in deck_frame()}
    st = stairs()

    # --- 1. grid ------------------------------------------------------------------------
    for w in walls.values():
        ok = on_grid_y(w.centre) if w.axis == "x" else on_grid_x(w.centre)
        check(ok, f"wall {w.name} centreline {w.centre} is on the grid")
    for p in wposts:
        check(on_grid_x(p.grid[0]) and on_grid_y(p.grid[1]), f"{p.name} belongs to a grid node")
        check(abs(p.x - p.grid[0]) <= 0.095 + 1e-9 and abs(p.y - p.grid[1]) <= 0.095 + 1e-9, f"{p.name} is within 95 mm of its node")
    for p in vposts.values():
        if p.name != "newel":
            check(on_grid_x(p.x) and on_grid_y(p.y), f"veranda post {p.name} at ({p.x}, {p.y}) is on a grid node")
    for c in CELLS:
        check(near(c.x1 - c.x0, GRID) and near(c.y1 - c.y0, GRID), f"cell {c.name} is 2 x 2 m")
        check(on_grid_x(c.x0) and (on_grid_y(c.y0) or c.kind == "tower"), f"cell {c.name} is bounded by grid lines")
    for m in plates_and_ties():
        if m.kind == "tie":
            check(on_grid_x(m.a[0]), f"{m.name} is on an X grid line")
    for name, m in frame.items():
        if m.kind == "bearer":
            check(on_grid_x(m.a[0]) if near(m.a[0], m.b[0]) else on_grid_y(m.a[1]), f"{name} is on a post line")
    check(near(BRICK_COURSES * BRICK_COURSE, BRICK_HEIGHT) and 0.110 <= BRICK_COURSE <= 0.118, "24 brick courses make the storey")

    # --- 2. walls and openings ------------------------------------------------------------
    for w in walls.values():
        check(near(sum(t for _, t in w.layers), WALL_T), f"wall {w.name} layers add up to 0.34")
        check(near(abs(w.face_out - w.centre), WALL_T / 2) and near(abs(w.face_in - w.centre), WALL_T / 2),
              f"wall {w.name} faces are 0.17 either side of the centreline")
        spans = list(w.post_spans)
        check(len(spans) == (4 if w.axis == "x" else 3), f"wall {w.name} has its wall posts")
        prev = None
        for o in sorted(w.openings, key=lambda q: q.u0):
            check(o.wall == w.name, f"{o.id} is listed on its own wall")
            check(o.sill_z >= w.z_base - 1e-9 and o.head_z + LINTEL_HEIGHT <= w.z_top - 2 * BRICK_COURSE,
                  f"{o.id} and its lintel fit in the wall height with two courses above")
            left = max(s[1] for s in spans if s[1] <= o.u0 + 1e-9)
            right = min(s[0] for s in spans if s[0] >= o.u1 - 1e-9)
            check(o.u0 - left >= MIN_MASONRY and right - o.u1 >= MIN_MASONRY,
                  f"{o.id} has {MIN_MASONRY} m of masonry to the nearest post (has {o.u0 - left:.3f}, {right - o.u1:.3f})")
            lt = o.lintel
            check(lt["u0"] >= left - 1e-9 and lt["u1"] <= right + 1e-9, f"{o.id} lintel bears on masonry between the posts")
            check(near(lt["z1"], Z_LINTEL_TOP), f"{o.id} lintel top is +3.00")
            if prev is not None:
                check(o.u0 - prev.u1 >= 2 * LINTEL_BEARING, f"{prev.id} and {o.id} lintels do not collide")
            prev = o
    d1 = OPENINGS_BY_ID["D1"]
    dd = door_details()
    check(near(dd["clear_u"][1] - dd["clear_u"][0], 0.85) and near(dd["clear_z"][1] - dd["clear_z"][0], 2.00), "door clear opening is 0.85 x 2.00")
    check(near(d1.sill_z, Z_FLOOR) and near(Z_FLOOR - Z_DECK, 0.05), "door threshold is the floor, 50 mm above the deck")
    check(sum(o.panes[0] * o.panes[1] for o in OPENINGS_BY_ID.values() if o.glazed) == 24, "24 glass panes in all")
    check(d1.head_z <= Z_BEAM_SOFFIT + 1e-9, "veranda beam soffit is not below the door head")
    pl = plinth()
    check(near(pl["outer"][2] - FACE_OUT_X, 0.03) and near(pl["z_top"], Z_FLOOR), "plinth projects 30 mm beyond the render and tops out at the floor")

    # --- 3. wall posts, plates --------------------------------------------------------------
    plates = {m.name: m for m in plates_and_ties()}
    for p in wposts:
        check(near(p.z_foot, pl["z_top"]) and near(p.z_top, Z_BRICK_TOP), f"{p.name} stands on the plinth and reaches the plate soffit")
        check(abs(p.x) + p.sx / 2 <= PLINTH_OUT_X and abs(p.y) + p.sy / 2 <= PLINTH_OUT_Y, f"{p.name} stands on the plinth")
        flush = near(abs(p.x) + p.sx / 2, FACE_OUT_X) or near(abs(p.y) + p.sy / 2, FACE_OUT_Y)
        check(flush, f"{p.name} outer face is flush with the render face")
        under = any(_dist_point_segment((p.x, p.y), m.a[:2], m.b[:2]) < 1e-6 for m in plates.values() if m.kind == "plate")
        check(under, f"{p.name} stands under a plate")
    for m in plates.values():
        if m.kind in ("plate", "tie"):
            check(near(m.a[2] + m.depth / 2, Z_PLATE_TOP) and near(m.a[2] - m.depth / 2, Z_BRICK_TOP), f"{m.name} spans +3.55..+3.70")

    # --- 4. roof planes ------------------------------------------------------------------
    mf, mb, fl, el = planes["main_front"], planes["main_back"], planes["front_leanto"], planes["east_leanto"]
    check(set(mf.corners[:2]) == set(mb.corners[:2]), "main roof planes share the ridge line exactly")
    check(near(Z_RIDGE_APEX, MAIN_Z_AT_CENTRELINE + 2.0 * _tan(30)), "ridge apex follows from the 30 degree pitch")
    check(HIP_TOP in fl.corners and HIP_FOOT in fl.corners and HIP_TOP in el.corners and HIP_FOOT in el.corners,
          "lean-to planes share both hip end points exactly")
    for k in range(11):
        t = k / 10
        x = HIP_TOP[0] + t * (HIP_FOOT[0] - HIP_TOP[0])
        y = HIP_TOP[1] + t * (HIP_FOOT[1] - HIP_TOP[1])
        check(near(_plane_z(fl, x, y), _plane_z(el, x, y), 5e-4) and near(front_leanto_z(y), east_leanto_z(x), 5e-4),
              f"lean-to planes meet on the hip without a gap (t = {t:.1f})")
    check(near(HIP_TOP[0] - HIP_TOP[1], -1.0) and near(HIP_FOOT[0] - HIP_FOOT[1], -1.0), "hip runs at 45 degrees in plan")
    for pln in planes.values():
        for c in pln.corners:
            check(near(_plane_z(pln, c[0], c[1]), c[2], 5e-4), f"{pln.name} corner {c} lies in its plane")
        check(_poly_area([c[:2] for c in pln.corners]) > 0, f"{pln.name} corners are counter-clockwise")
        drop = max(c[2] for c in pln.corners) - min(c[2] for c in pln.corners)
        check(near(pln.slope_length * _sin(pln.pitch_deg), drop, 2e-3), f"{pln.name} slope length matches its pitch and drop")
    tuck = -FACE_OUT_Y - MAIN_EAVE_FRONT_Y
    step = Z_MAIN_EAVE_FRONT - front_leanto_z(MAIN_EAVE_FRONT_Y)
    check(near(tuck, 0.13) and 0.19 <= step <= 0.23, f"front lean-to tucks 0.13 under the main eave with a 0.21 step (step {step:.3f})")
    check(LEANTO_Z_AT_WALL + _CREST <= Z_PLATE_TOP and LEANTO_Z_AT_WALL >= Z_BRICK_TOP, "lean-to sheet ends butt the face of the wall plate")
    check(MAIN_VERGE_X >= FRONT_LEANTO_VERGE_X and -MAIN_VERGE_X <= -FACE_OUT_X, "main eave covers the whole top edge of the front lean-to")
    check(MAIN_EAVE_BACK_Y >= EAST_LEANTO_VERGE_Y, "main verge covers the whole top edge of the east lean-to")
    check(near(LEANTO_PITCH, 13.0) and near(Z_BEAM_SOFFIT - Z_DECK, 2.15), "amendment: lean-to 13 degrees, headroom 2.15 m")
    for name in planes:
        cols = sheet_columns(name)
        pln = planes[name]
        axis = 0 if pln.eave_axis == "x" else 1
        lo = min(c[axis] for c in pln.corners)
        hi = max(c[axis] for c in pln.corners)
        check(len(cols) == len(SHEET_STATES[name][0]) and all(len(r) == len(cols) for r in SHEET_STATES[name]), f"{name} has a state for every sheet")
        check(min(c.lo for c in cols) <= lo + 0.01 and max(c.hi for c in cols) >= hi - 0.01,
              f"{name} sheet columns cover the plane ({min(c.lo for c in cols):.3f}..{max(c.hi for c in cols):.3f} vs {lo:.3f}..{hi:.3f})")
        over = 0.08 if "leanto" in name else 0.01       # a lean-to's last sheet is cut along the hip anyway
        check(min(c.lo for c in cols) >= lo - over and max(c.hi for c in cols) <= hi + over, f"{name} sheet columns do not overshoot the plane by more than {over * 1000:.0f} mm")
        ordered = sorted(cols, key=lambda c: c.lo)
        check(all(0.07 <= a.hi - b.lo <= 0.24 for a, b in zip(ordered, ordered[1:])), f"{name} neighbouring sheets lap by one to three corrugations")
        for c in cols:
            rows = sorted(c.rows)
            check(rows[0][0] <= RIDGE_GAP + 1e-9 and near(rows[-1][1], pln.slope_length, 2e-3), f"{name} column {c.index} runs from the top edge to the eave")
            check(all(a[1] - b[0] >= 0.14 for a, b in zip(rows, rows[1:])), f"{name} column {c.index} end laps are at least 0.14")
    for side, ss, rows in (("front", MAIN_PURLIN_S_FRONT, mf.rows), ("back", MAIN_PURLIN_S_BACK, mb.rows)):
        check(rows[1][0] < ss[2] < rows[0][1], f"a purlin lies under the end lap of the main {side} sheets")
    states = [s for name in planes for c in sheet_columns(name) for *_, s in c.rows]
    check(set(states) == set(SHEET_STATE_SHARE), "all five sheet states are used")
    for name, rows in SHEET_STATES.items():
        for row in rows:
            check(all(not (row[i] == row[i + 1] == row[i + 2]) for i in range(len(row) - 2)), f"{name}: never three neighbours in the same state")

    # --- 5. main roof timber --------------------------------------------------------------
    bm = main_birdsmouth()
    check(0.015 <= bm <= 0.035, f"main rafters are birdsmouthed about 25 mm onto the plate ({bm * 1000:.0f} mm)")
    rm = rafters_main()
    rafters = [m for m in rm if m.kind == "rafter"]
    check(len(rafters) == 14, "seven rafter couples")
    for m in rafters:
        foot = m.b
        check(abs(foot[1]) >= FACE_OUT_Y - 1e-9, f"{m.name} reaches the outer face of the plate")
        check(abs(m.a[1]) <= 0.02, f"{m.name} reaches the ridge board")
        top_z = m.b[2] + (m.depth / 2) / _cos(MAIN_PITCH)
        check(near(top_z + MAIN_PURLIN_T / _cos(MAIN_PITCH), main_roof_z(foot[1]), 1e-3), f"{m.name} top is one purlin under the sheet plane")
        check(abs(m.a[0]) <= FACE_OUT_X, f"{m.name} stands over the plates")
    check(all(any(near(abs(m.a[0]), GABLE_FRAME_X) for m in rafters if s in m.name) for s in ("front", "back")), "end rafters sit in the gable frames over the gable plates")
    check(FACE_OUT_X - SEC_PLATE[0] <= GABLE_FRAME_X <= FACE_OUT_X, "gable frame stands on the gable plate")
    ridge = next(m for m in rm if m.kind == "ridge_board")
    check(ridge.a[2] + ridge.depth / 2 < Z_RIDGE_APEX and ridge.a[2] + ridge.depth / 2 > Z_RIDGE_APEX - 0.09, "ridge board top is just under the apex")
    for m in purlins_main():
        y = m.a[1]
        check(near(m.a[2] + (m.depth / 2) / _cos(MAIN_PITCH), main_roof_z(y), 1e-3), f"{m.name} top is on the sheet plane")
        y_end = MAIN_RAFTER_END_FRONT_Y if y < 0 else MAIN_RAFTER_END_BACK_Y
        check(abs(y) + (m.width / 2) * _cos(MAIN_PITCH) <= abs(y_end) + 1e-9, f"{m.name} lies on the rafters")
    g = gables()
    for key in ("north", "south"):
        quad = g["east"]["attic_openings"][key]
        h_in, h_out = quad[3][2] - quad[0][2], quad[2][2] - quad[1][2]
        check(near(h_in, 0.78, 0.01) and near(h_out, 0.34, 0.01) and near(abs(quad[1][1] - quad[0][1]), 0.75),
              f"attic opening {key} is 0.75 wide, 0.78 high at the king post, 0.34 at the outer stud")

    # --- 6. veranda posts, beams, stumps ---------------------------------------------------
    sts = stumps()
    check(len(sts) == 15, "fifteen deck supports")
    for p in vposts.values():
        if p.name == "newel":
            continue
        check(near(p.z_top, Z_BEAM_SOFFIT), f"{p.name} top is the beam soffit")
        check(any(_dist_point_segment((p.x, p.y), b.a[:2], b.b[:2]) < 1e-6 for b in beams.values() if b.kind == "veranda_beam"),
              f"{p.name} stands under a veranda beam")
        check(any(near(s.x, p.x) and near(s.y, p.y) for s in sts), f"{p.name} stands over a stump or pier")
        check(near(p.z_foot, Z_BEARER_TOP) and any(_dist_point_segment((p.x, p.y), m.a[:2], m.b[:2]) < 0.04 for m in frame.values() if m.kind == "bearer"),
              f"{p.name} foot is on a bearer")
        check(near(p.z_top - Z_DECK, VERANDA_HEADROOM), f"{p.name} shows 2.15 m above the deck")
    for b in beams.values():
        if b.kind == "veranda_beam":
            check(near(b.a[2] - b.depth / 2, Z_BEAM_SOFFIT) and near(b.a[2] + b.depth / 2, Z_BEAM_TOP), f"{b.name} soffit +2.90, top +3.025")
        else:
            check(near(b.length, 0.45, 2e-3) and near(b.b[2], Z_BEAM_SOFFIT), f"{b.name} is 0.45 long and meets the beam soffit")
    check(near(Z_STUMP_TOP + SEC_BEARER[1] + SEC_JOIST[1] + SEC_DECK_BOARD[1], Z_DECK), "stump + bearer + joist + board = deck level")
    for s in sts:
        for bn in s.carries:
            b = frame[bn]
            check(_dist_point_segment((s.x, s.y), b.a[:2], b.b[:2]) < 0.04, f"{s.name} stands under {bn}")
            check(near(s.z_top, b.a[2] - b.depth / 2), f"{s.name} top is the soffit of {bn}")
        check(s.z_base <= ground_z(s.x, s.y) - 0.05, f"{s.name} is set at least 50 mm into the soil")
        clear_x = abs(s.x) - s.size / 2 - PLINTH_OUT_X
        clear_y = abs(s.y) - s.size / 2 - PLINTH_OUT_Y
        check(max(clear_x, clear_y) >= 0.05, f"{s.name} clears the plinth")
    for name, m in frame.items():
        if m.kind == "bearer":
            sup = [s for s in sts if name in s.carries]
            check(len(sup) == 2, f"{name} has an outer and an inner support")
            ends = (m.a[:2], m.b[:2])
            check(all(min(math.dist((s.x, s.y), e) for s in sup) <= 0.55 for e in ends), f"{name} is supported within 0.55 m of each end")
        if m.kind in ("joist", "rim_joist"):
            check(near(m.a[2] - m.depth / 2, Z_BEARER_TOP) and near(m.a[2] + m.depth / 2, Z_DECK_JOIST_TOP), f"{name} sits on the bearers under the boards")
            crossing = [b for b in frame.values() if b.kind == "bearer" and _segments_cross(m, b)]
            along = any(_dist_point_segment(m.a[:2], b.a[:2], b.b[:2]) <= 0.05 and _dist_point_segment(m.b[:2], b.a[:2], b.b[:2]) <= 0.05
                        for b in frame.values() if b.kind == "bearer")
            check(len(crossing) >= 2 or along, f"{name} rests on two bearers or lies along one ({len(crossing)} crossed)")
    zones = deck_zones()
    area = sum(_poly_area(z.polygon) for z in zones)
    full = (DECK_EDGE_WEST_X - DECK_EDGE_EAST_X) * (DECK_INNER_FRONT_Y - DECK_EDGE_FRONT_Y) \
        + (DECK_INNER_EAST_X - DECK_EDGE_EAST_X) * (DECK_EDGE_SOUTH_Y - DECK_INNER_FRONT_Y)
    check(near(area, full, 1e-6), "the two board fields tile the deck exactly")
    check(zones[0].board_count == 56 and zones[1].board_count == 28, "about 56 boards on the front and 28 on the east")
    check(near(-PLINTH_OUT_Y - DECK_INNER_FRONT_Y, DECK_PLINTH_GAP) and near(DECK_INNER_EAST_X + PLINTH_OUT_X, -DECK_PLINTH_GAP), "boards stop 20 mm short of the plinth")
    check(near(FRONT_LEANTO_EAVE_Y, DECK_EDGE_FRONT_Y - 0.25) and near(EAST_LEANTO_EAVE_X, DECK_EDGE_EAST_X - 0.25), "lean-to eaves drip 0.25 m outside the deck edge")

    # --- 7. lean-to timber ----------------------------------------------------------------
    lt = leanto_timber()
    bl = leanto_birdsmouth()
    check(0.010 <= bl <= 0.035, f"lean-to rafters are birdsmouthed 10..35 mm onto the beam ({bl * 1000:.0f} mm)")
    check(near(Z_LEDGER_TOP, leanto_z(LEDGER_CENTRE_T) - LEANTO_RAFTER_DROP, 1e-3), "lean-to rafters sit on the ledger")
    check(Z_LEDGER_TOP - SEC_LEDGER[1] >= Z_LINTEL_TOP + 0.10 and Z_LEDGER_TOP <= Z_BRICK_TOP, "ledger sits on the wall posts between the lintels and the plate")
    for m in lt:
        if m.kind == "leanto_rafter":
            front = "front" in m.name
            t_a = (-m.a[1] - FACE_OUT_Y) if front else (-m.a[0] - FACE_OUT_X)
            t_b = (-m.b[1] - FACE_OUT_Y) if front else (-m.b[0] - FACE_OUT_X)
            check(t_b >= LEANTO_RUN_TO_POSTS + BEAM_W / 2, f"{m.name} runs over the veranda beam")
            check(near(t_a, 0.0) or "jack" in m.name, f"{m.name} starts on the ledger")
            if "jack" in m.name:
                on_hip = near((m.a[0]) - (m.a[1]), -1.0, 1e-3)
                check(on_hip, f"{m.name} starts on the hip")
            top = m.a[2] + (m.depth / 2 + LEANTO_PURLIN_T) / _cos(LEANTO_PITCH)
            check(near(top, leanto_z(t_a), 1e-3), f"{m.name} top is one purlin under the sheet plane")
        if m.kind == "leanto_purlin":
            front = "front" in m.name
            t = (-m.a[1] - FACE_OUT_Y) if front else (-m.a[0] - FACE_OUT_X)
            check(near(m.a[2] + (m.depth / 2) / _cos(LEANTO_PITCH), leanto_z(t), 1e-3), f"{m.name} top is on the sheet plane")
            check(near(m.a[0] - m.a[1], -1.0, 1e-3), f"{m.name} starts on the hip")
    hip = next(m for m in lt if m.kind == "hip_rafter")
    check(near(hip.a[0] - hip.a[1], -1.0) and near(hip.b[0] - hip.b[1], -1.0), "hip rafter lies under the hip line")
    t_p1 = LEANTO_RUN_TO_POSTS
    hip_pitch = math.degrees(math.atan(_tan(LEANTO_PITCH) / math.sqrt(2)))
    hip_soffit_p1 = leanto_z(t_p1) - LEANTO_PURLIN_T / _cos(LEANTO_PITCH) - hip.depth / _cos(hip_pitch)
    check(0.0 <= Z_BEAM_TOP - hip_soffit_p1 <= 0.06, f"hip rafter is notched over the beams at P1 ({(Z_BEAM_TOP - hip_soffit_p1) * 1000:.0f} mm)")

    # --- 8. railing -------------------------------------------------------------------------
    runs = deck_edge_runs()
    for edge, segs in runs.items():
        for a, b in zip(segs, segs[1:]):
            check(near(a[3], b[2], 1e-4), f"{edge} edge: {a[1]} ends where {b[1]} starts ({a[3]} / {b[2]})")
    check(near(runs["front"][0][2], -5.075) and near(runs["front"][-1][3], 3.0625), "front edge is tiled from P1 to P5")
    check(near(runs["east"][0][2], -4.075) and near(runs["east"][-1][3], DECK_EDGE_SOUTH_Y), "east edge is tiled from P1 to the south end")
    check(near(runs["west_end"][-1][3], -FACE_OUT_Y), "R5 closes the west end against the front wall")
    opening = next(s for s in runs["front"] if s[0] == "open")
    check(opening[2] <= STAIR_X0 and opening[3] >= STAIR_X1 and (opening[3] - opening[2]) - (STAIR_X1 - STAIR_X0) <= 0.10,
          f"the stair opening ({opening[2]}..{opening[3]}) takes the 1.20 m stairs with under 0.1 m to spare")
    bays = rail_bays()
    check([b.name for b in bays] == [f"R{i}" for i in range(1, 9)], "railing bays R1..R8")
    for b in bays:
        check(near(b.top_z - Z_DECK, 0.95), f"{b.name} top rail is 0.95 above the deck")
        check(0.16 <= b.pitch <= 0.22, f"{b.name} balusters at {b.pitch:.3f} centres (0.20 +-0.04)")
        full_bay = b.span > 1.7
        check(b.balusters == (9 if b.name == "R5" else 8 if full_bay else 2), f"{b.name} has {b.balusters} balusters")
    check(near(Z_BOTTOM_RAIL_SOFFIT - Z_DECK, 0.10) and Z_SILL > Z_RAIL_TOP, "bottom rail clears the deck by 0.10; the rail top is below the window sills")

    # --- 9. stairs --------------------------------------------------------------------------
    levels = [Z_DECK] + [t[0] for t in st["treads"]] + [ground_z(-2.3, STAIR_FOOT_Y)]
    rises = [a - b for a, b in zip(levels, levels[1:])]
    check(len(rises) == 5 and all(near(r, STAIR_RISE) for r in rises), f"five equal risers of 0.150 reach the deck from the ground ({[round(r, 3) for r in rises]})")
    check(near(sum(rises), Z_DECK), "the risers add up to the deck height")
    check(len(st["treads"]) == 4, "four treads")
    noses = [t[1] for t in st["treads"]]
    check(all(near(a - b, STAIR_GOING) for a, b in zip(noses, noses[1:])), "tread nosings are 0.280 apart")
    check(0.0 <= DECK_EDGE_FRONT_Y - st["treads"][0][2] <= 0.03, "the top tread tucks up to the deck edge")
    check(all(near(ground_z(x, y), 0.0) for x in (STAIR_X0, STAIR_X1) for y in (STAIR_FOOT_Y, -5.45)), "the stair foot stands on the level pad")
    for m in st["stringers"]:
        check(STAIR_X0 < m.a[0] < STAIR_X1, f"{m.name} is under the treads")
    check(near(st["pitch_deg"], 28.2, 0.1), "stair pitch is 28 degrees")
    bs = st["back_steps"]
    back_levels = [Z_DECK, bs[0]["top_z"], bs[1]["top_z"], ground_z(-4.1, 3.4)]
    check(all(0.20 <= a - b <= 0.30 for a, b in zip(back_levels, back_levels[1:])), "back steps: three rises of 0.20..0.30")

    # --- 10. tower, dish, panel ---------------------------------------------------------------
    tw = tank_tower()
    check(near(tw["tank"]["rim_z"], 5.15) and near(tw["platform"]["top_z"], 3.95), "tank platform +3.95, rim +5.15")
    check(abs(tw["tank"]["rim_z"] - Z_RIDGE_CAP_TOP) <= 0.05, "tank rim is level with the ridge, as painted")
    for leg in tw["legs"]:
        check(near(leg.b[2], TOWER_LEG_TOP_Z) and leg.a[2] <= ground_z(leg.a[0], leg.a[1]) - 0.6, f"{leg.name} is set in the ground and reaches the bearers")
    check(min(leg.a[0] for leg in tw["legs"]) - TOWER_LEG_DIA / 2 > MAIN_VERGE_X + 1.0, "tower stands clear of the house roof")
    check(all(b.b[2] <= TOWER_LEG_TOP_Z and b.a[2] >= 0.2 - 1e-9 for b in tw["braces"]), "tower braces stay on the legs")
    dp = dish_and_panel()
    check(which_roof(*DISH_FOOT_XY) == "main_front", "dish foot is on the front slope of the main roof")
    check(near(math.sqrt(sum(c * c for c in DISH_NORMAL)), 1.0, 2e-3), "dish normal is a unit vector")
    check(dp["dish"]["foot_angle_iron_x"][0] <= GABLE_FRAME_X <= dp["dish"]["foot_angle_iron_x"][1], "dish foot reaches the end rafter")
    check(which_roof(*SOLAR_PANEL_XY) == "front_leanto", "solar panel lies on the front lean-to")

    # --- 11. props ---------------------------------------------------------------------------
    pr = props()
    keys = [p.key for p in pr]
    check(len(keys) == len(set(keys)), "prop keys are unique")
    check(all(p.owner in OWNERS for p in pr), "every prop has an owner")
    bykey = {p.key: p for p in pr}
    obstacles = [("stump " + s.name, (s.x - s.size / 2, s.y - s.size / 2, s.x + s.size / 2, s.y + s.size / 2)) for s in sts]
    obstacles += [("tower " + leg.name, (leg.a[0] - 0.1, leg.a[1] - 0.1, leg.a[0] + 0.1, leg.a[1] + 0.1)) for leg in tw["legs"]]
    obstacles += [("stairs", (STAIR_X0, STAIR_FOOT_Y - 0.15, STAIR_X1, DECK_EDGE_FRONT_Y))]
    obstacles += [("back step", (-4.35, 2.2, -3.85, 3.15))]
    plinth_box = (-PLINTH_OUT_X, -PLINTH_OUT_Y, PLINTH_OUT_X, PLINTH_OUT_Y)
    deck_boxes = [(DECK_EDGE_EAST_X, DECK_EDGE_FRONT_Y, DECK_EDGE_WEST_X, DECK_INNER_FRONT_Y),
                  (DECK_EDGE_EAST_X, DECK_EDGE_FRONT_Y, DECK_INNER_EAST_X, DECK_EDGE_SOUTH_Y)]
    post_boxes = [(p.name, p.span_x()[0], p.span_y()[0], p.span_x()[1], p.span_y()[1]) for p in vposts.values()]
    for p in pr:
        box = p.aabb()
        if p.rests_on == "ground":
            check(near(p.pos[2], ground_z(p.pos[0], p.pos[1]), 1e-3), f"prop {p.key} stands on the ground")
            check(not _overlap(box, plinth_box), f"prop {p.key} is outside the plinth")
            if not p.leaning:
                check(not any(_overlap(box, d) for d in deck_boxes), f"prop {p.key} is not under the deck")
            for name, ob in obstacles:
                check(not _overlap(box, ob), f"prop {p.key} clears {name}")
        elif p.rests_on == "deck":
            check(near(p.pos[2], Z_DECK), f"prop {p.key} stands on the deck")
            corners = ((box[0], box[1]), (box[2], box[1]), (box[0], box[3]), (box[2], box[3]))
            check(all(on_deck(cx, cy, 0.0) for cx, cy in corners) or p.leaning, f"prop {p.key} footprint is on the deck")
            check(box[0] >= VERANDA_POST_LINE_X + 0.06 and box[1] >= VERANDA_POST_LINE_Y + 0.06 and box[2] <= 3.0 - 0.06,
                  f"prop {p.key} is inside the railing")
            for name, x0, y0, x1, y1 in post_boxes:
                check(not _overlap(box, (x0, y0, x1, y1)), f"prop {p.key} clears {name}")
        elif p.rests_on == "under_deck":
            check(any(d[0] <= box[0] and box[2] <= d[2] and d[1] <= box[1] and box[3] <= d[3] for d in deck_boxes) and p.size[2] <= Z_BEARER_TOP - 0.05,
                  f"prop {p.key} fits under the deck")
            for name, ob in obstacles:
                check(not _overlap(box, ob), f"prop {p.key} clears {name}")
        elif p.rests_on == "floor":
            check(box[0] >= -FACE_IN_X and box[2] <= FACE_IN_X and box[1] >= -FACE_IN_Y and box[3] <= FACE_IN_Y, f"prop {p.key} is inside the room")
        elif p.rests_on.startswith("roof:"):
            check(which_roof(p.pos[0], p.pos[1]) == p.rests_on[5:] and near(p.pos[2], roof_z(p.pos[0], p.pos[1]) + _CREST, 1e-3),
                  f"prop {p.key} sits on the crests of {p.rests_on[5:]}")
        elif p.rests_on.startswith("on:") and p.rests_on[3:] in bykey:
            par = bykey[p.rests_on[3:]]
            pb = par.aabb()
            check(p.leaning or (pb[0] - 1e-6 <= box[0] and box[2] <= pb[2] + 1e-6 and pb[1] - 1e-6 <= box[1] and box[3] <= pb[3] + 1e-6),
                  f"prop {p.key} fits on top of {par.key}")
            check(near(p.pos[2], par.pos[2] + par.size[2]), f"prop {p.key} stands on the top of {par.key}")
    groups: Dict[str, List[Prop]] = {}
    for p in pr:
        cls = p.rests_on if p.rests_on.startswith("on:") else p.rests_on.split(":")[0]
        groups.setdefault(cls, []).append(p)
    table = bykey["table"]
    for cls, members in groups.items():
        if cls in ("hang", "wall"):
            continue
        for i, a in enumerate(members):
            for b in members[i + 1:]:
                if {a.key, b.key} & {"axe", "tap_basin"}:
                    continue
                if (a.key == "table" and b.number == 6) or (b.key == "table" and a.number == 6):
                    continue          # the things under the table are checked against it below
                if a.round and b.round:
                    hit = math.dist(a.pos[:2], b.pos[:2]) < a.radius + b.radius - 0.005
                else:
                    hit = _overlap(a.aabb(), b.aabb())
                check(not hit, f"props {a.key} and {b.key} do not overlap")
    for p in pr:
        if p.number == 6:
            tb = table.aabb()
            b = p.aabb()
            inside = tb[1] <= b[1] and b[3] <= tb[3] and b[2] <= tb[2] + 1e-6 and (b[0] >= tb[0] - 1e-6 or p.key == "sandals")
            check(inside and p.size[2] <= TABLE_SIZE[2] - 0.04, f"prop {p.key} fits under the table")
    check(-FACE_OUT_X - 0.08 <= table.aabb()[2] <= DECK_INNER_EAST_X, "table stands on the boards, 50..80 mm off the poster wall")
    drum = bykey["blue_rain_drum"]
    check(abs(-5.50 - drum.pos[0]) < DRUM_DIA / 2 - 0.05 and drum.pos[0] + DRUM_DIA / 2 < DECK_EDGE_EAST_X - 0.1, "gutter outlet (X -5.50) falls inside the blue drum, which clears the deck")
    check(drum.pos[0] - DRUM_DIA / 2 <= EAST_LEANTO_EAVE_X <= drum.pos[0] + DRUM_DIA / 2, "the east eave drips into the blue drum")
    for k in ("grey_drum_1", "grey_drum_2"):
        check(bykey[k].pos[1] + DRUM_DIA / 2 <= FRONT_LEANTO_EAVE_Y + 0.01, f"{k} stands under the front eave drip line")
    posts_e = posters()
    w3, w4 = OPENINGS_BY_ID["W3"], OPENINGS_BY_ID["W4"]
    for q in posts_e:
        check(w3.u1 <= q["y"][0] and q["y"][1] <= w4.u0, f"{q['key']} is on the wall between W3 and W4")
    check(posts_e[0]["z"][0] >= Z_DECK + TABLE_SIZE[2] and posts_e[1]["z"][0] >= Z_DECK + TABLE_SIZE[2], "posters 1 and 2 start above the table top")
    numbers = {p.number for p in pr}
    check(all(n in numbers for n in (1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 14, 15, 18, 19, 21, 22, 23, 24, 25, 27, 28)), "every prop row of section 4 has an anchor")

    # --- 12. environment ------------------------------------------------------------------------
    for t in TREES:
        check(which_roof(t.x, t.y) is None and not on_deck(t.x, t.y), f"tree {t.key} stands clear of the building")
        if t.kind == "umbrella thorn":
            check(abs(t.y) - t.crown_dia / 2 >= MAIN_EAVE_BACK_Y + 0.5, f"{t.key} crown stays clear of the roof")
    for x, y, d in ALOES + LOOSE_STONES:
        box = (x - d / 2, y - d / 2, x + d / 2, y + d / 2)
        check(not any(_overlap(box, dk) for dk in deck_boxes) and not any(_overlap(box, ob) for _, ob in obstacles), f"plant/stone at ({x}, {y}) is clear of the deck and stairs")
        check(not any(_overlap(box, q.aabb()) for q in pr if q.rests_on == "ground"), f"plant/stone at ({x}, {y}) is clear of the props")
    for i, (x, y, h) in enumerate(SMALL_ACACIAS):
        r = math.hypot(x, y)
        check(30.0 <= r <= 200.0 and 2.5 <= h <= 6.0, f"small acacia {i + 1} is 30..200 m out and 2.5..6 m tall")
        u, v, depth = HERO_CAMERA.project((x, y, Z_YARD_FAR + h / 2))
        if i < 3:
            check(0.0 < u < 0.10 and depth > 0, f"small acacia {i + 1} shows in the left tenth of the hero frame (u {u})")
        elif i < 7:
            check(0.90 < u < 1.0 and depth > 0, f"small acacia {i + 1} shows in the right tenth of the hero frame (u {u})")
    u, v, depth = HERO_CAMERA.project(OUTCROP["centre"] + (2.0,))
    check(0.90 < u < 1.0, f"the granite outcrop shows at the right edge of the hero frame (u {u})")
    yd = yard()
    check(yd["drip_trenches"]["front_leanto"][0][1] == FRONT_LEANTO_EAVE_Y, "front drip trench is under the eave edge")
    check(near(ground_z(0, 0), 0.0) and near(ground_z(-13.5, -15.0), Z_YARD_FAR) and near(ground_z(PAD_X1 + 2.0, 0), -0.05), "ground: level pad, 1:40 fall, -0.15 beyond 6 m")

    # --- 13. sun ---------------------------------------------------------------------------------
    check(near(math.sqrt(sum(c * c for c in SUN_VECTOR)), 1.0, 1e-3), "sun vector is a unit vector")
    check(all(near(a, b, 1e-3) for a, b in zip(SUN_VECTOR, (0.441, -0.765, 0.469))), "sun vector is (0.441, -0.765, 0.469)")
    rx, _, rz = (math.radians(a) for a in SUN_ROTATION_EULER_DEG)
    lamp = (-math.sin(rx) * math.sin(rz), math.sin(rx) * math.cos(rz), -math.cos(rx))     # the lamp's local -Z in world space
    check(all(near(a, -b, 1e-3) for a, b in zip(lamp, SUN_VECTOR)), "Blender sun euler (62, 0, 30) shines along minus the sun vector")
    sx, sy = shadow_on_ground((0.0, 0.0, 1.0))
    check(near(math.hypot(sx, sy), 1.88, 5e-3) and near(sx / math.hypot(sx, sy), -0.5, 5e-3) and near(sy / math.hypot(sx, sy), 0.866, 5e-3),
          "a 1 m pole throws a 1.88 m shadow toward (-0.50, +0.87)")
    sl = sun_line_on_front_wall()
    check(Z_FLOOR + 0.8 <= sl <= Z_FLOOR + 1.05, f"the sun band reaches 0.8..1.05 m up the front wall (Z {sl})")

    # --- 14. cameras -----------------------------------------------------------------------------
    for name, cam in CAMERAS.items():
        e, b = cam.rotation_euler_deg, BIBLE_EULER[name]
        check(abs(e[0] - b[0]) <= 0.15 and abs((e[2] - b[2] + 180) % 360 - 180) <= 0.15, f"{name} euler {e} matches the art bible {b}")
        check(cam.resolution == (1920, 1080) and cam.sensor_mm == 36.0, f"{name} is 1920 x 1080 on a 36 mm sensor")
        check(cam.pos[2] - ground_z(cam.pos[0], cam.pos[1]) >= 0.4, f"{name} is above the ground")
        cx, cy = TOWER_CENTRE
        inside = abs(cam.pos[0] - cx) <= TOWER_HALF_BASE + 0.15 and abs(cam.pos[1] - cy) <= TOWER_HALF_BASE + 0.15 - (0.07 if name == "S4a" else 0.0)
        check(not inside, f"{name} is outside the tank tower")
        check(which_roof(cam.pos[0], cam.pos[1]) is None and not on_deck(cam.pos[0], cam.pos[1]), f"{name} is outside the building")
    hero = HERO_CAMERA
    extremes = {f"roof corner {c}": c for pln in planes.values() for c in pln.corners}
    extremes.update({"ridge cap east": (-MAIN_VERGE_X, 0, Z_RIDGE_CAP_TOP), "ridge cap west": (MAIN_VERGE_X, 0, Z_RIDGE_CAP_TOP)})
    extremes.update({f"deck corner {i}": (x, y, Z_DECK) for i, (x, y) in enumerate(((DECK_EDGE_EAST_X, DECK_EDGE_FRONT_Y), (DECK_EDGE_WEST_X, DECK_EDGE_FRONT_Y), (DECK_EDGE_EAST_X, DECK_EDGE_SOUTH_Y)))})
    extremes.update({f"stump foot {s.name}": (s.x, s.y, 0.0) for s in sts if s.name.startswith("S_P")})
    extremes.update({"stair foot E": (STAIR_X0, STAIR_FOOT_Y, 0.0), "stair foot W": (STAIR_X1, STAIR_FOOT_Y, 0.0)})
    extremes.update({"tank lid apex": (6, -2, tw["tank"]["lid_apex_z"]), "tank west side": (6 + TANK_DIA / 2, -2, TANK_RIM_Z)})
    extremes.update({f"tower foot {leg.name}": (leg.a[0], leg.a[1], ground_z(leg.a[0], leg.a[1])) for leg in tw["legs"]})
    dc = dp["dish"]["centre"]
    extremes.update({"dish top": (dc[0], dc[1], dc[2] + DISH_DIA / 2), "grey drum 2": (2.25 + DRUM_DIA / 2, -4.75, 0.0),
                     "plinth corner SW": (PLINTH_OUT_X, PLINTH_OUT_Y, 0.0)})
    worst = (1.0, "")
    for name, pt in extremes.items():
        u, v, depth = hero.project(pt)
        margin = min(u, 1 - u, v, 1 - v)
        worst = min(worst, (margin, name))
        check(depth > 0 and margin >= 0.03, f"hero camera sees {name} (u {u}, v {v})")
    rms = hero_fit_rms()
    check(rms <= 25.0, f"hero camera still fits the concept landmarks ({rms} px RMS at the concept's size; 24.3 before the amendment)")
    horizon_v = 0.5 + (hero.focal_mm / hero.sensor_mm) * math.tan(math.radians(hero.rotation_euler_deg[0] - 90.0)) * (1920 / 1080)
    check(near(horizon_v, 0.565, 0.01), f"hero horizon at v 0.56 ({horizon_v:.3f})")
    for name, (eu, ev) in HERO_EXPECTED.items():
        u, v, _ = hero.project(hero_frame_features()[name])
        check(abs(u - eu) <= 0.006 and abs(v - ev) <= 0.006, f"hero frame: {name} at ({u:.3f}, {v:.3f}), recorded ({eu}, {ev})")
    s2 = CAMERAS["S2"]
    for name, pt in (("ridge cap west", (MAIN_VERGE_X, 0, Z_RIDGE_CAP_TOP)), ("tank centre", (6, -2, TANK_BASE_Z + TANK_HEIGHT / 2)),
                     ("tower foot", (6.9, -2.9, ground_z(6.9, -2.9))), ("house east end", (-FACE_OUT_X, -FACE_OUT_Y, Z_FLOOR))):
        u, v, depth = s2.project(pt)
        check(0.02 <= u <= 0.98 and 0.02 <= v <= 0.98, f"S2 sees {name} (u {u}, v {v})")
    s5 = CAMERAS["S5"]
    for name, pt in (("ridge cap east", (-MAIN_VERGE_X, 0, Z_RIDGE_CAP_TOP)), ("back eave west", (MAIN_VERGE_X, MAIN_EAVE_BACK_Y, Z_MAIN_EAVE_BACK)),
                     ("plinth foot", (-PLINTH_OUT_X, PLINTH_OUT_Y, 0.0)), ("hearth", (1.0, 5.2, 0.0))):
        u, v, depth = s5.project(pt)
        check(0.02 <= u <= 0.98 and 0.02 <= v <= 0.98, f"S5 sees {name} (u {u}, v {v})")

    # --- 15. ownership -----------------------------------------------------------------------------
    members = plates_and_ties() + rafters_main() + purlins_main() + list(beams.values()) + lt + list(frame.values()) + st["stringers"]
    names = [m.name for m in members] + [m.name for grp in ("legs", "bearers", "joists", "girts", "braces") for m in tw[grp]]
    check(len(names) == len(set(names)), "member names are unique")
    check(all(m.owner == TIMBER for m in members), "every house and veranda timber belongs to the timber module")
    check(all(m.owner == PROPS for grp in ("legs", "bearers", "joists", "girts", "braces") for m in tw[grp]), "the tower belongs to props")
    check(all(o.lintel["owner"] == WALLS for o in OPENINGS_BY_ID.values()), "lintels belong to walls")

    if verbose:
        print(f"self-check: {passed[0]} checks passed, {len(fails)} failed"
              + (f"; tightest hero-frame margin {worst[0]:.3f} at {worst[1]}" if not fails else ""))
        for f in fails:
            print("  FAIL:", f)
    return fails


def _segments_cross(m: Member, b: Member) -> bool:
    """True if the plan projections of a joist and a bearer cross (the joist rests on the bearer)."""
    if abs(m.a[0] - m.b[0]) < 1e-9:           # joist along Y
        if abs(b.a[1] - b.b[1]) > 1e-9:
            return False
        x, y = m.a[0], b.a[1]
        return min(m.a[1], m.b[1]) - 0.05 <= y <= max(m.a[1], m.b[1]) + 0.05 and min(b.a[0], b.b[0]) - 0.03 <= x <= max(b.a[0], b.b[0]) + 0.03
    if abs(b.a[0] - b.b[0]) > 1e-9:           # joist along X needs a bearer along Y
        return False
    x, y = b.a[0], m.a[1]
    return min(m.a[0], m.b[0]) - 0.05 <= x <= max(m.a[0], m.b[0]) + 0.05 and min(b.a[1], b.b[1]) - 0.03 <= y <= max(b.a[1], b.b[1]) + 0.03


# Where the art bible's table of hero-frame positions lands with the amended heights (u, v from
# the top-left). The self-check recomputes these; a change here means the hero frame moved.
HERO_EXPECTED: Dict[str, Vec2] = {
    "P1 base": (0.395, 0.806), "P1 top": (0.396, 0.422), "ground under P1": (0.395, 0.941),
    "gable apex": (0.298, 0.145), "ridge, west end": (0.660, 0.232), "P5 base": (0.855, 0.739),
    "P8 base": (0.116, 0.747), "stair head": (0.592, 0.779), "stair foot": (0.674, 0.919),
    "D1 centre": (0.605, 0.605), "W1 centre": (0.521, 0.537), "W2 centre": (0.705, 0.540),
    "W3 centre": (0.369, 0.536), "W4 centre": (0.273, 0.539), "tank centre": (0.854, 0.296),
    "tower foot": (0.856, 0.800), "dish": (0.729, 0.272), "blue rain drum": (0.166, 0.821),
    "grey drums": (0.853, 0.794), "T1 trunk": (0.089, 0.791), "T1 crown top": (0.092, 0.085),
    "T2 trunk": (0.405, 0.711), "T2 crown top": (0.406, 0.032),
}


def print_summary() -> None:
    """Print the key numbers of the blueprint."""
    def row(label, value):
        print(f"  {label:<46s} {value}")
    print("HOMESTEAD BLUEPRINT (metres; front -Y, east -X, west +X, back +Y)")
    print("Levels")
    for label, z in (("plinth footing", Z_FOOTING), ("stump tops / bearer soffit", Z_STUMP_TOP), ("bearer top / post feet", Z_BEARER_TOP),
                     ("deck", Z_DECK), ("floor, plinth top, threshold", Z_FLOOR), ("rail top", Z_RAIL_TOP), ("sills W1..W4", Z_SILL),
                     ("heads of all openings", Z_HEAD), ("veranda beam soffit", Z_BEAM_SOFFIT), ("lintel top", Z_LINTEL_TOP),
                     ("veranda beam top", Z_BEAM_TOP), ("lean-to eave edge (sheet plane)", Z_LEANTO_EAVE),
                     ("lean-to sheet plane over the posts", Z_LEANTO_AT_POSTS), ("ledger top", Z_LEDGER_TOP),
                     ("brick top / plate soffit", Z_BRICK_TOP), ("lean-to sheet plane at the wall", LEANTO_Z_AT_WALL),
                     ("main eave, back", Z_MAIN_EAVE_BACK), ("plate top", Z_PLATE_TOP), ("main eave, front", Z_MAIN_EAVE_FRONT),
                     ("tank platform", TOWER_PLATFORM_Z), ("main sheet plane over the wall centreline", MAIN_Z_AT_CENTRELINE),
                     ("attic sill rail", ATTIC_SILL_Z), ("ridge apex (sheet plane)", Z_RIDGE_APEX),
                     ("ridge cap top", Z_RIDGE_CAP_TOP), ("tank rim", TANK_RIM_Z)):
        row(label, f"{z:+.3f}")
    print("House")
    row("wall centrelines", f"X +-{HOUSE_HALF_X}, Y +-{HOUSE_HALF_Y}; wall {WALL_T:.2f} = {RENDER_T} + {BRICK_T} + {RENDER_T}")
    row("outer render face (reference planes)", f"|X| = {FACE_OUT_X}, |Y| = {FACE_OUT_Y}")
    row("storey", f"{BRICK_HEIGHT} m brick in {BRICK_COURSES} courses of {BRICK_COURSE * 1000:.1f} mm")
    for o in OPENINGS_BY_ID.values():
        row(f"{o.id} ({o.wall})", f"{o.u0:+.2f}..{o.u1:+.2f}, sill {o.sill_z:+.2f}, head {o.head_z:+.2f}  [{o.width} x {o.height}] {o.kind}")
    print("Roof")
    row("main roof", f"{MAIN_PITCH} deg, slopes {MAIN_FRONT_SLOPE:.3f} front / {MAIN_BACK_SLOPE:.3f} back, rafter seat {main_birdsmouth() * 1000:.0f} mm")
    row("lean-tos", f"{LEANTO_PITCH} deg, slope {LEANTO_SLOPE:.3f}, rafter seat on beam {leanto_birdsmouth() * 1000:.0f} mm")
    row("step under the main front eave", f"{Z_MAIN_EAVE_FRONT - front_leanto_z(MAIN_EAVE_FRONT_Y):.3f}")
    row("hip", f"{HIP_TOP} -> {HIP_FOOT}")
    for name in roof_planes():
        cols = sheet_columns(name)
        row(f"sheets, {name}", f"{len(cols)} columns, {sum(len(c.rows) for c in cols)} sheets")
    print("Veranda")
    row("headroom / rail", f"{VERANDA_HEADROOM} / {Z_RAIL_TOP - Z_DECK:.2f}")
    row("posts", ", ".join(f"{p.name}({p.x:g},{p.y:g})" for p in veranda_posts()))
    row("supports", f"{len(stumps())} ({sum(s.kind == 'log' for s in stumps())} logs, {sum(s.kind == 'pier' for s in stumps())} stone piers)")
    row("railing bays", ", ".join(f"{b.name}:{b.balusters}@{b.pitch:.3f}" for b in rail_bays()))
    st = stairs()
    row("stairs", f"X {STAIR_X0}..{STAIR_X1}, {STAIR_RISERS} x {STAIR_RISE}, going {STAIR_GOING}, pitch {st['pitch_deg']} deg")
    counts: Dict[str, int] = {}
    for m in plates_and_ties() + rafters_main() + purlins_main() + veranda_beams() + leanto_timber() + deck_frame() + st["stringers"]:
        counts[m.kind] = counts.get(m.kind, 0) + 1
    row("timber members", ", ".join(f"{k} {n}" for k, n in sorted(counts.items())))
    print("Site")
    tw = tank_tower()
    row("tank tower", f"centre {TOWER_CENTRE}, platform {TOWER_PLATFORM_Z:+.2f}, tank {TANK_DIA} x {TANK_HEIGHT}, lid apex {tw['tank']['lid_apex_z']:+.2f}")
    row("dish centre", str(dish_and_panel()["dish"]["centre"]))
    row("solar panel", str(dish_and_panel()["panel"]["centre"]))
    row("props / posters / trees", f"{len(props())} / {len(posters())} / {len(TREES)} + {len(SMALL_ACACIAS)} small acacias")
    print("Sun")
    row("vector to the sun", f"{SUN_VECTOR}, lamp euler {SUN_ROTATION_EULER_DEG} deg")
    row("1 m pole shadow", f"{math.hypot(*shadow_on_ground((0, 0, 1))):.2f} m to {shadow_on_ground((0, 0, 1))}")
    row("sun line on the front wall", f"{sun_line_on_front_wall():+.3f} ({sun_line_on_front_wall() - Z_FLOOR:.2f} above the floor)")
    print("Cameras")
    for c in CAMERAS.values():
        row(f"{c.name} {c.title}", f"{c.pos} -> {c.aim}, {c.focal_mm:g} mm f/{c.fstop:g}, euler {c.rotation_euler_deg}")
    row("hero fit to the concept landmarks", f"{hero_fit_rms()} px RMS at 1516 x 876")
    print("Hero frame (u, v from the top-left)")
    for name, pt in hero_frame_features().items():
        u, v, _ = HERO_CAMERA.project(pt)
        row(name, f"{u:.3f}, {v:.3f}")


def main(argv: Sequence[str]) -> int:
    print_summary()
    fails = self_check(verbose=True)
    if "--plot" in argv:
        out_dir = argv[argv.index("--plot") + 1]
        import layout_plot
        for path in layout_plot.write_plots(out_dir):
            print("wrote", path)
    assert not fails, f"{len(fails)} blueprint checks failed"
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
