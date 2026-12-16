#!/usr/bin/env python3
"""Militia outpost blockout: the blueprint as untextured grey shapes, lit as the homestead.

Like ../homestead/blockout.py (whose Shape helper, light rig and clay materials it uses): the
massing, the cameras and the light before any material exists. Sandbags are laid bag by bag from
sandbags.py already, as boxes, so the courses and their count are those of the detailed build.

Run it (headless, Cycles CPU)::

    HOMESTEAD_THREADS=4 python3 outpost_blockout.py            # four views + contact sheet + .blend
    HOMESTEAD_THREADS=4 python3 outpost_blockout.py --draft    # half size, 32 samples

Output goes to ``$MILITIA_OUT`` (default ``.cache/out`` next to this file, git-ignored).
"""
from __future__ import annotations

import argparse
import math
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
HOMESTEAD = os.path.join(os.path.dirname(HERE), "homestead")
for p in (HERE, HOMESTEAD):
    if p not in sys.path:
        sys.path.insert(0, p)

import bpy  # noqa: E402,F401
from mathutils import Vector  # noqa: E402

import common as hs  # noqa: E402
import blockout as hb  # noqa: E402  (the homestead blockout: Shape, light rig, clay)
import blueprint as M  # noqa: E402
import sandbags as sb  # noqa: E402

OUT_ENV = "MILITIA_OUT"
DEFAULT_OUT = os.path.join(HERE, ".cache", "out")
PREFIX = "mb_"
SAMPLES = 96
RESOLUTION = (1280, 720)


def out_dir() -> str:
    """Directory that receives ``renders/`` and the .blend files (``$MILITIA_OUT``)."""
    return os.environ.get(OUT_ENV, DEFAULT_OUT)


# --------------------------------------------------------------------------------------- helpers
def bag_boxes(shape: hb.Shape, bags) -> None:
    """Each planned bag as a box a little smaller than its slot, so the courses read."""
    for b in bags:
        shape.box_on((b.x, b.y, b.z), (b.length - 0.01, b.width - 0.01, M.COURSE_HEIGHT - 0.008), yaw_deg=b.yaw_deg)


def drum(shape: hb.Shape, x, y, z=0.0, upright=True, yaw_deg=0.0) -> None:
    """A 200 l drum: upright, or lying on its side along ``yaw_deg``."""
    if upright:
        shape.pole((x, y, z), (x, y, z + M.DRUM_H), M.DRUM_DIA)
    else:
        d = Vector((math.cos(math.radians(yaw_deg)), math.sin(math.radians(yaw_deg)), 0.0)) * (M.DRUM_H / 2)
        c = Vector((x, y, z + M.DRUM_DIA / 2))
        shape.pole(c - d, c + d, M.DRUM_DIA)


# ---------------------------------------------------------------------------------------- ground
def build_ground() -> list:
    """80 x 80 m ground: level, the road's dish, the guard post's pit dug inside its walls."""
    g = M.GP
    ix, iy = g.out_x - g.wall_t, g.out_y - g.wall_t

    def height(x, y):
        z = M.ground_z(x, y)
        if abs(x) < ix + 0.05 and abs(y) < iy + 0.05:
            return g.floor_z
        if g.entrance_x[0] < x < g.entrance_x[1] and iy - 0.05 < y < g.out_y + 0.45:
            return g.floor_z * max(0.0, min(1.0, (g.out_y + 0.45 - y) / 0.9))     # ramp up out of the entrance
        return z

    obj = hs.make_ground(PREFIX + "ground", size=(80.0, 80.0), cell_m=0.25, height_fn=height,
                         collection=hb.part_collection("ground"))
    obj.data.materials.append(hb.ground_material())
    return [obj]


