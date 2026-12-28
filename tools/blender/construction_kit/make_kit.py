"""
The construction kit: modular building pieces on a 2 m grid, written to
sandbox/assets/models/kit/ (one glTF per piece: <piece>_LOD0/1/2, <piece>_COL,
SNAP / EXCL markers), prefabs/kit/, materials/kit_*.material and
models/kit/construction_kit.blend.

    python3 tools/blender/construction_kit/make_kit.py      (pip install bpy; after the outpost kit's make_textures.py)

Foundations and floors, timber framing, walls in four materials (mud brick,
plaster, timber boards, corrugated iron), roofs, openings, veranda parts, a
fence, a few details. Buildings are put together from them like the pieces of
a toy: tools/blender/construction_kit/make_scene.py builds a homestead.

The grid (Blender axes: x right, y back, z up; a piece's front faces -y):
  - A cell is 2 x 2 m. Foundations, floors and roofs are centred on a cell.
  - Walls stand on a cell's edge: 2 m along x, centred on y = 0, outside
    towards -y. Posts stand on the cells' corners and cover the walls' ends.
  - A storey is 2.5 m. A piece's origin is at the level it stands on:
    foundations hang below it (their top is the floor level), walls rise from
    it, roofs and beams sit on the wall tops (floor level + 2.5).
  - Roofs pitch 1 in 2: a slope piece rises 1 m over its 2 m, the ridge piece
    0.5 m to its middle.

The mesh builder, the timber / tin / plank materials and their painting are
the outpost kit's (tools/blender/outpost_kit/make_kit.py). Masonry is drawn by
sandbox/shaders/masonry.frag, which lays its blocks out in world space: the
walls need no UVs and continue each other across pieces.
"""
import json
import math
import os
import random
import sys

import bpy
from mathutils import Matrix, Vector

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "outpost_kit"))
import make_kit as ok  # noqa: E402
from make_kit import P, Builder, CLEAN, WOOD, WOOD_TINTS, TIN_TINTS, ROOF_TINTS, Top, grimy, lerp  # noqa: E402

ASSETS = ok.ASSETS
MODELS = os.path.join(ASSETS, "models", "kit")
PREFABS = os.path.join(ASSETS, "prefabs", "kit")
G = 2.0        # the grid
H = 2.5        # a storey
FOUND = 0.5    # a foundation's height above the ground
MASONRY_T = 0.26
FRAME_T = 0.1

# Masonry materials: materials/kit_<name>.material for sandbox/shaders/masonry.frag.
#   name: (block albedo, normal, render albedo or None, params 4-9, roughness, colour in the .blend)
MASONRY = {
    # Sun-dried mud blocks, a thin mud render still on a third of the wall.
    "kit_mud": ("mud", "mud", "mud_render", [
        [0.5, 0.25, 0.02, 0.016], [1.55, 1.08, 0.74, 0.6], [0.3, 0.18, 0.1, 0.97], [1.2, 0.9, 0.66, 0.3],
        [0.34, 0.17, 0.09, 1.0], [0.5, 0.01, 0.6, 0.93]], 0.93, (0.5, 0.26, 0.11)),
    # The same wall under lime plaster, most of it still on.
    "kit_plaster": ("mud", "mud", "plaster", [
        [0.5, 0.25, 0.02, 0.016], [1.45, 1.05, 0.76, 0.6], [0.3, 0.18, 0.1, 0.97], [1.0, 0.97, 0.9, 0.86],
        [0.34, 0.17, 0.09, 1.0], [0.5, 0.012, 0.6, 0.85]], 0.93, (0.75, 0.72, 0.65)),
    # Rough stone in mud mortar: foundations.
    "kit_stone": ("concrete", "mud", None, [
        [0.42, 0.22, 0.03, 0.022], [0.8, 0.74, 0.68, 0.8], [0.17, 0.11, 0.07, 0.97], [1.0, 1.0, 1.0, 0.0],
        [0.34, 0.17, 0.09, 1.0], [0.6, 0.0, 1.0, 0.9]], 0.9, (0.4, 0.34, 0.27)),
}
for _name in MASONRY:
    ok.TILE_METRES[_name] = (1024, 1.0, 1.0)

# Wall materials: name -> (kind, material, thickness)
WALLS = {
    "mud": ("masonry", "kit_mud", MASONRY_T),
    "plaster": ("masonry", "kit_plaster", MASONRY_T),
    "timber": ("boards", "planks", FRAME_T),
    "tin": ("sheets", "tin", FRAME_T),
}
WALL_TITLES = {"mud": "mud brick", "plaster": "plaster", "timber": "timber", "tin": "corrugated iron"}
PAINT = P(0.0, 0.12)     # masonry: a little of the render knocked off everywhere, more near the ground
TIMBER = P(0.08, 0.25)
DOOR = (-0.5, 0.5, 0.0, 2.1)        # openings of the door / window walls: x0, x1, z0, z1
WINDOW = (-0.5, 0.5, 0.9, 2.15)


def seed_of(*parts):
    return sum((i + 1) * ord(c) for i, c in enumerate("/".join(str(p) for p in parts))) % 100000


# =============================================================================
# Walls
# =============================================================================

