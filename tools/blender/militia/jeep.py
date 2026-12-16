"""The Ridge Volunteers' patrol vehicle: an original open-top 4x4, built procedurally.

An invented design, not a copy of a real make: a slab-sided tub with angular (trapezoid) wheel
cut-outs, flat-topped wings standing proud of a narrow flat bonnet with a raised spine and side
louvres, square lamp boxes in the wing fronts, a recessed grille of six horizontal bars split by a
centre post, a split fold-down windscreen, a roll bar carrying a radio whip, a tubular bull bar,
and a spare on the tailgate. Underneath: a ladder chassis, solid axles on leaf springs, an exhaust
along the right rail. Right-hand drive.

Vehicle frame: x forward, y left, z up, metres; the origin on the ground midway between the axles.
Every part takes its material from ``mat(key)``: keys ``body`` and ``panel`` (the same paint; panels
with cut-outs are left unbevelled), ``chassis``, ``rim``, ``tyre``,
``glass``, ``seat``, ``tube``, ``lamp``, ``tail``, ``cargo`` and ``canvas`` (the blockout maps them all to clay).

    HOMESTEAD_THREADS=4 python3 jeep.py --blockout      # grey turnaround -> $MILITIA_OUT/renders
"""
from __future__ import annotations

import argparse
import math
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "homestead"))
sys.path.insert(0, HERE)

import bpy  # noqa: E402
import bmesh  # noqa: E402,F401  (after bpy)
from mathutils import Matrix, Vector  # noqa: E402

import common as hs  # noqa: E402
import props as pr  # noqa: E402
import timber as tb  # noqa: E402

# ------------------------------------------------------------------------------------- dimensions
WB = 2.30                 # wheelbase
XF, XR = WB / 2, -WB / 2  # axle stations
YW = 0.70                 # half track
R_TYRE = 0.385            # 7.50-16 class
W_TYRE = 0.23
Z_AXLE = R_TYRE - 0.012   # the tyres squat a little under the load
BODY_Y = 0.825            # outer face of the tub sides
FLOOR_Z = 0.62
BELT_Z = 1.15             # beltline at the rear tub
SCUTTLE_X = 0.56          # firewall
FRONT_X = 1.86            # wing fronts
REAR_X = -1.84            # tailgate
DRIVER_Y = -0.40          # right-hand drive


# ---------------------------------------------------------------------------------------- helpers
def prism(bm, outline, plane, a0, a1):
    """Extrude a 2D outline (any simple polygon) between a0 and a1 along the axis normal to ``plane``
    ('xz' extrudes along y, 'xy' along z, 'yz' along x)."""
    def p3(u, v, w):
        return Vector({"xz": (u, w, v), "xy": (u, v, w), "yz": (w, u, v)}[plane])
    lo = [bm.verts.new(p3(u, v, a0)) for u, v in outline]
    hi = [bm.verts.new(p3(u, v, a1)) for u, v in outline]
    faces = [bm.faces.new(lo), bm.faces.new(hi)]
    n = len(outline)
    for i in range(n):
        j = (i + 1) % n
        faces.append(bm.faces.new((lo[i], lo[j], hi[j], hi[i])))
    bmesh.ops.recalc_face_normals(bm, faces=faces)
    return faces


def block(bm, lo, hi, bevel=0.0):
    """Axis-aligned box between two corners."""
    lo, hi = Vector(lo), Vector(hi)
    pr.box(bm, Matrix.Translation((lo + hi) / 2), tuple(hi - lo), bevel=bevel)


def beam(bm, a, b, w, d, up=(0.0, 0.0, 1.0), bevel=0.0):
    """A box of section w (sideways) x d (along ``up``) from a to b."""
    a, b = Vector(a), Vector(b)
    m = tb.frame_matrix(a, b, up) @ Matrix.Translation(((b - a).length / 2, 0, 0))
    pr.box(bm, m, ((b - a).length, w, d), bevel=bevel)


def disc(bm, centre, axis, profile, segs=24):
    """A lathe about ``axis`` through ``centre``; profile [(r, along)]."""
    z = Vector(axis).normalized()
    u, v, _ = tb._basis(z)
    m = Matrix((u, v, z)).transposed().to_4x4()
    m.translation = Vector(centre)
    pr.lathe(bm, profile, segs, matrix=m)


def _mark(bm):
    return len(bm.verts)


def mirror_y(pts):
    return [(x, -y, z) for x, y, z in pts]


class Parts:
    """bmeshes collected per material key, turned into objects at the end."""

    def __init__(self):
        self.bms = {}

    def __getitem__(self, key):
        if key not in self.bms:
            self.bms[key] = bmesh.new()
        return self.bms[key]

    def finish(self, name, coll, mat, matrix, bevel_keys=("body",), make=None):
        """One object per key. ``make(name, bm, key)`` builds it from a bmesh already moved to world
        space (the detailed build: attributes need world positions); else it is placed by ``matrix``."""
        out = []
        for key, bm in self.bms.items():
            if make:
                bmesh.ops.transform(bm, matrix=matrix, verts=bm.verts)
                o = make("%s_%s" % (name, key), bm, key)
            else:
                o = hs.object_from_bmesh("%s_%s" % (name, key), bm, coll, smooth_angle_deg=35)
                o.data.materials.append(mat(key))
                o.matrix_world = matrix
            if key in bevel_keys and not os.environ.get("JEEP_NOBEVEL"):
                m = o.modifiers.new("bevel", "BEVEL")
                m.width, m.segments, m.limit_method, m.angle_limit = 0.007, 2, "ANGLE", math.radians(40)
            out.append(o)
        return out