# ------------------------------------------------------------------------------------ guard post
def guard_post_bags() -> dict:
    """The bag plans of the guard post: walls, baffle, roof edge."""
    g = M.GP
    walls = sb.ring(-g.out_x, g.out_x, -g.out_y, g.out_y, g.wall_t, g.courses, seed=7,
                    gaps=[("back", g.entrance_x[0], g.entrance_x[1])], split_bottom=3, top_sag=0.04, name="gp")
    by = g.baffle_y
    baffle = sb.wall((g.baffle_x[0], by), (g.baffle_x[1], by), M.BAG_WIDTH, g.baffle_courses, outer=+1, seed=8,
                     name="gp_baffle", double=False, split_bottom=2)
    # one course along the roof's front and side edges, on the sheets (weights)
    zf = g.roof_z(g.roof_front_y + 0.2) + 0.02
    roof = sb.wall((-g.roof_half_x + 0.15, g.roof_front_y + 0.2), (g.roof_half_x - 0.15, g.roof_front_y + 0.2),
                   M.BAG_WIDTH, 1, outer=0, seed=9, name="gp_roof_front", double=False, z0=zf)
    for side, x in (("left", -g.roof_half_x + 0.2), ("right", g.roof_half_x - 0.2)):
        for b in sb.wall((x, g.roof_front_y + 0.55), (x, g.roof_back_y - 0.3), M.BAG_WIDTH, 1, outer=0, seed=10,
                         name="gp_roof_" + side, double=False, z0=0.0):
            b.z = g.roof_z(b.y) + 0.02
            roof.append(b)
    return {"walls": walls, "baffle": baffle, "roof": roof}


def build_guard_post() -> list:
    g = M.GP
    plans = guard_post_bags()
    s = hb.Shape()
    for key in ("walls", "baffle"):
        bag_boxes(s, plans[key])
    objs = [s.finish(PREFIX + "gp_sandbags", "guardpost")]
    s = hb.Shape()
    bag_boxes(s, plans["roof"])
    objs.append(s.finish(PREFIX + "gp_roof_bags", "guardpost"))
    s = hb.Shape()
    for (px, py) in g.post_xy:
        top = g.roof_z(py) - g.beam_d
        s.pole((px, py, g.floor_z - g.post_bury), (px, py, top), g.post_dia, g.post_dia * 0.85)
    for py in (g.post_xy[0][1], g.post_xy[2][1]):
        z = g.roof_z(py) - g.beam_d / 2
        s.member((-1.3, py, z), (1.3, py, z), g.beam_w, g.beam_d)
    z = g.roof_z(0.0) - 0.05
    s.member((-1.9, 0.0, z), (1.9, 0.0, z), 0.05, 0.10)                       # middle purlin
    objs.append(s.finish(PREFIX + "gp_frame", "guardpost"))
    s = hb.Shape()
    yf, yb = g.roof_front_y, g.roof_back_y
    zf, zb = g.roof_z(yf), g.roof_z(yb)
    s.slab([(-g.roof_half_x, yf, zf), (g.roof_half_x, yf, zf), (g.roof_half_x, yb, zb), (-g.roof_half_x, yb, zb)],
           (0.0, 0.0, 0.02))
    objs.append(s.finish(PREFIX + "gp_roof", "guardpost"))
    s = hb.Shape()                                                               # a tyre on the roof, a drum by the door
    s.ellipsoid((0.9, 0.55, g.roof_z(0.55) + 0.12), (0.33, 0.33, 0.1))
    drum(s, -2.45, 1.25)
    drum(s, -2.4, 0.55, upright=False, yaw_deg=80)
    s.box_on((-0.2, 0.25, g.floor_z), (0.45, 0.35, 0.42))                       # a crate as a seat
    objs.append(s.finish(PREFIX + "gp_dressing", "guardpost"))
    return [o for o in objs if o]