def panel(b, lod, kind, mat, t, outline, rng, both=False):
    """A wall panel that isn't a rectangle (gables): `outline` is its (x, z)
    corners counter-clockwise seen from outside (-y). Masonry: a slab. Framed
    walls: cladding outside (and inside with `both`), over studs."""
    if lod == "col":
        xs, zs = [p[0] for p in outline], [p[1] for p in outline]
        b.box((min(xs), -max(t, 0.14) / 2, min(zs)), (max(xs), max(t, 0.14) / 2, max(zs) * 0.75 + min(zs) * 0.25), "concrete")
        return
    paint = PAINT if kind == "masonry" else rng.choice(WOOD_TINTS if kind == "boards" else TIN_TINTS)
    front = -t / 2
    b.poly([(x, front, z) for x, z in outline], mat, paint)
    if lod == 2:
        return
    if kind == "masonry" or both:
        back = t / 2
        b.poly([(x, back, z) for x, z in reversed(outline)], mat, grimy(paint, 0.8))
        if kind == "masonry":
            for (x0, z0), (x1, z1) in zip(outline, outline[1:] + outline[:1]):
                if abs(z0) < 1e-6 and abs(z1) < 1e-6:
                    continue  # the bottom edge
                b.poly([(x0, front, z0), (x0, back, z0), (x1, back, z1), (x1, front, z1)], mat, paint)
    else:
        b.poly([(x, front + 0.02, z) for x, z in reversed(outline)], mat, grimy(paint, 0.7))


def wall_piece(lod, material, width=G, height=H, openings=(), cap=False):
    """A rectangular wall: `width` along x, outside towards -y."""
    kind, mat, t = WALLS[material]
    b = Builder()
    rng = random.Random(seed_of(material, width, height, len(openings)))
    opens = [(x0 + width / 2, x1 + width / 2, z0, z1) for (x0, x1, z0, z1) in openings]
    top = Top((0, height), (width, height))
    p = (-width / 2, -t / 2, 0)
    if lod == "col":
        ok.wall_collision(b, (-width / 2, 0, 0), (1, 0), width, top, opens, max(0.14, t))
        return b
    if kind == "masonry":
        ok.wall(b, lod, rng, p, (1, 0), width, top, mat, opens, t, 0.0, [PAINT])
        if lod < 2:  # the ends and the top (a wall can stand free)
            for x, sgn in ((-width / 2, -1), (width / 2, 1)):
                pts = [(x, -t / 2, 0), (x, t / 2, 0), (x, t / 2, height), (x, -t / 2, height)]
                b.poly(pts if sgn > 0 else list(reversed(pts)), mat, PAINT)
            b.poly([(-width / 2, -t / 2, height), (width / 2, -t / 2, height), (width / 2, t / 2, height), (-width / 2, t / 2, height)], mat, PAINT)
        if cap and lod < 2:  # a low wall's coping: flat stones laid across it
            n = 5 if lod == 0 else 1
            for i in range(n):
                x0, x1 = lerp(-width / 2, width / 2, i / n) + 0.01, lerp(-width / 2, width / 2, (i + 1) / n) - 0.01
                b.box((x0, -t / 2 - 0.04, height), (x1, t / 2 + 0.04, height + 0.06 + rng.uniform(0, 0.02)), "kit_stone", P(0.1), skip="-z")
    else:
        boards = kind == "boards"
        ok.wall(b, lod, rng, p, (1, 0), width, top, mat, opens, 0.025 if boards else 0.02, 0.22 if boards else 0.8,
                WOOD_TINTS if boards else TIN_TINTS, patches=not boards)
        if lod == 0:
            ok.studs(b, p, (1, 0), width, top, opens, 0.025)
        if lod < 2:  # sole and head plates
            for z in (0.04, height - 0.04):
                gaps = [o for o in opens if o[2] < z < o[3]]
                runs, at = [], 0.0
                for o in sorted(gaps):
                    runs.append((at, o[0]))
                    at = o[1]
                runs.append((at, width))
                for a, c in runs:
                    if c - a > 0.05:
                        b.box((a - width / 2, -t / 2 + 0.025, z - 0.04), (c - width / 2, t / 2, z + 0.04), "timber", TIMBER, grain=0, skip="-y")
    if lod == 0:
        for (s0, s1, z0, z1) in opens:
            ok.frame(b, p, (1, 0), s0, s1, z0, z1, depth=t + 0.05, sill=z0 > 0.1, inset=t / 2 if kind == "masonry" else 0.03, col=TIMBER)
    return b


def gable_piece(lod, material, heights, mirror=False):
    """The wall under a roof's end, standing on the wall top: `heights` are its
    top at x = -1, 0 and 1 (m). A barge board follows the roof outside."""
    kind, mat, t = WALLS[material]
    b = Builder()
    rng = random.Random(seed_of(material, *heights))
    h = list(reversed(heights)) if mirror else list(heights)
    outline = [(-1.0, 0.0), (1.0, 0.0)]
    for x, z in ((1.0, h[2]), (0.0, h[1]), (-1.0, h[0])):
        if z > 1e-6:
            outline.append((x, z))
    panel(b, lod, kind, mat, t, outline, rng)
    if lod == "col" or lod == 2:
        return b
    for (x0, z0), (x1, z1) in (((-1.0, h[0]), (0.0, h[1])), ((0.0, h[1]), (1.0, h[2]))):
        b.beam((x0, -t / 2 - 0.02, z0 - 0.05), (x1, -t / 2 - 0.02, z1 - 0.05), 0.03, 0.16, "planks", P(0.05, 0.3))
        if lod == 0 and kind != "masonry":
            b.beam((x0, 0.0, z0 - 0.1), (x1, 0.0, z1 - 0.1), 0.05, 0.075, "timber", TIMBER)
    return b


def corner_piece(lod, material):
    """A masonry corner: a pier a little wider than the walls that meet in it."""
    _, mat, t = WALLS[material]
    b = Builder()
    r = t / 2 + 0.05
    if lod == "col":
        b.box((-r, -r, -0.3), (r, r, H), "concrete")
        return b
    b.box((-r, -r, 0.0), (r, r, H), mat, PAINT, skip="-z" if lod < 2 else "-z+z")
    return b


# =============================================================================
# Foundations, floors, framing
# =============================================================================

def foundation(lod, height=FOUND):
    b = Builder()
    if lod == "col":
        b.box((-1, -1, -height - 0.3), (1, 1, 0), "concrete")
        return b
    b.box((-1, -1, -height - 0.3), (1, 1, 0), "kit_stone", P(0.05), skip="-z")
    return b


