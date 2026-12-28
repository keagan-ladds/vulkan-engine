#!/usr/bin/env python3
"""Homestead detail module "structure" (layout owner ``timber``): every timber of the house.

Replaces the grey proxies of blockout.build_structure() with individual, weathered pieces:
wall posts, plates, tie beams, loft poles, ridge board, rafters, barge rafters and boards, purlins,
both gable frames with their boards, attic-opening trims and flap, the west vent, lean-to ledgers,
rafters, jack rafters, hip rafter and purlins, veranda posts, beams, knee braces, stumps and stone
piers, bearers, joists, deck boards, railings, newel, the front stairs with their foot stones and the
log-and-stone back steps, plus the fixings that hold them together (nails with rust weeps, bolts and
square washers, wire lashings, a sisal string).

Usage::

    import timber
    objs = timber.build()          # -> list of objects, all in the collection "hs_structure"

Every dimension comes from layout.py. The imperfections of ART_DIRECTION.md 2.9 (bow, twist, lean,
sag, worn arrises, deck steps and cupping, uneven board ends ...) are applied here, seeded, so a re-run
gives the same building. The roof module (roof.py) imports :func:`roof_deform_dz` so its sheets
follow the same ridge sag and veranda-beam sag as the purlins they sit on.

How a piece is made: :func:`sweep` builds a timber along local +X from a rounded section (each
arris its own radius, varying along the length), with bow, twist, taper, adze undulation and an
end chamfer; end caps carry material slot 1 (end grain). :func:`member` places it between two
layout points and applies plumb / level / mitre end cuts and the roof sag. Grain therefore always
runs along the piece (PIPELINE_NOTES 2.2). Weathering state is written per vertex as float
attributes (``wx`` weathered, ``bleach``, ``dust``, ``soot``, ``polish``, ``nail``, ``lane``) from
the piece's real exposure (layout roof footprint), orientation and use, and read by one master
timber shader (:func:`timber_material`).

Units: metres, Z up, front faces -Y (layout.py conventions).
"""
from __future__ import annotations

import math
import os
import random
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import bpy  # noqa: E402
import bmesh  # noqa: E402
from mathutils import Matrix, Vector, noise  # noqa: E402
from mathutils.bvhtree import BVHTree  # noqa: E402

import common as hs  # noqa: E402
import layout as L  # noqa: E402

PART = "structure"
COLLECTION = "hs_structure"
PREFIX = "hs_tb_"
SEED = 41051

# ------------------------------------------------------------------------------------- imperfections
RIDGE_SAG = 0.035            # m at mid-length (ART_DIRECTION 2.9)
RIDGE_HUMP = 0.010           # m over each tie beam
RIDGE_SAG_REACH = 2.1        # m from the ridge in plan where the sag has died out (wall plates stay put)
BEAM_SAG = 0.010             # m mid-bay sag of the veranda beams, carried by the lean-to rafters
POST_LEAN_PIVOT_Z = 1.75     # posts lean about this height so the beam and the bearer both still bear
P1_LEAN_DEG = 1.2
DECK_STEP = 0.002            # +- m between neighbouring boards
DECK_CUP = 0.002
DECK_END_STAGGER = 0.02
LANE_HALF_WIDTH = 0.40       # traffic lane, 0.8 m wide (ART_DIRECTION 3.5)
# traffic lane: stair head -> door D1 -> along the wall -> east veranda table
LANE_PATH = ((-2.30, -4.30), (-2.10, -3.40), (-0.60, -2.55), (-2.80, -2.50), (-3.70, -1.70), (-4.05, -0.40))
DOOR_XY = (-0.075, -2.17)    # middle of D1 on the front wall face
STAIR_GAP_X = (-2.90, -1.70)

SECTION_TOL = 0.04           # +- fraction of section size between pieces

# ----------------------------------------------------------------------------------------- utilities


def rng(*key) -> random.Random:
    """A Random seeded from SEED and ``key`` (deterministic, independent per piece)."""
    return random.Random(zlib.crc32(repr((SEED,) + key).encode()))


def _n1(x: float, s: float) -> float:
    """Smooth 1D noise, roughly -0.6..0.6, seeded by ``s``."""
    return noise.noise(Vector((x, s * 1.731 + 0.37, s * 0.917 + 5.1)))


def _smooth(e0: float, e1: float, x: float) -> float:
    if e1 == e0:
        return 1.0 if x >= e1 else 0.0
    t = min(1.0, max(0.0, (x - e0) / (e1 - e0)))
    return t * t * (3.0 - 2.0 * t)


def _clamp(v, lo=0.0, hi=1.0):
    return lo if v < lo else hi if v > hi else v


def collection(scene=None):
    """The collection ``hs_structure`` (created on first use)."""
    return hs.get_collection(COLLECTION, scene=scene)


# -------------------------------------------------------------------------------- deformation (sag)
def _main_ridge_dz(x: float) -> float:
    xr = min(1.0, abs(x) / L.MAIN_VERGE_X)
    hump = sum(math.exp(-((x - xt) / 0.35) ** 2) for xt in (-1.0, 1.0))
    return -RIDGE_SAG * (1.0 - xr * xr) + RIDGE_HUMP * hump


def roof_deform_dz(x: float, y: float, z: float, region: str) -> float:
    """Vertical offset (m, negative = down) of a roof-structure point from the nominal layout.

    ``region`` is ``"main"`` (ridge sags 35 mm mid-length, humps 10 mm over the ties, dying out
    towards the wall plates) or ``"leanto"`` (each veranda beam bay sags 10 mm mid-span; the lean-to
    rafters and sheets follow in proportion to their distance from the wall). Posts, walls and the
    deck are never deformed. roof.py uses the same function so sheets stay on their purlins.
    """
    if region == "main":
        f = max(0.0, 1.0 - abs(y) / RIDGE_SAG_REACH)
        return _main_ridge_dz(x) * f
    if region == "leanto":
        if x - y > -1.0:       # front lean-to side of the hip
            t = (-y - L.FACE_OUT_Y) / L.LEANTO_RUN_TO_POSTS
            phase = (x - L.VERANDA_POST_LINE_X) / 2.0
        else:
            t = (-x - L.FACE_OUT_X) / L.LEANTO_RUN_TO_POSTS
            phase = (y - L.VERANDA_POST_LINE_Y) / 2.0
        t = max(0.0, t)
        return -BEAM_SAG * math.sin(math.pi * phase) ** 2 * t
    return 0.0


# ------------------------------------------------------------------------------ exposure and masks
_ROOF_FOOT = (                  # plan outline of all roofs together, CCW

    (L.EAST_LEANTO_EAVE_X, L.FRONT_LEANTO_EAVE_Y), (L.FRONT_LEANTO_VERGE_X, L.FRONT_LEANTO_EAVE_Y),
    (L.FRONT_LEANTO_VERGE_X, L.MAIN_EAVE_FRONT_Y), (L.MAIN_VERGE_X, L.MAIN_EAVE_FRONT_Y),
    (L.MAIN_VERGE_X, L.MAIN_EAVE_BACK_Y), (-L.MAIN_VERGE_X, L.MAIN_EAVE_BACK_Y),
    (-L.MAIN_VERGE_X, L.EAST_LEANTO_VERGE_Y), (L.EAST_LEANTO_EAVE_X, L.EAST_LEANTO_VERGE_Y))


def _inside_poly(x, y, poly) -> bool:
    inside = False
    n = len(poly)
    for i in range(n):
        x1, y1 = poly[i]
        x2, y2 = poly[(i + 1) % n]
        if (y1 > y) != (y2 > y) and x < (x2 - x1) * (y - y1) / (y2 - y1) + x1:
            inside = not inside
    return inside


def _dist_segment(px, py, ax, ay, bx, by) -> float:
    dx, dy = bx - ax, by - ay
    t = _clamp(((px - ax) * dx + (py - ay) * dy) / max(dx * dx + dy * dy, 1e-12))
    return math.hypot(px - ax - t * dx, py - ay - t * dy)


def _dist_poly(x, y, poly) -> float:
    return min(_dist_segment(x, y, *poly[i], *poly[(i + 1) % len(poly)]) for i in range(len(poly)))


def exposure(p) -> float:
    """0 = deep under cover (or indoors), 1 = in sun and rain. From the layout roof footprint."""
    x, y, z = p
    if abs(x) < L.FACE_OUT_X - 0.02 and abs(y) < L.FACE_OUT_Y - 0.02:
        return 0.0                      # inside the house
    if not _inside_poly(x, y, _ROOF_FOOT):
        return 1.0
    rz = L.roof_z(x, y)
    if rz is not None and z > rz + 0.03:
        return 1.0
    d = _dist_poly(x, y, _ROOF_FOOT)
    return _clamp(1.0 - 0.92 * _smooth(0.05, 1.0, d))


def lane_distance(x, y) -> float:
    """Plan distance (m) to the centre line of the traffic lane across the deck."""
    pts = LANE_PATH
    return min(_dist_segment(x, y, *pts[i], *pts[i + 1]) for i in range(len(pts) - 1))


def soot_amount(p) -> float:
    """Soot from the hearth smoke: inside under the roof, above D1 and above the attic openings."""
    x, y, z = p
    s = 0.0
    if abs(x) < L.FACE_OUT_X and abs(y) < L.FACE_OUT_Y and z > L.Z_BRICK_TOP:
        s = 0.55 + 0.35 * _smooth(3.7, 4.8, z)
    if z > L.Z_HEAD - 0.05 and y < -L.FACE_IN_Y:
        s = max(s, 0.9 * math.exp(-((x - DOOR_XY[0]) / 0.75) ** 2) * math.exp(-((y - DOOR_XY[1]) / 0.7) ** 2))
    if x < -L.FACE_OUT_X + 0.05 and z > 4.2:
        s = max(s, 0.75 * math.exp(-((abs(y) - 0.47) / 0.4) ** 2) * _smooth(4.25, 4.6, z))
    return s


def grime_amount(p, n) -> float:
    """Hand grime on vertical faces at 0.85-1.65 m above the deck within reach of the stair head
    and the door (where people steady themselves)."""
    if abs(n.z) > 0.6:
        return 0.0
    d = min(math.hypot(p.x - LANE_PATH[0][0], p.y - LANE_PATH[0][1]), math.hypot(p.x - DOOR_XY[0], p.y - DOOR_XY[1]))
    h = p.z - L.Z_DECK
    return 0.85 * (1.0 - _smooth(0.7, 1.5, d)) * _smooth(0.8, 0.95, h) * (1.0 - _smooth(1.5, 1.7, h))


def timber_attrs(p, n, wx_bias=0.0, polish_fn=None, lane=False, extra=None, exposure_fn=None, soot_fn=None,
                 grime_fn=None) -> dict:
    """Weathering attributes of one timber vertex (world position ``p``, world normal ``n``).

    ``exposure_fn(p)`` (0 under cover .. 1 in sun and rain), ``soot_fn(p)`` and ``grime_fn(p, n)`` default
    to the homestead's :func:`exposure`, :func:`soot_amount` and :func:`grime_amount`; another building
    passes its own."""
    expo = (exposure_fn or exposure)(p)
    up = max(0.0, n.z)
    north = max(0.0, -n.y)
    west = max(0.0, n.x)
    wx = _clamp(expo * (0.62 + 0.22 * north + 0.25 * up + 0.12 * west) + wx_bias)
    bleach = _clamp(expo * (0.95 * up ** 1.5 + 0.3 * north + 0.2 * west) + 0.5 * max(0.0, wx_bias) * up)
    dust = (1.0 - expo) * _smooth(0.55, 0.92, n.z)
    out = {"wx": wx, "bleach": bleach, "dust": dust, "soot": (soot_fn or soot_amount)(p),
           "grime": (grime_fn or grime_amount)(p, n)}
    if polish_fn is not None:
        out["polish"] = polish_fn(p, n)
    if lane:
        out["lane"] = 1.0 - _smooth(LANE_HALF_WIDTH - 0.12, LANE_HALF_WIDTH + 0.1, lane_distance(p.x, p.y))
    if extra:
        out.update(extra)
    return out


# ------------------------------------------------------------------------------------ section sweep
STYLES = {
    # sawn hardwood: 2..4 mm arris (ART_DIRECTION 2.9), little bow
    "sawn": dict(r=(0.002, 0.0045), r_var=0.6, cseg=2, side=1, seg=0.16, adze=0.0004, adze_l=0.3,
                 bow=(0.0, 0.005), twist=1.2, taper=0.02, chamfer=0.003),
    # adzed posts and plates: 6..12 mm irregular roundover, face undulation
    "adzed": dict(r=(0.006, 0.013), r_var=0.7, cseg=3, side=2, seg=0.1, adze=0.0022, adze_l=0.22,
                  bow=(0.006, 0.015), twist=4.0, taper=0.04, chamfer=0.006),
    # boards: deck, gable, treads (cupping and dishing set per piece)
    "board": dict(r=(0.002, 0.004), r_var=0.5, cseg=2, side=3, seg=0.14, adze=0.0003, adze_l=0.25,
                  bow=(0.0, 0.004), twist=0.8, taper=0.015, chamfer=0.002),
    # thin flat trims and balusters
    "light": dict(r=(0.0018, 0.0035), r_var=0.5, cseg=2, side=0, seg=0.2, adze=0.0003, adze_l=0.25,
                  bow=(0.001, 0.005), twist=3.0, taper=0.03, chamfer=0.002),
}