# -------------------------------------------------------------------------------------- the gate
def build_gate() -> list:
    b = M.GATE
    s = hb.Shape()
    px, py = b.pivot
    drum(s, px, py)
    s.pole((px, py, M.DRUM_H), (px, py, b.pivot_z - 0.03), 0.12)                  # pivot post set in the drum
    root = Vector((px, py + b.tail, b.pivot_z))
    mid = Vector((px, py - b.length * 0.5, b.pivot_z - b.droop * 0.3))
    tip = Vector((px, py - b.length, b.pivot_z - b.droop))
    s.pole(root, mid, b.dia_root, (b.dia_root + b.dia_tip) / 2)
    s.pole(mid, tip, (b.dia_root + b.dia_tip) / 2, b.dia_tip)
    s.box_on((px, py + b.tail - 0.2, b.pivot_z - 0.22), (0.5, 0.32, 0.42))       # counterweight: lashed bags
    s.pole((px + 0.04, b.rest_y, 0.0), (px + 0.04, b.rest_y, b.pivot_z - b.droop - 0.06), 0.11)   # rest post
    for dx in (-0.07, 0.07):                                                     # its fork
        s.pole((px + 0.04, b.rest_y, b.pivot_z - b.droop - 0.08), (px + 0.04 + dx * 2, b.rest_y, b.pivot_z + 0.1), 0.045)
    sx, sy = b.sign_xy
    w, h = b.sign_size
    for dx in (-w / 2 + 0.1, w / 2 - 0.1):
        s.pole((sx + dx, sy, -0.3), (sx + dx, sy, b.sign_bottom_z + h + 0.08), 0.08)
    s.box_on((sx, sy - 0.06, b.sign_bottom_z), (w, 0.03, h))
    objs = [s.finish(PREFIX + "gate", "gate")]
    s = hb.Shape()
    for (x, y, yaw, upright) in M.CHICANE:
        drum(s, x, y, M.ground_z(x, y), upright, yaw)
    objs.append(s.finish(PREFIX + "chicane", "gate"))
    return [o for o in objs if o]