# ------------------------------------------------------------------------------------------ wheels
def wheel(P, centre, outward, tread_seed=0):
    """Tyre with off-road lugs on a stamped steel disc wheel with five nuts; ``outward`` = +-1 along y
    (or a full axis vector for the spare)."""
    ax = Vector(outward) if not isinstance(outward, (int, float)) else Vector((0, outward, 0))
    c = Vector(centre)
    R, W = R_TYRE, W_TYRE
    prof = [(0.215, -0.085), (0.27, -0.108), (0.33, -0.114), (R - 0.022, -0.104), (R - 0.012, -0.088),
            (R - 0.012, 0.088), (R - 0.022, 0.104), (0.33, 0.114), (0.27, 0.108), (0.215, 0.085)]
    disc(P["tyre"], c, ax, prof, segs=48)
    u, v, z = tb._basis(ax)
    n = 30
    for k in range(n):
        for row, (off, ang) in enumerate(((-0.055, 22.0), (0.055, -22.0))):
            a = 2 * math.pi * (k + 0.5 * row) / n + tread_seed
            radial = u * math.cos(a) + v * math.sin(a)
            tang = -u * math.sin(a) + v * math.cos(a)
            p = c + radial * (R - 0.005) + z * off
            d = (z * math.cos(math.radians(ang)) + tang * math.sin(math.radians(ang)))
            m = tb.frame_matrix(p - d * 0.05, p + d * 0.05, radial) @ Matrix.Translation((0.05, 0, 0))
            pr.box(P["tyre"], m, (0.1, 0.042, 0.016), bevel=0.003)
    rim = [(0.212, -0.082), (0.2, -0.075), (0.196, -0.06), (0.196, 0.055), (0.2, 0.07), (0.212, 0.078),
           (0.205, 0.082), (0.188, 0.06), (0.17, 0.04), (0.15, 0.045), (0.13, 0.04), (0.09, 0.05),
           (0.07, 0.065), (0.0, 0.065)]
    disc(P["rim"], c, ax, rim, segs=36)
    for k in range(5):
        a = 2 * math.pi * k / 5
        p = c + (u * math.cos(a) + v * math.sin(a)) * 0.085 + z * 0.06
        disc(P["chassis"], p, ax, [(0.0, 0.0), (0.014, 0.0), (0.014, 0.02), (0.008, 0.026), (0.0, 0.026)], segs=6)


# ----------------------------------------------------------------------------------------- chassis
def chassis(P):
    bm = P["chassis"]
    rail_z = 0.56
    for s in (-1, 1):
        block(bm, (-1.88, s * 0.42 - 0.03, rail_z - 0.065), (1.92, s * 0.42 + 0.03, rail_z + 0.065))
    for x in (1.89, 0.95, -0.15, -1.15, -1.85):
        block(bm, (x - 0.035, -0.42, rail_z - 0.05), (x + 0.035, 0.42, rail_z + 0.05))
    for xa, diff_y in ((XF, 0.14), (XR, 0.0)):
        pr.tube(bm, [(xa, -YW + 0.09, Z_AXLE), (xa, YW - 0.09, Z_AXLE)], 0.042, 12, caps=True)
        disc(bm, (xa - 0.02, diff_y, Z_AXLE), (1, 0, 0) if xa < 0 else (-1, 0, 0),
             [(0.0, -0.1), (0.1, -0.09), (0.135, -0.02), (0.12, 0.06), (0.07, 0.1), (0.0, 0.11)], segs=16)
        for s in (-1, 1):                                    # leaf springs, smile-shaped, 5 leaves
            y = s * 0.48
            for k in range(5):
                L = 1.0 * (1.0 - 0.17 * k)
                zc = Z_AXLE + 0.06 + (4 - k) * 0.011
                pts = [(xa + L * (i / 8 - 0.5), y, zc + 0.05 * (2 * (i / 8 - 0.5)) ** 2 * (L / 1.0) ** 2) for i in range(9)]
                for a, b in zip(pts[:-1], pts[1:]):
                    beam(bm, a, b, 0.055, 0.009)
            for e in (-0.5, 0.5):                            # hangers to the rails
                beam(bm, (xa + e, y, Z_AXLE + 0.11), (xa + e * 1.02, y, rail_z), 0.05, 0.03, up=(1, 0, 0))
            for du in (-0.04, 0.04):                         # U-bolts
                beam(bm, (xa + du, y, Z_AXLE - 0.05), (xa + du, y, Z_AXLE + 0.12), 0.012, 0.012, up=(1, 0, 0))
            pr.tube(bm, [(xa + 0.16, s * 0.56, Z_AXLE + 0.02), (xa + 0.26, s * 0.47, rail_z + 0.04)], 0.024, 8, caps=True)
    pr.tube(bm, [(XF - 0.17, -0.6, Z_AXLE + 0.02), (XF - 0.17, 0.6, Z_AXLE + 0.02)], 0.014, 8, caps=True)   # tie rod
    pr.tube(bm, [(XF - 0.1, -0.62, Z_AXLE + 0.05), (0.75, -0.45, rail_z)], 0.014, 8, caps=True)          # drag link
    block(bm, (0.95, -0.28, 0.42), (1.65, 0.28, 0.6))      # engine sump / gearbox lump
    block(bm, (-0.15, -0.14, 0.45), (0.95, 0.14, 0.58))
    pr.tube(bm, [(0.0, 0.0, 0.5), (XR + 0.15, 0.0, Z_AXLE + 0.03)], 0.03, 10, caps=True)               # prop shaft
    block(bm, (-1.75, -0.3, 0.46), (-1.25, 0.3, 0.6))     # fuel tank
    ex = [(1.1, -0.3, 0.55), (0.9, -0.32, 0.47), (0.3, -0.33, 0.47), (-1.3, -0.33, 0.47), (-1.85, -0.33, 0.47),
          (-1.95, -0.36, 0.43)]
    pr.tube(P["tube"], ex, 0.024, 10)
    disc(P["tube"], (-0.55, -0.33, 0.47), (1, 0, 0), [(0.0, -0.3), (0.075, -0.3), (0.085, -0.26), (0.085, 0.26),
                                                       (0.075, 0.3), (0.0, 0.3)], segs=16)