def _ring(hw, hd, radii, cseg, side):
    """Rounded-rectangle section, CCW in (y, z) seen from +X. Returns [(y, z, angle)]."""
    pts = []
    corners = ((1, 1, 0.0), (-1, 1, 90.0), (-1, -1, 180.0), (1, -1, 270.0))
    rr = [max(0.0008, min(r, hw * 0.92, hd * 0.92)) for r in radii]
    for ci, (sy, sz, a0) in enumerate(corners):
        r = rr[ci]
        cy, cz = sy * (hw - r), sz * (hd - r)
        for k in range(cseg + 1):
            a = math.radians(a0 + 90.0 * k / cseg)
            pts.append((cy + r * math.cos(a), cz + r * math.sin(a), a))
        nsy, nsz, na0 = corners[(ci + 1) % 4]
        rn = rr[(ci + 1) % 4]
        a1 = math.radians(na0)
        ny0, nz0 = nsy * (hw - rn) + rn * math.cos(a1), nsz * (hd - rn) + rn * math.sin(a1)
        y0, z0 = pts[-1][0], pts[-1][1]
        for j in range(1, side + 1):
            t = j / (side + 1)
            pts.append((y0 + (ny0 - y0) * t, z0 + (nz0 - z0) * t, math.radians(a0 + 90.0)))
    return pts


def sweep(length, width, depth, style="sawn", seed=0, extra_x=(), radius_fn=None, cup=0.0, dish=0.0,
          bow=None, twist_deg=None, end_jag=(0.0, 0.0), stone=False, profile_fn=None):
    """Mesh data of one timber along local +X from x = 0 to ``length``.

    Args:
        width, depth: section in metres along local Y and Z.
        style: key of STYLES (arris radius, segment spacing, bow/twist budget, adze undulation).
        seed: per-piece seed; everything random about the piece follows from it.
        extra_x: additional ring positions (metres along the piece), e.g. nail lines.
        radius_fn: f(x, corner_index, r) -> r, to vary an arris along the length (worn nosings).
        cup: board cupping in metres (top edges raised); dish: hollow worn into the top, metres.
        bow: (y, z) bow in metres at mid-length (default: random within the style's budget).
        twist_deg: end-to-end twist (default: random within the style's budget).
        end_jag: (a, b) random +- metres added to the end rings: splintered, broken ends.
        stone: round both ends down to make a lumpy slab (stones, log rounds).
        profile_fn: f(t) -> section scale along the length (0..1), for poles and stones.
    Returns (verts, faces, material_indices, rings) with rings = list of vertex-index lists.
    """
    st = STYLES[style]
    r = rng("sweep", seed)
    hw0 = width / 2.0 * (1.0 + r.uniform(-SECTION_TOL, SECTION_TOL) * 0.5)
    hd0 = depth / 2.0 * (1.0 + r.uniform(-SECTION_TOL, SECTION_TOL) * 0.5)
    radii0 = [r.uniform(*st["r"]) for _ in range(4)]
    if bow is None:
        amp = r.uniform(*st["bow"]) * min(1.0, length / 2.0)
        ang = r.uniform(0, 2 * math.pi)
        bow = (amp * math.cos(ang), amp * math.sin(ang))
    if twist_deg is None:
        twist_deg = r.uniform(-st["twist"], st["twist"]) * min(1.0, length / 2.0)
    taper = r.uniform(-st["taper"], st["taper"])
    ch = min(st["chamfer"], length * 0.1)
    n_seg = max(2, int(math.ceil((length - 2 * ch) / st["seg"])))
    xs = [0.0, ch] + [ch + (length - 2 * ch) * i / n_seg for i in range(1, n_seg)] + [length - ch, length]
    for x in extra_x:
        if 2 * ch < x < length - 2 * ch:
            xs.append(x)
    xs = sorted(xs)
    clean = [xs[0]]
    for x in xs[1:]:
        if x - clean[-1] > 0.004 or x == length:
            clean.append(x)
        elif x == length:
            clean[-1] = x
    xs = clean
    s1 = seed * 0.37 + 11.0
    verts, faces, mats, rings = [], [], [], []
    for i, x in enumerate(xs):
        t = x / length
        end = i == 0 or i == len(xs) - 1
        scale = 1.0 + taper * (t - 0.5)
        if profile_fn is not None:
            scale *= profile_fn(t)
        hw = hw0 * scale - (ch if end else 0.0)
        hd = hd0 * scale - (ch if end else 0.0)
        radii = []
        for c in range(4):
            rc = radii0[c] * (1.0 + st["r_var"] * _n1(x / 0.35, s1 + c * 3.1))
            if radius_fn is not None:
                rc = radius_fn(x, c, rc)
            radii.append(max(0.001, rc))
        ring = _ring(max(hw, 0.002), max(hd, 0.002), radii, st["cseg"], st["side"])
        tw = math.radians(twist_deg) * (t - 0.5)
        ct, stw = math.cos(tw), math.sin(tw)
        by = bow[0] * 4.0 * t * (1.0 - t)
        bz = bow[1] * 4.0 * t * (1.0 - t)
        idx = []
        jag = 0.0
        for (y, z, a) in ring:
            off = st["adze"] * (noise.noise(Vector((x / st["adze_l"], math.cos(a) * 0.9 + s1, math.sin(a) * 0.9)))
                                + 0.4 * noise.noise(Vector((x / (st["adze_l"] * 0.31), math.cos(a) * 2.0, s1 + math.sin(a) * 2.0))))
            if stone:
                off += min(hw0, hd0) * (0.13 * noise.noise(Vector((x / 0.16 + s1, math.cos(a) * 0.8, math.sin(a) * 0.8)))
                                        + 0.05 * noise.noise(Vector((x / 0.05 + s1, math.cos(a) * 2.5, math.sin(a) * 2.5))))
            yy = y + off * math.cos(a)
            zz = z + off * math.sin(a)
            if cup and zz > 0:
                zz += cup * (yy / hw0) ** 2 * min(1.0, zz / hd0 * 1.5)
            if dish and zz > 0:
                zz -= dish * (1.0 - min(1.0, (yy / hw0) ** 2)) * math.sin(math.pi * t) * min(1.0, zz / hd0)
            yr = yy * ct - zz * stw
            zr = yy * stw + zz * ct
            xx = x
            if end and (end_jag[0] if i == 0 else end_jag[1]):
                amp = end_jag[0] if i == 0 else end_jag[1]
                xx += amp * noise.noise(Vector((yy / 0.012, zz / 0.012, s1 + i)))
            idx.append(len(verts))
            verts.append((xx, yr + by, zr + bz))
        rings.append(idx)
    n = len(rings[0])
    for i in range(len(rings) - 1):
        a, b = rings[i], rings[i + 1]
        for j in range(n):
            k = (j + 1) % n
            faces.append((a[j], a[k], b[k], b[j]))
            mats.append(0)
    faces.append(tuple(reversed(rings[0])))
    mats.append(0 if stone else 1)
    faces.append(tuple(rings[-1]))
    mats.append(0 if stone else 1)
    return verts, faces, mats, rings


def frame_matrix(a, b, depth_dir=(0.0, 0.0, 1.0)) -> Matrix:
    """4x4 matrix: origin ``a``, local X towards ``b``, local Z along ``depth_dir`` (orthogonalised)."""
    a, b = Vector(a), Vector(b)
    x = (b - a).normalized()
    d = Vector(depth_dir)
    z = d - x * x.dot(d)
    if z.length < 1e-6:
        z = Vector((0.0, 0.0, 1.0)) - x * x.z
        if z.length < 1e-6:
            z = Vector((0.0, 1.0, 0.0))
    z.normalize()
    y = z.cross(x)
    m = Matrix((x, y, z)).transposed().to_4x4()
    m.translation = a
    return m


def apply_cut(verts, rings, at_start, matrix, plane_point, plane_normal):
    """Re-cut one end of a swept piece to a world plane (plumb, level or mitre cut).

    The two end rings (cap and chamfer) slide along local X onto the plane, keeping their spacing.
    """
    inv = matrix.inverted()
    pl = inv @ Vector(plane_point)
    nl = (inv.to_3x3() @ Vector(plane_normal)).normalized()
    if abs(nl.x) < 0.05:
        return
    end_rings = (rings[0], rings[1]) if at_start else (rings[-1], rings[-2])
    x_end = verts[end_rings[0][0]][0]
    for ring in end_rings:
        for vi in ring:
            x, y, z = verts[vi]
            xp = pl.x - ((y - pl.y) * nl.y + (z - pl.z) * nl.z) / nl.x
            verts[vi] = (xp + (x - x_end), y, z)


def make_object(name, verts, faces, mats, matrix, materials, coll, smooth_deg=50.0, weighted=True):
    """Mesh object from raw data, linked into ``coll``, with smooth-by-angle and weighted normals."""
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata([tuple(v) for v in verts], [], [tuple(f) for f in faces])
    mesh.update()
    if mats:
        mesh.polygons.foreach_set("material_index", mats)
    for m in materials:
        mesh.materials.append(m)
    obj = bpy.data.objects.new(name, mesh)
    coll.objects.link(obj)
    obj.matrix_world = matrix
    if smooth_deg:
        hs.shade_smooth_by_angle(obj, smooth_deg, weighted=weighted)
    return obj


def deform_object(obj, region):
    """Apply :func:`roof_deform_dz` to an object's vertices (world-space offset, local storage)."""
    if not region:
        return
    m = obj.matrix_world
    inv = m.inverted()
    for v in obj.data.vertices:
        w = m @ v.co
        w.z += roof_deform_dz(w.x, w.y, w.z, region)
        v.co = inv @ w
    obj.data.update()


def write_attrs(obj, fn):
    """Evaluate ``fn(world_pos, world_normal) -> {name: value}`` per vertex and store float attributes."""
    mesh = obj.data
    m = obj.matrix_world
    nm = m.to_3x3().inverted().transposed()
    values = {}
    for i, v in enumerate(mesh.vertices):
        res = fn(m @ v.co, (nm @ v.normal).normalized())
        for k, val in res.items():
            values.setdefault(k, [0.0] * len(mesh.vertices))[i] = float(val)
    for k, arr in values.items():
        attr = mesh.attributes.get(k) or mesh.attributes.new(k, "FLOAT", "POINT")
        attr.data.foreach_set("value", arr)


# ---------------------------------------------------------------------------------------- materials
_MATS = {}


def _attr(g, name):
    return hs.mask_attribute(g, name)


