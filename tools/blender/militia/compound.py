#!/usr/bin/env python3
"""Militia compound look-dev: the store (a steel container), the utility room (hollow concrete
blocks, generator lean-to, radio mast) and the garage (open pole shed on a slab, where the
vehicles stand overnight and get repaired). Dimensions from blueprint.py (STORE, UTIL, GARAGE).

Built by outpost.build_all() with outpost's builder (MB) and roof builder, so the timber, sheets,
nails, drums and imported props weather and read exactly like the guard post and tower's.
"""
from __future__ import annotations

import math
import random

import bpy
import bmesh  # noqa: F401  (after bpy)
import numpy as np
from mathutils import Matrix, Vector, noise

import common as hs
import props as pr
import timber as tb
import blueprint as M
import sandbags as sb
import bags
import paint
import outpost as op

ST, UT, GA = M.STORE, M.UTIL, M.GARAGE
_MATS = {}


def _smooth(e0, e1, x):
    t = min(1.0, max(0.0, (x - e0) / (e1 - e0)))
    return t * t * (3.0 - 2.0 * t)


# ------------------------------------------------------------------------------------- weathering
def exposure(p) -> float:
    """0 under cover .. 1 in the open, for the three buildings (outpost.exposure falls back here)."""
    x, y, z = p
    sx0, sx1 = ST.x(-ST.length / 2), ST.x(ST.length / 2)
    sy0, sy1 = ST.centre[1] - ST.width / 2, ST.centre[1] + ST.width / 2
    if sx0 + 0.02 < x < sx1 - 0.02 and sy0 + 0.02 < y < sy1 - 0.02 and z < ST.floor_z + ST.height - 0.02:
        return 0.04                                                    # inside the container
    o = UT.roof_overhang
    if UT.x0 - o < x < UT.x1 + o and UT.y0 - o < y < UT.y1 + o and z < UT.roof_z(y) - 0.02:
        inside = UT.x0 + 0.19 < x < UT.x1 - 0.19 and UT.y0 + 0.19 < y < UT.y1 - 0.19
        return 0.05 if inside else 0.55
    gx0, gx1, gy0, gy1 = UT.gen_shelter
    if gx0 < x < gx1 and gy0 < y < gy1 and z < UT.gen_shelter_z[1]:
        return 0.35
    if GA.post_x[0] - 0.3 < x < GA.post_x[-1] + 0.3 and GA.roof_front_y < y < GA.roof_back_y and z < GA.roof_z(y) - 0.03:
        return 0.15 + 0.35 * _smooth(GA.y0 + 1.5, GA.y0 - 0.4, y)
    return 1.0


def footprints():
    """Plan boxes (x0, x1, y0, y1) the ground treats as trodden round (no grass)."""
    sx0, sx1 = ST.x(-ST.length / 2), ST.x(ST.length / 2)
    return [(sx0 - 0.3, sx1 + 1.0, ST.centre[1] - ST.width / 2 - 0.8, ST.centre[1] + ST.width / 2 + 0.2),
            (UT.x0 - 0.2, UT.gen_shelter[1] + 0.2, UT.y0 - 0.6, UT.y1 + 0.2),
            (UT.mast_xy[0] - 0.4, UT.mast_xy[0] + 0.4, UT.mast_xy[1] - 0.4, UT.mast_xy[1] + 0.4),
            (GA.x0 - 0.2, GA.x1 + 0.3, GA.y0 - 1.0, GA.y1 + 0.3)]


def _paint_attrs(p, n, rust=0.0, wear=0.0, streak=0.0):
    sun = max(0.0, 0.6 * n.z - 0.45 * n.y + 0.3 * n.x) * op.exposure(p)
    return {"sun": _smooth(0.05, 0.7, sun), "rust": rust, "wear": wear, "streak": streak}


MATS = {
    "container": lambda: pr.paint_material("mo_container", color=(0.06, 0.022, 0.014), rough=0.55, metallic=0.35,
                                           chalk=(0.12, 0.075, 0.06), chalk_rough=0.82, patches=0.4, splash=0.6,
                                           mottle=0.22, mineral=(0.13, 0.06, 0.03), rust_tint=(0.6, 0.48, 0.42)),
    "door_green": lambda: pr.paint_material("mo_door_green", color=(0.035, 0.07, 0.045), rough=0.5, metallic=0.4,
                                            chalk=(0.09, 0.12, 0.09), chalk_rough=0.8, patches=0.2, splash=0.6, mottle=0.2),
    "steel_dark": lambda: pr.paint_material("mo_steel_dark", color=(0.035, 0.034, 0.032), rough=0.5, metallic=0.7,
                                            chalk=(0.08, 0.075, 0.07), chalk_rough=0.7, patches=0.3, mottle=0.2),
    "engine": lambda: pr.paint_material("mo_engine", color=(0.03, 0.03, 0.028), rough=0.38, metallic=0.6,
                                        patches=0.35, mottle=0.25, dust=0.15, rust_tint=(0.5, 0.42, 0.38)),
    "plywood": lambda: hs.pbr_material("mo_plywood", "timber.boards_rough_sawn", projection="box", space="object",
                                       tint=(0.62, 0.52, 0.42)),
}


def _mat(B, key):
    if key not in _MATS:
        _MATS[key] = MATS[key]()
    return _MATS[key]


def _grid(bm, us, vs, fn):
    """Quad grid through fn(u, v) -> world point for every (u, v) of the two sample lists."""
    rows = [[bm.verts.new(fn(u, v)) for u in us] for v in vs]
    for j in range(len(vs) - 1):
        for i in range(len(us) - 1):
            bm.faces.new((rows[j][i], rows[j][i + 1], rows[j + 1][i + 1], rows[j + 1][i]))
    return rows


_TRAP = (0.0, 0.03, 0.27, 0.32, 0.48, 0.53, 0.77, 0.82, 0.98)


def trap_samples(length, pitch):
    """Sample positions along a trapezoidal corrugation that land on its corners."""
    out = []
    k = 0
    while k * pitch < length:
        out += [min(length, (k + f) * pitch) for f in _TRAP]
        k += 1
    out.append(length)
    return sorted(set(round(u, 5) for u in out))


def trap(u, pitch, depth):
    """Height of a trapezoidal corrugation (outer flat, slope, inner flat, slope)."""
    f = (u / pitch) % 1.0
    if f < 0.3:
        h = 1.0
    elif f < 0.5:
        h = 1.0 - (f - 0.3) / 0.2
    elif f < 0.8:
        h = 0.0
    else:
        h = (f - 0.8) / 0.2
    return depth * (h - 0.5)


def _dent(u, v, dents):
    return sum(d * math.exp(-((u - du) ** 2 + (v - dv) ** 2) / (r * r)) for du, dv, r, d in dents)