# -------------------------------------------------------------------------------------------- body
def _arch(xc):
    """The angular wheel cut-out (bottom span, top span), as outline points front to back."""
    return [(xc + 0.53, None), (xc + 0.36, 0.92), (xc - 0.36, 0.92), (xc - 0.53, None)]


def body(P):
    bm = P["body"]
    # floor, firewall, cowl
    block(bm, (REAR_X, -BODY_Y, FLOOR_Z), (SCUTTLE_X, BODY_Y, FLOOR_Z + 0.025))
    block(bm, (SCUTTLE_X - 0.03, -BODY_Y, FLOOR_Z), (SCUTTLE_X, BODY_Y, 1.12))
    block(bm, (SCUTTLE_X - 0.2, -BODY_Y, 1.1), (SCUTTLE_X + 0.03, BODY_Y, 1.125))
    # tub sides: door cut-outs, angular rear arches, a swage line
    z0 = FLOOR_Z
    side = [(REAR_X, BELT_Z), (REAR_X, z0)]
    for x, z in reversed(_arch(XR)):
        side.append((x, z if z is not None else z0))
    side += [(SCUTTLE_X, z0), (SCUTTLE_X, 1.125), (0.44, 1.125), (0.40, 0.92), (0.35, 0.87), (-0.38, 0.87),
             (-0.44, 0.92), (-0.48, BELT_Z)]
    for s in (-1, 1):
        prism(P["panel"], side, "xz", s * (BODY_Y - 0.022), s * BODY_Y)
        block(bm, (REAR_X, s * BODY_Y - 0.005, 0.97), (XR - 0.53, s * BODY_Y + 0.008, 0.99))     # swage
        block(bm, (XR + 0.53, s * BODY_Y - 0.005, 0.97), (-0.38, s * BODY_Y + 0.008, 0.99))
        pr.tube(bm, [(REAR_X, s * (BODY_Y - 0.012), BELT_Z), (-0.48, s * (BODY_Y - 0.012), BELT_Z)], 0.016, 8, caps=True)
        block(bm, (XR - 0.45, s * 0.56, FLOOR_Z), (XR + 0.45, s * (BODY_Y - 0.02), 0.93))           # wheel tubs
        block(bm, (-0.3, s * (BODY_Y + 0.0), 0.5), (0.2, s * (BODY_Y + 0.07), 0.52))               # step
        pr.tube(bm, [(-0.62, s * BODY_Y, 1.0), (-0.62, s * (BODY_Y + 0.04), 1.02), (-0.62, s * (BODY_Y + 0.04), 1.12),
                     (-0.62, s * BODY_Y, 1.14)], 0.011, 8)                                       # grab handle
    # rear panel and tailgate (a separate leaf on two hinges)
    block(bm, (REAR_X - 0.025, -BODY_Y, FLOOR_Z), (REAR_X, BODY_Y, BELT_Z))
    block(bm, (REAR_X - 0.04, -0.66, FLOOR_Z + 0.05), (REAR_X - 0.025, 0.66, BELT_Z - 0.04), bevel=0.004)
    for y in (-0.5, 0.5):
        pr.tube(bm, [(REAR_X - 0.045, y - 0.06, FLOOR_Z + 0.06), (REAR_X - 0.045, y + 0.06, FLOOR_Z + 0.06)], 0.014, 8, caps=True)
    # bonnet: narrow, flat, falling slightly to the front, a raised spine and louvred sides
    bonnet = [(SCUTTLE_X, 0.66), (1.72, 0.66), (1.72, 1.04), (SCUTTLE_X, 1.1)]
    prism(bm, bonnet, "xz", -0.53, 0.53)
    prism(bm, [(SCUTTLE_X + 0.02, 1.1), (1.7, 1.04), (1.7, 1.058), (SCUTTLE_X + 0.02, 1.118)], "xz", -0.07, 0.07)
    for s in (-1, 1):
        for k in range(6):
            x = 0.95 + k * 0.1
            beam(bm, (x, s * 0.535, 0.9), (x + 0.07, s * 0.535, 0.97), 0.014, 0.012, up=(0, s, 0))
        block(bm, (1.45, s * 0.535 - 0.01, 0.99), (1.5, s * 0.535 + 0.02, 1.03))                   # latch
    # wings: flat tops proud of the bonnet, outer valances with angular arches, lamp boxes in front
    wing = [(SCUTTLE_X, 0.66)]
    for x, z in reversed(_arch(XF)):
        wing.append((x, z if z is not None else 0.66))
    wing += [(FRONT_X, 0.66), (FRONT_X, 1.0), (SCUTTLE_X, 1.0)]
    for s in (-1, 1):
        prism(P["panel"], wing, "xz", s * (BODY_Y - 0.02), s * BODY_Y)
        block(bm, (SCUTTLE_X - 0.1, min(s * 0.53, s * BODY_Y), 0.98), (FRONT_X + 0.01, max(s * 0.53, s * BODY_Y), 1.0))
        block(bm, (SCUTTLE_X, min(s * 0.53, s * 0.55), 0.66), (FRONT_X, max(s * 0.53, s * 0.55), 0.98))   # inner wing
        block(bm, (FRONT_X - 0.02, min(s * 0.55, s * BODY_Y), 0.78), (FRONT_X, max(s * 0.55, s * BODY_Y), 0.98))
        block(bm, (FRONT_X, s * 0.69 - 0.11, 0.78), (FRONT_X + 0.07, s * 0.69 + 0.11, 0.98), bevel=0.01)  # lamp box
        disc(P["lamp"], (FRONT_X + 0.07, s * 0.69, 0.88), (1, 0, 0),
             [(0.0, -0.01), (0.078, -0.01), (0.078, 0.004), (0.06, 0.014), (0.0, 0.017)], segs=20)
        block(P["tail"], (FRONT_X + 0.0, s * 0.80 - 0.025, 0.72), (FRONT_X + 0.03, s * 0.80 + 0.025, 0.76))  # indicator
        block(P["tail"], (REAR_X - 0.05, s * 0.74 - 0.05, 1.0), (REAR_X - 0.025, s * 0.74 + 0.05, 1.08))   # tail lamp
    # recessed grille: frame, six bars, centre post
    gx = 1.70
    block(bm, (gx, -0.53, 0.64), (gx + 0.04, -0.49, 1.04))
    block(bm, (gx, 0.49, 0.64), (gx + 0.04, 0.53, 1.04))
    block(bm, (gx, -0.53, 1.0), (gx + 0.04, 0.53, 1.04))
    block(bm, (gx, -0.53, 0.64), (gx + 0.04, 0.53, 0.68))
    block(bm, (gx + 0.005, -0.025, 0.66), (gx + 0.045, 0.025, 1.02))
    for k in range(6):
        z = 0.71 + k * 0.05
        block(bm, (gx + 0.01, -0.49, z), (gx + 0.035, 0.49, z + 0.022), bevel=0.003)
    block(P["chassis"], (gx - 0.06, -0.45, 0.66), (gx - 0.02, 0.45, 1.0))                         # radiator behind
    # dash with gauges, steering
    block(bm, (SCUTTLE_X - 0.05, -0.78, 0.92), (SCUTTLE_X - 0.03, 0.78, 1.1))
    for k, y in enumerate((DRIVER_Y - 0.12, DRIVER_Y, DRIVER_Y + 0.12)):
        disc(P["lamp"], (SCUTTLE_X - 0.05, y, 1.03), (-1, 0, 0), [(0.0, 0.0), (0.038, 0.0), (0.038, 0.008), (0.0, 0.006)], 16)
    col_a, col_b = Vector((SCUTTLE_X - 0.05, DRIVER_Y, 0.9)), Vector((0.2, DRIVER_Y, 1.12))
    pr.tube(P["chassis"], [col_a, col_b], 0.02, 10)
    ax = (col_b - col_a).normalized()
    u, v, _ = tb._basis(ax)
    pr.tube(P["seat"], [col_b + (u * math.cos(a) + v * math.sin(a)) * 0.19 for a in
                        [2 * math.pi * i / 32 for i in range(33)]], 0.014, 8)
    for a in (math.pi / 2, math.pi * 7 / 6, math.pi * 11 / 6):
        pr.tube(P["chassis"], [col_b, col_b + (u * math.cos(a) + v * math.sin(a)) * 0.18], 0.009, 6)
    block(P["chassis"], (0.2, -0.04, FLOOR_Z + 0.02), (0.3, 0.04, 0.95))                           # gear lever housing
    pr.tube(P["chassis"], [(0.25, 0.0, 0.9), (0.18, 0.02, 1.08)], 0.01, 6)


