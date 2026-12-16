"""The compound's barbed-wire perimeter (blueprint ``FENCE``): gum posts, strainers with stays at the
corners and gate, five sagging barbed strands stapled to the posts, a pole-and-wire field gate
swung open over the garage track, and concertina razor wire along the road verge.

The fence is put up by hand and kept up badly: posts lean and wander off the line, one top strand
has snapped and curled into the grass, one span has gone slack, and the razor coils are pegged with
bent steel rods.
"""
from __future__ import annotations

import math
import random

import bpy
import bmesh  # noqa: F401  (after bpy)
from mathutils import Matrix, Vector, noise

import common as hs
import props as pr
import timber as tb
import blueprint as M
import paint
import outpost as op

Z = Vector((0.0, 0.0, 1.0))


def _gz(x, y):
    return op.base_ground(x, y)


def _wire_mats():
    return {"barbed": tb.metal_material("mo_barbed_wire", (0.27, 0.25, 0.23), 0.6, rust=0.7),
            "plain": tb.metal_material("mo_plain_wire", (0.36, 0.35, 0.33), 0.5, rust=0.45),
            "razor": tb.metal_material("mo_razor_wire", (0.55, 0.55, 0.53), 0.3, rust=0.25)}


class Post:
    """A fence post: its foot (below ground) and top; ``at(h)`` is its axis ``h`` m above the ground."""

    def __init__(self, x, y, dia, lean, r):
        self.dia = dia
        g = _gz(x, y)
        self.ground = g
        f = M.FENCE
        h = f.post_h + r.uniform(-0.06, 0.05)
        self.foot = Vector((x, y, g - f.post_bury))
        self.top = Vector((x + lean[0] * (h + f.post_bury), y + lean[1] * (h + f.post_bury), g + h))

    def at(self, h):
        t = (h + M.FENCE.post_bury) / (self.top.z - self.foot.z)
        return self.foot.lerp(self.top, t)


def _layout(line, r):
    """Posts along a polyline: strainers at its vertices, line posts between at about the spacing."""
    f = M.FENCE
    posts, strain, outward = [], [], []
    for i in range(len(line) - 1):
        a, b = Vector(line[i]), Vector(line[i + 1])
        d = b - a
        n = max(1, round(d.length / f.post_spacing))
        out = Vector((-d.y, d.x)).normalized()
        for k in range(n + (1 if i == len(line) - 2 else 0)):
            p = a.lerp(b, k / n)
            end = k == 0 or k == n
            if not end:
                p += d.normalized() * r.uniform(-0.2, 0.2) + out * r.uniform(-0.05, 0.05)
            lean = (0.0, 0.0) if end else (r.gauss(0, 0.025), r.gauss(0, 0.025))
            posts.append(Post(p.x, p.y, f.strainer_dia if end else f.post_dia * r.uniform(0.85, 1.2), lean, r))
            strain.append(end)
            outward.append(out)
    return posts, strain, outward


def _strainer_stays(B, posts, strain, key):
    """A diagonal stay from each strainer, 1.0 m up, to the ground 1.5 m into its span(s)."""
    for i, (p, s) in enumerate(zip(posts, strain)):
        if not s:
            continue
        for j in (i - 1, i + 1):
            if 0 <= j < len(posts):
                d = (posts[j].foot - p.foot)
                d.z = 0.0
                d.normalize()
                g = p.foot + d * 1.5
                foot = Vector((g.x, g.y, _gz(g.x, g.y) - 0.15))
                top = p.at(1.0) + d * p.dia * 0.45
                B.pole("%s_stay_%02d_%d" % (key, i, j > i), foot, top, 0.085, taper=0.15, segs=9, lump=0.04)
                op.lashing(B, top - d * 0.02, Vector((0, 0, 1)), p.dia / 2, turns=4)