# -------------------------------------------------------------------------------------- the store
def build_store(B, R):
    cx, cy = ST.centre
    L, W, H = ST.length, ST.width, ST.height
    z0 = ST.floor_z
    x0, x1 = cx - L / 2, cx + L / 2
    y0, y1 = cy - W / 2, cy + W / 2
    rr = tb.rng("store")
    mat = _mat(B, "container")
    # sleepers and blocks it stands on
    for k, dx in enumerate((0.35, L / 2, L - 0.35)):
        if k == 1:
            for y in (y0 + 0.2, y1 - 0.2):
                B.stone_slab("store_block_%d" % (y > cy), (x0 + dx, y, z0 / 2), (0.4, 0.2, z0), 5.0, material=B.mat("concrete"))
            continue
        B.member("store_sleeper_%d" % k, (x0 + dx, y0 - 0.15, z0 / 2), (x0 + dx, y1 + 0.15, z0 / 2), 0.22, z0 - 0.004,
                 style="adzed")

    def frame_attrs(p, n):
        return _paint_attrs(p, n, rust=0.55 * (1 - _smooth(z0, z0 + 0.25, p.z)) + 0.2, wear=0.0)
    # steel frame: bottom and top side rails, corner posts, end rails, corner castings
    bm = bmesh.new()
    for y, s in ((y0, -1), (y1, 1)):
        pr.box(bm, Matrix.Translation((cx, y - s * 0.03, z0 + 0.08)), (L - 0.3, 0.06, 0.16), bevel=0.006)
        pr.box(bm, Matrix.Translation((cx, y - s * 0.03, z0 + H - 0.05)), (L - 0.3, 0.06, 0.1), bevel=0.006)
    for x in (x0, x1):
        sgn = 1 if x == x0 else -1
        pr.box(bm, Matrix.Translation((x + sgn * 0.06, cy, z0 + 0.1)), (0.12, W - 0.3, 0.2), bevel=0.006)
        pr.box(bm, Matrix.Translation((x + sgn * 0.06, cy, z0 + H - 0.1)), (0.12, W - 0.3, 0.2 if x == x1 else 0.12),
               bevel=0.006)
        for y in (y0, y1):
            sy = 1 if y == y0 else -1
            pr.box(bm, Matrix.Translation((x + sgn * 0.075, y + sy * 0.075, z0 + H / 2)), (0.15, 0.15, H - 0.2), bevel=0.008)
            for z in (z0 + 0.059, z0 + H - 0.059):
                pr.box(bm, Matrix.Translation((x + sgn * 0.089, y + sy * 0.081, z)), (0.178, 0.162, 0.118), bevel=0.01)
    B.obj("store_frame", bm, mat, smooth=30, attrs=frame_attrs)
    # long sides: trapezoidal corrugation, a few dents, rust runs down from the top rail
    pitch, depth = ST.side_pitch, ST.side_depth
    us = trap_samples(L - 0.3, pitch)
    vs = list(np.linspace(0.0, H - 0.26, 14))
    surface = {}
    for side, y, s in (("s", y0, -1), ("n", y1, 1)):
        dents = [(rr.uniform(0.5, L - 0.8), rr.uniform(0.2, 1.8), rr.uniform(0.15, 0.4), rr.uniform(0.01, 0.03))
                 for _ in range(rr.randint(2, 4))]
        runs = [rr.uniform(0.2, L - 0.5) for _ in range(9)]

        def fn(u, v, y=y, s=s, dents=dents):
            h = trap(u, pitch, depth) - _dent(u, v, dents)
            return Vector((x0 + 0.15 + u, y - s * (0.03 - h), z0 + 0.16 + v))
        surface[side] = fn
        bm = bmesh.new()
        _grid(bm, us, vs, fn)

        def attrs(p, n, runs=runs, dents=dents):
            u = p.x - x0 - 0.15
            st = max((1.0 - _smooth(0.005, 0.03, abs(u - r))) * (1.0 - _smooth(0.3, 1.6, z0 + H - 0.1 - p.z)) for r in runs)
            dr = max((math.exp(-((u - du) ** 2 + (p.z - z0 - 0.16 - dv) ** 2) / (r * r)) for du, dv, r, d in dents), default=0)
            return _paint_attrs(p, n, rust=0.6 * (1 - _smooth(z0 + 0.16, z0 + 0.4, p.z)) + 0.55 * dr, streak=st)
        B.obj("store_side_" + side, bm, mat, smooth=25, attrs=attrs, solidify=0.002)
    # roof: shallow corrugation across the width, sagging a little in the middle
    bm = bmesh.new()
    rp, rd = ST.roof_pitch, ST.roof_depth
    _grid(bm, trap_samples(L - 0.3, rp), list(np.linspace(0, W - 0.1, 9)),
          lambda u, v: Vector((x0 + 0.15 + u, y0 + 0.05 + v, z0 + H - 0.015 + trap(u, rp, rd)
                               - 0.03 * math.sin(math.pi * u / (L - 0.3)) * math.sin(math.pi * v / (W - 0.1)))))
    B.obj("store_roof", bm, mat, smooth=25, solidify=0.002,
          attrs=lambda p, n: _paint_attrs(p, n, rust=0.35 + 0.4 * (noise.noise(Vector((p.x / 0.6, p.y / 0.6, 1.0))) > 0.25)))
    # blind end (west): vertical corrugation
    bm = bmesh.new()
    _grid(bm, trap_samples(W - 0.3, pitch), list(np.linspace(0, H - 0.32, 12)),
          lambda u, v: Vector((x0 + 0.03 - trap(u, pitch, depth * 0.8), y0 + 0.15 + u, z0 + 0.2 + v)))
    B.obj("store_end", bm, mat, smooth=25, solidify=0.002, attrs=lambda p, n: _paint_attrs(p, n, rust=0.3))
    # floor: plywood over the cross members
    bm = bmesh.new()
    pr.box(bm, Matrix.Translation((cx, cy, z0 + 0.15)), (L - 0.25, W - 0.12, 0.028))
    B.obj("store_floor", bm, _mat(B, "plywood"), smooth=20)
    # doors: two leaves, vertical corrugation, four lock rods, handles, hinges; the south leaf swung open
    leaf_w, leaf_h = W / 2 - 0.06, H - 0.32
    for k, (hinge_y, sgn, ang) in enumerate(((y1 - 0.06, -1, ST.door_open_deg[0]), (y0 + 0.06, 1, ST.door_open_deg[1]))):
        bm = bmesh.new()
        _grid(bm, trap_samples(leaf_w - 0.08, 0.3), list(np.linspace(0, leaf_h - 0.12, 10)),
              lambda u, v: Vector((0.018 + trap(u, 0.3, 0.025), 0.04 + u, 0.06 + v)))
        for v in (0.0, leaf_h - 0.06):
            pr.box(bm, Matrix.Translation((0.03, leaf_w / 2, v + 0.03)), (0.05, leaf_w, 0.06), bevel=0.004)
        for u in (0.02, leaf_w - 0.02):
            pr.box(bm, Matrix.Translation((0.03, u, leaf_h / 2)), (0.05, 0.04, leaf_h), bevel=0.004)
        for u in (0.2, leaf_w - 0.25):                                   # lock rods with keepers and a handle
            pr.tube(bm, [Vector((0.07, u, -0.03)), Vector((0.07, u, leaf_h + 0.03))], 0.0135, 10, caps=True)
            for z in (0.02, leaf_h - 0.02):
                pr.box(bm, Matrix.Translation((0.065, u, z)), (0.05, 0.07, 0.06), bevel=0.004)
            pr.box(bm, Matrix.Translation((0.1, u + 0.12, 1.0)), (0.025, 0.28, 0.03), bevel=0.006)
            pr.box(bm, Matrix.Translation((0.075, u + 0.05, 1.0)), (0.03, 0.05, 0.06), bevel=0.004)
        for z in (0.35, 0.95, 1.55, leaf_h - 0.25):
            pr.box(bm, Matrix.Translation((0.04, 0.0, z)), (0.06, 0.05, 0.1), bevel=0.005)
        a = math.radians(ang)
        m = (Matrix.Translation((x1, hinge_y, z0 + 0.12)) @ Matrix.Rotation(-sgn * a, 4, "Z")
             @ Matrix.Diagonal((1.0, sgn, 1.0, 1.0)))
        bmesh.ops.transform(bm, matrix=m, verts=bm.verts)
        if sgn < 0:
            bmesh.ops.reverse_faces(bm, faces=bm.faces[:])
        B.obj("store_door_%d" % k, bm, mat, smooth=25,
              attrs=lambda p, n: _paint_attrs(p, n, rust=0.5 * (1 - _smooth(z0 + 0.1, z0 + 0.35, p.z)),
                                              wear=float(abs(p.z - z0 - 1.12) < 0.05)))
    B.wires.append([Vector((x1 + 0.11, y1 - 0.06 - 0.2 - k * 0.02, z0 + 1.13)) for k in range(2)])
    # inside, by the open door: ammo boxes, crates, cans
    for k, (dx, dy, dz, yaw) in enumerate(((-0.45, -0.75, 0, 0.1), (-0.45, -0.75, 0.2, -0.05), (-0.8, -0.72, 0, 0.0),
                                           (-0.8, -0.72, 0.2, 0.08), (-0.45, -0.75, 0.4, 0.2))):
        op.ammo_box(B, "store_ammo_%d" % k, (x1 + dx, cy + dy, z0 + 0.165 + dz), yaw)
    B.imp("containers.chest_wooden", "store_crate", Matrix.Translation((x1 - 1.7, cy - 0.45, z0 + 0.165)) @
          Matrix.Rotation(1.57, 4, "Z"), mult=(0.7, 0.62, 0.55), rough_add=0.1, dust=0.4)
    for k, dy in enumerate((0.55, 0.78)):
        B.imp("containers.jerrycan_metal_green", "store_jerrycan_%d" % k, Matrix.Translation((x1 - 0.35, cy + dy, z0 + 0.165))
              @ Matrix.Rotation(0.05 * k, 4, "Z"), mult=(0.75, 0.75, 0.7), dust=0.3)
    # stencils on the south side
    img = paint.stencil_image("store_stencil", [("RV-7", 40, 30, 280), ("STORE 2", 40, 360, 190)], 1400, 600)
    ux0 = 1.2
    us2 = [u - ux0 for u in trap_samples(L - 0.3, pitch) if ux0 <= u <= ux0 + 1.4]
    us2 = sorted(set([0.0] + us2 + list(np.linspace(0, 1.4, 40)) + [1.4]))
    bm = bmesh.new()
    uv = bm.loops.layers.uv.new("UVMap")
    rows = _grid(bm, us2, list(np.linspace(0, 0.6, 14)),                # on the panel's own surface, 2 mm proud
                 lambda u, v: surface["s"](ux0 + u, 0.94 + v) - Vector((0.0, 0.002, 0.0)))
    for f in bm.faces:
        for loop in f.loops:
            co = loop.vert.co
            loop[uv].uv = ((co.x - x0 - 0.15 - ux0) / 1.4, (co.z - z0 - 1.1) / 0.6)
    bmesh.ops.reverse_faces(bm, faces=bm.faces[:])
    o = hs.object_from_bmesh(op.PREFIX + "store_stencil", bm, B.coll, smooth_angle_deg=60)
    o.data.materials.append(paint.decal_material("mo_stencil_paint", img))
    B.objects.append(o)
    # a short bag wall along the south face
    plan = sb.wall((cx + ST.bag_wall[0], y0 - 0.5), (cx + ST.bag_wall[1], y0 - 0.5), M.BAG_WIDTH, ST.bag_courses,
                   outer=-1, seed=31, name="store_bags", double=False, split_bottom=1)
    bags.build(plan, op.PREFIX + "store_bags", op._np_support(op.base_ground), exposure=op.exposure, collection=B.coll,
               material=bags.bag_material())