def timber_material(name="hs_timber", shelter=(1.41, 0.84, 0.47), weather=(1.60, 1.20, 0.86),
                    bleach=(1.75, 1.45, 1.10), rough_base=0.78, seed=0.0, tint=None):
    """The master timber shader. Base: rough_wood scan glued to each piece (object box projection,
    grain along local X, random offset / flip / tint per object). Its colour is graded into five
    states by the per-vertex attributes of :func:`timber_attrs`: sheltered warm brown (#7d5a3c),
    weathered silver-brown (#958a7b) with long dark checks, bleached tops (#aaa192), dust film on
    covered up-facing faces, soot, hand polish (#5e4029, roughness 0.35), deck traffic lane
    (#8a6a48, roughness 0.42), rust halos round nails, and the ground-contact splash (#4c3b2d) on the
    bottom 0.45 m. Multipliers are linear RGB relative to the scan (mean linear ~0.145, 0.122, 0.095).
    """
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    base = hs.pbr_layer(g, "timber.structural_posts_beams", projection="box", space="object", rotation_deg=90,
                        tile_scale=2.0, random_offset=1.0, random_flip=True, seed=seed,
                        random_tint=(0.014, 0.12, 0.2), use_height=False, tint=tint)
    # knots and grain at lower contrast than the scan (it reads as pallet pine otherwise)
    c = g.mix(0.42, base.color, (0.15, 0.126, 0.099, 1.0), "RGBA")
    obj_rand = g.node("ShaderNodeObjectInfo").outputs["Random"]
    r2 = g.math("FRACT", g.math("MULTIPLY", obj_rand, 17.31))
    # member age: a few visibly older / darker pieces, a few newer ones, the rest spread between
    old = g.math("MAXIMUM", _attr(g, "age"), g.map_range(obj_rand, 0.8, 0.9, 0.0, 1.0))
    new = g.map_range(obj_rand, 0.1, 0.03, 0.0, 1.0)
    c = g.mix(old, c, g.mix(0.4, g.mix(1.0, c, (0.62, 0.58, 0.58, 1.0), "RGBA", blend="MULTIPLY"),
                            (0.075, 0.068, 0.062, 1.0), "RGBA"), "RGBA")
    c = g.mix(new, c, g.mix(1.0, c, (1.12, 1.05, 0.9, 1.0), "RGBA", blend="MULTIPLY"), "RGBA")
    lum = g.node("ShaderNodeRGBToBW")
    g.link(c, lum.inputs["Color"])
    lum_c = g.combine_xyz(lum.outputs["Val"], lum.outputs["Val"], lum.outputs["Val"])

    def mul(col, k):
        return g.mix(1.0, col, tuple(k) + (1.0,), "RGBA", blend="MULTIPLY")
    sheltered = mul(c, shelter)
    weathered = g.mix(0.22, mul(lum_c, weather), mul(c, weather), "RGBA")
    bleached = mul(lum_c, bleach)
    ground = mul(c, (0.5, 0.36, 0.27))
    polished = mul(c, (0.80, 0.43, 0.24))

    # weathering, broken up so it follows the grain a little
    brk = hs.mask_noise(g, scale_m=0.25, threshold=0.5, softness=0.35, space="object", per_object=True, seed=seed + 1)
    wx = g.math("ADD", _attr(g, "wx"), g.math("MULTIPLY", g.math("SUBTRACT", brk, 0.5), 0.35))
    wx = g.math("ADD", wx, g.math("MULTIPLY", g.math("SUBTRACT", r2, 0.5), 0.45))       # per-piece exposure
    wx = g.math("ADD", wx, g.math("SUBTRACT", g.math("MULTIPLY", old, 0.25), g.math("MULTIPLY", new, 0.3)), clamp=True)
    wx = hs.mask_levels(g, wx, 0.25, 0.75)
    col = g.mix(wx, sheltered, weathered, "RGBA")
    rough = g.mix(wx, rough_base - 0.03, rough_base + 0.07, "FLOAT")
    bl = g.math("MULTIPLY", _attr(g, "bleach"), g.math("ADD", 0.55, g.math("MULTIPLY", brk, 0.6)), clamp=True)
    col = g.mix(bl, col, bleached, "RGBA")
    # per-piece value spread so neighbouring boards and balusters read as different sticks
    col = g.vmath("SCALE", col, scale=g.map_range(g.math("FRACT", g.math("MULTIPLY", obj_rand, 5.77)), 0.0, 1.0, 0.76, 1.2))
    # long checks along the grain on weathered faces (object space, stretched along X)
    tex = g.node("ShaderNodeTexCoord")
    scale_v = g.vmath("MULTIPLY", tex.outputs["Object"], (1.3, 55.0, 55.0))
    scale_v = g.vmath("ADD", scale_v, g.combine_xyz(g.math("MULTIPLY", obj_rand, 50.0), 0.0, 0.0))
    nz = g.node("ShaderNodeTexNoise", noise_dimensions="3D")
    g.link(scale_v, nz.inputs["Vector"])
    nz.inputs["Scale"].default_value = 1.0
    nz.inputs["Detail"].default_value = 3.0
    line = g.map_range(g.math("ABSOLUTE", g.math("SUBTRACT", hs.socket(nz.outputs, "Fac"), 0.5)), 0.0, 0.018, 1.0, 0.0)
    gate = hs.mask_noise(g, scale_m=0.5, threshold=0.55, softness=0.1, space="object", per_object=True, seed=seed + 4)
    checks = g.math("MULTIPLY", g.math("MULTIPLY", line, gate), g.math("ADD", 0.25, wx), clamp=True)
    col = g.mix(g.math("MULTIPLY", checks, 0.75), col, mul(col, (0.22, 0.2, 0.18)), "RGBA")
    # water marks: dark streaks running down below joints (attribute "wet") on weathered faces
    wv = g.vmath("MULTIPLY", tex.outputs["Object"], (2.5, 40.0, 40.0))
    wn = g.node("ShaderNodeTexNoise", noise_dimensions="4D")
    g.link(wv, wn.inputs["Vector"])
    g.link(g.math("MULTIPLY", obj_rand, 23.0), wn.inputs["W"])
    wn.inputs["Scale"].default_value = 1.0
    wet = g.math("MULTIPLY", _attr(g, "wet"), g.map_range(hs.socket(wn.outputs, "Fac"), 0.4, 0.62, 0.15, 1.0), clamp=True)
    col = g.mix(g.math("MULTIPLY", wet, 0.75), col, mul(col, (0.42, 0.38, 0.36)), "RGBA")
    # ground contact: red soil splash and damp darkening over the bottom 0.4 m, speckles above it
    gmask = hs.mask_height(g, 0.04, 0.42, noise_scale_m=0.1, noise_amount=0.5, seed=seed + 2)
    col = g.mix(g.math("MULTIPLY", gmask, 0.9), col, g.mix(0.45, ground, (0.2, 0.085, 0.04, 1.0), "RGBA"), "RGBA")
    rough = g.mix(gmask, rough, 0.93, "FLOAT")
    spk = g.math("MULTIPLY", hs.mask_noise(g, scale_m=0.012, threshold=0.64, softness=0.05, space="object", per_object=True, seed=seed + 8),
                 hs.mask_height(g, 0.1, 0.65, noise_scale_m=0.15, noise_amount=0.4, seed=seed + 9))
    col = g.mix(g.math("MULTIPLY", spk, 0.8), col, (0.22, 0.095, 0.045, 1.0), "RGBA")
    # grimy hand-height band (attribute "grime") on posts by the stairs and the door
    grm = g.math("MULTIPLY", _attr(g, "grime"), g.map_range(brk, 0.0, 1.0, 0.55, 1.0), clamp=True)
    col = g.mix(grm, col, mul(g.mix(0.4, col, lum_c, "RGBA"), (0.42, 0.37, 0.33)), "RGBA")
    rough = g.mix(grm, rough, 0.55, "FLOAT")
    # soot
    sm = g.math("MULTIPLY", _attr(g, "soot"), g.math("ADD", 0.6, g.math("MULTIPLY", brk, 0.5)), clamp=True)
    col = g.mix(sm, col, (0.035, 0.028, 0.022, 1.0), "RGBA")
    rough = g.mix(sm, rough, 0.9, "FLOAT")
    # hand polish
    pm = hs.mask_levels(g, _attr(g, "polish"), 0.15, 0.85)
    col = g.mix(pm, col, polished, "RGBA")
    rough = g.mix(pm, rough, 0.36, "FLOAT")
    # traffic lane on deck boards and treads
    fine = hs.mask_noise(g, scale_m=0.06, threshold=0.5, softness=0.3, space="object", per_object=True, seed=seed + 6)
    lm = g.math("MULTIPLY", hs.mask_levels(g, _attr(g, "lane"), 0.1, 0.9), g.math("ADD", 0.75, g.math("MULTIPLY", fine, 0.25)), clamp=True)
    lane_col = mul(g.mix(0.6, c, lum_c, "RGBA"), (1.9, 1.25, 0.75))
    col = g.mix(lm, col, lane_col, "RGBA")
    rough = g.mix(lm, rough, 0.42, "FLOAT")
    # settled dust on covered up-facing faces
    dm = g.math("MULTIPLY", _attr(g, "dust"), g.math("ADD", 0.45, g.math("MULTIPLY", fine, 0.55)), clamp=True)
    dm = g.math("MULTIPLY", dm, g.math("SUBTRACT", 1.0, g.math("MULTIPLY", lm, 0.8)), clamp=True)
    col = g.mix(g.math("MULTIPLY", dm, 0.7), col, (0.40, 0.24, 0.135, 1.0), "RGBA")
    rough = g.mix(dm, rough, 0.95, "FLOAT")
    # rust halos round nails
    nm_ = g.math("MULTIPLY", hs.mask_levels(g, _attr(g, "nail"), 0.25, 0.9), g.math("ADD", 0.5, g.math("MULTIPLY", fine, 0.7)), clamp=True)
    col = g.mix(nm_, col, (0.075, 0.03, 0.012, 1.0), "RGBA")
    # roughness keeps a little of the scan's own variation
    rough = g.math("ADD", rough, g.math("MULTIPLY", g.math("SUBTRACT", base.roughness, 0.5), 0.25), clamp=True)
    layer = hs.Layer(color=col, roughness=rough, metallic=0.0, ao=base.ao, normal=base.normal)
    hs.finish_material(mat, g, layer, displacement="bump", ao_strength=0.35)
    _MATS[name] = mat
    return mat


def endgrain_material():
    """Cut ends: growth rings round an off-centre pith, radial checks, greyed where weathered."""
    name = "hs_timber_endgrain"
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    tc = g.node("ShaderNodeTexCoord").outputs["Object"]
    rnd = g.node("ShaderNodeObjectInfo").outputs["Random"]
    _x, y, z = g.separate_xyz(tc)
    py = g.math("ADD", y, g.math("MULTIPLY", g.math("SUBTRACT", rnd, 0.5), 0.12))
    pz = g.math("ADD", z, g.math("MULTIPLY", g.math("SUBTRACT", g.math("FRACT", g.math("MULTIPLY", rnd, 7.3)), 0.5), 0.12))
    radial = g.combine_xyz(0.0, py, pz)
    wave = g.node("ShaderNodeTexWave", wave_type="RINGS", rings_direction="SPHERICAL")
    g.link(radial, wave.inputs["Vector"])
    wave.inputs["Scale"].default_value = 70.0
    wave.inputs["Distortion"].default_value = 6.0
    wave.inputs["Detail"].default_value = 3.0
    wave.inputs["Detail Scale"].default_value = 2.0
    rings = hs.socket(wave.outputs, "Fac")
    col = g.mix(rings, (0.085, 0.05, 0.027, 1.0), (0.145, 0.09, 0.05, 1.0), "RGBA")
    ang = g.math("ARCTAN2", pz, py)
    nz = g.node("ShaderNodeTexNoise", noise_dimensions="2D")
    g.link(g.combine_xyz(g.math("MULTIPLY", ang, 2.0), g.math("MULTIPLY", rnd, 30.0), 0.0), nz.inputs["Vector"])
    nz.inputs["Scale"].default_value = 3.0
    crack = g.map_range(g.math("ABSOLUTE", g.math("SUBTRACT", hs.socket(nz.outputs, "Fac"), 0.5)), 0.0, 0.012, 1.0, 0.0)
    dist = g.vmath("LENGTH", radial)
    crack = g.math("MULTIPLY", crack, g.map_range(dist, 0.005, 0.05, 0.0, 1.0), clamp=True)
    wx = hs.mask_levels(g, _attr(g, "wx"), 0.2, 0.9)
    grey = g.mix(0.5, col, (0.17, 0.152, 0.13, 1.0), "RGBA")
    col = g.mix(wx, col, grey, "RGBA")
    stain = g.math("MULTIPLY", hs.mask_height(g, 0.1, 0.65, noise_scale_m=0.05, noise_amount=0.5, seed=4),
                   hs.mask_noise(g, scale_m=0.04, threshold=0.4, softness=0.3, space="object", per_object=True, seed=6))
    col = g.mix(g.math("MULTIPLY", stain, 0.8), col, (0.06, 0.035, 0.02, 1.0), "RGBA")
    col = g.mix(crack, col, (0.02, 0.015, 0.01, 1.0), "RGBA")
    soot = _attr(g, "soot")
    col = g.mix(soot, col, (0.035, 0.028, 0.022, 1.0), "RGBA")
    bump = g.node("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.25
    bump.inputs["Distance"].default_value = 0.001
    g.link(g.math("SUBTRACT", rings, crack), bump.inputs["Height"])
    layer = hs.Layer(color=col, roughness=0.88, metallic=0.0, normal=bump.outputs["Normal"])
    hs.finish_material(mat, g, layer, displacement="bump")
    _MATS[name] = mat
    return mat


def pole_material():
    """Gum pole: pale debarked wood with bark strips left on it (bark scan by an elongated mask)."""
    name = "hs_timber_pole"
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    wood = hs.pbr_layer(g, "timber.structural_posts_beams", projection="box", space="object", rotation_deg=90,
                        tile_scale=2.0, random_offset=1.0, random_flip=True, random_tint=(0.01, 0.1, 0.12),
                        use_height=False, tint=(1.18, 0.95, 0.72), blend=0.25)
    bark = hs.pbr_layer(g, "timber.bark", projection="box", space="object", rotation_deg=90, tile_scale=0.3,
                        random_offset=1.0, use_height=False, blend=0.25, tint=(0.9, 0.85, 0.8))
    tc = g.node("ShaderNodeTexCoord").outputs["Object"]
    nz = g.node("ShaderNodeTexNoise", noise_dimensions="4D")
    g.link(g.vmath("MULTIPLY", tc, (2.0, 14.0, 14.0)), nz.inputs["Vector"])
    g.link(g.math("MULTIPLY", g.node("ShaderNodeObjectInfo").outputs["Random"], 40.0), nz.inputs["W"])
    nz.inputs["Scale"].default_value = 1.0
    nz.inputs["Detail"].default_value = 4.0
    m = g.map_range(hs.socket(nz.outputs, "Fac"), 0.56, 0.6, 0.0, 1.0)
    layer = hs.mix_layers(g, wood, bark, m)
    wx = hs.mask_levels(g, _attr(g, "wx"), 0.3, 0.9)
    layer.color = g.mix(g.math("MULTIPLY", wx, 0.5), layer.color, (0.14, 0.115, 0.088, 1.0), "RGBA")
    gm = hs.mask_height(g, 0.04, 0.42, noise_scale_m=0.1, noise_amount=0.5)
    layer.color = g.mix(g.math("MULTIPLY", gm, 0.9), layer.color, (0.11, 0.05, 0.026, 1.0), "RGBA")
    layer.color = g.mix(_attr(g, "soot"), layer.color, (0.035, 0.028, 0.022, 1.0), "RGBA")
    layer.roughness = g.math("ADD", layer.roughness, 0.15, clamp=True)
    hs.finish_material(mat, g, layer, displacement="bump", ao_strength=0.3)
    _MATS[name] = mat
    return mat


def stone_material():
    """Field stone of the piers and steps (#8d8177, some iron-stained), splash-stained at the soil."""
    name = "hs_tb_stone"
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    rock = hs.pbr_layer(g, "ground.rock", projection="box", space="object", random_offset=1.0, random_rotation_deg=180,
                        blend=0.3, tile_scale=0.6, random_tint=(0.02, 0.3, 0.22), use_height=False, tint=(0.52, 0.72, 1.1))
    gm = hs.mask_height(g, 0.0, 0.18, noise_scale_m=0.06, noise_amount=0.5, seed=3)
    rock.color = g.mix(g.math("MULTIPLY", gm, 0.4), rock.color, (0.2, 0.12, 0.075, 1.0), "RGBA")
    up = hs.mask_slope(g, 25, 60)
    dust = hs.mask_noise(g, scale_m=0.05, threshold=0.45, softness=0.25, space="object", seed=5)
    rock.color = g.mix(g.math("MULTIPLY", g.math("MULTIPLY", up, dust), 0.5), rock.color, (0.42, 0.25, 0.14, 1.0), "RGBA")
    rock.roughness = g.math("ADD", rock.roughness, 0.1, clamp=True)
    hs.finish_material(mat, g, rock, displacement="bump", ao_strength=0.5)
    _MATS[name] = mat
    return mat


def metal_material(name, color, rough, metallic=1.0, rust=0.0):
    """Small fixings: nails, bolts, washers, wire. ``rust`` 0..1 blends in a rust skin by noise."""
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    m = hs.mask_noise(g, scale_m=0.01, threshold=1.0 - rust, softness=0.2, space="object", per_object=True, seed=9) \
        if rust > 0 else 0.0
    col = g.mix(m, tuple(color) + (1.0,), (0.11, 0.045, 0.018, 1.0), "RGBA")
    layer = hs.Layer(color=col, roughness=g.mix(m, rough, 0.88, "FLOAT"), metallic=g.mix(m, metallic, 0.0, "FLOAT"))
    hs.finish_material(mat, g, layer)
    _MATS[name] = mat
    return mat


def weep_material():
    """Rust weep decal: a halo round the nail and a tapering streak below it. UV in metres
    (u across, v down from the nail); the attribute ``weep_len`` is the streak length."""
    name = "hs_tb_rust_weep"
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    uv = g.node("ShaderNodeUVMap", uv_map="UVMap").outputs["UV"]
    u, v, _ = g.separate_xyz(uv)
    length = _attr(g, "weep_len")
    halo = g.map_range(g.vmath("LENGTH", g.combine_xyz(u, v, 0.0)), 0.004, 0.016, 0.85, 0.0)
    vt = g.math("DIVIDE", v, g.math("MAXIMUM", length, 0.01))
    width = g.math("MULTIPLY_ADD", vt, 0.004, 0.004)
    across = g.map_range(g.math("DIVIDE", g.math("ABSOLUTE", u), width), 0.3, 1.0, 1.0, 0.0)
    along = g.math("MULTIPLY", g.map_range(vt, 0.0, 1.0, 0.75, 0.0), g.map_range(v, -0.004, 0.003, 0.0, 1.0))
    nz = g.node("ShaderNodeTexNoise", noise_dimensions="3D")
    g.link(g.combine_xyz(g.math("MULTIPLY", u, 3.0), g.math("MULTIPLY", v, 0.6), g.node("ShaderNodeObjectInfo").outputs["Random"]), nz.inputs["Vector"])
    nz.inputs["Scale"].default_value = 90.0
    streak = g.math("MULTIPLY", g.math("MULTIPLY", across, along), g.map_range(hs.socket(nz.outputs, "Fac"), 0.3, 0.7, 0.3, 1.0))
    alpha = g.math("MAXIMUM", halo, streak, clamp=True)
    col = g.mix(halo, (0.16, 0.06, 0.02, 1.0), (0.07, 0.028, 0.012, 1.0), "RGBA")
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=0.85), alpha=alpha)
    _MATS[name] = mat
    return mat