def _barb(bm, p, t, r, size=0.022):
    """A four-point barb: two short twisted wires crossing the strand at ``p``."""
    u, v, _ = tb._basis(t)
    a = r.uniform(0, math.pi)
    for k in range(2):
        s = (u * math.cos(a + k * math.pi / 2) + v * math.sin(a + k * math.pi / 2)) * size / 2
        pr.tube(bm, [p - s + t * 0.002, p + s - t * 0.002], 0.0011, 4)


def _strand(bm, pts, r, barbs=True):
    """Tube through a polyline with barbs every ``barb_step`` metres of its length."""
    pr.tube(bm, pts, 0.0014, 5)
    if not barbs:
        return
    step = M.FENCE.barb_step
    acc = step * r.random()
    for a, b in zip(pts[:-1], pts[1:]):
        seg = (b - a).length
        if seg < 1e-6:
            continue
        t = (b - a) / seg
        while acc < seg:
            _barb(bm, a + t * acc, t, r)
            acc += step
        acc -= seg


def _span(pa, pb, sag, n=12):
    return pr.sag_path(pa, pb, sag, n)


def _staple(bm, c, out, along):
    """A U-staple over a strand where it crosses a post's face."""
    pr.tube(bm, [c - along * 0.009 - out * 0.008, c - along * 0.009 + out * 0.003, c + Z * 0.004 + out * 0.004,
                 c + along * 0.009 + out * 0.003, c + along * 0.009 - out * 0.008], 0.0012, 4)


def _broken_end(p, d, length, r):
    """A snapped strand's end: it springs back and curls down into the grass from ``p`` along ``d``."""
    pts, q, dz = [], Vector(p), 0.0
    for i in range(14):
        pts.append(q.copy())
        dz -= 0.022 + 0.004 * i
        q += d * length / 14 + Z * dz * 0.5 + Vector((r.gauss(0, 0.01), r.gauss(0, 0.01), 0))
        g = _gz(q.x, q.y) + 0.03
        if q.z < g:
            q.z = g
    return pts


def build_line(B, line, key, bm_barbed, bm_fix, r, broken=None, slack=None):
    """Posts, stays and strands of one polyline; ``broken``/``slack`` = (span index, strand index)."""
    f = M.FENCE
    posts, strain, outward = _layout(line, r)
    for i, p in enumerate(posts):
        B.pole("%s_post_%02d" % (key, i), p.foot, p.top, p.dia, taper=0.1 if strain[i] else 0.14,
               segs=12 if strain[i] else 9, lump=0.05, crook=0.015)
    _strainer_stays(B, posts, strain, key)
    for si, h in enumerate(f.strands):
        pts = []
        for i, p in enumerate(posts):
            out = Vector((outward[i].x, outward[i].y, 0.0))
            c = p.at(h + r.uniform(-0.02, 0.02)) + out * (p.dia / 2 + 0.002)
            along = Vector((-out.y, out.x, 0.0))
            _staple(bm_fix, c, out, along)
            pts.append(c)
        path = []
        for i in range(len(pts) - 1):
            sag = 0.012 + 0.012 * (pts[i + 1] - pts[i]).length / f.post_spacing * r.random()
            if slack and (i, si) == slack:
                sag = 0.24
            if broken and (i, si) == broken:
                _strand(bm_barbed, path + [pts[i]], r)
                d = (pts[i + 1] - pts[i]).normalized()
                _strand(bm_barbed, _broken_end(pts[i], d, 1.1, r), r)
                _strand(bm_barbed, _broken_end(pts[i + 1], -d, 0.8, r), r)
                path = []
                continue
            seg = _span(pts[i], pts[i + 1], sag)
            path += seg if not path else seg[1:]
        if path:
            _strand(bm_barbed, path, r)
    return posts