# -------------------------------------------------------------------------------- the utility room
def block_material():
    if "block" in _MATS:
        return _MATS["block"]
    mat, g = hs.new_material("mo_block")
    a = lambda k: hs.mask_attribute(g, k)  # noqa: E731
    con = hs.pbr_layer(g, "misc.concrete_worn", projection="box", space="world", random_offset=1.0, tint=(0.66, 0.63, 0.58))
    wash = hs.pbr_layer(g, "walls.limewash", projection="box", space="world", random_offset=1.0, seed=3.0,
                        tint=(0.95, 0.92, 0.86))
    tone = g.map_range(a("tone"), 0.0, 1.0, 0.82, 1.1)
    col = g.vmath("SCALE", con.color, scale=tone)
    flake = hs.mask_noise(g, scale_m=0.22, threshold=0.42, softness=0.08, seed=31)
    wm = g.math("MULTIPLY", a("wash"), flake)
    col = g.mix(wm, col, wash.color, "RGBA")
    rgh = g.mix(wm, con.roughness, wash.roughness, "FLOAT")
    nrm = g.vmath("NORMALIZE", g.mix(wm, con.normal, wash.normal, "VECTOR"))
    splash = hs.mask_height(g, 0.0, 0.5, noise_scale_m=0.08, noise_amount=0.6, seed=32)
    col = g.mix(g.math("MULTIPLY", splash, 0.7), col, (0.2, 0.1, 0.05, 1.0), "RGBA")
    streak = g.math("MULTIPLY", a("streak"), hs.mask_noise(g, scale_m=0.05, threshold=0.45, softness=0.3, seed=33))
    col = g.mix(g.math("MULTIPLY", streak, 0.6), col, g.vmath("SCALE", col, scale=0.55), "RGBA")
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rgh, normal=nrm), specular=0.35)
    _MATS["block"] = mat
    return mat


def _block_runs(a, b, k, cuts):
    """Blocks of one course along [a, b]: running bond (half a block offset on odd courses), cut to
    fit at the ends and either side of any opening in ``cuts`` ([(c0, c1)])."""
    mod = UT.block[0] + 0.01
    out = []
    segs = [(a, b)]
    for c0, c1 in cuts:
        nxt = []
        for s0, s1 in segs:
            if c1 <= s0 or c0 >= s1:
                nxt.append((s0, s1))
                continue
            if c0 > s0:
                nxt.append((s0, c0))
            if c1 < s1:
                nxt.append((c1, s1))
        segs = nxt
    for s0, s1 in segs:
        x = s0 - (mod / 2 if k % 2 else 0.0)
        while x < s1 - 0.02:
            lo, hi = max(x, s0), min(x + mod, s1)
            if hi - lo > 0.06:
                out.append((lo, hi - 0.01 if hi < s1 - 1e-6 else hi))
            x += mod
    return out