# --------------------------------------------------------------------------------- the watchtower
def build_tower() -> list:
    w = M.WT
    cx, cy = w.centre
    s = hb.Shape()
    top = w.leg_top
    for c in range(4):
        x0, y0 = w.leg_xy(c, -w.leg_bury)
        x1, y1 = w.leg_xy(c, top)
        s.pole((x0, y0, -w.leg_bury), (x1, y1, top), w.leg_dia + 0.01, w.leg_dia * 0.8)
    for z in w.ring_z:                                                           # rings, overrunning the legs
        for c in range(4):
            a, b = Vector(w.leg_xy(c, z) + (z,)), Vector(w.leg_xy((c + 1) % 4, z) + (z,))
            d = (b - a).normalized()
            s.pole(a - d * 0.12, b + d * 0.12, w.ring_dia)
    tiers = [(w.brace_z0, w.ring_z[0]), (w.ring_z[0], w.ring_z[1])]
    for z0, z1 in tiers:                                                         # X-braces on every face
        for c in range(4):
            n = (c + 1) % 4
            for (ca, za), (cb, zb) in (((c, z0), (n, z1)), ((n, z0), (c, z1))):
                a, b = Vector(w.leg_xy(ca, za) + (za,)), Vector(w.leg_xy(cb, zb) + (zb,))
                d = (b - a).normalized()
                s.pole(a - d * 0.08, b + d * 0.08, w.brace_dia)
    objs = [s.finish(PREFIX + "wt_frame", "tower")]
    # platform: joists on the top ring, boards around the hatch
    s = hb.Shape()
    zr = w.ring_z[-1] + w.ring_dia / 2
    zj = zr + w.joist_d / 2
    for i in range(7):
        x = cx - 1.2 + i * 0.4
        s.member((x, cy - w.deck_half + 0.05, zj), (x, cy + w.deck_half - 0.05, zj), 0.05, w.joist_d)
    zt = w.deck_z
    (hx0, hy0), (hx1, hy1) = w.hatch
    H = w.deck_half
    for (xa, xb, ya, yb) in ((-H, H, -H, hy0), (-H, H, hy1, H), (-H, hx0, hy0, hy1), (hx1, H, hy0, hy1)):
        s.box((cx + xa, cy + ya, zt - w.board_t), (cx + xb, cy + yb, zt))
    objs.append(s.finish(PREFIX + "wt_deck", "tower"))
    # parapet: posts, rail, cladding on the outside of the posts
    s = hb.Shape()
    P = w.parapet_half
    for i in (-1, 0, 1):
        for j in (-1, 0, 1):
            if i == 0 and j == 0:
                continue
            s.box_on((cx + i * P, cy + j * P, zt), (0.075, 0.075, w.rail_h + 0.05))
    zr0 = zt + w.rail_h - 0.1
    for a, b in (((-P, -P), (P, -P)), ((P, -P), (P, P)), ((P, P), (-P, P)), ((-P, P), (-P, -P))):
        s.member((cx + a[0], cy + a[1], zr0 + 0.05), (cx + b[0], cy + b[1], zr0 + 0.05), 0.05, 0.10)
    objs.append(s.finish(PREFIX + "wt_parapet", "tower"))
    s = hb.Shape()
    zc0, zc1 = zt + w.cladding_bottom, zt + w.rail_h
    o = P + 0.05
    s.box((cx - o - 0.02, cy - o - 0.02, zc0), (cx + o + 0.02, cy - o, zc1))           # front
    s.box((cx + o, cy - o, zc0), (cx + o + 0.02, cy + o, zc1))                         # right
    s.box((cx - o - 0.02, cy - o, zc0), (cx - o, cy + o, zc1))                         # left
    s.box((cx - o - 0.02, cy + o, zc0), (cx + 0.2, cy + o + 0.02, zc1))                # back, part (the rest open)
    objs.append(s.finish(PREFIX + "wt_cladding", "tower"))
    s = hb.Shape()                                                                     # bags inside the front and left
    bags = sb.wall((cx - P + 0.32, cy - P + 0.2), (cx + P - 0.32, cy - P + 0.2), M.BAG_WIDTH, 2, outer=0, seed=21,
                   name="wt_front", double=False, z0=zt)
    bags += sb.wall((cx - P + 0.2, cy - P + 0.4), (cx - P + 0.2, cy + P - 0.35), M.BAG_WIDTH, 1, outer=0, seed=22,
                    name="wt_left", double=False, z0=zt)
    bag_boxes(s, bags)
    objs.append(s.finish(PREFIX + "wt_bags", "tower"))
    # roof: posts, purlins, sheet slab
    s = hb.Shape()
    R = w.roof_post_half
    for i, j in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
        x, y = cx + i * R, cy + j * R
        s.pole((x, y, zt - 0.3), (x, y, w.roof_z(y) - 0.1), 0.11, 0.095)
    for y in (cy - R, cy, cy + R):
        z = w.roof_z(y) - 0.05
        s.member((cx - w.roof_half_x + 0.1, y, z), (cx + w.roof_half_x - 0.1, y, z), 0.05, 0.10)
    objs.append(s.finish(PREFIX + "wt_roof_frame", "tower"))
    s = hb.Shape()
    y0, y1 = cy - w.roof_half_y, cy + w.roof_half_y
    s.slab([(cx - w.roof_half_x, y0, w.roof_z(y0)), (cx + w.roof_half_x, y0, w.roof_z(y0)),
            (cx + w.roof_half_x, y1, w.roof_z(y1)), (cx - w.roof_half_x, y1, w.roof_z(y1))], (0.0, 0.0, 0.02))
    objs.append(s.finish(PREFIX + "wt_roof", "tower"))
    # ladder through the hatch, hatch lid propped against the right parapet
    s = hb.Shape()
    tx, ty, tz = w.ladder_top
    fy = cy + w.ladder_foot_y
    for dx in (-w.ladder_w / 2, w.ladder_w / 2):
        s.pole((tx + dx, fy, -0.05), (tx + dx, ty + 0.02, tz + 0.9), 0.07, 0.06)
    n = int(tz / w.rung_step)
    for k in range(1, n + 1):
        z = k * w.rung_step
        y = fy + (ty - fy) * (z / tz)
        s.pole((tx - w.ladder_w / 2, y, z), (tx + w.ladder_w / 2, y, z), 0.035)
    lid = [(cx + hx0, cy + hy1, zt), (cx + hx1, cy + hy1, zt), (cx + hx1, cy + hy1 + 0.12, zt + 0.63),
           (cx + hx0, cy + hy1 + 0.12, zt + 0.63)]
    s.slab(lid, (0.0, 0.035, -0.006))
    objs.append(s.finish(PREFIX + "wt_ladder", "tower"))
    s = hb.Shape()                                                               # a few things on the platform
    s.box_on((cx - 0.75, cy + 0.85, zt), (0.45, 0.42, 0.45))                     # chair proxy
    s.box_on((cx + 0.85, cy - 0.85, zt), (0.2, 0.15, 0.32))                      # jerrycan proxy
    objs.append(s.finish(PREFIX + "wt_dressing", "tower"))
    return [o for o in objs if o]