def seats(P):
    bm = P["seat"]
    for y in (DRIVER_Y, -DRIVER_Y):
        block(P["chassis"], (-0.22, y - 0.2, FLOOR_Z + 0.02), (0.14, y + 0.2, 0.82))
        block(bm, (-0.26, y - 0.24, 0.82), (0.2, y + 0.24, 0.92), bevel=0.03)
        m = Matrix.Translation((-0.29, y, 0.92)) @ Matrix.Rotation(math.radians(-12), 4, "Y") @ Matrix.Translation((0, 0, 0.25))
        pr.box(bm, m, (0.09, 0.46, 0.5), bevel=0.03)
    for s in (-1, 1):                                                                                # inward benches
        block(bm, (XR - 0.44, s * 0.58, 0.93), (XR + 0.44, s * (BODY_Y - 0.03), 1.0), bevel=0.025)


def windscreen(P, fold_deg=0.0):
    """Split screen on hinges at the cowl, raked back 8 deg (``fold_deg`` lays it toward the bonnet)."""
    h0 = Vector((SCUTTLE_X + 0.02, 0.0, 1.13))
    rot = Matrix.Translation(h0) @ Matrix.Rotation(math.radians(8.0 - fold_deg), 4, "Y") @ Matrix.Translation(-h0)
    H, Wd, t = 0.44, 0.8, 0.035
    marks = {k: _mark(P[k]) for k in ("tube", "glass", "chassis")}
    bm = P["tube"]
    block(bm, (h0.x - t / 2, -Wd, h0.z), (h0.x + t / 2, Wd, h0.z + t))
    block(bm, (h0.x - t / 2, -Wd, h0.z + H - t), (h0.x + t / 2, Wd, h0.z + H))
    for y in (-Wd, Wd - t, -t / 2):
        block(bm, (h0.x - t / 2, y, h0.z), (h0.x + t / 2, y + t, h0.z + H))
    for y0, y1 in ((-Wd + t, -t / 2), (t / 2, Wd - t)):
        block(P["glass"], (h0.x - 0.003, y0, h0.z + t), (h0.x + 0.003, y1, h0.z + H - t))
    for y in (DRIVER_Y, -DRIVER_Y + 0.05):
        beam(P["chassis"], (h0.x + 0.03, y, h0.z + 0.05), (h0.x + 0.03, y + 0.06, h0.z + 0.33), 0.012, 0.006, up=(1, 0, 0))
    for k, n0 in marks.items():
        P[k].verts.ensure_lookup_table()
        bmesh.ops.transform(P[k], matrix=rot, verts=list(P[k].verts)[n0:])
    for s in (-1, 1):                                                                                # hinges
        disc(P["tube"], (h0.x, s * 0.6, h0.z + 0.01), (0, 1, 0), [(0.0, -0.04), (0.018, -0.04), (0.018, 0.04), (0.0, 0.04)], 10)
    # driver's mirror on an arm off the screen post
    top = rot @ Vector((h0.x, -Wd, h0.z + H * 0.8))
    arm_end = top + Vector((0.05, -0.2, 0.06))
    pr.tube(P["tube"], [top, arm_end], 0.008, 6)
    disc(P["tube"], arm_end + Vector((0.01, 0, 0)), (1, 0, 0), [(0.0, 0.0), (0.07, 0.0), (0.07, 0.02), (0.0, 0.025)], 16)