def floor_tile(lod):
    """Stone flags bedded in mud."""
    b = Builder()
    rng = random.Random(5)
    if lod == "col":
        b.box((-1, -1, 0), (1, 1, 0.06), "concrete")
        return b
    if lod == 0:
        b.box((-1, -1, 0), (1, 1, 0.035), "kit_stone", P(0.3), skip="-z")
        for i in range(3):
            for j in range(3):
                x0, y0 = -1 + i * G / 3 + 0.012, -1 + j * G / 3 + 0.012
                b.box((x0, y0, 0.03), (x0 + G / 3 - 0.024, y0 + G / 3 - 0.024, 0.055 + rng.uniform(0, 0.01)), "concrete", P(rng.uniform(0.1, 0.35)), skip="-z")
    else:
        b.box((-1, -1, 0), (1, 1, 0.06), "concrete", P(0.25), skip="-z")
    return b


def deck(b, lod, rng, x0, y0, x1, y1, z, along_x=True):
    """Floor boards (their tops at z), each its own shade, gaps between them."""
    if lod == "col":
        b.box((x0, y0, z - 0.04), (x1, y1, z), "concrete")
        return
    if lod != 0:
        b.box((x0, y0, z - 0.04), (x1, y1, z), "planks", WOOD, grain=0 if along_x else 1, skip="-z" if lod == 2 else "")
        return
    span = (y1 - y0) if along_x else (x1 - x0)
    n = max(1, round(span / 0.2))
    for i in range(n):
        a, c = i * span / n + 0.004, (i + 1) * span / n - 0.004
        lift = rng.uniform(0.0, 0.006)
        if along_x:
            b.box((x0, y0 + a, z - 0.04), (x1, y0 + c, z + lift), "planks", rng.choice(WOOD_TINTS), grain=0, uv_off=(rng.random(), rng.random()))
        else:
            b.box((x0 + a, y0, z - 0.04), (x0 + c, y1, z + lift), "planks", rng.choice(WOOD_TINTS), grain=1, uv_off=(rng.random(), rng.random()))


def floor_wood(lod):
    """Boards on joists."""
    b = Builder()
    rng = random.Random(7)
    deck(b, lod, rng, -1, -1, 1, 1, 0.05)
    return b


def veranda_floor(lod):
    """A deck at floor level on its own posts and bearers (it needs no foundation)."""
    b = Builder()
    rng = random.Random(9)
    deck(b, lod, rng, -1, -1, 1, 1, 0.05, along_x=False)
    if lod == "col":
        return b
    for sx in (-1, 1):
        for sy in (-1, 1):
            x, y = sx * 0.9, sy * 0.9
            if lod == 2:
                b.box((x - 0.07, y - 0.07, -FOUND - 0.3), (x + 0.07, y + 0.07, 0.0), "timber", TIMBER, skip="+z-z")
            else:
                b.beam((x, y, -FOUND - 0.3), (x, y, -0.12), 0.14, 0.14, "timber", TIMBER, skip="+z-z")
    if lod < 2:
        for y in (-0.9, 0.0, 0.9):
            b.beam((-1, y, -0.07), (1, y, -0.07), 0.14, 0.09, "timber", TIMBER)
        for x in (-0.99, 0.99):
            b.box((x - 0.015, -1, -0.16), (x + 0.015, 1, 0.01), "planks", WOOD, grain=1)
    return b


def post(lod, height=H):
    """A squared post on a stone pad."""
    b = Builder()
    if lod == "col":
        b.box((-0.08, -0.08, -0.1), (0.08, 0.08, height), "concrete")
        return b
    if lod == 2:
        b.box((-0.08, -0.08, 0), (0.08, 0.08, height), "timber", TIMBER, skip="-z+z")
        return b
    b.beam((0, 0, 0.0), (0, 0, height), 0.16, 0.16, "timber", TIMBER, skip="-z")
    b.box((-0.13, -0.13, -0.04), (0.13, 0.13, 0.07), "concrete", P(0.3), skip="-z")
    return b


def beam(lod):
    """A wall plate: lies along x on the wall tops, its top at the piece's origin + 0.02."""
    b = Builder()
    if lod == "col":
        b.box((-1, -0.07, -0.16), (1, 0.07, 0.02), "concrete")
        return b
    if lod == 2:
        b.box((-1, -0.07, -0.16), (1, 0.07, 0.02), "timber", TIMBER, grain=0, skip="-x+x")
    else:
        b.beam((-1.08, 0, -0.07), (1.08, 0, -0.07), 0.18, 0.14, "timber", TIMBER, roll=math.pi / 2)
    return b


def brace(lod):
    """A knee brace: from a post (at the origin, 0.75 m below the plate) up to the plate 0.75 m along x."""
    b = Builder()
    if lod == "col" or lod == 2:
        return b
    b.beam((0.06, 0, -0.85), (0.8, 0, -0.14), 0.09, 0.09, "timber", TIMBER)
    return b


def lintel(lod):
    """An open bay: two posts and a header."""
    b = Builder()
    if lod == "col":
        for x in (-0.92, 0.92):
            b.box((x - 0.08, -0.08, 0), (x + 0.08, 0.08, H), "concrete")
        b.box((-1, -0.08, H - 0.2), (1, 0.08, H), "concrete")
        return b
    for x in (-0.92, 0.92):
        b.beam((x, 0, 0), (x, 0, H - 0.18), 0.16, 0.16, "timber", TIMBER, skip="-z+z")
    b.beam((-1, 0, H - 0.09), (1, 0, H - 0.09), 0.18, 0.16, "timber", TIMBER, roll=math.pi / 2)
    if lod == 0:
        for sx in (-1, 1):
            b.beam((sx * 0.86, 0, H - 0.75), (sx * 0.3, 0, H - 0.2), 0.08, 0.08, "timber", TIMBER)
    return b