def build_utility(B, R):
    u = UT
    t = u.block[1]
    ch = u.course_h
    rr = tb.rng("blocks")
    ym = (u.y0 + u.y1) / 2
    blocks = []                                    # (x0, x1, y0, y1, z0, z1, wall)
    for k in range(u.front_courses):
        z0 = k * ch
        z1 = z0 + u.block[2]
        even = k % 2 == 0
        # south (with the door; a lintel course over it) and north walls run through the corners on even courses
        sx = (u.x0, u.x1) if even else (u.x0 + t + 0.01, u.x1 - t - 0.01)
        cuts = [u.door_x] if k < u.door_courses else ([(u.door_x[0] - 0.2, u.door_x[1] + 0.2)] if k == u.door_courses else [])
        for a, b in _block_runs(sx[0], sx[1], k, cuts):
            blocks.append((a, b, u.y0, u.y0 + t, z0, z1, "s"))
        if k < u.back_courses:
            for a, b in _block_runs(sx[0], sx[1], k + 1, []):
                blocks.append((a, b, u.y1 - t, u.y1, z0, z1, "n"))
        sy = (u.y0 + t + 0.01, u.y1 - t - 0.01) if even else (u.y0, u.y1)
        top = sy[1] if k < u.back_courses else ym
        for side, xa in (("w", u.x0), ("e", u.x1 - t)):
            cuts = []
            if side == "e" and u.window_courses[0] <= k < u.window_courses[1]:
                cuts = [u.window_y]
            elif side == "e" and k == u.window_courses[1]:
                cuts = [(u.window_y[0] - 0.2, u.window_y[1] + 0.2)]
            for a, b in _block_runs(sy[0], top, k, cuts):
                blocks.append((xa, xa + t, a, b, z0, z1, side))
    bm = bmesh.new()
    tone, wash, streak = [], [], []
    for (a, b, c, d, z0, z1, wall) in blocks:
        j = Vector((rr.uniform(-0.002, 0.002), rr.uniform(-0.002, 0.002), 0.0))
        vs = pr.box(bm, Matrix.Translation(Vector(((a + b) / 2, (c + d) / 2, (z0 + z1) / 2)) + j),
                    (b - a, d - c, z1 - z0), bevel=0.004, segments=1)
        tone.append(rr.random())
        wash.append(wall)
    obj = B.obj("util_blocks", bm, block_material(), smooth=30)
    # per-block tone (islands), limewash on the outer faces of the south and east walls, rain streaks
    mesh = obj.data
    vals_t = np.zeros(len(mesh.vertices))
    vals_w = np.zeros(len(mesh.vertices))
    vals_s = np.zeros(len(mesh.vertices))
    per = len(mesh.vertices) // max(1, len(blocks))
    for i, (blk, tn) in enumerate(zip(blocks, tone)):
        vals_t[i * per:(i + 1) * per] = tn
    co = np.array([tuple(v.co) for v in mesh.vertices])
    nrm = np.array([tuple(v.normal) for v in mesh.vertices])
    out_s = (co[:, 1] < u.y0 + 0.01) & (nrm[:, 1] < -0.5)
    out_e = (co[:, 0] > u.x1 - 0.01) & (nrm[:, 0] > 0.5)
    vals_w = np.where(out_s | out_e, 1.0, 0.0) * np.clip((2.1 - co[:, 2]) / 0.6, 0.0, 1.0)
    lap = np.array([noise.noise(Vector((x / 0.07, 3.0, 0.0))) for x in co[:, 0] + co[:, 1]])
    vals_s = np.clip(lap * 2.0, 0.0, 1.0) * np.clip((co[:, 2] - 1.2) / 1.0, 0.0, 1.0) * (out_s | out_e | (nrm[:, 0] < -0.5))
    for k, v in (("tone", vals_t), ("wash", vals_w), ("streak", vals_s)):
        a = mesh.attributes.new(k, "FLOAT", "POINT")
        a.data.foreach_set("value", v.astype(np.float32).tolist())
    # mortar behind every joint
    bm = bmesh.new()
    hf, hb_ = u.front_courses * ch - 0.01, u.back_courses * ch - 0.01
    for (x0, x1, y0, y1, h) in ((u.x0 + 0.006, u.door_x[0], u.y0 + 0.006, u.y0 + t - 0.006, hf),
                                (u.door_x[1], u.x1 - 0.006, u.y0 + 0.006, u.y0 + t - 0.006, hf),
                                (u.x0 + 0.006, u.x1 - 0.006, u.y1 - t + 0.006, u.y1 - 0.006, hb_),
                                (u.x0 + 0.006, u.x0 + t - 0.006, u.y0 + t, ym, hf),
                                (u.x0 + 0.006, u.x0 + t - 0.006, ym, u.y1 - t, hb_),
                                (u.x1 - t + 0.006, u.x1 - 0.006, ym, u.y1 - t, hb_)):
        pr.box(bm, Matrix.Translation(((x0 + x1) / 2, (y0 + y1) / 2, h / 2)), (x1 - x0, y1 - y0, h))
    ey0 = u.y0 + t
    for (y0, y1, za, zb) in ((ey0, u.window_y[0], 0, hf), (u.window_y[1], ym, 0, hf), (u.window_y[0], u.window_y[1], 0,
                                                                                         u.window_courses[0] * ch - 0.01),
                             (u.window_y[0], u.window_y[1], u.window_courses[1] * ch, hf)):
        pr.box(bm, Matrix.Translation((u.x1 - t / 2, (y0 + y1) / 2, (za + zb) / 2)), (t - 0.012, y1 - y0, zb - za))
    pr.box(bm, Matrix.Translation(((u.door_x[0] + u.door_x[1]) / 2, u.y0 + t / 2, (u.door_courses * ch + hf) / 2)),
           (u.door_x[1] - u.door_x[0], t - 0.012, hf - u.door_courses * ch))
    B.obj("util_mortar", bm, B.mat("concrete"), smooth=20)
    # lintels over the door and the window, a steel door ajar, window bars and a board inside
    zl = u.door_courses * ch
    B.member("util_lintel_door", (u.door_x[0] - 0.2, u.y0 + t / 2, zl + 0.095), (u.door_x[1] + 0.2, u.y0 + t / 2, zl + 0.095),
             t - 0.01, 0.18, style="adzed")
    zw = u.window_courses[1] * ch
    B.member("util_lintel_window", (u.x1 - t / 2, u.window_y[0] - 0.2, zw + 0.095), (u.x1 - t / 2, u.window_y[1] + 0.2, zw + 0.095),
             t - 0.01, 0.18, style="adzed")
    bm = bmesh.new()
    dw, dh = u.door_x[1] - u.door_x[0] - 0.02, zl - 0.02
    pr.box(bm, Matrix.Translation((dw / 2, 0.0, dh / 2)), (dw, 0.04, dh), bevel=0.006)
    for z in (0.3, dh / 2, dh - 0.3):
        pr.box(bm, Matrix.Translation((dw / 2, -0.024, z)), (dw - 0.1, 0.01, 0.05), bevel=0.003)
    pr.box(bm, Matrix.Translation((dw - 0.08, -0.05, 1.0)), (0.03, 0.06, 0.14), bevel=0.006)
    for z in (0.25, dh - 0.25):
        pr.box(bm, Matrix.Translation((0.0, -0.02, z)), (0.04, 0.05, 0.12), bevel=0.006)
    bmesh.ops.transform(bm, matrix=Matrix.Translation((u.door_x[0] + 0.01, u.y0 - 0.005, 0.02)) @ Matrix.Rotation(
        math.radians(38.0), 4, "Z"), verts=bm.verts)
    B.obj("util_door", bm, _mat(B, "door_green"), smooth=30,
          attrs=lambda p, n: _paint_attrs(p, n, rust=0.6 * (1 - _smooth(0.05, 0.3, p.z)), wear=float(0.9 < p.z < 1.1)))
    for k in range(5):
        y = u.window_y[0] + 0.06 + k * (u.window_y[1] - u.window_y[0] - 0.12) / 4
        op.pipe(B, "util_bar_%d" % k, (u.x1 - 0.05, y, u.window_courses[0] * ch - 0.02),
                (u.x1 - 0.05, y, zw + 0.01), 0.016, _mat(B, "steel_dark"))
    bm = bmesh.new()
    pr.box(bm, Matrix.Translation((u.x1 - t + 0.02, (u.window_y[0] + u.window_y[1]) / 2, (u.window_courses[0] * ch + zw) / 2)),
           (0.012, u.window_y[1] - u.window_y[0] + 0.1, zw - u.window_courses[0] * ch + 0.08))
    B.obj("util_window_board", bm, _mat(B, "plywood"), smooth=20)
    # roof: purlins on the walls (packers on the side walls' step), sheets, a tyre and loose blocks on top
    o = u.roof_overhang
    pys = (u.y0 + t / 2, ym + 0.15, u.y1 - t / 2)
    for k, y in enumerate(pys):
        zc = u.roof_z(y) - u.purlin_dia / 2 - 0.006
        B.pole("util_purlin_%d" % k, (u.x0 - o + 0.05, y, zc), (u.x1 + o - 0.05, y, zc), u.purlin_dia, taper=0.08,
               crook=0.006, lump=0.03)
        if k == 1:
            for x in (u.x0 + t / 2, u.x1 - t / 2):
                zp = (u.back_courses * ch + zc - u.purlin_dia / 2) / 2
                B.member("util_packer_%d" % (x > u.x0 + 1), (x, y - 0.1, zp), (x, y + 0.1, zp), t - 0.04,
                         zc - u.purlin_dia / 2 - u.back_courses * ch, style="adzed")
        for x in (u.x0 + t / 2, u.x1 - t / 2):
            B.wires.append(pr.ring_wire(Vector((x, y, zc - 0.03)), (1, 0, 0), u.purlin_dia / 2 + 0.02, 12))
    ya, yb = u.y0 - o, u.y1 + o
    c = math.cos(math.radians(math.degrees(math.atan((u.roof_z(u.y0) - u.roof_z(u.y1)) / (u.y1 - u.y0)))))
    pitch = math.degrees(math.atan((u.roof_z(u.y0) - u.roof_z(u.y1)) / (u.y1 - u.y0)))
    plane = op.sheet_plane("ut_roof", (u.x0 - o, ya, u.roof_z(ya)), (u.x1 + o, ya, u.roof_z(ya)), (0.0, 1.0), pitch,
                           (yb - ya) / c, ((0.0, (yb - ya) / c),), (1, 1, 1, 1), (u.x0 - o - 0.03, 1))
    op.lay_sheets(R, plane, (("R2", "R1", "G2", "R1", "PX"),), [(y - ya) / c for y in pys])
    B.imp("yard_dressing.tyre", "util_roof_tyre", Matrix.Translation((u.x0 + 0.9, ym - 0.3, u.roof_z(ym - 0.3) + op.SHEET_TOP)),
          mult=(0.8, 0.78, 0.76), rough_add=0.1, dust=0.6)
    bm = bmesh.new()
    for k, (x, y, yaw) in enumerate(((u.x1 - 0.5, u.y0 + 0.25, 0.2), (u.x1 - 0.9, u.y1 - 0.1, -0.3), (u.x0 + 0.5, u.y1, 1.4))):
        pr.box(bm, Matrix.Translation((x, y, u.roof_z(y) + op.SHEET_TOP + 0.095)) @ Matrix.Rotation(yaw, 4, "Z"),
               u.block, bevel=0.004, segments=1)
    B.obj("util_roof_blocks", bm, block_material(), smooth=30)
    build_generator(B, R)
    build_mast(B)