def simple(name, color, rough, metallic=0.0):
    """Cached plain material."""
    if name not in _MATS:
        _MATS[name] = hs.simple_material(name, color, rough, metallic)
    return _MATS[name]


def dust_fill_material():
    """Red dust and litter packed in the inner deck gaps."""
    name = "hs_tb_gap_dust"
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    dirt = hs.pbr_layer(g, "ground.dirt_red", tile_scale=0.5, roughness_offset=0.2, use_height=False)
    dirt.color = g.mix(0.4, dirt.color, (0.38, 0.22, 0.12, 1.0), "RGBA")
    hs.finish_material(mat, g, dirt, displacement="bump")
    _MATS[name] = mat
    return mat


# ----------------------------------------------------------------------------------- piece builders
class Builder:
    """Collects the pieces of the structure, their fixings and decals."""

    def __init__(self, scene=None, collection_name=None, prefix=None, attrs_fn=None):
        """``collection_name`` / ``prefix`` (default ``hs_structure`` / ``hs_tb_``) let another building
        reuse the builder; ``attrs_fn(p, n) -> {name: value}`` gives the default weathering attributes of
        every member and pole (default :func:`timber_attrs`, which reads the homestead's roof footprint)."""
        self.coll = hs.get_collection(collection_name, scene=scene) if collection_name else collection(scene)
        self.prefix = prefix or PREFIX
        self.attrs_fn = attrs_fn or (lambda p, n: timber_attrs(p, n))
        self.objects = []
        self.timber = timber_material()
        self.timber_east = timber_material("hs_timber_east", shelter=(1.6, 0.78, 0.42), weather=(1.60, 1.20, 0.86),
                                           bleach=(1.8, 1.5, 1.15), seed=3.0)
        self.timber_new = timber_material("hs_timber_new", shelter=(2.1, 1.6, 0.85), weather=(2.1, 1.65, 0.95),
                                          bleach=(2.3, 1.9, 1.2), rough_base=0.7, seed=5.0)
        self.endgrain = endgrain_material()
        self.pole_mat = pole_material()
        self.stone = stone_material()
        self.nails = []          # (location, normal, kind)
        self.weeps = []          # (location, normal, length)
        self.bolts = []          # (location, normal, size)
        self.wires = []          # list of polylines (world)
        self.strings = []
        self._bvh = {}

    # -- generic pieces
    def member(self, name, a, b, width, depth, depth_dir=(0, 0, 1), style="sawn", seed=None, cut_a=None, cut_b=None,
               region=None, material=None, attrs=None, extend=(0.0, 0.0), **sweep_kw):
        """One rectangular timber from ``a`` to ``b`` (layout centroid axis). ``cut_a``/``cut_b`` are
        (point, normal) world planes or the words "plumb" / "level"; ``region`` the roof sag region."""
        a, b = Vector(a), Vector(b)
        d = (b - a).normalized()
        a = a - d * extend[0]
        b = b + d * extend[1]
        seed = zlib.crc32(name.encode()) % 100000 if seed is None else seed
        m = frame_matrix(a, b, depth_dir)
        verts, faces, mats, rings = sweep((b - a).length, width, depth, style, seed, **sweep_kw)
        for at_start, cut, p in ((True, cut_a, a), (False, cut_b, b)):
            if cut is None:
                continue
            if cut == "plumb":
                h = Vector((d.x, d.y, 0.0))
                if h.length < 1e-6:
                    continue
                cut = (p, h.normalized())
            elif cut == "level":
                cut = (p, Vector((0.0, 0.0, 1.0)))
            apply_cut(verts, rings, at_start, m, cut[0], cut[1])
        obj = make_object(self.prefix + name, verts, faces, mats, m, [material or self.timber, self.endgrain], self.coll)
        deform_object(obj, region)
        write_attrs(obj, attrs or self.attrs_fn)
        self.objects.append(obj)
        return obj

    def pole(self, name, a, b, dia, seed=None, taper=0.12, segs=12, seg_len=0.12, lump=0.05, region=None,
             material=None, attrs=None, crook=0.01, top_rot=0.0):
        """A round pole / log from ``a`` to ``b``: tapered, lumpy, crooked, with end-grain caps."""
        a, b = Vector(a), Vector(b)
        seed = zlib.crc32(name.encode()) % 100000 if seed is None else seed
        r = rng("pole", seed)
        length = (b - a).length
        m = frame_matrix(a, b, (0, 0, 1) if abs((b - a).normalized().z) < 0.9 else (0, 1, 0))
        n_ring = max(3, int(math.ceil(length / seg_len)) + 1)
        xs = [0.0, 0.004] + [length * i / (n_ring - 1) for i in range(1, n_ring - 1)] + [length - 0.004, length]
        bow_a = r.uniform(0, 2 * math.pi)
        s1 = r.uniform(0, 100)
        verts, faces, mats, rings = [], [], [], []
        for i, x in enumerate(xs):
            t = x / length
            rad = dia / 2.0 * (1.0 + taper * (0.5 - t))
            if i in (0, len(xs) - 1):
                rad -= 0.004
            bx = crook * math.sin(math.pi * t) * math.cos(bow_a) + 0.4 * crook * _n1(t * 3, s1)
            by = crook * math.sin(math.pi * t) * math.sin(bow_a) + 0.4 * crook * _n1(t * 3, s1 + 9)
            idx = []
            for k in range(segs):
                ang = 2 * math.pi * k / segs
                rr = rad * (1.0 + lump * noise.noise(Vector((x / 0.25, math.cos(ang) * 1.2 + s1, math.sin(ang) * 1.2))))
                idx.append(len(verts))
                verts.append((x, rr * math.cos(ang) + bx, rr * math.sin(ang) + by))
            rings.append(idx)
        for i in range(len(rings) - 1):
            for j in range(segs):
                k = (j + 1) % segs
                faces.append((rings[i][j], rings[i][k], rings[i + 1][k], rings[i + 1][j]))
                mats.append(0)
        faces.append(tuple(reversed(rings[0])))
        mats.append(1)
        faces.append(tuple(rings[-1]))
        mats.append(1)
        obj = make_object(self.prefix + name, verts, faces, mats, m, [material or self.pole_mat, self.endgrain], self.coll,
                          smooth_deg=60.0, weighted=False)
        deform_object(obj, region)
        write_attrs(obj, attrs or self.attrs_fn)
        self.objects.append(obj)
        return obj

    def stone_slab(self, name, centre, size, yaw_deg=0.0, seed=None, material=None):
        """A lumpy flat field stone centred at ``centre`` (x, y, z of its middle), ``size`` (l, w, h)."""
        seed = zlib.crc32(name.encode()) % 100000 if seed is None else seed
        l, w, h = size
        rr = rng("stone", seed)
        radii = [min(w, h) * rr.uniform(0.12, 0.32) for _ in range(4)]
        verts, faces, mats, rings = sweep(l, w, h, "adzed", seed, stone=True, bow=(0.0, rr.uniform(-0.2, 0.2) * h),
                                          twist_deg=rr.uniform(-8, 8),
                                          radius_fn=lambda x, c, r: radii[c],
                                          profile_fn=lambda t: max(0.72, (1.0 - abs(2 * t - 1) ** 7)) ** 0.5)
        yaw = math.radians(yaw_deg)
        tilt = Matrix.Rotation(math.radians(rr.uniform(-4, 4)), 4, "X") @ Matrix.Rotation(math.radians(rr.uniform(-3, 3)), 4, "Y")
        m = Matrix.Translation(Vector(centre)) @ Matrix.Rotation(yaw, 4, "Z") @ tilt @ Matrix.Translation((-l / 2, 0, 0))
        obj = make_object(self.prefix + name, verts, faces, mats, m, [material or self.stone], self.coll,
                          smooth_deg=70.0, weighted=False)
        self.objects.append(obj)
        return obj

    # -- fixings
    def surface_hit(self, obj, origin, direction, dist=0.5):
        """World-space ray cast against one piece: (location, normal) or (None, None)."""
        key = obj.name
        if key not in self._bvh:
            m = obj.matrix_world
            self._bvh[key] = BVHTree.FromPolygons([m @ v.co for v in obj.data.vertices],
                                                  [tuple(p.vertices) for p in obj.data.polygons])
        loc, nor, _i, _d = self._bvh[key].ray_cast(Vector(origin), Vector(direction).normalized(), dist)
        return loc, nor

    def nail_on(self, obj, origin, direction, kind="nail", weep=None):
        """Drive a nail into ``obj`` where the ray hits it; optional rust weep of ``weep`` metres."""
        loc, nor = self.surface_hit(obj, origin, direction)
        if loc is None:
            return False
        self.nails.append((loc, nor, kind))
        if weep:
            self.weeps.append((loc, nor, weep))
        return True

    def finish_fixings(self):
        """Join all nail heads, bolts, washers into a few objects; build the weep decals and wires."""
        r = rng("fixings")
        groups = {"bright": [], "rusty": []}
        for loc, nor, kind in self.nails:
            groups["rusty" if (kind == "rusty" or r.random() < 0.55) else "bright"].append((loc, nor, kind))
        mats = {"bright": metal_material("hs_tb_nail_bright", (0.42, 0.42, 0.40), 0.42, rust=0.25),
                "rusty": metal_material("hs_tb_nail_rusty", (0.25, 0.22, 0.2), 0.6, rust=0.75)}
        for key, items in groups.items():
            if not items:
                continue
            bm = bmesh.new()
            for loc, nor, kind in items:
                dia = r.uniform(0.008, 0.010)
                proud = r.uniform(0.0005, 0.0025) if r.random() < 0.25 else 0.0006
                _disc(bm, loc, nor, dia / 2, proud + 0.0008, 7, dome=0.0008, tilt=r.uniform(0, 12) if r.random() < 0.2 else 0.0)
            obj = hs.object_from_bmesh(self.prefix + "nails_" + key, bm, self.coll, smooth_angle_deg=60)
            obj.data.materials.append(mats[key])
            self.objects.append(obj)
        if self.bolts:
            bm = bmesh.new()
            for loc, nor, size in self.bolts:
                _square_washer(bm, loc, nor, size, 0.004, r.uniform(-15, 15))
                _disc(bm, loc + nor * 0.004, nor, size * 0.28, 0.009, 6, dome=0.0)
                _disc(bm, loc + nor * 0.013, nor, size * 0.12, 0.012, 6, dome=0.002)
            obj = hs.object_from_bmesh(self.prefix + "bolts", bm, self.coll, smooth_angle_deg=35)
            obj.data.materials.append(metal_material("hs_tb_bolt", (0.2, 0.19, 0.18), 0.65, rust=0.8))
            self.objects.append(obj)
        if self.weeps:
            self.objects.append(_weep_decals(self.weeps, self.coll, self.prefix))
        if self.wires:
            bm = bmesh.new()
            for path in self.wires:
                _tube(bm, path, 0.0015, 5)
            obj = hs.object_from_bmesh(self.prefix + "wire", bm, self.coll, smooth_angle_deg=80)
            obj.data.materials.append(metal_material("hs_tb_wire", (0.34, 0.33, 0.31), 0.55, rust=0.45))
            self.objects.append(obj)
        if self.strings:
            bm = bmesh.new()
            for path in self.strings:
                _tube(bm, path, 0.0025, 6)
            obj = hs.object_from_bmesh(self.prefix + "sisal_string", bm, self.coll, smooth_angle_deg=80)
            obj.data.materials.append(simple("hs_tb_sisal", (0.42, 0.34, 0.2), 0.9))
            self.objects.append(obj)