def build_gate(B, bm_plain, bm_barbed, r):
    """The vehicle gate: a pole frame with a brace and wire, hung on the east gate strainer, open."""
    f = M.FENCE
    hx, hy = f.gate_hinge
    a = math.radians(180.0 - f.gate_open_deg)
    u = Vector((math.cos(a), math.sin(a), 0.0))          # closed it points west (-x); open it swings north
    hinge = Vector((hx, hy, 0.0)) + u * (f.strainer_dia / 2 + 0.05)
    w = f.gate_width - f.strainer_dia / 2 - 0.12
    g0 = _gz(hinge.x, hinge.y)

    def at(s, h):
        p = hinge + u * s
        return Vector((p.x, p.y, g0 + h))

    z0, z1 = 0.14, 1.32
    B.pole("gate_stile_hinge", at(0, z0 - 0.04), at(0, z1 + 0.06), 0.085, taper=0.08, segs=10)
    B.pole("gate_stile_latch", at(w, z0 - 0.08), at(w, z1 + 0.02), 0.075, taper=0.08, segs=10)
    B.pole("gate_rail_top", at(-0.03, z1 - 0.02), at(w + 0.04, z1 - 0.06), 0.07, taper=0.1, segs=10)
    B.pole("gate_rail_bottom", at(-0.03, z0 + 0.06), at(w + 0.04, z0 + 0.02), 0.07, taper=0.1, segs=10)
    B.pole("gate_brace", at(0.05, z0 + 0.08), at(w - 0.05, z1 - 0.1), 0.06, taper=0.1, segs=8)
    for h in (0.42, 0.7, 0.98):
        pr.tube(bm_plain, pr.sag_path(at(0.04, h), at(w - 0.04, h - 0.04), 0.03, 10), 0.0015, 5)
    _strand(bm_barbed, pr.sag_path(at(0.0, z1 + 0.04), at(w, z1), 0.02, 12), r)
    post = Vector((hx, hy, 0.0))
    for h in (z0 + 0.15, z1 - 0.12):
        c = post + Z * (_gz(hx, hy) + h)
        op.lashing(B, c, Z, f.strainer_dia / 2 + 0.002, turns=3)
        mid = c + u * (f.strainer_dia / 2 + 0.05)
        B.wires.append(pr.ring_wire(mid, Z, 0.05, 10))
    latch = at(w, z1 - 0.25)
    chain = [latch + Vector((0, 0, -0.012 * k)) + u * 0.01 * math.sin(k) for k in range(30)]
    pr.tube(bm_plain, chain, 0.004, 5)
    return at(w, 0.0)


def build_coil(bm, bm_blades, a0, a1, r, key):
    """A run of concertina razor wire: an irregular helix resting on the verge, blades every 4 cm."""
    f = M.FENCE
    a0, a1 = Vector((a0[0], a0[1], 0)), Vector((a1[0], a1[1], 0))
    axis = (a1 - a0)
    length = axis.length
    axis.normalize()
    side = Vector((-axis.y, axis.x, 0.0))
    pts = []
    s, th = 0.0, r.uniform(0, 2 * math.pi)
    seed = r.uniform(0, 100)
    while s < length:
        nz = noise.noise(Vector((s / 1.3, seed, 0.0)))
        rad = f.coil_radius * (0.93 + 0.08 * nz + 0.03 * math.sin(th * 0.5 + seed))
        c = a0 + axis * s
        g = _gz(c.x, c.y)
        p = c + side * math.cos(th) * rad + Z * (g + rad * 0.95 + math.sin(th) * rad)
        p.z = max(p.z, _gz(p.x, p.y) + 0.012)
        pts.append(p)
        th += 2 * math.pi / 22
        s += f.coil_pitch * (1.0 + 0.5 * nz) / 22
    pr.tube(bm, pts, 0.0013, 4)
    acc = 0.0
    for p, q in zip(pts[:-1], pts[1:]):
        seg = (q - p).length
        t = (q - p) / seg
        while acc < seg:
            c = p + t * acc
            ax = a0 + axis * (c - a0).dot(axis)
            rad = (c - ax - Z * (c.z - ax.z - f.coil_radius * 0.95))
            rad = rad.normalized() if rad.length > 1e-6 else Z
            b = t.cross(rad).normalized()
            vs = [bm_blades.verts.new(c - t * 0.013), bm_blades.verts.new(c + b * 0.0065 - t * 0.003),
                  bm_blades.verts.new(c + t * 0.013), bm_blades.verts.new(c - b * 0.0065 - t * 0.003)]
            bm_blades.faces.new(vs)
            acc += 0.04
        acc -= seg
    for k in range(int(length / 3.0)):
        c = a0 + axis * (1.4 + 3.0 * k + r.uniform(-0.3, 0.3))
        g = _gz(c.x, c.y)
        foot = c + side * r.uniform(-0.15, 0.15) + Z * (g - 0.3)
        top = foot + Z * 1.0 + side * r.uniform(-0.06, 0.06) + axis * r.uniform(-0.08, 0.08)
        op.pipe(B_HOLDER[0], "%s_picket_%02d" % (key, k), foot, top, 0.014, B_HOLDER[0].mat("galv_dark"))