# ------------------------------------------------------------------------------ store, utility, garage
def build_store() -> list:
    st = M.STORE
    cx, cy = st.centre
    s = hb.Shape()
    for dx in (-st.length / 2 + 0.3, st.length / 2 - 0.3):
        s.box_on((cx + dx, cy, 0.0), (0.2, st.width + 0.2, st.sleeper_h))           # sleepers
    s.box_on((cx, cy, st.floor_z), (st.length, st.width, st.height))
    hw = st.width / 2                                                                # doors at +X: one shut, one open
    x1 = cx + st.length / 2
    a = math.radians(st.door_open_deg[1])
    s.box_on((x1 + 0.6 * math.sin(a), cy - hw + 0.6 * math.cos(a) - 0.02, st.floor_z), (0.04, hw, st.height - 0.05),
             yaw_deg=90.0 - st.door_open_deg[1])
    objs = [s.finish(PREFIX + "store", "store")]
    s = hb.Shape()
    bag_boxes(s, sb.wall((cx + st.bag_wall[0], cy - hw - 0.45), (cx + st.bag_wall[1], cy - hw - 0.45), M.BAG_WIDTH,
                         st.bag_courses, outer=-1, seed=31, name="store_bags", double=False))
    objs.append(s.finish(PREFIX + "store_bags", "store"))
    return [o for o in objs if o]


def build_utility() -> list:
    u = M.UTIL
    s = hb.Shape()
    t = u.block[1]
    hf, hb_ = u.front_courses * u.course_h, u.back_courses * u.course_h
    s.box((u.x0, u.y0, 0.0), (u.door_x[0], u.y0 + t, hf))                           # south wall with the door
    s.box((u.door_x[1], u.y0, 0.0), (u.x1, u.y0 + t, hf))
    s.box((u.door_x[0], u.y0, u.door_courses * u.course_h), (u.door_x[1], u.y0 + t, hf))
    s.box((u.x0, u.y1 - t, 0.0), (u.x1, u.y1, hb_))                                 # north
    ym = (u.y0 + u.y1) / 2
    for x0 in (u.x0, u.x1 - t):                                                      # east / west, stepped tops
        s.box((x0, u.y0 + t, 0.0), (x0 + t, ym, hf))
        s.box((x0, ym, 0.0), (x0 + t, u.y1 - t, hb_))
    objs = [s.finish(PREFIX + "util_walls", "utility")]
    s = hb.Shape()
    o = u.roof_overhang
    y0, y1 = u.y0 - o, u.y1 + o
    s.slab([(u.x0 - o, y0, u.roof_z(y0)), (u.x1 + o, y0, u.roof_z(y0)), (u.x1 + o, y1, u.roof_z(y1)),
            (u.x0 - o, y1, u.roof_z(y1))], (0, 0, 0.02))
    gx0, gx1, gy0, gy1 = u.gen_shelter
    za, zb = u.gen_shelter_z
    s.slab([(gx0, gy0, za), (gx1, gy0, zb), (gx1, gy1, zb), (gx0, gy1, za)], (0, 0, 0.02))
    for y in (gy0 + 0.1, gy1 - 0.1):
        s.pole((gx1 - 0.1, y, -0.4), (gx1 - 0.1, y, zb - 0.02), 0.1)
    s.box_on(((gx0 + gx1) / 2 + 0.05, (gy0 + gy1) / 2, 0.0), (0.7, 0.55, 0.55))      # generator
    mx, my = u.mast_xy
    s.pole((mx, my, 0.0), (mx, my, u.mast_h), u.mast_dia)
    objs.append(s.finish(PREFIX + "util_roof", "utility"))
    return [o for o in objs if o]