# =============================================================================
# Roofs: corrugated iron on purlins and rafters. Pitch 1 in 2.
# =============================================================================

def roof_plane(b, lod, rng, low_y, high_y, z0, z1, eave=0.0, x0=-1.0, x1=1.0, rafter=True):
    """A plane rising from (low_y, z0) to (high_y, z1), `eave` m longer at its
    low end. Every plane laps 0.1 m over whatever lies below it, as sheets do."""
    s = Vector((0, high_y - low_y, z1 - z0)).normalized()
    run = math.hypot(high_y - low_y, z1 - z0)
    fascia = eave > 0
    eave = max(eave, 0.1)
    e = Vector((x0, low_y, z0 + 0.07)) - s * eave
    if lod == "col":
        ok.roof_collision(b, e, (1, 0, 0), x1 - x0, s, run + eave)
        return
    ok.roof(b, lod, rng, e, (1, 0, 0), x1 - x0, s, run + eave, "tin_rust", ROOF_TINTS, purlins=lod == 0)
    if lod == 0 and rafter:
        ok.rafters(b, e, (1, 0, 0), x1 - x0, s, run + eave, spacing=0.9)
    if fascia and lod < 2:  # a fascia board along the eave
        f = e + Vector((0, 0, -0.1)) + s * 0.03
        b.beam(f, f + Vector((x1 - x0, 0, 0)), 0.025, 0.15, "planks", P(0.05, 0.3))


def roof_slope(lod, eave=0.0, rise=1.0):
    b = Builder()
    roof_plane(b, lod, random.Random(seed_of("slope", eave, rise)), -1, 1, 0.0, rise, eave)
    return b


def roof_gable(lod):
    """The ridge: two planes meeting 0.5 m up, a cap over them."""
    b = Builder()
    rng = random.Random(21)
    roof_plane(b, lod, rng, -1, 0, 0.0, 0.5)
    roof_plane(b, lod, rng, 1, 0, 0.0, 0.5)
    if lod != "col" and lod < 2:
        for side in (-1, 1):
            s = Vector((0, side, -0.5)).normalized()
            p0, p1 = Vector((-1.0, 0, 0.5 + 0.115)), Vector((1.0, 0, 0.5 + 0.115))
            pts = [p0, p1, p1 + s * 0.24, p0 + s * 0.24] if side < 0 else [p1, p0, p0 + s * 0.24, p1 + s * 0.24]
            b.poly(pts, "tin_rust", P(0.15, 0.55), s)
        if lod == 0:
            b.beam((-1, 0, 0.5 - 0.06), (1, 0, 0.5 - 0.06), 0.06, 0.14, "timber", TIMBER, roll=math.pi / 2)
    return b


def roof_flat(lod):
    """Sheets laid nearly flat (falling 6 cm to the front) on joists."""
    b = Builder()
    roof_plane(b, lod, random.Random(23), -1, 1, 0.0, 0.06, rafter=True)
    return b


def roof_hip(lod):
    """A pyramid over one cell (a tower, a porch, a granary)."""
    b = Builder()
    rng = random.Random(25)
    apex = Vector((0, 0, 1.0))
    o = 0.2  # overhang
    if lod == "col":
        b.box((-1 - o, -1 - o, 0.0), (1 + o, 1 + o, 0.12), "concrete")
        b.box((-0.5, -0.5, 0.12), (0.5, 0.5, 0.6), "concrete")
        return b
    c = [Vector((-1 - o, -1 - o, -0.03)), Vector((1 + o, -1 - o, -0.03)), Vector((1 + o, 1 + o, -0.03)), Vector((-1 - o, 1 + o, -0.03))]
    for i in range(4):
        a, d = c[i] + Vector((0, 0, 0.07)), c[(i + 1) % 4] + Vector((0, 0, 0.07))
        top = apex + Vector((0, 0, 0.07))
        mid = (a + d) / 2
        tint = rng.choice(ROOF_TINTS)
        v = (top - mid).normalized()
        b.poly([a, d, top], "tin_rust", tint, v)
        if lod < 2:
            b.poly([d - Vector((0, 0, 0.012)), a - Vector((0, 0, 0.012)), top - Vector((0, 0, 0.012))], "tin_rust", grimy(tint, 0.6), v)
        if lod == 0:  # hip rafters, and a cap strip along each hip
            b.beam(c[i] + Vector((0, 0, 0.0)), apex - Vector((0, 0, 0.02)), 0.06, 0.1, "timber", TIMBER)
            n = (a - apex).cross(Vector((0, 0, 1))).normalized() * 0.09
            b.poly([a + n + Vector((0, 0, 0.012)), a - n + Vector((0, 0, 0.012)), top + Vector((0, 0, 0.03))], "tin_rust", P(0.15, 0.55), v)
    return b


# =============================================================================
# Openings: what goes into the door and window walls
# =============================================================================

def door_wood(lod):
    """A ledged and braced plank door, standing ajar."""
    b = Builder()
    if lod == "col":
        with b.at(Matrix.Translation((-0.5, 0, 0)) @ Matrix.Rotation(-0.5, 4, "Z")):
            b.box((0, -0.03, 0), (0.98, 0.03, 2.05), "concrete")
        return b
    ok.door_leaf(b, lod, (-0.49, 0.0, 0.0), (1, 0), 0.97, 2.06, -0.5, P(0.05, 0.3), "planks")
    if lod == 0:  # strap hinges, a latch
        with b.at(Matrix.Translation((-0.49, 0, 0)) @ Matrix.Rotation(-0.5, 4, "Z")):
            for z in (0.3, 1.75):
                b.box((0.0, -0.028, z - 0.02), (0.45, -0.02, z + 0.02), "painted_metal", P(0.0, 0.8), grain=0, skip="+y")
            b.box((0.86, -0.04, 1.0), (0.93, -0.02, 1.12), "painted_metal", P(0.0, 0.8), skip="+y")
    return b