def build_generator(B, R):
    u = UT
    gx0, gx1, gy0, gy1 = u.gen_shelter
    za, zb = u.gen_shelter_z
    pitch = math.degrees(math.atan((za - zb) / (gx1 - gx0)))
    c = math.cos(math.radians(pitch))
    roof_z = lambda x: za - (x - gx0) * math.tan(math.radians(pitch))   # noqa: E731
    B.member("gen_ledger", (gx0 + 0.04, gy0, roof_z(gx0 + 0.04) - 0.06), (gx0 + 0.04, gy1, roof_z(gx0 + 0.04) - 0.06),
             0.05, 0.1, style="sawn")
    for k in range(3):
        B.bolts.append((Vector((gx0 + 0.066, gy0 + 0.2 + k * (gy1 - gy0 - 0.4) / 2, roof_z(gx0) - 0.06)), Vector((1, 0, 0)), 0.04))
    px = gx1 - 0.12
    for k, y in enumerate((gy0 + 0.12, gy1 - 0.12)):
        B.pole("gen_post_%d" % k, (px, y, -0.5), (px, y, roof_z(px) - 0.09 - 0.1), 0.1, crook=0.01)
    B.member("gen_beam", (px, gy0 - 0.05, roof_z(px) - 0.09 - 0.05), (px, gy1 + 0.05, roof_z(px) - 0.09 - 0.05), 0.05, 0.1)
    for k, x in enumerate((gx0 + 0.04, px)):
        zc = roof_z(x) - 0.04
        if k == 0:
            continue
    plane = op.sheet_plane("gen_roof", (gx0, gy0 - 0.05, za), (gx0, gy1 + 0.05, za), (1.0, 0.0), pitch, (gx1 - gx0) / c,
                           ((0.0, (gx1 - gx0) / c),), (2, 2), (gy0 - 0.08, 1))
    op.lay_sheets(R, plane, (("R1", "PX", "R2"),), [0.04 / c, (px - gx0) / c])
    # the generator on two sleepers, a drum of diesel with a hand pump, cans, the cable into the wall
    gx, gy = (gx0 + gx1) / 2 + 0.05, (gy0 + gy1) / 2 - 0.15
    for k, dy in enumerate((-0.22, 0.22)):
        B.member("gen_sleeper_%d" % k, (gx - 0.45, gy + dy, 0.04), (gx + 0.45, gy + dy, 0.04), 0.1, 0.08, style="adzed")
    objs = B.imp("yard_dressing.generator", "generator", Matrix.Translation((gx, gy, 0.08)) @ Matrix.Rotation(1.57, 4, "Z"),
                 mult=(0.62, 0.55, 0.45), rough_add=0.15, dust=0.6)
    _ = objs
    op.drum_at(B, "gen_diesel", gx1 - 0.45, gy1 - 0.42, B.mat("grey_drum_green"))
    op.pipe(B, "gen_pump", (gx1 - 0.45, gy1 - 0.42, M.DRUM_H - 0.02), (gx1 - 0.45, gy1 - 0.42, M.DRUM_H + 0.45), 0.03,
            _mat(B, "steel_dark"))
    for k, (dx, dy, yaw) in enumerate(((0.1, 0.35, 0.3), (0.42, 0.4, -0.2))):
        B.imp("containers.jerrycan_plastic", "gen_can_%d" % k, Matrix.Translation((gx0 + dx, gy0 + dy, 0.0)) @
              Matrix.Rotation(yaw, 4, "Z"), mult=(0.8, 0.65, 0.2), rough_add=0.15, dust=0.5)
    bm = bmesh.new()
    pts = [Vector((gx - 0.3, gy, 0.35)), Vector((gx - 0.45, gy, 0.05)), Vector((gx0 + 0.3, gy + 0.2, 0.02)),
           Vector((gx0 + 0.05, gy + 0.3, 0.3)), Vector((gx0 + 0.01, gy + 0.32, 1.2)), Vector((gx0 - 0.02, gy + 0.32, 1.35))]
    pr.tube(bm, pts, 0.008, 8)
    B.obj("gen_cable", bm, B.mat("rubber"), smooth=70)