B_HOLDER = [None]


def build_plate(B, post, out):
    """A tin plate wired to the fence by the gate, its warning stencilled by hand (invented text)."""
    img = paint.stencil_image("fence_plate", [("RV-7", 40, 30, 170), ("KEEP OUT", 40, 250, 105)], 700, 420)
    c = post.at(1.0) + Vector((out.x, out.y, 0)) * (post.dia / 2 + 0.025)
    along = Vector((-out.y, out.x, 0)).normalized()
    nrm = Vector((out.x, out.y, 0)).normalized()
    w, h = 0.46, 0.28
    bm = bmesh.new()
    pr.box(bm, _plate_matrix(c, along, nrm), (w, 0.003, h), bevel=0.001)
    B.obj("fence_plate", bm, [B.mat("drum_red")], smooth=30, attrs=lambda p, n: op._paint_attrs(p, n, wear=0.4))
    bm = bmesh.new()
    uv = bm.loops.layers.uv.new("UVMap")
    pr.grid_sheet(bm, 8, 6, lambda s, t: c + nrm * 0.0025 + along * (s - 0.5) * w * 0.94 + Z * (0.5 - t) * h * 0.92, uv)
    o = hs.object_from_bmesh(op.PREFIX + "fence_plate_paint", bm, B.coll, smooth_angle_deg=30)
    o.data.materials.append(paint.decal_material("mo_plate_paint", img))
    for s in (-0.42, 0.42):
        B.wires.append(pr.ring_wire(c + along * s * w + Z * h * 0.38, along, 0.012, 8))


def _plate_matrix(c, along, nrm):
    m = Matrix.Identity(4)
    m.col[0][:3] = along
    m.col[1][:3] = nrm
    m.col[2][:3] = along.cross(nrm)
    m.col[3][:3] = c
    return m


def build(B):
    """The whole fence into the outpost's collection."""
    B_HOLDER[0] = B
    f = M.FENCE
    r = random.Random(77)
    mats = _wire_mats()
    bm_barbed, bm_fix, bm_plain, bm_razor, bm_blades = (bmesh.new() for _ in range(5))
    main = build_line(B, f.line, "fence", bm_barbed, bm_fix, r, broken=(16, 4), slack=(4, 1))
    stub = build_line(B, f.stub, "fence_stub", bm_barbed, bm_fix, r)
    build_gate(B, bm_plain, bm_barbed, r)
    for k, (a0, a1) in enumerate(f.coils):
        build_coil(bm_razor, bm_blades, a0, a1, r, "razor_%d" % k)
    build_plate(B, stub[0], Vector((0, -1, 0)))
    for name, bm, mat in (("fence_barbed", bm_barbed, mats["barbed"]), ("fence_staples", bm_fix, mats["plain"]),
                          ("fence_gate_wire", bm_plain, mats["plain"]), ("fence_razor", bm_razor, mats["razor"]),
                          ("fence_razor_blades", bm_blades, mats["razor"])):
        o = hs.object_from_bmesh(op.PREFIX + name, bm, B.coll, smooth_angle_deg=80)
        o.data.materials.append(mat)
    return main