def door_metal(lod):
    """A sheet-iron door on a welded frame, shut."""
    b = Builder()
    if lod == "col":
        b.box((-0.49, -0.03, 0), (0.49, 0.03, 2.07), "concrete")
        return b
    b.sheet([(-0.48, -0.02, 0.03), (0.48, -0.02, 0.03), (0.48, -0.02, 2.07), (-0.48, -0.02, 2.07)], "shutter", P(0.05, 0.35), None, 0.03)
    if lod == 0:
        for x in (-0.47, 0.47):
            b.box((x - 0.02, -0.035, 0.03), (x + 0.02, 0.02, 2.07), "painted_metal", P(0.0, 0.6), skip="-z")
        for z in (0.05, 1.05, 2.05):
            b.box((-0.47, -0.035, z - 0.02), (0.47, 0.02, z + 0.02), "painted_metal", P(0.0, 0.6), grain=0, skip="-x+x")
        b.box((0.33, -0.06, 0.98), (0.41, -0.03, 1.1), "painted_metal", P(0.0, 0.8))
    return b


def window(lod):
    """A timber casement frame with glazing bars (no glass left in it)."""
    b = Builder()
    x0, x1, z0, z1 = WINDOW
    if lod == "col":
        b.box((x0, -0.03, z0), (x1, 0.03, z1), "concrete")
        return b
    if lod == 2:
        return b
    r = 0.045
    for x in (x0 + r / 2, x1 - r / 2):
        b.box((x - r / 2, -0.025, z0), (x + r / 2, 0.025, z1), "planks", P(0.05, 0.3), skip="-z+z")
    for z in (z0 + r / 2, z1 - r / 2):
        b.box((x0 + r, -0.025, z - r / 2), (x1 - r, 0.025, z + r / 2), "planks", P(0.05, 0.3), grain=0, skip="-x+x")
    b.box((-0.014, -0.018, z0 + r), (0.014, 0.018, z1 - r), "planks", P(0.05, 0.3), skip="-z+z")
    if lod == 0:
        for z in (lerp(z0, z1, 1 / 3), lerp(z0, z1, 2 / 3)):
            b.box((x0 + r, -0.018, z - 0.012), (x1 - r, 0.018, z + 0.012), "planks", P(0.05, 0.3), grain=0, skip="-x+x")
    return b


def shutter(lod):
    """A pair of plank shutters, folded back against the wall outside."""
    b = Builder()
    x0, x1, z0, z1 = WINDOW
    if lod == "col" or lod == 2:
        return b
    ok.shutter_pair(b, lod, (0, -MASONRY_T / 2, 0), (1, 0), x0, x1, z0, z1, "planks_green", random.Random(31), P(0.05, 0.35))
    return b


# =============================================================================
# Extensions, perimeter, details
# =============================================================================

def stairs(lod):
    """Three steps down from floor level to the ground, 1 m wide, running out towards -y from the piece's origin."""
    b = Builder()
    rng = random.Random(41)
    n, rise, tread = 3, FOUND / 3, 0.3
    if lod == "col":
        ok.ramp(b, lod, -0.5, 0.5, 0.0, -n * tread, 0.0, -FOUND)
        return b
    for sx in (-1, 1):  # stringers
        x = sx * 0.47
        pts = [(x, 0.0, 0.0), (x, 0.0, -0.3), (x, -n * tread, -FOUND - 0.3), (x, -n * tread - 0.1, -FOUND - 0.3), (x, -n * tread - 0.1, -FOUND + 0.02)]
        if lod < 2:
            for face, flip in ((pts, sx > 0), ([(px - sx * 0.05, py, pz) for px, py, pz in pts], sx < 0)):
                b.poly(face if not flip else list(reversed(face)), "planks", WOOD)
    for i in range(n):
        z = -rise * (i + 1) + 0.02
        y1 = -tread * i
        if lod == 0:
            for k in range(2):
                b.box((-0.52, y1 - tread + 0.01 + k * 0.15, z - 0.04), (0.52, y1 - tread + 0.15 + k * 0.15, z + rng.uniform(0, 0.006)), "planks", rng.choice(WOOD_TINTS),
                      grain=0, uv_off=(rng.random(), rng.random()))
        else:
            b.box((-0.52, y1 - tread, z - 0.04 if lod == 1 else -FOUND - 0.3), (0.52, y1, z), "planks", WOOD, grain=0, skip="" if lod == 1 else "-z+y")
    return b


def railing(lod):
    """A balustrade 2 m long: rails between the posts at its ends, a cross in between."""
    b = Builder()
    if lod == "col":
        b.box((-1, -0.04, 0), (1, 0.04, 0.95), "concrete")
        return b
    if lod == 2:
        return b
    b.beam((-0.94, 0, 0.92), (0.94, 0, 0.92), 0.08, 0.06, "timber", TIMBER, skip="+z-z", roll=math.pi / 2)
    b.beam((-0.94, 0, 0.16), (0.94, 0, 0.16), 0.06, 0.06, "timber", TIMBER, skip="+z-z")
    b.beam((0, 0, 0.19), (0, 0, 0.89), 0.06, 0.06, "timber", TIMBER, skip="+z-z")
    if lod == 0:
        for sx in (-1, 1):
            b.beam((sx * 0.9, 0.0, 0.2), (sx * 0.04, 0.0, 0.88), 0.045, 0.03, "timber", TIMBER)
            b.beam((sx * 0.9, 0.0, 0.88), (sx * 0.04, 0.0, 0.2), 0.045, 0.03, "timber", TIMBER)
    return b