def build_mast(B):
    u = UT
    mx, my = u.mast_xy
    st = _mat(B, "steel_dark")
    galv = B.mat("galv_dark")
    h = u.mast_h
    secs = ((0.0, h * 0.4, 0.065), (h * 0.4 - 0.3, h * 0.75, 0.05), (h * 0.75 - 0.3, h, 0.038))
    for k, (a, b, d) in enumerate(secs):
        op.pipe(B, "mast_%d" % k, (mx, my, a - (0.3 if k == 0 else 0.0)), (mx, my, b), d, galv)
    op.pipe(B, "mast_whip", (mx, my, h - 0.05), (mx, my, h + 1.6), 0.012, st)
    op.pipe(B, "mast_dipole", (mx - 1.0, my, h - 0.4), (mx + 1.0, my, h - 0.4), 0.014, st)
    bm = bmesh.new()
    pr.box(bm, Matrix.Translation((mx, my, h - 0.4)), (0.09, 0.07, 0.12), bevel=0.01)
    pr.box(bm, Matrix.Translation((mx, my, -0.05)), (0.5, 0.5, 0.14), bevel=0.02)
    B.obj("mast_box", bm, B.mat("concrete"), smooth=30)
    bm = bmesh.new()
    for k in range(3):
        a = math.radians(30.0 + 120.0 * k)
        gx, gy = mx + u.guy_radius * math.cos(a), my + u.guy_radius * math.sin(a)
        for z in (h * 0.4, h * 0.75):
            pr.tube(bm, pr.sag_path(Vector((mx, my, z)), Vector((gx, gy, 0.25)), 0.03, 12), 0.0025, 5)
        pr.tube(bm, [Vector((gx, gy, -0.4)), Vector((gx + 0.05 * math.cos(a), gy + 0.05 * math.sin(a), 0.3))], 0.012, 6, caps=True)
    B.obj("mast_guys", bm, galv, smooth=70, attrs=lambda p, n: _paint_attrs(p, n, rust=0.3))
    bm = bmesh.new()
    pr.tube(bm, [Vector((mx + 0.04, my, h - 0.4)), Vector((mx + 0.045, my, 2.0)), Vector((mx + 0.05, my, 1.6)),
                 Vector((mx + 0.4, my, 1.75)), Vector((u.x0 - 0.02, my, 1.8))], 0.006, 8)
    B.obj("mast_coax", bm, B.mat("coax"), smooth=70)
    for z in (1.5, 3.0, 4.5, 6.0):
        B.wires.append(pr.ring_wire(Vector((mx, my, z)), (0, 0, 1), 0.05, 10))


# ------------------------------------------------------------------------------------- the garage
def slab_material():
    if "slab" in _MATS:
        return _MATS["slab"]
    mat, g = hs.new_material("mo_slab")
    a = lambda k: hs.mask_attribute(g, k)  # noqa: E731
    con = hs.pbr_layer(g, "misc.concrete_worn", projection="box", space="world", random_offset=1.0, tint=(0.62, 0.58, 0.53))
    soil = hs.pbr_layer(g, "ground.dirt_red", projection="box", space="world", random_offset=1.0, seed=2.0)
    blot = hs.mask_noise(g, scale_m=0.35, threshold=0.5, softness=0.25, seed=41)
    fine = hs.mask_noise(g, scale_m=0.06, threshold=0.5, softness=0.3, seed=42)
    oil = g.math("MULTIPLY", a("oil"), g.math("ADD", g.math("MULTIPLY", blot, 0.7), g.math("MULTIPLY", fine, 0.4)), clamp=True)
    oil = hs.mask_levels(g, oil, 0.3, 0.6)
    col = g.mix(g.math("MULTIPLY", oil, 0.85), con.color, (0.012, 0.011, 0.01, 1.0), "RGBA")
    rgh = g.mix(oil, con.roughness, 0.3, "FLOAT")
    dirt = g.math("MULTIPLY", a("dirt"), g.map_range(fine, 0.0, 1.0, 0.4, 1.1), clamp=True)
    col = g.mix(dirt, col, soil.color, "RGBA")
    rgh = g.mix(dirt, rgh, soil.roughness, "FLOAT")
    nrm = g.vmath("NORMALIZE", g.mix(dirt, con.normal, soil.normal, "VECTOR"))
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rgh, normal=nrm), specular=0.45)
    _MATS["slab"] = mat
    return mat


def _bounds(objs):
    bpy.context.view_layer.update()
    pts = [o.matrix_world @ Vector(c) for o in objs if o.type == "MESH" for c in o.bound_box]
    lo = Vector((min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)))
    hi = Vector((max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)))
    return lo, hi


def _imp_fit(B, role, name, centre, yaw, long_axis_y=False, z=0.0, flat=False, **kw):
    """Import a model, lay it on its side if ``flat`` and it stands upright (a tyre), turn it so its
    long side lies along Y if asked, and stand it at ``centre``."""
    objs = B.imp(role, name, Matrix.Identity(4), **kw)
    lo, hi = _bounds(objs)
    if flat and (hi.z - lo.z) > 1.5 * min(hi.x - lo.x, hi.y - lo.y):
        axis = "Y" if (hi.x - lo.x) < (hi.y - lo.y) else "X"
        for o in objs:
            if o.parent is None:
                o.matrix_world = Matrix.Rotation(math.pi / 2, 4, axis) @ o.matrix_world
        lo, hi = _bounds(objs)
    rot = yaw + (math.pi / 2 if long_axis_y and (hi.x - lo.x) > (hi.y - lo.y) else 0.0)
    mid = (lo + hi) / 2
    m = Matrix.Translation((centre[0], centre[1], z)) @ Matrix.Rotation(rot, 4, "Z") @ Matrix.Translation((-mid.x, -mid.y, -lo.z))
    for o in objs:
        if o.parent is None:
            o.matrix_world = m @ o.matrix_world
    return objs, hi - lo