def tubes(P):
    bm = P["tube"]
    xb = -0.55
    hoop = [(xb, 0.76, BELT_Z), (xb, 0.76, 1.78), (xb, 0.71, 1.87), (xb, -0.71, 1.87), (xb, -0.76, 1.78), (xb, -0.76, BELT_Z)]
    pr.tube(bm, hoop, 0.03, 12)
    for s in (-1, 1):
        pr.tube(bm, [(xb, s * 0.76, 1.76), (REAR_X + 0.06, s * 0.76, BELT_Z + 0.01)], 0.026, 12, caps=True)
        block(bm, (xb - 0.07, s * 0.76 - 0.05, BELT_Z - 0.005), (xb + 0.07, s * 0.76 + 0.05, BELT_Z + 0.01))
    # bull bar on the front bumper
    block(bm, (1.92, -0.9, 0.5), (2.02, 0.9, 0.64), bevel=0.008)
    bar = [(2.0, -0.42, 0.62), (2.06, -0.42, 0.98), (2.05, -0.36, 1.05), (2.05, 0.36, 1.05), (2.06, 0.42, 0.98),
           (2.0, 0.42, 0.62)]
    pr.tube(bm, bar, 0.025, 12)
    pr.tube(bm, [(2.04, -0.42, 0.84), (2.04, 0.42, 0.84)], 0.02, 10)
    for s in (-1, 1):
        pr.tube(bm, [(2.04, s * 0.42, 0.9), (1.98, s * 0.69, 0.98), (1.96, s * 0.69, 0.78), (2.0, s * 0.6, 0.62)], 0.016, 8)
        pr.tube(bm, [(2.02, s * 0.3, 0.5), (2.07, s * 0.3, 0.46), (2.07, s * 0.3, 0.42), (2.02, s * 0.3, 0.42)], 0.012, 8)
    # rear bumper with a tow pin, the spare on a bracket on the tailgate
    block(bm, (REAR_X - 0.13, -0.84, 0.48), (REAR_X - 0.02, 0.84, 0.6), bevel=0.006)
    pr.tube(bm, [(REAR_X - 0.13, 0.0, 0.54), (REAR_X - 0.2, 0.0, 0.54)], 0.03, 10, caps=True)
    block(bm, (REAR_X - 0.08, -0.1, 0.72), (REAR_X - 0.04, 0.1, 1.08))
    # radio whip on the left rear corner: a spring base, the whip pulled forward and tied to the hoop
    base = Vector((REAR_X + 0.1, 0.74, BELT_Z + 0.02))
    disc(P["chassis"], base, (0, 0, 1), [(0.0, 0.0), (0.035, 0.0), (0.03, 0.06), (0.02, 0.18), (0.0, 0.18)], 10)
    whip = [base + Vector((0, 0, 0.18))]
    for i in range(1, 25):
        t = i / 24
        whip.append(base + Vector((0.9 * t ** 1.6 + 0.4 * t, 0.02 * t, 0.18 + 1.75 * math.sin(t * 1.25) ** 1.0)))
    pr.tube(P["chassis"], whip, lambda t: 0.006 * (1 - 0.6 * t), 6)
    pr.tube(P["chassis"], [whip[-1], (xb, 0.7, 1.86)], 0.002, 4)