def fence(lod):
    """Split poles on two rails, 2 m of it, 1.25 m high."""
    b = Builder(dirt=0.4)
    rng = random.Random(51)
    if lod == "col":
        b.box((-1, -0.05, -0.2), (1, 0.05, 1.25), "concrete")
        return b
    if lod == 2:
        b.sheet([(-1, 0, -0.2), (1, 0, -0.2), (1, 0, 1.2), (-1, 0, 1.2)], "planks", WOOD, None, 0.0)
        b.poly([(1, 0.01, -0.2), (-1, 0.01, -0.2), (-1, 0.01, 1.2), (1, 0.01, 1.2)], "planks", WOOD)
        return b
    for x in (-0.95, 0.95):
        b.cyl((x, 0.03, -0.4), (x, 0.03, 1.3), 0.06, 6 if lod == 0 else 4, "timber", TIMBER, r1=0.05, caps="+")
    for z in (0.3, 0.95):
        b.beam((-1, 0.03, z), (1, 0.03, z), 0.05, 0.05, "timber", TIMBER, skip="+z-z")
    n = 12 if lod == 0 else 6
    for i in range(n):
        x = -1 + (i + 0.5) * G / n
        w = G / n * 0.42
        top = 1.25 + rng.uniform(-0.12, 0.05)
        lean = rng.uniform(-0.03, 0.03)
        b.beam((x + lean, -0.02, -0.05), (x, -0.02, top), w * 2, 0.03, "planks", rng.choice(WOOD_TINTS), skip="-z")
    return b


def gate(lod):
    """A framed gate leaf between two posts, standing a little open."""
    b = Builder(dirt=0.4)
    if lod == "col":
        for x in (-0.95, 0.95):
            b.box((x - 0.08, -0.08, -0.2), (x + 0.08, 0.08, 1.6), "concrete")
        return b
    for x in (-0.95, 0.95):
        if lod == 2:
            b.box((x - 0.07, -0.07, -0.3), (x + 0.07, 0.07, 1.6), "timber", TIMBER, skip="-z")
        else:
            b.beam((x, 0, -0.4), (x, 0, 1.6), 0.15, 0.15, "timber", TIMBER, skip="-z")
    with b.at(Matrix.Translation((-0.86, 0, 0)) @ Matrix.Rotation(-0.45, 4, "Z")):
        w, h = 1.68, 1.3
        if lod == 2:
            b.box((0, -0.02, 0.1), (w, 0.02, h), "planks", WOOD)
            return b
        for z in (0.2, h - 0.1):
            b.beam((0, 0, z), (w, 0, z), 0.09, 0.05, "timber", TIMBER, roll=0.0)
        for x in (0.03, w - 0.03):
            b.beam((x, 0, 0.1), (x, 0, h), 0.09, 0.05, "timber", TIMBER, roll=math.pi / 2)
        b.beam((0.06, 0, 0.22), (w - 0.06, 0, h - 0.14), 0.08, 0.04, "timber", TIMBER)
        rng = random.Random(53)
        n = 9 if lod == 0 else 4
        for i in range(n):
            x = 0.06 + (i + 0.5) * (w - 0.12) / n
            b.box((x - (w - 0.12) / n * 0.42, -0.045, 0.12), (x + (w - 0.12) / n * 0.42, -0.025, h + rng.uniform(-0.04, 0.03)), "planks", rng.choice(WOOD_TINTS))
    return b


def lamp(lod):
    """A hurricane lamp hung from a bracket on a pole (the light is the scene's)."""
    b = Builder(dirt=0.4)
    if lod == "col":
        b.box((-0.06, -0.06, -0.2), (0.06, 0.06, 2.6), "concrete")
        return b
    b.cyl((0.02, 0, -0.4), (0, 0, 2.6), 0.06, [8, 5, 4][lod], "timber", TIMBER, r1=0.045, caps="+")
    if lod == 2:
        return b
    b.beam((0, 0, 2.45), (0.5, 0, 2.45), 0.04, 0.04, "timber", TIMBER)
    b.beam((0.03, 0, 2.1), (0.42, 0, 2.43), 0.03, 0.03, "timber", TIMBER)
    segs = 8 if lod == 0 else 5
    with b.move(0.45, 0, 2.02):
        b.cyl((0, 0, 0.38), (0, 0, 0.42), 0.004, 4, "painted_metal", P(0, 0.6), caps="")
        b.lathe([(0.0, 0.0), (0.075, 0.0), (0.08, 0.07), (0.05, 0.1)], segs, "painted_metal_red", P(0.0, 0.4), around=1, v_scale=0.3)
        b.lathe([(0.05, 0.1), (0.062, 0.18), (0.045, 0.26)], segs, "painted_metal", P(0.0, 0.1), around=1, v_scale=0.3)
        b.lathe([(0.045, 0.26), (0.07, 0.28), (0.03, 0.34), (0.0, 0.345)], segs, "painted_metal_red", P(0.0, 0.4), around=1, v_scale=0.3)
    return b


def sign(lod):
    """A painted board on two stakes."""
    b = Builder(dirt=0.4)
    if lod == "col":
        b.box((-0.5, -0.04, 0), (0.5, 0.04, 1.3), "concrete")
        return b
    for x in (-0.38, 0.38):
        b.beam((x, 0.03, -0.3), (x, 0.03, 1.32), 0.06, 0.05, "timber", TIMBER, skip="-z")
    b.box((-0.5, -0.02, 0.78), (0.5, 0.005, 1.28), "planks_blue", P(0.0, 0.3), grain=0, skip="" if lod < 2 else "+y")
    return b