def build_garage() -> list:
    ga = M.GARAGE
    s = hb.Shape()
    sx0, sx1, sy0, sy1 = ga.slab
    s.box((sx0, sy0, -0.05), (sx1, sy1, ga.slab_t - 0.05))
    for x in ga.post_x:
        for y in ga.post_y:
            s.pole((x, y, -ga.post_bury), (x, y, ga.roof_z(y) - 0.3), ga.post_dia)
    for x in ga.post_x:
        y0, y1 = ga.roof_front_y + 0.05, ga.roof_back_y - 0.05
        s.member((x, y0, ga.roof_z(y0) - 0.2), (x, y1, ga.roof_z(y1) - 0.2), 0.1, 0.2)
    xa, xb = ga.post_x[0] - ga.roof_half_over, ga.post_x[-1] + ga.roof_half_over
    y0, y1 = ga.roof_front_y, ga.roof_back_y
    s.slab([(xa, y0, ga.roof_z(y0)), (xb, y0, ga.roof_z(y0)), (xb, y1, ga.roof_z(y1)), (xa, y1, ga.roof_z(y1))],
           (0, 0, 0.02))
    s.box((ga.x0 - 0.1, ga.y1 + 0.1, 0.0), (ga.x1 + 0.1, ga.y1 + 0.12, ga.clad_h))          # back cladding
    s.box((ga.x0 - 0.12, ga.y0, 0.0), (ga.x0 - 0.1, ga.y1 + 0.1, ga.clad_h))                 # west cladding
    objs = [s.finish(PREFIX + "garage", "garage")]
    s = hb.Shape()                                                                         # a covered truck, bench, tyres
    s.box_on((5.3, 7.3, ga.slab_t - 0.05), (1.9, 4.6, 1.75))
    s.box_on((9.8, 9.9, ga.slab_t - 0.05), (2.0, 0.6, 0.9))
    for k in range(4):
        s.pole((7.5, 9.6, 0.07 + 0.2 * k), (7.5, 9.6, 0.27 + 0.2 * k), 0.62)
    objs.append(s.finish(PREFIX + "garage_dressing", "garage"))
    return [o for o in objs if o]


# ----------------------------------------------------------------------------------------- views
def add_camera(scene, name, make_active=True):
    c = M.CAMERAS[name]
    return hs.add_camera(scene, location=c.pos, target=c.aim, focal_mm=c.focal_mm, name="cam_" + name,
                         make_active=make_active, fstop=c.fstop or None, focus_distance=c.focus_m or None)


def build_all(scene=None) -> dict:
    """Every part of the blockout; returns {part: [objects]}."""
    return {"ground": build_ground(), "guardpost": build_guard_post(), "gate": build_gate(), "tower": build_tower(),
            "store": build_store(), "utility": build_utility(), "garage": build_garage()}


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--draft", action="store_true", help="half size, 32 samples")
    ap.add_argument("--views", default="hero,tower,post,gate")
    args = ap.parse_args(argv)
    fails = M.self_check(verbose=False)
    if fails:
        print("blueprint self-check FAILED:", fails)
        return 1
    renders = os.path.join(out_dir(), "renders")
    os.makedirs(renders, exist_ok=True)
    t0 = time.time()
    scene = hs.reset_scene()
    built = build_all(scene)
    plans = guard_post_bags()
    print("built %d objects, %d faces in %.1f s; guard post %s, roof %s, baffle %s"
          % (sum(len(v) for v in built.values()), sum(len(o.data.polygons) for v in built.values() for o in v),
             time.time() - t0, sb.stats(plans["walls"]), sb.stats(plans["roof"]), sb.stats(plans["baffle"])))
    res = (RESOLUTION[0] // 2, RESOLUTION[1] // 2) if args.draft else RESOLUTION
    hs.setup_cycles(scene, "preview", samples=32 if args.draft else SAMPLES, resolution=res)
    hs.clear_post(scene)
    light = hb.setup_lighting(scene)
    paths = []
    for name in args.views.split(","):
        cam = add_camera(scene, name)
        path = os.path.join(renders, "blockout_%s.png" % name)
        st = hs.render(scene, path, camera=cam)
        print("  %s: %.1f s, peak %.0f MiB -> %s" % (name, st["seconds"], st["peak_memory_mb"], path))
        paths.append(path)
    sheet = hs.contact_sheet(paths, os.path.join(renders, "blockout_sheet.jpg"), columns=2)
    print("sheet", sheet, "| exposure %.2f EV" % light["exposure"])
    print("saved", hs.save_blend(os.path.join(out_dir(), "blockout.blend")))
    print("total %.1f s" % (time.time() - t0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