def cargo(P, clay=False):
    """The spare, jerrycans in their racks, a rolled tarp, sandbags, an ammo box (boxes in the blockout)."""
    wheel(P, (REAR_X - 0.2, 0.0, 0.92), (-1, 0, 0), tread_seed=0.3)
    for s in (-1, 1):
        y = s * 0.6
        block(P["tube"], (REAR_X - 0.26, y - 0.12, 0.6), (REAR_X - 0.04, y + 0.12, 0.63))           # rack
        block(P["cargo"], (REAR_X - 0.23, y - 0.08, 0.63), (REAR_X - 0.065, y + 0.08, 1.1), bevel=0.01)
        pr.tube(P["tube"], [(REAR_X - 0.25, y - 0.12, 0.98), (REAR_X - 0.25, y + 0.12, 0.98)], 0.008, 6)
    disc(P["canvas"], (-1.25, 0.0, FLOOR_Z + 0.025 + 0.13), (0, 1, 0),
         [(0.0, -0.5), (0.13, -0.5), (0.14, -0.45), (0.14, 0.45), (0.13, 0.5), (0.0, 0.5)], 18)
    for k, (x, y, yaw) in enumerate(((-1.6, -0.35, 10.0), (-1.6, 0.35, -8.0))):
        m = Matrix.Translation((x, y, FLOOR_Z + 0.025 + 0.07)) @ Matrix.Rotation(math.radians(yaw + 90), 4, "Z")
        pr.box(P["canvas"], m, (0.55, 0.3, 0.14), bevel=0.05)
    m = Matrix.Translation((-0.85, -0.3, FLOOR_Z + 0.025 + 0.1)) @ Matrix.Rotation(math.radians(5), 4, "Z")
    pr.box(P["cargo"], m, (0.3, 0.17, 0.2), bevel=0.008)


def build(coll, mat, matrix=Matrix(), name="jeep", clay=False, make=None, decals=None, road_wheels=True):
    """The whole vehicle as one object per material key, placed by ``matrix``; ``make`` and
    ``decals(P)`` are the detailed build's object factory and paintwork. ``road_wheels=False``
    leaves the four road wheels off (the drivable game model has them as models of their own)."""
    P = Parts()
    for xa in (XF, XR):
        for s in (-1, 1):
            if road_wheels:
                wheel(P, (xa, s * YW, Z_AXLE), s, tread_seed=0.17 * (xa + s))
    chassis(P)
    body(P)
    seats(P)
    windscreen(P)
    tubes(P)
    cargo(P, clay)
    if decals:
        decals(P)
    return P.finish(name, coll, mat, matrix, make=make)


# ----------------------------------------------------------------------------------- detailed build
def _smooth(e0, e1, x):
    t = max(0.0, min(1.0, (x - e0) / (e1 - e0)))
    return t * t * (3 - 2 * t)


def materials():
    """Faded olive drab over steel, chipped where boots and hands go, red dust low down."""
    olive = dict(color=(0.058, 0.062, 0.033), rough=0.6, metallic=0.25, chalk=(0.15, 0.14, 0.1), chalk_rough=0.86,
                 patches=0.1, splash=0.9, mottle=0.16, dust=0.6, rust_tint=(0.6, 0.48, 0.4), bare=(0.2, 0.19, 0.18))
    body = pr.paint_material("mo_jeep_paint", **olive)
    return {
        "body": body, "panel": body,
        "rim": pr.paint_material("mo_jeep_rim", color=(0.05, 0.054, 0.03), rough=0.62, metallic=0.25,
                                 chalk=(0.13, 0.12, 0.09), patches=0.2, splash=1.0, dust=0.7, mottle=0.2),
        "chassis": pr.paint_material("mo_jeep_chassis", color=(0.03, 0.029, 0.027), rough=0.66, metallic=0.4,
                                     chalk=(0.1, 0.09, 0.075), patches=0.35, splash=1.0, dust=0.8, mottle=0.2),
        "tube": pr.paint_material("mo_jeep_tube", color=(0.036, 0.036, 0.033), rough=0.55, metallic=0.5,
                                  chalk=(0.11, 0.1, 0.09), patches=0.15, splash=0.8, dust=0.5),
        "tyre": pr.paint_material("mo_jeep_tyre", color=(0.022, 0.021, 0.02), rough=0.9, chalk=(0.05, 0.045, 0.04),
                                  chalk_rough=0.95, splash=0.7, dust=0.35, mottle=0.1),
        "glass": pr.plastic_material("mo_jeep_glass", (0.5, 0.53, 0.5), 0.04, dust=0.8, transmission=0.92),
        "lamp": pr.plastic_material("mo_jeep_lamp", (0.42, 0.42, 0.4), 0.1, dust=0.6, transmission=0.5),
        "tail": pr.plastic_material("mo_jeep_tail", (0.28, 0.02, 0.012), 0.2, dust=0.6, transmission=0.4),
        "seat": pr.cloth_material("mo_jeep_seat", (0.075, 0.068, 0.045), translucent=0.0, fade=0.5),
        "canvas": pr.cloth_material("mo_jeep_canvas", (0.12, 0.11, 0.065), translucent=0.05, fade=0.4),
        "cargo": pr.paint_material("mo_jeep_cans", color=(0.045, 0.05, 0.028), rough=0.5, metallic=0.5,
                                   chalk=(0.1, 0.1, 0.075), patches=0.15, mottle=0.15, dust=0.6),
    }