def build_garage(B, R):
    g = GA
    sx0, sx1, sy0, sy1 = g.slab
    rr = tb.rng("garage")
    top = g.slab_t - 0.05
    # slab: a slightly uneven top, broken edges, oil under the bays, dirt carried in from the track
    bm = bmesh.new()
    xs = list(np.arange(sx0, sx1 + 1e-6, 0.1))
    ys = list(np.arange(sy0, sy1 + 1e-6, 0.1))
    _grid(bm, xs, ys, lambda x, y: Vector((x, y, top + 0.004 * noise.noise(Vector((x / 0.8, y / 0.8, 5.0)))
                                          - 0.025 * (1 - _smooth(0.0, 0.12, min(x - sx0, sx1 - x, y - sy0, sy1 - y)))
                                          * (0.5 + 0.5 * noise.noise(Vector((x / 0.3, y / 0.3, 1.0)))))))
    bays = [((g.post_x[i] + g.post_x[i + 1]) / 2) for i in range(3)]

    def slab_attrs(p, n):
        oil = max(math.exp(-(((p.x - bx) / 0.7) ** 2 + ((p.y - 7.4) / 1.6) ** 2)) for bx in bays[:2])
        dirt = max(1.0 - _smooth(0.0, 1.8, p.y - sy0), 0.6 * (1.0 - _smooth(0.0, 0.5, min(p.x - sx0, sx1 - p.x, sy1 - p.y))))
        for bx in bays[:2]:
            for dx in (-0.78, 0.78):
                dirt = max(dirt, 0.7 * (1 - _smooth(0.08, 0.2, abs(p.x - bx - dx))) * (1 - _smooth(0.5, 3.5, p.y - sy0)))
        return {"oil": oil, "dirt": dirt}
    B.obj("garage_slab", bm, slab_material(), smooth=60, attrs=slab_attrs, solidify=0.14)
    # frame: posts, beams, purlins (outpost.roof_structure), knee braces on the open front
    posts = [(x, y) for y in g.post_y for x in g.post_x]
    cxm = (g.post_x[0] + g.post_x[-1]) / 2
    half = (g.post_x[-1] - g.post_x[0]) / 2 + g.roof_half_over
    op.roof_structure(B, "ga", posts, -g.post_bury, g.post_dia, g.post_x, (g.roof_front_y + 0.03, g.roof_back_y - 0.06),
                      g.roof_z, g.purlin_y, half, centre_x=cxm, beam=(0.10, 0.22), purlin_dia=0.09)
    for i, x in enumerate(g.post_x):
        zt = g.roof_z(g.y0) - 0.09 - 0.22
        for dy in (-1.0, 1.0):
            if g.y0 + dy * 0.9 < g.roof_front_y:
                continue
            B.pole("ga_knee_%d_%+d" % (i, dy), (x + 0.02, g.y0, zt - 0.85), (x + 0.02, g.y0 + dy * 0.85, zt - 0.02), 0.08,
                   crook=0.008)
    # roof sheets
    c = math.cos(math.radians(g.roof_pitch_deg))
    slope = g.roof_slope_length
    xa, xb = cxm - half, cxm + half
    yf = g.roof_front_y
    plane = op.sheet_plane("ga_roof", (xa, yf, g.roof_z(yf)), (xb, yf, g.roof_z(yf)), (0.0, 1.0), g.roof_pitch_deg, slope,
                           ((0.0, 2.45), (2.3, 4.65), (4.5, slope)), (1, 1, 2, 1, 1, 1, 2, 1, 1), (xa - 0.03, 1))
    states = tuple(tuple(rr.choice(("G2", "G2", "R1", "R1", "R2", "PX")) for _ in range(10)) for _ in range(3))
    op.lay_sheets(R, plane, states, [(y - yf) / c for y in g.purlin_y])
    # girts and corrugated cladding on the back and the west side
    girts = (0.35, 1.3, 2.25)
    yb = g.y1 + g.post_dia / 2 + 0.045
    xw = g.post_x[0] - g.post_dia / 2 - 0.045
    for k, z in enumerate(girts):
        B.pole("ga_girt_back_%d" % k, (g.post_x[0] - 0.12, yb, z), (g.post_x[-1] + 0.12, yb, z), 0.08, crook=0.006, lump=0.03)
        B.pole("ga_girt_west_%d" % k, (xw, g.y0 - 0.1, z), (xw, g.y1 + 0.1, z), 0.08, crook=0.006, lump=0.03)
    hgt = g.clad_h + 0.05
    plane = op.sheet_plane("ga_clad_back", (g.post_x[0] - 0.14, yb + 0.045, g.clad_h), (g.post_x[-1] + 0.14, yb + 0.045, g.clad_h),
                           (0.0, 1.0), 90.0, hgt, ((0.0, hgt),), (1, 1, 2, 1, 1, 1, 2, 1, 1), (g.post_x[0] - 0.14, 1))
    op.lay_sheets(R, plane, (tuple(rr.choice(("R1", "R2", "G2", "PX")) for _ in range(10)),), [g.clad_h - z for z in girts])
    plane = op.sheet_plane("ga_clad_west", (xw - 0.045, g.y0 - 0.12, g.clad_h), (xw - 0.045, g.y1 + 0.14, g.clad_h),
                           (-1.0, 0.0), 90.0, hgt, ((0.0, hgt),), (1,) * 7, (g.y0 - 0.12, 1))
    fr, sheets = op.lay_sheets(R, plane, (tuple(rr.choice(("R1", "R2", "G2", "PX")) for _ in range(8)),),
                               [g.clad_h - z for z in girts])
    op.decal_on_sheets(B, "ga_emblem", fr, sheets, (g.y0 + 1.4, g.y0 + 2.2), (0.35, 1.15), paint.emblem_image(),
                       "mo_emblem_paint")
    # left bay: a vehicle under its tarp; middle bay: an engine on the hoist; right bay: bench, tyres, drums
    _imp_fit(B, "yard_dressing.car_covered", "garage_vehicle", (bays[0], 7.3), 0.0, long_axis_y=True, z=top,
             mult=(0.8, 0.78, 0.7), dust=0.6)
    build_hoist(B, bays[1], 7.0, top)
    build_bench(B, bays[2], g.y1 - 0.45, top)
    tz = top
    for k in range(4):
        objs, size = _imp_fit(B, "yard_dressing.tyre", "garage_tyre_%d" % k, (bays[2] + 0.75 + rr.uniform(-0.03, 0.03),
                                                                            8.1 + rr.uniform(-0.03, 0.03)), rr.uniform(0, 6.3),
                              z=tz, flat=True, mult=(0.8, 0.78, 0.76), rough_add=0.1, dust=0.4)
        tz += size.z - 0.01
    _imp_fit(B, "yard_dressing.wheel_rim", "garage_rim", (bays[2] - 0.6, 8.3), 0.4, z=top, dust=0.3)
    for k, (dx, dy) in enumerate(((-0.9, 6.0), (-0.3, 5.85))):
        op.drum_at(B, "garage_drum_%d" % k, bays[2] + dx, dy, B.mat(("grey_drum", "drum_olive")[k]), z=top)
    op.drum_at(B, "garage_drum_lying", g.x1 + 0.5, 6.2, B.mat("blue_drum"), upright=False, yaw_deg=8.0)
    for k, (x, y, yaw) in enumerate(((bays[1] + 1.0, 8.9, 0.4), (bays[1] + 1.25, 8.95, -0.2))):
        B.imp("containers.jerrycan_metal_green", "garage_can_%d" % k, Matrix.Translation((x, y, top)) @
              Matrix.Rotation(yaw, 4, "Z"), mult=(0.75, 0.75, 0.7), dust=0.3)