def _basis(nor):
    nor = Vector(nor).normalized()
    t = Vector((0, 0, 1)) if abs(nor.z) < 0.9 else Vector((1, 0, 0))
    u = t.cross(nor).normalized()
    v = nor.cross(u)
    return u, v, nor


def _disc(bm, loc, nor, radius, height, segs, dome=0.0, tilt=0.0):
    """A small cylinder (nail head, bolt) standing on ``loc`` along ``nor``; ``dome`` raises its centre."""
    u, v, n = _basis(nor)
    if tilt:
        n = (n + u * math.tan(math.radians(tilt))).normalized()
    base = Vector(loc) - n * 0.0005
    bot, top = [], []
    for k in range(segs):
        a = 2 * math.pi * k / segs
        d = u * math.cos(a) * radius + v * math.sin(a) * radius
        bot.append(bm.verts.new(base + d))
        top.append(bm.verts.new(base + d + n * height))
    c = bm.verts.new(base + n * (height + dome))
    bm.faces.new(list(reversed(bot)))
    for k in range(segs):
        j = (k + 1) % segs
        bm.faces.new((bot[k], bot[j], top[j], top[k]))
        bm.faces.new((top[k], top[j], c))


def _square_washer(bm, loc, nor, size, thick, rot_deg):
    u, v, n = _basis(nor)
    a = math.radians(rot_deg)
    u, v = u * math.cos(a) + v * math.sin(a), -u * math.sin(a) + v * math.cos(a)
    h = size / 2
    corners = [u * sx * h + v * sy * h for sx, sy in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    bot = [bm.verts.new(Vector(loc) + c - n * 0.0003) for c in corners]
    top = [bm.verts.new(Vector(loc) + c + n * thick) for c in corners]
    bm.faces.new(list(reversed(bot)))
    bm.faces.new(top)
    for k in range(4):
        j = (k + 1) % 4
        bm.faces.new((bot[k], bot[j], top[j], top[k]))


def _tube(bm, path, radius, segs):
    """Round tube along a world polyline (wire, string)."""
    pts = [Vector(p) for p in path]
    rings = []
    for i, p in enumerate(pts):
        t = (pts[min(i + 1, len(pts) - 1)] - pts[max(i - 1, 0)]).normalized()
        u, v, _ = _basis(t)
        rings.append([bm.verts.new(p + (u * math.cos(2 * math.pi * k / segs) + v * math.sin(2 * math.pi * k / segs)) * radius)
                      for k in range(segs)])
    for i in range(len(rings) - 1):
        for k in range(segs):
            j = (k + 1) % segs
            bm.faces.new((rings[i][k], rings[i][j], rings[i + 1][j], rings[i + 1][k]))


def _weep_decals(weeps, coll, prefix=PREFIX):
    """One object of rust-weep quads lying 0.4 mm off the timber below each nail."""
    r = rng("weeps")
    verts, faces, uvs, lens = [], [], [], []
    for loc, nor, length in weeps:
        n = Vector(nor).normalized()
        down = Vector((0, 0, -1)) - n * (-n.z)
        if down.length < 0.3:
            down = Vector((0, -1, 0)) - n * n.dot(Vector((0, -1, 0)))
        down.normalize()
        across = n.cross(down).normalized()
        length = length * r.uniform(0.6, 1.3)
        half = 0.018
        o = Vector(loc) + n * 0.0004
        base = len(verts)
        for du, dv in ((-half, -0.018), (half, -0.018), (half, length), (-half, length)):
            verts.append(o + across * du + down * dv)
            uvs.append((du, dv))
            lens.append(length)
        faces.append((base, base + 1, base + 2, base + 3))
    mesh = bpy.data.meshes.new(prefix + "rust_weeps")
    mesh.from_pydata([tuple(v) for v in verts], [], faces)
    uv = mesh.uv_layers.new(name="UVMap")
    for poly in mesh.polygons:
        for li in poly.loop_indices:
            uv.data[li].uv = uvs[mesh.loops[li].vertex_index]
    attr = mesh.attributes.new("weep_len", "FLOAT", "POINT")
    attr.data.foreach_set("value", lens)
    mesh.materials.append(weep_material())
    obj = bpy.data.objects.new(prefix + "rust_weeps", mesh)
    coll.objects.link(obj)
    obj.visible_shadow = False
    return obj


# ------------------------------------------------------------------------------------- post leans
def post_leans() -> dict:
    """Lean of every veranda post and the newel: name -> (dx, dy) per metre of height.

    Each post leans 0.3..1.2 degrees in its own direction (P1 1.2 degrees to the north-east) about
    POST_LEAN_PIVOT_Z, so beam and bearer still bear on it.
    """
    out = {}
    for p in L.veranda_posts():
        r = rng("lean", p.name)
        if p.name == "P1":
            deg, ang = P1_LEAN_DEG, math.atan2(-1.0, -1.0)
        else:
            deg, ang = r.uniform(0.3, 1.1), r.uniform(0.0, 2.0 * math.pi)
        k = math.tan(math.radians(deg))
        out[p.name] = (k * math.cos(ang), k * math.sin(ang))
    return out


_LEANS = None


def post_xy(name: str, z: float):
    """Plan position of the axis of veranda post ``name`` at height ``z`` (lean included)."""
    global _LEANS
    if _LEANS is None:
        _LEANS = post_leans()
    p = next(q for q in L.veranda_posts() if q.name == name)
    lx, ly = _LEANS[name]
    return p.x + lx * (z - POST_LEAN_PIVOT_Z), p.y + ly * (z - POST_LEAN_PIVOT_Z)


def post_shift(name: str, z: float) -> Vector:
    x, y = post_xy(name, z)
    p = next(q for q in L.veranda_posts() if q.name == name)
    return Vector((x - p.x, y - p.y, 0.0))


# -------------------------------------------------------------------------------- house frame
def build_house_frame(B: Builder):
    """Wall posts, plates, tie beams and loft poles."""
    for p in L.wall_posts():
        B.member("wall_post_" + p.name.strip("WP()").replace(",", "_"), (p.x, p.y, p.z_foot), (p.x, p.y, p.z_top),
                 p.sx, p.sy, (0, 1, 0), style="adzed")
    for m in L.plates_and_ties():
        if m.round:
            B.pole(m.name, m.a, m.b, m.width, segs=9, seg_len=0.4, lump=0.04, crook=0.012, material=B.pole_mat_inside)
        else:
            B.member(m.name, m.a, m.b, m.width, m.depth, m.depth_dir, style="adzed")


def build_main_roof_frame(B: Builder):
    """Ridge board, rafters, barge rafters and boards, purlins: all following the ridge sag."""
    for m in L.rafters_main():
        cut = "plumb" if m.kind in ("rafter", "barge_rafter", "barge_board") else None
        obj = B.member(m.name, m.a, m.b, m.width, m.depth, m.depth_dir, style="sawn", cut_a=cut, cut_b=cut,
                       region="main", bow=(rng("bow", m.name).uniform(-0.006, 0.006), 0.0))
        if m.kind == "barge_board":
            a, b = Vector(m.a), Vector(m.b)
            out = Vector((1.0 if a.x > 0 else -1.0, 0.0, 0.0))
            n_n = int((b - a).length / 0.55)
            for i in range(1, n_n + 1):
                p = a + (b - a) * (i / (n_n + 1.0))
                p.z += roof_deform_dz(p.x, p.y, p.z, "main")
                B.nail_on(obj, p + out * 0.2, -out, weep=0.06)
    for m in L.purlins_main():
        B.member(m.name, m.a, m.b, m.width, m.depth, m.depth_dir, style="sawn", region="main",
                 bow=(rng("bow", m.name).uniform(-0.008, 0.008), 0.0))


def _gable_layout(segments, r):
    """Board edges filling each (y0, y1) segment with 140..160 boards and 4..9 mm gaps."""
    boards = []
    for y0, y1 in segments:
        span = y1 - y0
        n = max(1, round(span / 0.155))
        widths = [r.uniform(0.14, 0.16) for _ in range(n)]
        gaps = [r.uniform(0.004, 0.009) for _ in range(n)]
        k = span / (sum(widths) + sum(gaps))
        y = y0 + gaps[0] * k / 2
        for w, g in zip(widths, gaps):
            boards.append((y, y + w * k))
            y += (w + g) * k
    return boards


def build_gables(B: Builder):
    """Both gables: vertical boards cut to the roof slope, attic openings with trims and the
    propped flap (east), the slatted vent (west), king posts, studs and the attic sill rail."""
    G = L.gables()
    z0 = G["board_z0"]
    t = L.SEC_GABLE_BOARD[1]
    drop = G["board_top_below_sheet_plane"]

    def top(y):
        return L.main_roof_z(y) - drop

    def slope_normal(y):
        return Vector((0.0, -0.5 if y < 0 else 0.5, 0.866))

    for side in (-1, 1):
        r = rng("gable", side)
        sx = side * (G["board_outer_face_x"] - t / 2)
        spec = G["east" if side < 0 else "west"]
        if side < 0:
            o = spec["attic_openings"]
            holes = [(min(p[1] for p in o[k]), max(p[1] for p in o[k])) for k in ("north", "south")]
            def hole_z(y, h):
                q = o["north"] if h[0] < 0 else o["south"]
                lo = min(p[2] for p in q)
                return lo, top(y) - (top(q[3][1]) - q[3][2])
            cuts = [0.1, 0.85]
        else:
            (va, vb), (vz0, vz1) = spec["vent"]["y"], spec["vent"]["z"]
            holes = [(va, vb)]
            def hole_z(y, h):
                return vz0, vz1
            cuts = [vb]
        edges = sorted(set([0.0] + cuts + [2.17]))
        half = list(zip(edges[:-1], edges[1:]))
        segs = half + [(-b, -a) for a, b in half]
        for i, (ya, yb) in enumerate(_gable_layout(segs, r)):
            yc, w = (ya + yb) / 2, yb - ya
            name = "gable_%s_board_%02d" % ("E" if side < 0 else "W", i)
            bz0 = z0 - r.uniform(0.0, 0.012)
            ztop = top(yc) + 0.12
            hole = next((h for h in holes if h[0] - 0.01 <= yc <= h[1] + 0.01), None)
            pieces = [(bz0, ztop, None)]
            if hole is not None:
                hz0, hz1 = hole_z(yc, hole)
                pieces = [(bz0, hz0, None), (hz1, ztop, hz1)]
            for k, (za, zb, bottom_slope) in enumerate(pieces):
                cut_a = None
                if bottom_slope is not None and side < 0:
                    cut_a = (Vector((sx, yc, za)), slope_normal(yc))
                if zb >= ztop - 1e-6:
                    cut_b = (Vector((sx, yc, top(yc))), slope_normal(yc))
                    zb = top(yc) + 0.1
                else:
                    cut_b = None
                if zb - za < 0.04:
                    continue
                obj = B.member(name + ("" if len(pieces) == 1 else "_%d" % k), (sx, yc, za), (sx, yc, zb), w, t,
                               (1, 0, 0), style="board", cut_a=cut_a, cut_b=cut_b,
                               bow=(r.uniform(-0.004, 0.004), r.uniform(-0.003, 0.003)))
                rows = (4.05, 4.5) if side < 0 else (3.78, 4.35)
                for zr in rows:
                    if za + 0.05 < zr < min(zb, top(yc)) - 0.05:
                        for dy in (-w / 4, w / 4):
                            B.nail_on(obj, (sx + side * 0.2, yc + dy + r.uniform(-0.01, 0.01), zr + r.uniform(-0.015, 0.015)),
                                      (-side, 0, 0), weep=0.05)
        # frame behind the boards
        fx = side * G["frame_plane_x"]
        fw = G["frame_thickness"]
        kp = G["king_post"]
        B.member("gable_%s_king_post" % ("E" if side < 0 else "W"), (fx, 0.0, kp["z0"]), (fx, 0.0, kp["z1"]),
                 kp["y"][1] - kp["y"][0], fw, (1, 0, 0), style="sawn")
        hs_ = L.SEC_GABLE_STUD[1]
        for y in spec["studs_y"]:
            soff = L.main_roof_z(abs(y) + hs_ / 2) - L.MAIN_RAFTER_DROP
            B.member("gable_%s_stud_%+.2f" % ("E" if side < 0 else "W", y), (fx, y, z0), (fx, y, soff + 0.05),
                     hs_, fw, (1, 0, 0), style="sawn",
                     cut_b=(Vector((fx, y, L.main_roof_z(abs(y)) - L.MAIN_RAFTER_DROP)), slope_normal(y)))
        if side < 0:
            rail = spec["sill_rail"]
            zc = rail["top_z"] - rail["section"][1] / 2
            B.member("gable_E_sill_rail", (fx, rail["y"][0], zc), (fx, rail["y"][1], zc), rail["section"][0],
                     rail["section"][1], style="sawn")
            _attic_trims_and_flap(B, spec, side, top, slope_normal)
        else:
            _west_vent(B, spec, side)


def _attic_trims_and_flap(B, spec, side, top, slope_normal):
    """Trims round both east attic openings, the north flap propped open 35 degrees on a stick, and
    the one hinge left of the missing south flap."""
    o = spec["attic_openings"]
    tt, tw = 0.022, 0.075
    x_trim = side * (L.FACE_OUT_X + tt / 2)
    for key in ("north", "south"):
        q = [Vector(p) for p in o[key]]
        ys = sorted((q[0].y, q[1].y))
        y_lo, y_hi = ys
        sill_z = q[0].z
        head = lambda y: q[2].z + (y - q[2].y) * (q[3].z - q[2].z) / (q[3].y - q[2].y)
        B.member("attic_%s_sill_trim" % key, (x_trim, y_lo - tw, sill_z + 0.04), (x_trim, y_hi + tw, sill_z + 0.04),
                 tt + 0.006, 0.08, style="light")
        for y in (y_lo - tw / 2, y_hi + tw / 2):
            B.member("attic_%s_jamb_%+.2f" % (key, y), (x_trim, y, sill_z + 0.08), (x_trim, y, head(y) + 0.12),
                     tw, tt, (1, 0, 0), style="light", cut_b=(Vector((x_trim, y, head(y) + tw)), slope_normal(y)))
        ya, yb = y_lo - tw, y_hi + tw
        nrm = slope_normal((ya + yb) / 2)
        B.member("attic_%s_head_trim" % key, (x_trim, ya, head(ya) + tw / 2), (x_trim, yb, head(yb) + tw / 2),
                 tt, tw, nrm, style="light", cut_a="plumb", cut_b="plumb")
    # north flap: five planks, two battens, top-hung, swung out 35 degrees, on a stick
    q = [Vector(p) for p in o["north"]]
    x_c = side * (L.FACE_OUT_X + tt + 0.012)
    h1 = Vector((x_c, q[2].y, q[2].z + 0.03))
    h2 = Vector((x_c, q[3].y, q[3].z + 0.03))
    axis = (h2 - h1).normalized()
    rot = None
    for sign in (1.0, -1.0):
        m = Matrix.Translation(h1) @ Matrix.Rotation(sign * math.radians(35.0), 4, axis) @ Matrix.Translation(-h1)
        if (m @ Vector((x_c, -0.47, q[0].z))).x < x_c:
            rot = m
            break
    r = rng("flap")
    y_edges = _gable_layout([(min(q[0].y, q[1].y) - 0.02, max(q[0].y, q[1].y) + 0.02)], r)
    flap = []
    for i, (ya, yb) in enumerate(y_edges):
        yc = (ya + yb) / 2
        zt = h1.z + (yc - h1.y) * (h2.z - h1.z) / (h2.y - h1.y)
        flap.append(B.member("attic_flap_plank_%d" % i, (x_c, yc, q[0].z - 0.02), (x_c, yc, zt + 0.1), yb - ya - 0.004, 0.02,
                             (1, 0, 0), style="board", cut_b=(Vector((x_c, yc, zt)), slope_normal(yc))))
    for zb in (q[0].z + 0.05, (q[0].z + h2.z) / 2 - 0.02):
        flap.append(B.member("attic_flap_batten_%.2f" % zb, (x_c + 0.021, y_edges[0][0] + 0.03, zb),
                             (x_c + 0.021, y_edges[-1][1] - 0.03, zb), 0.02, 0.07, style="light"))
    for ob in flap:
        ob.matrix_world = rot @ ob.matrix_world
        write_attrs(ob, lambda p, n: timber_attrs(p, n))
    foot = Vector((side * (L.FACE_OUT_X + tt + 0.02), -0.45, q[0].z + 0.085))
    tip = rot @ Vector((x_c, -0.45, q[0].z + 0.01))
    B.pole("attic_flap_stick", foot, tip + Vector((0, 0, 0.005)), 0.028, crook=0.006, segs=7, seg_len=0.15)
    straps = B.metal_dark
    for y in (h1.y + 0.12, h2.y - 0.12):
        zt = h1.z + (y - h1.y) * (h2.z - h1.z) / (h2.y - h1.y)
        s = B.member("attic_flap_hinge_%.2f" % y, (x_c - 0.012, y, zt + 0.05), (x_c - 0.012, y, zt - 0.2), 0.03, 0.004,
                     (1, 0, 0), style="light", material=straps)
        s.matrix_world = rot @ s.matrix_world
    # south flap is gone; one strap hinge is left hanging from its pin
    qs = [Vector(p) for p in o["south"]]
    y = qs[3].y + 0.15
    zt = top(y) - 0.25 + 0.03
    B.member("attic_south_hinge_left", (side * (L.FACE_OUT_X + 0.003), y, zt), (side * (L.FACE_OUT_X + 0.006), y + 0.06, zt - 0.2),
             0.03, 0.004, (1, 0, 0), style="light", material=straps)


def _west_vent(B, spec, side):
    """The slatted vent in the west gable: four trims and four slats at 40 degrees."""
    (va, vb), (vz0, vz1) = spec["vent"]["y"], spec["vent"]["z"]
    tt = 0.022
    x_t = side * (L.FACE_OUT_X + tt / 2)
    B.member("vent_sill", (x_t, va - 0.06, vz0 - 0.03), (x_t, vb + 0.06, vz0 - 0.03), tt + 0.004, 0.06, style="light")
    B.member("vent_head", (x_t, va - 0.06, vz1 + 0.03), (x_t, vb + 0.06, vz1 + 0.03), tt, 0.06, style="light")
    for y in (va - 0.03, vb + 0.03):
        B.member("vent_jamb_%+.2f" % y, (x_t, y, vz0), (x_t, y, vz1), 0.06, tt, (1, 0, 0), style="light")
    n = 4
    for i in range(n):
        z = vz0 + (vz1 - vz0) * (i + 0.5) / n
        d = Vector((side * math.sin(math.radians(40)), 0.0, math.cos(math.radians(40))))
        B.member("vent_slat_%d" % i, (side * (L.FACE_OUT_X - 0.01), va, z), (side * (L.FACE_OUT_X - 0.01), vb, z),
                 0.012, 0.07, d, style="light")


def build_leanto_frame(B: Builder):
    """Ledgers, lean-to rafters and jack rafters, hip rafter, lean-to purlins (sagging with the beam)."""
    hip_n = Vector((1.0, -1.0, 0.0)).normalized()
    for m in L.leanto_timber():
        a, b = Vector(m.a), Vector(m.b)
        cut_a = cut_b = None
        if m.kind in ("leanto_rafter", "hip_rafter"):
            cut_a = cut_b = "plumb"
            if m.name.startswith("lt_jack"):
                front = m.name.startswith("lt_jack_front")
                cut_a = (a + hip_n * (0.0255 if front else -0.0255), hip_n)
        elif m.kind == "leanto_purlin":
            cut_a = (a, hip_n)
        region = None if m.kind == "ledger" else "leanto"
        B.member(m.name, a, b, m.width, m.depth, m.depth_dir, style="sawn", cut_a=cut_a, cut_b=cut_b, region=region,
                 bow=(rng("bow", m.name).uniform(-0.006, 0.006), 0.0))


def build_veranda(B: Builder):
    """Veranda posts (leaning, P7 the round replacement pole), newel, beams with their open splices
    and bolts, knee braces (one shrunk open at its head) with wire lashings."""
    by = {}
    for p in L.veranda_posts():
        foot = Vector((*post_xy(p.name, p.z_foot), p.z_foot))
        top = Vector((*post_xy(p.name, p.z_top), p.z_top))
        if p.name == "P2":
            pol = lambda q, n: _smooth(1.68, 1.8, q.z) * (1.0 - _smooth(2.1, 2.22, q.z))
        elif p.name == "newel":
            pol = lambda q, n: _smooth(1.6, 1.74, q.z) * 0.8
        else:
            pol = None
        if p.round:
            obj = B.pole(p.name, foot, top, p.sx, taper=0.08, segs=14, seg_len=0.1, lump=0.035, crook=0.012,
                         attrs=lambda q, n: timber_attrs(q, n, wx_bias=-0.25))
        else:
            bias = 0.15 if p.name == "P5" else 0.0
            zt = p.z_top
            obj = B.member("post_" + p.name, foot, top, p.sx, p.sy, (0, 1, 0), style="adzed",
                           attrs=lambda q, n, pol=pol, bias=bias, zt=zt: timber_attrs(
                               q, n, wx_bias=bias, polish_fn=pol,
                               extra={"wet": 0.8 * math.exp(-max(0.0, zt - q.z) / 0.45) * (1.0 - _smooth(0.3, 0.8, n.z))}))
        by[p.name] = obj
    # beams: two pieces each, spliced over P3 / P7 with an open joint and a 5 mm step
    for m in L.veranda_beams():
        if m.kind != "veranda_beam":
            continue
        a, b = Vector(m.a), Vector(m.b)
        d = (b - a).normalized()
        splice = Vector((-1.0, -4.0, a.z)) if m.name == "beam_front" else Vector((-5.0, 0.0, a.z))
        mat = B.timber_east if m.name == "beam_east" else B.timber
        gap = rng("splice", m.name).uniform(0.003, 0.008)
        s_ = (splice - a).dot(d)
        pa = B.member(m.name + "_a", a, a + d * (s_ - gap / 2), m.width, m.depth, style="adzed", region="leanto",
                      material=mat, bow=(0.004, 0.0))
        pb = B.member(m.name + "_b", a + d * (s_ + gap / 2) + Vector((0, 0, -0.005)), b + Vector((0, 0, -0.005)), m.width,
                      m.depth, style="adzed", region="leanto", material=mat, bow=(-0.005, 0.0))
        side = Vector((-d.y, d.x, 0.0))
        if side.dot(Vector((0, -1, 0)) if m.name == "beam_front" else Vector((-1, 0, 0))) < 0:
            side = -side
        for piece, off in ((pa, -0.06), (pb, 0.06)):
            p = splice + d * off + Vector((0, 0, 0.0))
            loc, nor = B.surface_hit(piece, p + side * 0.3, -side)
            if loc is not None:
                B.bolts.append((loc, nor, 0.05))
    # knee braces: foot on the (leaning) post face, head level under the beam
    for m in L.veranda_beams():
        if m.kind != "knee_brace":
            continue
        post = m.name.split("_")[1]
        a = Vector(m.a) + post_shift(post, m.a[2])
        b = Vector(m.b)
        d = (b - a).normalized()
        shrink = 0.005 if m.name == "brace_P1_east" else 0.0
        obj = B.member(m.name, a, b - d * shrink, m.width, m.depth, m.depth_dir, style="sawn", cut_a="plumb",
                       cut_b=(b, Vector((0, 0, 1))) if not shrink else (b - Vector((0, 0, shrink)), Vector((0, 0, 1))))
        side = Vector((0, 0, 1)).cross(d).normalized()
        for t_, off in ((0.12, 0.0), (0.85, 0.0)):
            p = a + (b - a) * t_
            for s in (1, -1):
                B.nail_on(obj, p + side * s * 0.2, -side * s, weep=0.045 if s > 0 else None)
        if m.name in ("brace_P1_front", "brace_P2"):
            pc = Vector((*post_xy(post, a.z), a.z))
            centre = (pc + a + d * 0.06) / 2
            B.wires.append(_lash_path(centre, d.x, d.y, 0.115, 0.09, a.z - 0.02, turns=4, pitch=0.007))
    # P7 wired to the beam, two lashings either side of the pole top
    pc = Vector((*post_xy("P7", 2.9), 2.9))
    for dy in (-0.07, 0.07):
        c = Vector((pc.x, pc.y + dy, 2.905))
        B.wires.append(_lash_vertical(c, 0.068, 0.13, turns=3, pitch=0.006))
    # bolts and square washers: rim joists to the posts
    B.post_objects = by


def _lash_path(centre, ux, uy, ra, rb, z0, turns=4, pitch=0.006, steps=28):
    """Horizontal wire lashing: elliptic coils round ``centre`` (long axis along (ux, uy)), plus a twisted tail."""
    u = Vector((ux, uy, 0.0)).normalized()
    v = Vector((-u.y, u.x, 0.0))
    pts = []
    for i in range(turns * steps + 1):
        a = 2 * math.pi * i / steps
        pts.append(Vector((centre.x, centre.y, z0)) + u * ra * math.cos(a) + v * rb * math.sin(a)
                   + Vector((0, 0, pitch * i / steps)))
    end = pts[-1]
    for k in range(1, 7):
        pts.append(end + u * 0.007 * k + v * 0.002 * math.sin(k * 2.0) + Vector((0, 0, 0.002 * math.cos(k * 2.0))))
    return pts


def _lash_vertical(centre, rx, rz, turns=3, pitch=0.006, steps=28):
    """Wire coils in the X-Z plane round a beam and the pole top under it (P7)."""
    pts = []
    for i in range(turns * steps + 1):
        a = 2 * math.pi * i / steps
        pts.append(centre + Vector((rx * math.cos(a), pitch * i / steps, rz * math.sin(a) - 0.02)))
    return pts


# ----------------------------------------------------------------------------------- deck and below
def build_substructure(B: Builder):
    """Stumps (split hardwood logs), stone piers with timber packers, bearers, joists, rim joists."""
    for st in L.stumps():
        r = rng("stump", st.name)
        if st.kind == "log":
            B.pole("stump_" + st.name, (st.x + r.uniform(-0.01, 0.01), st.y + r.uniform(-0.01, 0.01), st.z_base),
                   (st.x, st.y, st.z_top), st.size, taper=0.05, segs=14, seg_len=0.12, lump=0.06, crook=0.01,
                   material=B.timber, attrs=lambda p, n: timber_attrs(p, n, wx_bias=0.05, extra={"age": 1.0, "wet": 0.75}))
        else:
            gz = L.ground_z(st.x, st.y)
            packer = r.uniform(0.035, 0.055)
            z = gz - 0.06
            top_target = st.z_top - packer
            hs_ = [0.38, 0.33, 0.29]
            total = top_target - z
            sizes = [(st.size * 1.2, st.size * 1.05), (st.size * 1.0, st.size * 0.88), (st.size * 0.85, st.size * 0.72)]
            for k in range(3):
                h = total * hs_[k] / sum(hs_) + 0.012
                l, w = sizes[k]
                B.stone_slab("pier_%s_%d" % (st.name, k), (st.x + r.uniform(-0.03, 0.03), st.y + r.uniform(-0.03, 0.03),
                             z + h / 2 - 0.006), (l * r.uniform(0.9, 1.1), w * r.uniform(0.9, 1.1), h), r.uniform(0, 180))
                z += h - 0.012
            B.member("packer_" + st.name, (st.x - 0.11, st.y + r.uniform(-0.01, 0.01), st.z_top - packer / 2),
                     (st.x + 0.11, st.y, st.z_top - packer / 2), 0.15, packer, style="sawn")
    for m in L.deck_frame():
        B.member(m.name, m.a, m.b, m.width, m.depth, m.depth_dir, style="sawn",
                 bow=(rng("bow", m.name).uniform(-0.006, 0.006), 0.0))


def _fit_boards(span, n, r, replaced=None):
    """Widths and gaps of ``n`` boards over ``span`` metres: 140 +-10 wide, gaps 3..12 (mean 6)."""
    widths = [L.SEC_DECK_BOARD[0] + r.uniform(-0.01, 0.01) for _ in range(n)]
    if replaced is not None:
        widths[replaced] = 0.12
    gaps = [min(0.012, max(0.003, r.triangular(0.003, 0.012, 0.0045))) for _ in range(n)]
    k = (span - sum(widths)) / sum(gaps)
    gaps = [g * k for g in gaps]
    return widths, gaps


def _post_blocks():
    """Footprints of the posts at deck level: (x, y, half size + clearance)."""
    out = []
    for p in L.veranda_posts():
        x, y = post_xy(p.name, L.Z_DECK)
        out.append((x, y, p.sx / 2 + 0.006))
    return out


def build_deck(B: Builder):
    """Deck boards one by one (front zone along Y, east zone along X), with steps, cupping, ragged
    ends, gaps, notches round the posts, nail pairs on every joist, the yellow replacement board in
    bay C, the board broken out near P4, and red dust packed in the inner gaps."""
    blocks = _post_blocks()
    joists_front = [m.a[1] for m in L.deck_frame() if m.a[1] == m.b[1] and m.name != "joist_butt"]
    joists_east = [m.a[0] for m in L.deck_frame() if m.a[0] == m.b[0] and m.kind != "bearer"]
    zones = {z.name: z for z in L.deck_zones()}
    t = L.SEC_DECK_BOARD[1]
    r = rng("deck")
    # ---- front zone: boards run along Y
    span = L.DECK_EDGE_WEST_X - L.DECK_EDGE_EAST_X
    n = zones["front"].board_count
    widths, gaps = _fit_boards(span, n, r, replaced=48)
    x = L.DECK_EDGE_EAST_X
    for i in range(n):
        x0 = x + gaps[i] / 2
        x1 = x0 + widths[i]
        x = x1 + gaps[i] / 2
        xc = (x0 + x1) / 2
        y_out = L.DECK_EDGE_FRONT_Y + _stagger(r)
        y_in = (L.DECK_BUTT_Y - 0.003 if x1 <= L.DECK_INNER_EAST_X + 0.002 else L.DECK_INNER_FRONT_Y) - r.uniform(0.0, 0.006)
        pieces = _split_by_posts(y_out, y_in, xc, widths[i] / 2, blocks, axis="y")
        if i == 41:     # near P4: a 250 mm piece broken out
            pieces = [(y_out, -3.78, (0.0, 0.016)), (-3.53, y_in, (0.016, 0.0))]
        for k, (ya, yb, jag) in enumerate(pieces):
            _deck_board(B, "deck_F%02d_%d" % (i, k), (xc, ya), (xc, yb), widths[i], t, joists_front + [L.DECK_EDGE_FRONT_Y + 0.025],
                        r, replaced=(i == 48), jag=jag)
    # ---- east zone: boards run along X
    span = L.DECK_EDGE_SOUTH_Y - L.DECK_BUTT_Y
    n = zones["east"].board_count
    widths, gaps = _fit_boards(span, n, r)
    y = L.DECK_BUTT_Y
    for i in range(n):
        y0 = y + gaps[i] / 2
        y1 = y0 + widths[i]
        y = y1 + gaps[i] / 2
        yc = (y0 + y1) / 2
        x_out = L.DECK_EDGE_EAST_X + _stagger(r)
        x_in = L.DECK_INNER_EAST_X - r.uniform(0.0, 0.006)
        for k, (xa, xb, jag) in enumerate(_split_by_posts(x_out, x_in, yc, widths[i] / 2, blocks, axis="x")):
            _deck_board(B, "deck_E%02d_%d" % (i, k), (xa, yc), (xb, yc), widths[i], t, joists_east + [L.DECK_EDGE_EAST_X + 0.025],
                        r, along_x=True, jag=jag)
    # ---- red dust packed in the inner gaps (a sheet just under the board tops, seen only in the gaps)
    z = L.Z_DECK - 0.011
    quads = [((L.DECK_EDGE_EAST_X + 0.6, -3.05), (L.DECK_EDGE_WEST_X, -3.05), (L.DECK_EDGE_WEST_X, L.DECK_INNER_FRONT_Y + 0.004),
              (L.DECK_EDGE_EAST_X + 0.6, L.DECK_INNER_FRONT_Y + 0.004)),
             ((-4.35, L.DECK_INNER_FRONT_Y + 0.004), (L.DECK_INNER_EAST_X - 0.004, L.DECK_INNER_FRONT_Y + 0.004),
              (L.DECK_INNER_EAST_X - 0.004, L.DECK_EDGE_SOUTH_Y - 0.3), (-4.35, L.DECK_EDGE_SOUTH_Y - 0.3))]
    verts, faces = [], []
    for q in quads:
        base = len(verts)
        verts += [(px, py, z) for px, py in q]
        faces.append((base, base + 1, base + 2, base + 3))
    mesh = bpy.data.meshes.new(PREFIX + "deck_gap_dust")
    mesh.from_pydata(verts, [], faces)
    mesh.materials.append(dust_fill_material())
    obj = bpy.data.objects.new(PREFIX + "deck_gap_dust", mesh)
    B.coll.objects.link(obj)
    B.objects.append(obj)


def _stagger(r):
    s = r.uniform(-DECK_END_STAGGER, DECK_END_STAGGER)
    return s * 1.6 if r.random() < 0.08 else s


def _split_by_posts(s0, s1, c, half_w, blocks, axis):
    """Pieces (a, b, jag) of a board from s0 to s1 (along ``axis``) at cross position ``c`` that
    stop short of every post they would run into."""
    lo, hi = min(s0, s1), max(s0, s1)
    cuts = []
    for bx, by_, h in blocks:
        cross, along = (bx, by_) if axis == "y" else (by_, bx)
        if abs(cross - c) < half_w + h and lo - h < along < hi + h:
            cuts.append((along - h, along + h))
    pieces = [(lo, hi)]
    for ca, cb in cuts:
        new = []
        for a, b in pieces:
            if cb <= a or ca >= b:
                new.append((a, b))
                continue
            if ca - a > 0.06:
                new.append((a, ca))
            if b - cb > 0.06:
                new.append((cb, b))
        pieces = new
    out = [(a, b, (0.0, 0.0)) for a, b in pieces]
    if s0 > s1:
        out = [(b, a, j) for a, b, j in reversed(out)]
    return out


def _deck_board(B, name, a2, b2, width, t, joists, r, along_x=False, replaced=False, jag=(0.0, 0.0)):
    """One deck board from plan point ``a2`` to ``b2`` with nails where it crosses ``joists``."""
    step = r.uniform(-DECK_STEP, DECK_STEP)
    zc = L.Z_DECK - t / 2 + step
    a = Vector((a2[0], a2[1], zc))
    b = Vector((b2[0], b2[1], zc))
    d = (b - a).normalized()
    length = (b - a).length
    axis = 0 if along_x else 1
    cross = a2[1] if along_x else a2[0]
    crossings = [jy for jy in joists if min(a[axis], b[axis]) + 0.03 < jy < max(a[axis], b[axis]) - 0.03]
    extra = []
    for jy in crossings:
        s = (jy - a[axis]) / d[axis]
        extra += [s - 0.016, s, s + 0.016]

    def radius_fn(x, c, rr):
        p = a + d * x
        lane = 1.0 - _smooth(LANE_HALF_WIDTH - 0.1, LANE_HALF_WIDTH + 0.1, lane_distance(p.x, p.y))
        return rr + (0.004 if c in (0, 1) else 0.0) * lane

    nails = []
    for jy in crossings:
        for sgn in (-1, 1):
            off = sgn * (width / 4 + r.uniform(-0.006, 0.006))
            nails.append((jy, cross + off) if along_x else (cross + off, jy))

    def attrs(p, n):
        v = 0.0
        if n.z > 0.5:
            for nx, ny in nails:
                dd = math.hypot(p.x - nx, p.y - ny)
                v = max(v, 1.0 - _smooth(0.006, 0.026, dd))
        return timber_attrs(p, n, lane=True, extra={"nail": v})

    style = "board"
    kw = {}
    if replaced:
        kw = dict(radius_fn=lambda x, c, rr: 0.0013)
    else:
        kw = dict(radius_fn=radius_fn)
    obj = B.member(name, a, b, width, t, (0, 0, 1), style=style, material=B.timber_new if replaced else B.timber,
                   attrs=attrs, extra_x=extra, cup=r.uniform(0.001, DECK_CUP + 0.0005),
                   bow=(r.uniform(-0.004, 0.004), r.uniform(-0.002, 0.002)), end_jag=jag, **kw)
    for nx, ny in nails:
        p = Vector((nx, ny, L.Z_DECK + 0.05))
        lane = lane_distance(nx, ny) < LANE_HALF_WIDTH
        B.nail_on(obj, p, (0, 0, -1), kind="bright" if lane else "nail")
    return obj


def build_railing(B: Builder):
    """Top and bottom rails and balusters of every bay of layout.rail_bays(): bowed top rails, balusters
    turned and spaced irregularly, two leaning out of line, the R4 branch, the R5 damage, the R7
    wire lashing, a sisal string on R6 and bird lime on the rail tops."""
    tw, tt = L.SEC_TOP_RAIL
    bw, bd = L.SEC_BOTTOM_RAIL
    leaners = {("R1", 3), ("R6", 5)}
    lime = []
    for bay in L.rail_bays():
        r = rng("bay", bay.name)
        zt = bay.top_z - tt / 2
        zb = bay.bottom_rail_soffit_z + bd / 2

        def end_point(name, pt, z):
            v = Vector((pt[0], pt[1], z))
            if name in ("front wall",):
                return v
            return v + post_shift(name, z)
        a_t, b_t = end_point(bay.frm, bay.a, zt), end_point(bay.to, bay.b, zt)
        a_b, b_b = end_point(bay.frm, bay.a, zb), end_point(bay.to, bay.b, zb)
        d = (b_t - a_t).normalized()
        inward = Vector((-d.y, d.x, 0.0))
        if inward.dot(Vector((-1.0, 1.0, 0.0)) - Vector((a_t.x, a_t.y, 0.0)) * 0.0) < 0 and abs(d.x) > 0.5:
            inward = -inward
        if abs(d.x) > 0.5:
            inward = Vector((0, 1, 0))
        else:
            inward = Vector((1, 0, 0)) if a_t.x < 0 else Vector((-1, 0, 0))

        def pol(p, n, inward=inward):
            zone = 0.0
            if abs(p.y + 4.0) < 0.15:
                for lo, hi in ((-3.65, -2.95), (-1.65, 0.95)):
                    zone = max(zone, _smooth(lo - 0.12, lo, p.x) * (1.0 - _smooth(hi, hi + 0.12, p.x)))
            face = max(_smooth(0.5, 0.9, n.z), _smooth(0.5, 0.9, n.dot(inward)) * 0.8)
            return zone * face
        B.member("rail_%s_top" % bay.name, a_t, b_t, tw, tt, style="sawn",
                 bow=(r.choice((-1, 1)) * r.uniform(0.006, 0.009), -0.003),
                 attrs=lambda p, n, pol=pol: timber_attrs(p, n, wx_bias=0.1, polish_fn=pol))
        if bay.name == "R5":
            mid = (a_b + b_b) / 2
            B.member("rail_R5_bottom_a", a_b, mid - d * 0.006 + Vector((0, 0, -0.035)), bw, bd, style="sawn", end_jag=(0.0, 0.02))
            B.member("rail_R5_bottom_b", mid + d * 0.006 + Vector((0, 0, -0.06)), b_b, bw, bd, style="sawn", end_jag=(0.02, 0.0))
        else:
            B.member("rail_%s_bottom" % bay.name, a_b, b_b, bw, bd, style="sawn",
                     bow=(r.uniform(-0.005, 0.005), -0.002))
        z0, z1 = bay.bottom_rail_soffit_z + bd, bay.top_z - tt
        h = L.SEC_BALUSTER[0]
        for i in range(1, bay.balusters + 1):
            if i in bay.missing:
                continue
            s = bay.pitch * i + r.uniform(-0.02, 0.02)
            s = min(max(s, 0.04), (b_t - a_t).length - 0.04)
            p0 = Vector((a_t.x, a_t.y, z0)) + d * s
            p1 = Vector((a_t.x, a_t.y, z1)) + d * s
            if bay.name == "R5":
                p0.z -= 0.06 * (1.0 - abs(2.0 * s / (b_t - a_t).length - 1.0))
            if bay.name == "R4" and i == 5:
                B.pole("rail_R4_branch", p0 - Vector((0, 0, 0.01)), p1 + Vector((0, 0, 0.02)), 0.042, crook=0.018, segs=9,
                       seg_len=0.08, lump=0.08, taper=0.2)
                continue
            if (bay.name, i) in leaners:
                p1 = p1 + inward * r.choice((-1, 1)) * 0.022
            yaw = math.radians(r.uniform(-4.0, 4.0))
            dd = Vector((d.x * math.cos(yaw) - d.y * math.sin(yaw), d.x * math.sin(yaw) + d.y * math.cos(yaw), 0.0))
            B.member("baluster_%s_%d" % (bay.name, i), p0, p1, h * r.uniform(0.95, 1.06), h * r.uniform(0.95, 1.06), dd,
                     style="light", bow=(r.uniform(-0.004, 0.004), r.uniform(-0.004, 0.004)),
                     attrs=lambda p, n: timber_attrs(p, n, wx_bias=0.05))
        if bay.name == "R7":
            c = Vector((*post_xy("P7", zt), zt)) + d * 0.03
            B.wires.append(_lash_path(c, d.x, d.y, 0.095, 0.072, zt - 0.03, turns=5, pitch=0.007))
        if bay.name == "R6":
            c = a_t + d * 1.05
            path = [c + Vector((0.065 * math.cos(2 * math.pi * k / 24), 0.004 * k / 24.0, 0.04 * math.sin(2 * math.pi * k / 24)))
                    for k in range(24 * 3)]
            end = path[-1]
            for k in range(1, 14):
                path.append(end + Vector((0.012 * math.sin(k * 0.6), 0.004 * k, -0.016 * k)))
            B.strings.append(path)
        if bay.name in ("R3", "R4", "R6"):
            for k in range(1 if bay.name != "R4" else 2):
                s = r.uniform(0.3, (b_t - a_t).length - 0.3)
                lime.append(Vector((a_t.x, a_t.y, bay.top_z + 0.0003)) + d * s + inward * r.uniform(-0.025, 0.025))
    if lime:
        bm = bmesh.new()
        r = rng("lime")
        for p in lime:
            for k in range(r.randint(2, 4)):
                q = p + Vector((r.uniform(-0.02, 0.02), r.uniform(-0.02, 0.02), 0.0))
                _disc(bm, q, (0, 0, 1), r.uniform(0.004, 0.012), 0.0007, 8, dome=0.0004)
        obj = hs.object_from_bmesh(PREFIX + "bird_lime", bm, B.coll, smooth_angle_deg=80)
        obj.data.materials.append(simple("hs_tb_bird_lime", (0.62, 0.6, 0.55), 0.9))
        B.objects.append(obj)


def build_stairs(B: Builder):
    """Front stairs: cut stringers (east foot sunk 15 mm), two-board treads dished and worn round at
    the nosing in the middle 0.6 m, the foot stones; and the log round and flat stone at the back."""
    st = L.stairs()
    x0, x1 = st["x"]
    t = st["tread_thickness"]
    wb = L.SEC_TREAD_BOARD[0]
    r = rng("stairs")
    seats = []
    for k, (z_top, nose, back) in enumerate(st["treads"]):
        tilt = math.radians(r.uniform(-1.0, 1.0))
        dd = (0.0, math.sin(tilt), math.cos(tilt))
        for j, (ya, yb) in enumerate(((nose, nose + wb), (back - wb, back))):
            yc = (ya + yb) / 2
            nails = [(xs + r.uniform(-0.006, 0.006), yc + sg * wb / 4) for xs in (-2.75, -1.85) for sg in (-1, 1)]

            def rad(x, c, rr, j=j):
                mid = _smooth(0.2, 0.42, x) * (1.0 - _smooth(0.78, 1.0, x))
                if j == 0 and c == 1:
                    return rr + 0.013 * mid
                return rr + 0.004 * mid if c in (0, 1) else rr

            def attrs(p, n, nails=nails):
                v = 0.0
                if n.z > 0.5:
                    v = max([1.0 - _smooth(0.006, 0.024, math.hypot(p.x - a_, p.y - b_)) for a_, b_ in nails])
                return timber_attrs(p, n, wx_bias=0.55, extra={"nail": v})
            obj = B.member("tread_%d_%d" % (k, j), (x0 + r.uniform(-0.012, 0.0), yc, z_top - t / 2),
                           (x1 + r.uniform(0.0, 0.012), yc, z_top - t / 2), yb - ya - 0.002, t, dd, style="board",
                           radius_fn=rad, dish=0.006, cup=0.001, attrs=attrs, extra_x=(0.3, 0.6, 0.9))
            for nx, ny in nails:
                B.nail_on(obj, (nx, ny, z_top + 0.05), (0, 0, -1), kind="rusty")
        seats.append((z_top - t, back))
    for m in st["stringers"]:
        _stringer(B, m, st, seats, sunk=0.015 if m.a[0] < -2.3 else 0.0)
    for k, stone in enumerate(st["foot_stones"]):
        cx, cy, cz = stone["centre"]
        sx, sy, sz = stone["size"]
        B.stone_slab("stair_foot_stone_%d" % k, (cx, cy, L.ground_z(cx, cy) + 0.012 - sz / 2), (sx, sy, sz), r.uniform(-8, 8) + 90)
    log, stone = st["back_steps"]
    gx, gy = log["centre"]
    B.pole("back_step_log", (gx, gy, L.ground_z(gx, gy) - 0.06), (gx, gy, log["top_z"]), log["dia"], taper=0.02, segs=20,
           seg_len=0.15, lump=0.05, crook=0.004, material=B.pole_mat, attrs=lambda p, n: timber_attrs(p, n, wx_bias=0.3))
    gx, gy = stone["centre"]
    sx, sy = stone["size"]
    hh = stone["top_z"] - L.ground_z(gx, gy) + 0.06
    B.stone_slab("back_step_stone", (gx, gy, stone["top_z"] - hh / 2), (sx, sy, hh), 12.0)


def _stringer(B, m, st, seats, sunk=0.0):
    """One cut stringer: sawtooth seats under the treads, plumb against the rim, level on its stone."""
    x = m.a[0]
    pitch = st["rise"] / st["going"]
    first_seat_z, first_back = seats[-1]
    seats_up = sorted(seats, key=lambda s: s[0])      # bottom tread first
    # line through the outer (upper) corners of the sawtooth, then the bottom edge 250 mm below it
    z_outer0 = seats_up[1][0]
    y_outer0 = seats_up[0][1]

    def top_line(y):
        return z_outer0 + (y - y_outer0) * pitch
    drop = m.depth / math.cos(math.radians(st["pitch_deg"]))
    y_top = L.DECK_EDGE_FRONT_Y + 0.03
    y_foot = st["stringers"][0].b[1]
    g = L.ground_z(x, y_foot) + 0.012 - sunk
    poly = []
    yb0 = y_outer0 + (g - (top_line(0) - drop) - 0.0) / pitch - (0 - y_outer0) * 0.0
    # bottom edge crosses the ground at:
    y_cross = y_outer0 + (g - (z_outer0 - drop)) / pitch
    poly.append((y_foot, g))
    poly.append((max(y_cross, y_foot + 0.05), g))
    poly.append((y_top, top_line(y_top) - drop))
    poly.append((y_top, L.Z_DECK_JOIST_TOP - 0.02))
    poly.append((seats_up[-1][1], L.Z_DECK_JOIST_TOP - 0.02))
    for k in range(len(seats_up) - 1, -1, -1):
        z_seat, back = seats_up[k]
        prev_back = seats_up[k - 1][1] if k > 0 else y_foot
        poly.append((back, z_seat))
        poly.append((prev_back, z_seat))
        if k > 0:
            poly.append((prev_back, seats_up[k - 1][0]))
    # clean duplicates
    clean = []
    for p in poly:
        if not clean or (abs(p[0] - clean[-1][0]) > 1e-4 or abs(p[1] - clean[-1][1]) > 1e-4):
            clean.append(p)
    if abs(clean[0][0] - clean[-1][0]) < 1e-4 and abs(clean[0][1] - clean[-1][1]) < 1e-4:
        clean.pop()
    bm = bmesh.new()
    w = m.width
    front = [bm.verts.new((x - w / 2, y, z)) for y, z in clean]
    back = [bm.verts.new((x + w / 2, y, z)) for y, z in clean]
    f1 = bm.faces.new(front)
    f2 = bm.faces.new(list(reversed(back)))
    n = len(clean)
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new((front[j], front[i], back[i], back[j]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    bmesh.ops.bevel(bm, geom=list(bm.edges), offset=0.003, segments=2, affect="EDGES", profile=0.5, clamp_overlap=True)
    bmesh.ops.triangulate(bm, faces=[f for f in bm.faces if len(f.verts) > 4])
    foot = Vector((x, y_foot, g))
    topp = Vector((x, y_top, top_line(y_top) - drop / 2))
    mtx = frame_matrix(foot, topp, (0, -math.sin(math.radians(st["pitch_deg"])), math.cos(math.radians(st["pitch_deg"]))))
    inv = mtx.inverted()
    for v in bm.verts:
        v.co = inv @ v.co
    obj = hs.object_from_bmesh(PREFIX + m.name, bm, B.coll)
    obj.matrix_world = mtx
    obj.data.materials.append(B.timber)
    obj.data.materials.append(B.endgrain)
    hs.shade_smooth_by_angle(obj, 45, weighted=True)
    write_attrs(obj, lambda p, n: timber_attrs(p, n, wx_bias=0.3))
    B.objects.append(obj)


# --------------------------------------------------------------------------------------------- build
def build(scene=None) -> list:
    """Build every timber of the house, roof frame, veranda, deck, railing and stairs, with fixings.

    Returns the list of objects added (all in the collection ``hs_structure``).
    """
    _MATS.clear()
    global _LEANS
    _LEANS = None
    B = Builder(scene)
    B.pole_mat_inside = B.pole_mat
    B.metal_dark = metal_material("hs_tb_strap", (0.12, 0.11, 0.1), 0.7, metallic=0.6, rust=0.7)
    build_house_frame(B)
    build_main_roof_frame(B)
    build_gables(B)
    build_leanto_frame(B)
    build_veranda(B)
    build_substructure(B)
    build_deck(B)
    build_railing(B)
    build_stairs(B)
    _rim_bolts(B)
    B.finish_fixings()
    return B.objects


def _rim_bolts(B: Builder):
    """Coach bolts with square washers where the rim joists meet the posts."""
    rims = {o.name: o for o in B.objects if o.name.startswith(PREFIX + "rim_")}
    for p in L.veranda_posts():
        if p.name == "newel":
            continue
        z = 0.655
        if abs(p.y + 4.0) < 0.01:
            o = rims.get(PREFIX + "rim_front")
            if o:
                loc, nor = B.surface_hit(o, (p.x + 0.0, -4.4, z), (0, 1, 0))
                if loc is not None:
                    B.bolts.append((loc, nor, 0.05))
        if abs(p.x + 5.0) < 0.01:
            o = rims.get(PREFIX + "rim_east")
            if o:
                loc, nor = B.surface_hit(o, (-5.4, p.y + 0.0, z), (1, 0, 0))
                if loc is not None:
                    B.bolts.append((loc, nor, 0.05))


if __name__ == "__main__":
    import time
    t0 = time.time()
    hs.reset_scene()
    objs = build()
    nverts = sum(len(o.data.vertices) for o in objs if o.type == "MESH")
    print("timber: %d objects, %d vertices, %.1f s" % (len(objs), nverts, time.time() - t0))