def weathering(key, inv):
    """Per-vertex paint attributes from the vehicle-frame position: chips at the door cut-outs, step,
    beltline, bonnet latches and bull bar; rust on the sills; sun chalking on what faces up."""
    rot = inv.to_3x3()

    def fn(p, n):
        q, m = inv @ Vector(p), (rot @ Vector(n)).normalized()
        sun = _smooth(0.0, 0.8, 0.75 * m.z + 0.25)
        wear = 0.0
        if key in ("body", "panel", "tube"):
            if -0.5 < q.x < 0.46 and abs(q.y) > BODY_Y - 0.05 and q.z > 0.84:
                wear = 0.85                                          # door cut-outs, climbed over
            elif abs(q.y) > BODY_Y - 0.03 and abs(q.z - BELT_Z) < 0.03:
                wear = 0.6                                           # beltline lip
            elif q.z < 0.53 and -0.32 < q.x < 0.22:
                wear = 0.95                                          # steps
            elif q.x > 1.9:
                wear = 0.55                                          # bull bar and bumper
            elif 1.44 < q.x < 1.52 and q.z > 0.98:
                wear = 0.7
        rust = 0.45 * _smooth(0.78, 0.63, q.z) if key in ("body", "panel", "chassis") else 0.0
        return {"sun": sun, "rust": rust, "wear": wear, "streak": 0.0,
                "dustin": 0.8 if (key == "body" and q.z < FLOOR_Z + 0.05 and abs(q.y) < BODY_Y - 0.05) else 0.0}
    return fn


def paintwork(B, matrix):
    """The emblem on the bonnet and RV-7 / 12 stencilled on both sides of the tub (invented marks)."""
    import paint
    out = []
    side = paint.stencil_image("jeep_side", [("RV-7", 40, 40, 260), ("12", 960, 40, 260)], 1400, 360)
    zb = lambda x: 1.1 - 0.06 * (x - SCUTTLE_X) / (1.72 - SCUTTLE_X) + 0.0025  # noqa: E731
    for name, img, fn in (
            ("emblem", paint.emblem_image(),
             lambda u, v: Vector((1.0 + 0.34 * v, 0.27 - 0.34 * (u - 0.5) - 0.0, zb(1.0 + 0.34 * v)))),
            ("side_l", side, lambda u, v: Vector((-0.6 - 1.05 * u, BODY_Y + 0.0025, 1.005 + 0.135 * v))),
            ("side_r", side, lambda u, v: Vector((-1.65 + 1.05 * u, -BODY_Y - 0.0025, 1.005 + 0.135 * v)))):
        bm = bmesh.new()
        uv = bm.loops.layers.uv.new("UVMap")
        pr.grid_sheet(bm, 12, 6, fn, uv)
        bmesh.ops.transform(bm, matrix=matrix, verts=bm.verts)
        o = hs.object_from_bmesh("mo_jeep_" + name, bm, B.coll, smooth_angle_deg=30)
        o.data.materials.append(paint.decal_material("mo_jeep_%s_paint" % name.split("_")[0], img))
        out.append(o)
    return out


def place(x, y, yaw_deg, ground):
    """The vehicle's matrix standing at plan (x, y): settled on ``ground(x, y)`` under its four wheels,
    pitched and rolled to them, 8 mm sunk into the dirt."""
    yaw = math.radians(yaw_deg)
    f, l = Vector((math.cos(yaw), math.sin(yaw), 0)), Vector((-math.sin(yaw), math.cos(yaw), 0))
    c = Vector((x, y, 0))
    h = {(a, s): ground(*(c + f * xa + l * s * YW).xy) for a, xa in (("f", XF), ("r", XR)) for s in (-1, 1)}
    z = sum(h.values()) / 4 - 0.008
    pitch = math.atan2((h["f", -1] + h["f", 1]) - (h["r", -1] + h["r", 1]), 2 * WB)
    roll = math.atan2((h["f", 1] + h["r", 1]) - (h["f", -1] + h["r", -1]), 4 * YW)
    return (Matrix.Translation((x, y, z)) @ Matrix.Rotation(yaw, 4, "Z") @ Matrix.Rotation(-pitch, 4, "Y")
            @ Matrix.Rotation(roll, 4, "X"))