def build_hoist(B, x, y, floor):
    """An A-frame hoist of gum poles over the middle bay, a chain and an engine hanging from it."""
    apex = 2.55
    for k, dx in enumerate((-1.05, 1.05)):
        for j, dy in enumerate((-0.85, 0.85)):
            B.pole("hoist_leg_%d%d" % (k, j), (x + dx, y + dy, floor), (x + dx, y + 0.02 * dy, floor + apex + 0.04), 0.1,
                   crook=0.01)
        B.bolts.append((Vector((x + dx + 0.06, y, floor + apex)), Vector((1, 0, 0)), 0.05))
    B.pole("hoist_bar", (x - 1.25, y, floor + apex + 0.1), (x + 1.25, y, floor + apex + 0.1), 0.11, crook=0.01)
    for dx in (-1.05, 1.05):
        op.lashing(B, (x + dx, y, floor + apex + 0.06), (0, 0, 1), 0.08, turns=3)
    # chain: alternate links down to a hook
    bm = bmesh.new()
    zc = floor + apex + 0.05
    ez = floor + 1.15
    n = int((zc - ez - 0.1) / 0.045)
    for k in range(n):
        c = Vector((x, y, zc - k * 0.045))
        axis = (1, 0, 0) if k % 2 else (0, 1, 0)
        ring = [c + Vector((0, 0, 0.028 * math.sin(a))) + (Vector(axis).cross(Vector((0, 0, 1))) * 0.012 * math.cos(a))
                for a in np.linspace(0, 2 * math.pi, 11)]
        pr.tube(bm, ring, 0.004, 6)
    pr.tube(bm, [Vector((x, y, ez + 0.1)), Vector((x, y, ez + 0.03)), Vector((x + 0.03, y, ez)), Vector((x + 0.05, y, ez + 0.04))],
            0.007, 8)
    B.obj("hoist_chain", bm, _mat(B, "steel_dark"), smooth=60, attrs=lambda p, n: _paint_attrs(p, n, rust=0.6))
    # engine: block, head, sump, pulley, manifold; slings to the hook
    bm = bmesh.new()
    e = Vector((x, y, ez - 0.42))
    pr.box(bm, Matrix.Translation(e + Vector((0, 0, 0.1))), (0.58, 0.42, 0.36), bevel=0.02)
    pr.box(bm, Matrix.Translation(e + Vector((0, 0, 0.33))), (0.56, 0.36, 0.12), bevel=0.015)
    pr.box(bm, Matrix.Translation(e + Vector((0, 0, -0.13))), (0.5, 0.3, 0.12), bevel=0.02)
    pr.lathe(bm, [(0.0, 0.0), (0.09, 0.0), (0.09, 0.04), (0.0, 0.04)], 20,
             Matrix.Translation(e + Vector((0.31, 0.0, 0.0))) @ Matrix.Rotation(math.pi / 2, 4, "Y"))
    for k in range(4):
        pr.tube(bm, [e + Vector((-0.2 + 0.13 * k, -0.18, 0.3)), e + Vector((-0.2 + 0.13 * k, -0.27, 0.25)),
                     e + Vector((-0.2 + 0.13 * k, -0.28, 0.1)), e + Vector((0.0, -0.3, 0.05))], 0.018, 8)
    B.obj("hoist_engine", bm, _mat(B, "engine"), smooth=35,
          attrs=lambda p, n: {"sun": 0.0, "rust": 0.25 * (p.y < y - 0.2), "wear": 0.0})
    for dx in (-0.22, 0.22):
        B.wires.append([Vector((x + 0.04, y, ez + 0.02)), e + Vector((dx, 0.0, 0.4))])
    drum = op.drum_at(B, "hoist_drip_tray", x - 0.1, y - 0.05, B.mat("grey_drum"), z=floor, top="cut")
    drum.scale = (1.0, 1.0, 0.2)


def build_bench(B, x, y, floor):
    """A plank bench along the back wall with a shelf, a vice and a toolbox."""
    L_, D = 2.0, 0.62
    for k, (dx, dy) in enumerate(((-L_ / 2 + 0.08, -D / 2 + 0.06), (L_ / 2 - 0.08, -D / 2 + 0.06),
                                  (-L_ / 2 + 0.08, D / 2 - 0.06), (L_ / 2 - 0.08, D / 2 - 0.06))):
        B.member("bench_leg_%d" % k, (x + dx, y + dy, floor), (x + dx, y + dy, floor + 0.86), 0.07, 0.07, depth_dir=(1, 0, 0))
    for k in range(3):
        yy = y - D / 2 + 0.1 + k * 0.205
        B.member("bench_top_%d" % k, (x - L_ / 2 - 0.05, yy, floor + 0.885), (x + L_ / 2 + 0.05, yy, floor + 0.885), 0.2, 0.05,
                 style="board")
        if k < 2:
            B.member("bench_shelf_%d" % k, (x - L_ / 2 + 0.04, yy + 0.1, floor + 0.25), (x + L_ / 2 - 0.04, yy + 0.1, floor + 0.25),
                     0.2, 0.025, style="board")
    for dy in (-D / 2 + 0.06, D / 2 - 0.06):
        B.member("bench_rail_%+d" % (dy > 0), (x - L_ / 2 + 0.04, y + dy, floor + 0.82), (x + L_ / 2 - 0.04, y + dy, floor + 0.82),
                 0.04, 0.08)
    bm = bmesh.new()
    vx, vy, vz = x - L_ / 2 + 0.25, y - D / 2 + 0.02, floor + 0.91
    pr.box(bm, Matrix.Translation((vx, vy, vz + 0.04)), (0.18, 0.12, 0.08), bevel=0.008)
    pr.box(bm, Matrix.Translation((vx, vy - 0.07, vz + 0.12)), (0.16, 0.03, 0.1), bevel=0.006)
    pr.box(bm, Matrix.Translation((vx, vy + 0.04, vz + 0.12)), (0.16, 0.03, 0.1), bevel=0.006)
    pr.tube(bm, [Vector((vx, vy - 0.2, vz + 0.1)), Vector((vx, vy + 0.1, vz + 0.1))], 0.008, 8, caps=True)
    pr.tube(bm, [Vector((vx - 0.1, vy - 0.2, vz + 0.1)), Vector((vx + 0.1, vy - 0.2, vz + 0.1))], 0.007, 8, caps=True)
    B.obj("bench_vice", bm, B.mat("grey_drum_green"), smooth=30, attrs=lambda p, n: {"sun": 0.0, "rust": 0.2, "wear": 0.3})
    _imp_fit(B, "tools.toolbox", "bench_toolbox", (x + 0.35, y), 0.2, z=floor + 0.91, dust=0.3)
    B.imp("lighting.lantern_hurricane", "garage_lantern", Matrix.Translation((x - 0.4, y + 0.1, floor + 0.91)),
          variant="painted", dust=0.4)


def build(B, R):
    """The three buildings, into outpost's builders."""
    build_store(B, R)
    build_utility(B, R)
    build_garage(B, R)