def satellite_dish(lod):
    """A mesh dish on a pipe mast, for a roof or a yard."""
    b = Builder(dirt=0.2)
    if lod == "col":
        b.box((-0.05, -0.05, 0), (0.05, 0.05, 1.5), "concrete")
        return b
    b.cyl((0, 0, 0), (0, 0, 1.0), 0.03, 6 if lod == 0 else 4, "tin", P(0.0, 0.5), caps="")
    segs = [16, 10, 6][lod]
    tilt = Matrix.Translation((0, -0.08, 1.0)) @ Matrix.Rotation(math.radians(-58), 4, "X")
    with b.at(tilt):
        prof = [(0.0, 0.0), (0.15, 0.01), (0.28, 0.035), (0.4, 0.075), (0.5, 0.12)] if lod < 2 else [(0.0, 0.0), (0.5, 0.12)]
        b.lathe(prof, segs, "tin", P(0.0, 0.25), around=2, v_scale=1.0)
        if lod < 2:  # its back
            b.lathe([(r, z - 0.006) for r, z in reversed(prof)], segs, "tin", P(0.0, 0.55), around=2, v_scale=1.0)
            for i in range(3):
                a = 2 * math.pi * i / 3
                b.cyl((math.cos(a) * 0.46, math.sin(a) * 0.46, 0.1), (0, 0, 0.42), 0.008, 4, "tin", P(0.0, 0.6), caps="", smooth=False)
            b.cyl((0, 0, 0.38), (0, 0, 0.48), 0.03, 6, "tin", P(0.0, 0.3))
    return b


# =============================================================================
# The pieces
# =============================================================================

# name -> (builder, title, snap points: "cell" (four edges), "edge" (a wall's foot), "top" (a roof / beam) or None, foliage footprint or None)
PIECES = [
    ("foundation", foundation, "Foundation", "cell", (2.2, 2.2)),
    ("foundation_raised", lambda lod: foundation(lod, 1.0), "Raised foundation", "cell", (2.2, 2.2)),
    ("floor_tile", floor_tile, "Floor: stone flags", "cell", None),
    ("floor_wood", floor_wood, "Floor: boards", "cell", None),
    ("post", post, "Post", None, None),
    ("post_short", lambda lod: post(lod, 1.84), "Post (veranda)", None, None),
    ("beam", beam, "Beam", "top", None),
    ("brace", brace, "Knee brace", None, None),
    ("lintel", lintel, "Open bay", "edge", None),
]
for _m in WALLS:
    _t = WALL_TITLES[_m]
    PIECES += [
        (f"wall_full_{_m}", lambda lod, m=_m: wall_piece(lod, m), f"Wall, {_t}", "edge", None),
        (f"wall_half_{_m}", lambda lod, m=_m: wall_piece(lod, m, width=1.0), f"Half wall, {_t}", "edge", None),
        (f"wall_low_{_m}", lambda lod, m=_m: wall_piece(lod, m, height=1.25, cap=True), f"Low wall, {_t}", "edge", None),
        (f"wall_door_{_m}", lambda lod, m=_m: wall_piece(lod, m, openings=[DOOR]), f"Door wall, {_t}", "edge", None),
        (f"wall_window_{_m}", lambda lod, m=_m: wall_piece(lod, m, openings=[WINDOW]), f"Window wall, {_t}", "edge", None),
        (f"gable_side_l_{_m}", lambda lod, m=_m: gable_piece(lod, m, (0.0, 0.5, 1.0)), f"Gable, rising to the right, {_t}", "edge", None),
        (f"gable_side_r_{_m}", lambda lod, m=_m: gable_piece(lod, m, (0.0, 0.5, 1.0), mirror=True), f"Gable, rising to the left, {_t}", "edge", None),
        (f"gable_peak_{_m}", lambda lod, m=_m: gable_piece(lod, m, (0.0, 0.5, 0.0)), f"Gable peak, {_t}", "edge", None),
        (f"gable_peak_tall_{_m}", lambda lod, m=_m: gable_piece(lod, m, (1.0, 1.5, 1.0)), f"Gable peak over two slopes, {_t}", "edge", None),
    ]
PIECES += [
    ("corner_mud", lambda lod: corner_piece(lod, "mud"), "Corner pier, mud brick", None, None),
    ("corner_plaster", lambda lod: corner_piece(lod, "plaster"), "Corner pier, plaster", None, None),
    ("roof_flat", roof_flat, "Roof: flat", "top", None),
    ("roof_slope", roof_slope, "Roof: slope", "top", None),
    ("roof_slope_eave", lambda lod: roof_slope(lod, eave=0.45), "Roof: slope with eave", "top", None),
    ("roof_lean", lambda lod: roof_slope(lod, eave=0.35, rise=0.5), "Roof: veranda lean-to", "top", None),
    ("roof_gable", roof_gable, "Roof: ridge", "top", None),
    ("roof_hip", roof_hip, "Roof: hip", "top", None),
    ("door_wood", door_wood, "Door: planks", "edge", None),
    ("door_metal", door_metal, "Door: sheet iron", "edge", None),
    ("window", window, "Window frame", "edge", None),
    ("shutter", shutter, "Shutters", "edge", None),
    ("veranda_floor", veranda_floor, "Veranda deck", "cell", (2.2, 2.2)),
    ("stairs", stairs, "Steps", "edge", None),
    ("railing", railing, "Railing", "edge", None),
    ("fence", fence, "Pole fence", "edge", None),
    ("gate", gate, "Gate", "edge", None),
    ("lamp", lamp, "Lamp pole", None, None),
    ("sign", sign, "Sign", None, None),
    ("satellite_dish", satellite_dish, "Satellite dish", None, None),
]