def build_detailed(B, x, y, yaw_deg, ground):
    """The textured vehicle into the outpost's builder ``B`` (objects named ``mo_jeep_*``)."""
    mats = materials()
    m = place(x, y, yaw_deg, ground)
    inv = m.inverted()

    def make(name, bm, key):
        o = B.obj(name, bm, mats[key], smooth=35, attrs=weathering(key, inv))
        o.name = "mo_" + name
        if key == "body":
            mod = o.modifiers.new("bevel", "BEVEL")
            mod.width, mod.segments, mod.limit_method, mod.angle_limit = 0.007, 2, "ANGLE", math.radians(40)
        return o
    objs = build(B.coll, lambda k: mats[k], m, make=make)
    return objs + paintwork(B, m)


# Blender's frame of the drivable game model: the vehicle turned so its front faces +y, which the
# glTF's axes make the engine's forward (-z); its right (-y here) faces +x, the engine's right.
VEHICLE_FRAME = Matrix.Rotation(math.pi / 2, 4, "Z")
WHEEL_AT = (XF, -YW, Z_AXLE)   # the wheel built for the wheel model: front right, then moved to the origin


def build_vehicle(B):
    """The drivable game model's pieces at the origin in ``VEHICLE_FRAME`` (the ground under the tyres
    at z 0, midway between the axles): (body objects, wheel objects, wheel centre). The body has no
    road wheels; the wheel is the front right one, weathered where it stands, its outer face towards
    the engine's +x; ``bake_model`` moves it back to the origin by the centre it returns."""
    mats = materials()
    m = VEHICLE_FRAME
    inv = m.inverted()

    def make(name, bm, key):
        o = B.obj(name, bm, mats[key], smooth=35, attrs=weathering(key, inv))
        o.name = "mo_" + name
        if key == "body":
            mod = o.modifiers.new("bevel", "BEVEL")
            mod.width, mod.segments, mod.limit_method, mod.angle_limit = 0.007, 2, "ANGLE", math.radians(40)
        return o
    body = build(B.coll, lambda k: mats[k], m, make=make, road_wheels=False) + paintwork(B, m)
    P = Parts()
    wheel(P, WHEEL_AT, -1, tread_seed=0.17 * (XF - 1))
    wheels = P.finish("jeep_wheel", B.coll, lambda k: mats[k], m, make=make)
    return body, wheels, tuple(m @ Vector(WHEEL_AT))


# --------------------------------------------------------------------------------------- turnaround
TURN = (("front", (5.2, -3.9, 1.55), (0.15, 0.0, 0.85), 40.0),
        ("rear", (-5.0, 3.6, 2.1), (-0.2, 0.0, 0.9), 40.0),
        ("side", (0.0, -8.5, 1.05), (0.0, 0.0, 0.95), 50.0),
        ("above", (3.2, 2.6, 3.9), (-0.3, 0.0, 0.9), 35.0))
if os.environ.get("JEEP_VIEWS"):
    TURN = tuple(t for t in TURN if t[0] in os.environ["JEEP_VIEWS"].split(","))


def _camera(scene, name, loc, tgt, lens):
    cam = bpy.data.objects.new("cam_" + name, bpy.data.cameras.new("cam_" + name))
    scene.collection.objects.link(cam)
    cam.location = loc
    cam.rotation_euler = (Vector(tgt) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
    cam.data.lens = lens
    return cam


def blockout(argv):
    import blockout as hb
    ap = argparse.ArgumentParser()
    ap.add_argument("--draft", action="store_true")
    ap.add_argument("--samples", type=int, default=96)
    args = ap.parse_args(argv)
    out = os.path.join(os.environ.get("MILITIA_OUT", os.path.join(HERE, "out")), "renders")
    os.makedirs(out, exist_ok=True)
    t0 = time.time()
    scene = hs.reset_scene()
    coll = hb.part_collection("jeep", scene)
    clay = hb.clay_material()
    objs = build(coll, lambda key: clay, Matrix.Rotation(math.radians(0.0), 4, "Z"), clay=True)
    bm = bmesh.new()
    block(bm, (-30, -30, -0.05), (30, 30, 0.0))
    g = hs.object_from_bmesh("jeep_ground", bm, coll)
    g.data.materials.append(hb.ground_material())
    print("built %d faces in %.1f s" % (sum(len(o.data.polygons) for o in objs), time.time() - t0))
    res = (640, 400) if args.draft else (1200, 750)
    hs.setup_cycles(scene, "preview", samples=32 if args.draft else args.samples, resolution=res)
    hs.clear_post(scene)
    hb.setup_lighting(scene)
    paths = []
    for name, loc, tgt, lens in TURN:
        cam = _camera(scene, name, loc, tgt, lens)
        path = os.path.join(out, "jeep_blockout_%s.png" % name)
        st = hs.render(scene, path, camera=cam)
        print("  %s %.1f s -> %s" % (name, st["seconds"], path))
        paths.append(path)
    print("sheet", hs.contact_sheet(paths, os.path.join(out, "jeep_blockout_sheet.jpg"), columns=2))
    return 0


if __name__ == "__main__":
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    if "--blockout" in argv:
        argv.remove("--blockout")
        sys.exit(blockout(argv))