def make_masonry_materials():
    """materials/kit_<name>.material for masonry.frag, and a plain stand-in of the same name for the .blend."""
    out = {}
    tex = "textures/outpost/"
    for name, (albedo, normal, render, params, roughness, colour) in MASONRY.items():
        data = {"version": 1, "fragmentShader": "masonry.frag", "vertexColorWeight": 0, "albedo": f"{tex}{albedo}_albedo.jpg",
                "normal": f"{tex}{normal}_normal.jpg", "baseColor": [1.0, 1.0, 1.0, 1.0], "roughness": roughness, "metallic": 0.0, "normalStrength": 1.0,
                "textures": [{"slot": 7, "path": f"{tex}{render}_albedo.jpg"}] if render else [],
                "params": [{"slot": 4 + i, "value": v} for i, v in enumerate(params)], "receiveDecals": True}
        with open(os.path.join(ASSETS, "materials", f"{name}.material"), "w") as f:
            json.dump(data, f, indent=2)
            f.write("\n")
        mat = bpy.data.materials.new(name)
        mat.diffuse_color = (*colour, 1.0)
        if bpy.app.version < (5, 0, 0):
            mat.use_nodes = True
        bsdf = next((n for n in mat.node_tree.nodes if n.type == "BSDF_PRINCIPLED"), None)
        if bsdf:
            bsdf.inputs["Base Color"].default_value = (*colour, 1.0)
            bsdf.inputs["Roughness"].default_value = roughness
        out[name] = mat
    return out


def marker(coll, name, location, yaw=0.0, scale=None):
    e = bpy.data.objects.new(name, None)
    e.empty_display_type = "CUBE" if scale else "SINGLE_ARROW"
    e.empty_display_size = 1.0 if scale else 0.3
    e.location = location
    e.rotation_euler = (0.0, 0.0, yaw)
    if scale:
        e.scale = scale
    coll.objects.link(e)
    return e


def write_prefab(name, title):
    os.makedirs(PREFABS, exist_ok=True)
    data = {"version": 1,
            "object": {"type": "GameObject", "name": title, "active": True, "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1],
                       "components": [{"type": "ModelInstance", "enabled": True, "fields": {"path": f"models/kit/{name}.gltf", "staticColliders": True}}]},
            "icon": {"size": 192, "yaw": 35.0, "pitch": 20.0}}
    with open(os.path.join(PREFABS, f"{name}.prefab"), "w") as f:
        json.dump(data, f, indent=2)
        f.write("\n")


def main():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.unit_settings.system = "METRIC"
    os.makedirs(MODELS, exist_ok=True)
    materials = ok.make_materials()
    materials.update(make_masonry_materials())
    report = {}
    cursor = 0.0
    for (name, fn, title, snap, footprint) in PIECES:
        coll = bpy.data.collections.new(name)
        scene.collection.children.link(coll)
        objects, counts = [], []
        for lod in (0, 1, 2):
            Builder.split_low = lod < 2
            Builder.detail = lod == 0
            b = fn(lod)
            if not b.faces:  # nothing left of it at this distance: a sliver far below the ground, so the level exists
                b.poly([(0, 0, -5.0), (0.01, 0, -5.0), (0, 0.01, -5.0)], "timber", CLEAN)
            objects.append(b.to_object(f"{name}_LOD{lod}", coll, materials))
            counts.append(b.triangles())
        Builder.split_low = Builder.detail = False
        cb = fn("col")
        col_tris = 0
        if cb.faces:
            col_obj = cb.to_object(f"{name}_COL", coll, None)
            col_obj.display_type = "WIRE"
            objects.append(col_obj)
            col_tris = len(col_obj.data.polygons) * 2
        # Snap points (docs/03-conventions.md, "Marker nodes"): a marker faces its -Y in Blender.
        if snap == "cell":
            for i, (x, y) in enumerate(((0, -1), (1, 0), (0, 1), (-1, 0))):
                objects.append(marker(coll, "SNAP_cell_cell+edge_align" + ("" if i == 0 else f".{i:03d}"), (x, y, 0.0), math.pi / 2 * i))
        elif snap == "edge":
            objects.append(marker(coll, "SNAP_edge_cell_align", (0.0, 0.0, 0.0)))
        elif snap == "top":
            objects.append(marker(coll, "SNAP_top_top+edge_align", (0.0, 0.0, 0.0)))
        if footprint:
            objects.append(marker(coll, "EXCL", (0.0, 0.0, 0.0), scale=(footprint[0] / 2, footprint[1] / 2, 1.0)))
            objects[-1]["falloff"] = 0.5
        report[name] = {"title": title, "triangles": counts, "collisionTriangles": col_tris, "materials": len(objects[0].data.materials)}

        bpy.ops.object.select_all(action="DESELECT")
        for o in objects:
            o.select_set(True)
        bpy.context.view_layer.objects.active = objects[0]
        bpy.ops.export_scene.gltf(
            filepath=os.path.join(MODELS, f"{name}.gltf"), export_format="GLTF_SEPARATE", use_selection=True, export_yup=True,
            export_apply=True, export_extras=True, export_vertex_color="ACTIVE", export_all_vertex_colors=False,
            export_active_vertex_color_when_no_material=False, export_keep_originals=True, export_animations=False,
            export_tangents=False, export_cameras=False, export_lights=False)
        # In the .blend: the pieces in a row, their levels behind one another.
        for i, o in enumerate(objects):
            row = i if i < 3 else (0 if o.type == "EMPTY" else 3)
            o.location = (o.location.x + cursor, o.location.y + row * 4.0, o.location.z)
        cursor += 3.0
        write_prefab(name, title)
        print(f"{name:26s} LOD0 {counts[0]:5d}  LOD1 {counts[1]:5d}  LOD2 {counts[2]:4d}  COL {col_tris:4d} tris")

    with open(os.path.join(MODELS, "kit.json"), "w") as f:
        json.dump(report, f, indent=2)
        f.write("\n")
    bpy.context.preferences.filepaths.save_version = 0
    blend = os.path.join(MODELS, "construction_kit.blend")
    bpy.ops.wm.save_as_mainfile(filepath=blend, relative_remap=True, compress=True)
    print("Saved", blend, f"({len(PIECES)} pieces)")


if __name__ == "__main__":
    main()
