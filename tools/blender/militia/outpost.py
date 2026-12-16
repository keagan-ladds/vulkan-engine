#!/usr/bin/env python3
"""Militia outpost look-dev: the guard post, watchtower, boom gate and chicane built in detail.

Every dimension comes from blueprint.py; the art direction is ART_DIRECTION.md (an addendum to
the homestead's). The homestead's builders do the heavy lifting:

    timber.Builder   gum poles, sawn beams, deck boards, nails, bolts, wire (its weathering told
                     where this outpost's roofs are by :func:`exposure`)
    roof             corrugated sheets on any plane: the two roofs and the tower's cladding (vertical
                     planes), with their laps, dents, curls, nails and rust runs
    props            drums, paint / cloth / galvanised materials, imported Poly Haven models
    environment      the dry grass, pebbles and stones scattered on the ground
    bags             the sandbags of sandbags.py's plans as geometry
    compound         the store, utility room and garage behind the checkpoint (compound.py)
    fence            the barbed-wire perimeter, its vehicle gate and the razor wire (fence.py)
    jeep             the patrol vehicle, an original open-top 4x4 (jeep.py)

For the game: game_models.py bakes the parts into models (with the homestead's baker) and
game_outpost.py writes the sandbox scene (docs/17-militia-outpost.md).

Run it (headless, Cycles CPU)::

    HOMESTEAD_THREADS=4 python3 outpost.py                    # four views + contact sheet + .blend
    HOMESTEAD_THREADS=4 python3 outpost.py --draft            # half size, 32 samples
    HOMESTEAD_THREADS=4 python3 outpost.py --views hero
    HOMESTEAD_THREADS=4 python3 outpost.py --views compound,garage,store,utility    # the compound
    HOMESTEAD_THREADS=4 python3 outpost.py --views fence,jeep,jeep_rear              # perimeter, vehicle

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

import bpy  # noqa: E402
import bmesh  # noqa: E402  (after bpy)
import numpy as np  # noqa: E402
from mathutils import Matrix, Vector, noise  # noqa: E402

import common as hs  # noqa: E402
import layout as L  # noqa: E402
import timber as tb  # noqa: E402
import roof as rf  # noqa: E402
import props as pr  # noqa: E402
import blockout as hb  # noqa: E402
import environment as env  # noqa: E402
import blueprint as M  # noqa: E402
import sandbags as sb  # noqa: E402
import bags  # noqa: E402
import outpost_blockout as ob  # noqa: E402
import paint  # noqa: E402

PREFIX = "mo_"
COLLECTION = "mo_outpost"
SAMPLES = 128
RESOLUTION = (1280, 720)
Z = Vector((0.0, 0.0, 1.0))
SHEET_TOP = rf.D + rf.T            # crest height of a sheet above its sheet plane


def _smooth(e0, e1, x):
    t = min(1.0, max(0.0, (x - e0) / (e1 - e0)))
    return t * t * (3.0 - 2.0 * t)


# ------------------------------------------------------------------------------------- weathering
def exposure(p) -> float:
    """0 deep under cover .. 1 in sun and rain, from the two roofs of the blueprint."""
    x, y, z = p
    g = M.GP
    if abs(x) < g.roof_half_x and g.roof_front_y < y < g.roof_back_y and z < g.roof_z(y) - 0.03:
        inner = abs(x) < g.out_x - g.wall_t and abs(y) < g.out_y - g.wall_t
        return 0.12 if inner else 0.55
    w = M.WT
    cx, cy = w.centre
    dx, dy = abs(x - cx), abs(y - cy)
    if dx < w.roof_half_x and dy < w.roof_half_y and w.deck_z - 0.3 < z < w.roof_z(y) - 0.03:
        return 0.3 if (dx < w.parapet_half and dy < w.parapet_half) else 0.6
    if dx < w.deck_half and dy < w.deck_half and z < w.deck_z - 0.3:
        return 0.75
    import compound
    return compound.exposure(p)


def _timber_attrs(p, n):
    return tb.timber_attrs(p, n, exposure_fn=exposure, soot_fn=lambda q: 0.0, grime_fn=lambda q, m: 0.0)


def _paint_attrs(p, n, wear=0.0):
    """Attributes of props.paint_material on a painted outdoor part: chalking where the sun reaches."""
    sun = max(0.0, 0.6 * n.z - 0.45 * n.y + 0.3 * n.x) * exposure(p)
    return {"sun": _smooth(0.05, 0.7, sun), "wear": wear, "rust": 0.0}


MILITIA_MATS = {
    "drum_olive": lambda: pr.paint_material("mo_drum_olive", color=(0.05, 0.058, 0.03), rough=0.62, metallic=0.4,
                                            chalk=(0.11, 0.11, 0.08), chalk_rough=0.8, patches=0.3, splash=0.6,
                                            mottle=0.2, rust_tint=(0.55, 0.45, 0.4)),
    "drum_white": lambda: pr.paint_material("mo_drum_white", color=(0.46, 0.44, 0.37), rough=0.6, metallic=0.3,
                                            chalk=(0.55, 0.53, 0.47), chalk_rough=0.85, patches=0.25, splash=0.7,
                                            mottle=0.12),
    "drum_red": lambda: pr.paint_material("mo_drum_red", color=(0.2, 0.035, 0.022), rough=0.6, metallic=0.3,
                                          chalk=(0.28, 0.11, 0.08), chalk_rough=0.85, patches=0.25, splash=0.7,
                                          mottle=0.15),
    # the boom: paint on a gum pole, worn to grey wood (``bare``) where hands and the rest post rub
    "boom_white": lambda: pr.paint_material("mo_boom_white", color=(0.44, 0.42, 0.355), rough=0.72,
                                            chalk=(0.52, 0.5, 0.44), chalk_rough=0.9, bare=(0.15, 0.13, 0.1),
                                            dust=0.5, mottle=0.1, splash=0.3),
    "boom_red": lambda: pr.paint_material("mo_boom_red", color=(0.2, 0.036, 0.024), rough=0.68,
                                          chalk=(0.27, 0.1, 0.075), chalk_rough=0.9, bare=(0.15, 0.13, 0.1),
                                          dust=0.5, mottle=0.14, splash=0.3),
    "ammo": lambda: pr.paint_material("mo_ammo_box", color=(0.045, 0.05, 0.028), rough=0.5, metallic=0.5,
                                      chalk=(0.09, 0.09, 0.07), chalk_rough=0.75, patches=0.12, mottle=0.15),
    "tarp_olive": lambda: pr.cloth_material("mo_tarp_olive", (0.12, 0.115, 0.065), translucent=0.08, fade=0.4),
    "concrete": lambda: hs.pbr_material("mo_concrete", "misc.concrete_worn", projection="box", space="object",
                                        tint=(0.72, 0.66, 0.6)),
}


class MB(pr.PB):
    """props.PB writing into ``mo_outpost`` with the ``mo_`` prefix, weathered by :func:`exposure`."""

    def __init__(self, scene=None):
        tb.Builder.__init__(self, scene, collection_name=COLLECTION, prefix=PREFIX, attrs_fn=_timber_attrs)
        self.m = {}

    def mat(self, key):
        if key not in self.m and key in MILITIA_MATS:
            self.m[key] = MILITIA_MATS[key]()
        return self.m[key] if key in self.m else pr.PB.mat(self, key)

    def obj(self, name, bm, mats, smooth=40.0, attrs=None, solidify=0.0):
        o = pr.PB.obj(self, name, bm, mats, smooth, attrs, solidify)
        o.name = self.prefix + name
        return o

    def imp(self, role, name, matrix, mult=None, rough_add=0.0, dust=0.0, variant=None):
        objs = pr.PB.imp(self, role, name, matrix, mult, rough_add, dust, variant)
        for o in objs:
            o.name = o.name.replace(pr.PREFIX, self.prefix, 1)
        return objs


def roof_builder(scene):
    """A roof._Roof collecting sheets and roofing nails into the outpost's collection."""
    R = rf._Roof(scene, COLLECTION)
    R.prefix = PREFIX + "rf_"
    return R


# ----------------------------------------------------------------------------------- shared parts
def drum_at(B, name, x, y, material, upright=True, yaw_deg=0.0, z=0.0, top="closed", bands=None):
    """A 200 l drum standing at (x, y) or lying along ``yaw_deg``; ``bands`` = (material, [(z0, z1)])
    repaints the faces between those heights (drum frame, metres up from its foot)."""
    o, _pos, R, H = pr.drum(B, name, (x, y, z), material, top=top)
    if bands:
        bmat, ranges = bands
        o.data.materials.append(bmat)
        idx = len(o.data.materials) - 1
        for poly in o.data.polygons:
            c = poly.center
            r = math.hypot(c.x - x, c.y - y)
            if r > R - 0.004 and any(z0 < c.z - z < z1 for z0, z1 in ranges):
                poly.material_index = idx
    if not upright:
        yaw = math.radians(yaw_deg)
        o.matrix_world = (Matrix.Translation((x, y, z + R - 0.008)) @ Matrix.Rotation(yaw, 4, "Z")
                          @ Matrix.Rotation(math.radians(90.0), 4, "Y") @ Matrix.Translation((-x, -y, -z - H / 2)))
    return o


def pipe(B, name, a, b, dia, material):
    """A straight steel pipe (a pole with no taper, lumps or crook, its caps the same steel)."""
    o = B.pole(name, a, b, dia, taper=0.0, lump=0.0, crook=0.0, segs=16, material=material,
               attrs=lambda p, n: _paint_attrs(p, n))
    o.data.materials[1] = material
    return o


def lashing(B, centre, axis, radius, turns=3, pitch=0.008):
    """Fencing wire wound ``turns`` times round a pole at ``centre``."""
    for k in range(turns):
        c = Vector(centre) + Vector(axis).normalized() * (k - (turns - 1) / 2) * pitch
        B.wires.append(pr.ring_wire(c, axis, radius + 0.0015, 12))


def roof_structure(B, key, posts, post_foot_z, post_dia, beam_xs, beam_y, roof_z, purlin_y, half_x, centre_x=0.0,
                   beam=(0.10, 0.20), purlin_dia=0.09):
    """Gum posts, a sawn beam along Y on each line of posts, gum purlins along X on the beams; the
    purlins' tops are the sheet plane ``roof_z(y)``. Bolted and wired."""
    bw, bd = beam
    under = lambda y: roof_z(y) - purlin_dia - 0.006            # noqa: E731  (beam top)
    for i, (px, py) in enumerate(posts):
        top = under(py) - bd
        B.pole("%s_post_%d" % (key, i), (px, py, post_foot_z), (px, py, top + 0.01), post_dia, taper=0.14, crook=0.012)
        side = 1.0 if px > centre_x else -1.0
        B.bolts.append((Vector((px + side * (post_dia / 2 + 0.002), py, top - 0.12)), Vector((side, 0, 0)), 0.05))
    for x in beam_xs:
        y0, y1 = beam_y
        a = Vector((x, y0, under(y0) - bd / 2))
        b = Vector((x, y1, under(y1) - bd / 2))
        B.member("%s_beam_%+.2f" % (key, x), a, b, bw, bd, style="sawn")
    for k, y in enumerate(purlin_y):
        zc = roof_z(y) - purlin_dia / 2 - 0.008
        B.pole("%s_purlin_%d" % (key, k), (centre_x - half_x + 0.04, y, zc), (centre_x + half_x - 0.06, y, zc),
               purlin_dia, taper=0.1, crook=0.006, lump=0.03, seg_len=0.2)
        for x in beam_xs:
            lashing(B, (x, y, zc - 0.01), (1.0, 0.0, 0.0), purlin_dia / 2 + 0.01, turns=2)


def sheet_plane(name, top_a, top_b, fall, pitch_deg, slope_length, rows, laps, laid_from):
    """A layout.RoofPlane for any corrugated surface: a roof (pitch ~5) or cladding (pitch 90).
    ``top_a``/``top_b`` are the ends of its top edge (world); ``fall`` the plan direction down it."""
    c, s = math.cos(math.radians(pitch_deg)), math.sin(math.radians(pitch_deg))
    run = slope_length * c
    drop = slope_length * s
    fa = (fall[0] * run, fall[1] * run, -drop)
    a, b = Vector(top_a), Vector(top_b)
    corners = (tuple(a), tuple(b), tuple(b + Vector(fa)), tuple(a + Vector(fa)))
    axis = "x" if abs(b.x - a.x) > abs(b.y - a.y) else "y"
    normal = (fall[0] * s, fall[1] * s, c)
    return L.RoofPlane(name, corners, pitch_deg, fall, normal, slope_length, axis, rows, laps, laid_from, False,
                       "top", ())


def lay_sheets(R, plane, states, purlins, deform=None):
    """Plan and build every sheet of ``plane``; returns (frame, sheets)."""
    cols = L.columns_for(plane, states, {})
    _p, sheets = rf.plan_sheets(plane.name, plane=plane, cols=cols, purlins=purlins, special={})
    frame = rf.PlaneFrame(plane)
    for sh in sheets:
        rf.build_sheet(R, plane, frame, sh, sheets, purlins=purlins, deform=deform)
    return frame, sheets


def decal_on_sheets(B, name, frame, sheets, u_range, s_range, image, material_name, res=(48, 24)):
    """A painted decal following the corrugations of the top sheet under each point."""
    u0, u1 = u_range
    s0, s1 = s_range

    def fn(u, v):
        uu, ss = u0 + (u1 - u0) * u, s1 - (s1 - s0) * v
        top = [sh for sh in sheets if sh.lo <= uu <= sh.hi and sh.s0 <= ss <= sh.s1]
        sh = max(top, key=lambda q: q.order) if top else sheets[0]
        h = float(rf.sheet_height(sh, np.array([uu]), np.array([ss]))[0]) + rf.T + 0.0012
        return Vector(frame.world([uu], [ss], [h])[0])
    bm = bmesh.new()
    uv = bm.loops.layers.uv.new("UVMap")
    pr.grid_sheet(bm, res[0], res[1], fn, uv)
    mat = paint.decal_material(material_name, image)
    o = hs.object_from_bmesh(PREFIX + name, bm, B.coll, smooth_angle_deg=80)
    o.data.materials.append(mat)
    B.objects.append(o)
    return o


# ----------------------------------------------------------------------------------------- ground
def _plans():
    return ob.guard_post_bags()


def _wall_boxes():
    g = M.GP
    return [(-g.out_x, g.out_x, -g.out_y, g.out_y), (g.baffle_x[0], g.baffle_x[1], g.baffle_y - 0.15, g.baffle_y + 0.15)]


def base_ground(x, y) -> float:
    """What the sandbags stand on: the blueprint ground, the pit, the entrance ramp, the ruts."""
    g = M.GP
    ix, iy = g.out_x - g.wall_t, g.out_y - g.wall_t
    if abs(x) < ix + 0.05 and abs(y) < iy + 0.05:
        return g.floor_z + 0.015 * noise.noise(Vector((x / 0.5, y / 0.5, 2.0)))
    z = M.ground_z(x, y)
    if g.entrance_x[0] < x < g.entrance_x[1] and iy - 0.05 < y < g.out_y + 0.45:
        return g.floor_z * max(0.0, min(1.0, (g.out_y + 0.45 - y) / 0.9))
    d = y - M.ROAD_Y
    for c in (-0.85, 0.85):
        z -= 0.03 * math.exp(-((d - c) / 0.17) ** 2)
    td = float(_seg_dist(x, y, *TRACK))
    if td < 1.4:
        z -= 0.025 * math.exp(-((td - 0.85) / 0.16) ** 2)                  # the garage track's ruts
    z += 0.018 * noise.noise(Vector((x / 2.2, y / 2.2, 0.3))) + 0.005 * noise.noise(Vector((x / 0.4, y / 0.4, 1.1)))
    return z


def _box_dist(x, y, box):
    x0, x1, y0, y1 = box
    return math.hypot(max(x0 - x, 0.0, x - x1), max(y0 - y, 0.0, y - y1))


def ground_height(x, y, spills) -> float:
    """base_ground plus soil heaped against the bag walls and earth spilt from split bags."""
    z = base_ground(x, y)
    g = M.GP
    ix, iy = g.out_x - g.wall_t, g.out_y - g.wall_t
    if abs(x) < ix + 0.05 and abs(y) < iy + 0.05:
        return z
    for box in _wall_boxes():
        d = _box_dist(x, y, box)
        if d < 0.35:
            z += 0.055 * (1.0 - d / 0.35) ** 2
    for sx, sy, _o in spills:
        d2 = (x - sx) ** 2 + (y - sy) ** 2
        if d2 < 0.25:
            z += 0.07 * math.exp(-d2 / 0.03)
    return z


def _np_support(fn):
    return lambda x, y: np.array([fn(a, b) for a, b in zip(np.ravel(x), np.ravel(y))])


PATHS = (((-0.8, 2.5), (-1.9, 3.2), (-3.6, 4.6), (-5.4, 6.2)),               # entrance to the tower ladder
         ((-0.8, 2.5), (-2.2, 2.4), (-2.5, 0.0), (-2.1, -2.3)),               # round the baffle to the road
         ((1.9, 0.9), (2.4, -0.8), (2.7, -1.5)),                                # to the gate
         ((-0.8, 2.6), (0.6, 5.0), (2.9, 7.4)),                                 # to the store's doors
         ((-5.4, 6.2), (-8.0, 6.6), (-10.3, 7.2)),                              # to the utility room
         ((2.9, 7.4), (5.9, 7.0)))                                              # store to garage
TRACK = ((M.GARAGE.track_from[0], M.GARAGE.track_from[1]), (9.2, 4.2))           # road to the garage, ruts


def _seg_dist(px, py, a, b):
    ax, ay = a
    bx, by = b
    dx, dy = bx - ax, by - ay
    t = np.clip(((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy), 0.0, 1.0)
    return np.hypot(px - ax - t * dx, py - ay - t * dy)


def _ground_attributes(obj, spills):
    co = np.array([tuple(v.co) for v in obj.data.vertices])
    X, Y = co[:, 0], co[:, 1]
    g, w = M.GP, M.WT
    road = 1.0 - np.clip((np.abs(Y - M.ROAD_Y) - M.ROAD_HALF_WIDTH) / 0.6, 0.0, 1.0)
    rut = np.zeros_like(X)
    for c in (-0.85, 0.85):
        rut = np.maximum(rut, np.exp(-((Y - M.ROAD_Y - c) / 0.2) ** 2))
    rut *= road
    td = _seg_dist(X, Y, *TRACK)
    track = 1.0 - np.clip((td - 1.2) / 0.6, 0.0, 1.0)
    road = np.maximum(road, 0.8 * track)
    rut = np.maximum(rut, np.exp(-((td - 0.85) / 0.2) ** 2) * track)
    path = np.zeros_like(X)
    for line in PATHS:
        for a, b in zip(line[:-1], line[1:]):
            path = np.maximum(path, 1.0 - np.clip((_seg_dist(X, Y, a, b) - 0.2) / 0.35, 0.0, 1.0))
    near = np.full_like(X, 99.0)
    boxes = _wall_boxes() + [(w.centre[0] - 1.6, w.centre[0] + 1.6, w.centre[1] - 1.6, w.centre[1] + 1.6),
                             (2.3, 3.1, -2.4, -1.5), (3.6, 5.2, -1.8, -1.3)]
    import compound
    boxes += compound.footprints()
    cs = M.JEEP.corners()                                                        # parked on, worn bare
    boxes.append((min(c[0] for c in cs) + 0.4, max(c[0] for c in cs) - 0.4, min(c[1] for c in cs) + 0.4,
                  max(c[1] for c in cs) - 0.4))
    for x0, x1, y0, y1 in boxes:
        near = np.minimum(near, np.hypot(np.maximum(np.maximum(x0 - X, X - x1), 0.0), np.maximum(np.maximum(y0 - Y, Y - y1), 0.0)))
    trodden = np.clip(1.0 - near / 1.2, 0.0, 1.0)
    pit = ((np.abs(X) < g.out_x - g.wall_t + 0.05) & (np.abs(Y) < g.out_y - g.wall_t + 0.05)).astype(float)
    clump = np.array([noise.noise(Vector((x / 1.6, y / 1.6, 7.0))) for x, y in zip(X, Y)])
    grass = np.clip(0.75 + 0.9 * clump, 0.0, 1.0) * (1.0 - road) * (1.0 - path) * (1.0 - trodden) * (1.0 - pit)
    grass *= np.clip((np.abs(Y - M.ROAD_Y) - 2.4) / 1.5, 0.0, 1.0)
    spill = np.zeros_like(X)
    for sx, sy, _o in spills:
        spill = np.maximum(spill, np.exp(-((X - sx) ** 2 + (Y - sy) ** 2) / 0.04))
    for k, v in (("road", road), ("rut", rut), ("path", np.maximum(path, 0.6 * trodden)), ("pit", pit),
                 ("grass", grass), ("verge", np.clip(grass * 1.5, 0, 1)), ("spill", spill)):
        env._float_attribute(obj, k, v)


def ground_material():
    mat, g = hs.new_material(PREFIX + "ground")
    a = lambda k: hs.mask_attribute(g, k)  # noqa: E731
    soil = hs.pbr_layer(g, "ground.dirt_red", projection="box", space="world", random_offset=1.0)
    grav = hs.pbr_layer(g, "ground.dirt_gravelly", projection="box", space="world", random_offset=1.0,
                        tint=(1.05, 0.82, 0.7), seed=3.0)
    litter = hs.pbr_layer(g, "ground.grass_dry", projection="box", space="world", random_offset=1.0, seed=5.0)
    big = hs.mask_noise(g, scale_m=3.0, threshold=0.5, softness=0.35, seed=21)
    mid = hs.mask_noise(g, scale_m=0.6, threshold=0.5, softness=0.4, seed=22)
    road = g.math("MULTIPLY", a("road"), g.map_range(mid, 0.0, 1.0, 0.6, 1.2), clamp=True)
    col = g.mix(road, soil.color, grav.color, "RGBA")
    rgh = g.mix(road, soil.roughness, grav.roughness, "FLOAT")
    nrm = g.mix(road, soil.normal, grav.normal, "VECTOR")
    trod = g.math("MAXIMUM", g.math("MULTIPLY", a("path"), 0.6), g.math("MULTIPLY", road, 0.35))
    col = g.mix(trod, col, g.vmath("SCALE", col, scale=1.16), "RGBA")                  # compacted, dusty, paler
    col = g.mix(g.math("MULTIPLY", a("rut"), 0.45), col, g.vmath("SCALE", col, scale=0.78), "RGBA")
    col = g.mix(g.math("MULTIPLY", a("pit"), 0.5), col, g.vmath("SCALE", col, scale=0.62), "RGBA")
    lit = g.math("MULTIPLY", a("verge"), g.map_range(big, 0.0, 1.0, 0.25, 0.75), clamp=True)
    col = g.mix(lit, col, litter.color, "RGBA")
    rgh = g.mix(lit, rgh, litter.roughness, "FLOAT")
    nrm = g.vmath("NORMALIZE", g.mix(lit, nrm, litter.normal, "VECTOR"))
    col = g.mix(g.math("MULTIPLY", a("spill"), 0.8), col, g.vmath("SCALE", soil.color, scale=0.8), "RGBA")
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rgh, normal=nrm), specular=0.4)
    return mat


def build_ground(B, spills):
    t = time.time()
    obj = hs.make_ground(PREFIX + "ground", size=(70.0, 70.0), cell_m=0.14,
                         height_fn=lambda x, y: ground_height(x, y, spills), collection=B.coll)
    _ground_attributes(obj, spills)
    obj.data.materials.append(ground_material())
    grass_tall = env._import_sources("grass_tall", "grass_medium_02", variant="dry", translucency=0.45, filter_fn=env._lod0)
    grass_low = env._import_sources("grass_low", "grass_medium_01", variant="dry", translucency=0.45, filter_fn=env._lod0)
    pebbles = env._import_sources("pebbles", "namaqualand_stones_01", max_px=512)
    rocks = env._import_sources("rocks", "namaqualand_rocks_01", max_px=1024)
    sc = lambda *a, **k: hs.scatter_on_surface(obj, *a, collection=B.coll, **k)  # noqa: E731
    out = [obj,
           sc(grass_tall, density=7.0, density_attribute="grass", seed=1, scale=(1.8, 3.2), tilt_deg=7, sink_m=0.015,
              name=PREFIX + "grass_tall"),
           sc(grass_low, density=9.0, density_attribute="verge", seed=2, scale=(1.2, 2.2), tilt_deg=8, sink_m=0.01,
              name=PREFIX + "grass_low"),
           sc(pebbles, density=6.0, density_attribute="path", seed=3, scale=(0.25, 0.7), tilt_deg=25, align_to_normal=1.0,
              sink_m=0.008, name=PREFIX + "pebbles"),
           sc(rocks, density=0.05, density_attribute="verge", seed=4, scale=(0.4, 1.0), tilt_deg=20, align_to_normal=1.0,
              sink_m=0.035, min_distance=1.5, name=PREFIX + "stones")]
    print("  ground %.1f s" % (time.time() - t))
    return out


# ------------------------------------------------------------------------------------ guard post
def build_guard_post(B, R, plans):
    g = M.GP
    bmat = bags.bag_material()
    sup = _np_support(base_ground)
    bags.build(plans["walls"] + plans["baffle"], PREFIX + "gp_bags", sup, exposure=exposure, collection=B.coll,
               material=bmat)
    # roof: posts set in the pit floor, beams along Y, purlins, sheets, then the bags and a tyre on top
    roof_structure(B, "gp", g.post_xy, g.floor_z - g.post_bury, g.post_dia, (-1.05, 1.05), g.beam_y, g.roof_z,
                   g.purlin_y, g.roof_half_x)
    yf, yb = g.roof_front_y, g.roof_back_y
    slope = g.roof_slope_length
    c = math.cos(math.radians(g.roof_pitch_deg))
    plane = sheet_plane("gp_roof", (-g.roof_half_x, yf, g.roof_z(yf)), (g.roof_half_x, yf, g.roof_z(yf)), (0.0, 1.0),
                        g.roof_pitch_deg, slope, ((0.0, 2.0), (1.85, slope)), (2, 1, 2, 2, 1), (-g.roof_half_x - 0.05, 1))
    states = (("R1", "G2", "R2", "G2", "PX", "R1"), ("G2", "R1", "G2", "R2", "G2", "R1"))
    lay_sheets(R, plane, states, [(y - yf) / c for y in g.purlin_y])
    top = lambda x, y: np.array([g.roof_z(v) for v in np.ravel(y)]) + SHEET_TOP + 0.002   # noqa: E731
    bags.build(plans["roof"], PREFIX + "gp_roof_bags", top, exposure=exposure, collection=B.coll,
               ground=lambda x, y: top(x, y) - 5.0, material=bmat)
    tz = g.roof_z(0.55) + SHEET_TOP
    B.imp("yard_dressing.tyre", "gp_roof_tyre", Matrix.Translation((0.85, 0.55, tz)) @ Matrix.Rotation(0.4, 4, "Z"),
          mult=(0.8, 0.78, 0.76), rough_add=0.1, dust=0.6)
    # by the entrance: a drum, one lying in the grass; inside: a crate seat, an ammo box, a lantern
    drum_at(B, "gp_drum", -2.45, 1.25, B.mat("grey_drum"))
    drum_at(B, "gp_drum_lying", -2.4, 0.45, B.mat("drum_olive"), upright=False, yaw_deg=80.0)
    B.imp("containers.chest_wooden", "gp_crate", Matrix.Translation((-0.15, 0.3, g.floor_z)) @ Matrix.Rotation(0.12, 4, "Z"),
          mult=(0.7, 0.62, 0.55), rough_add=0.1, dust=0.4)
    B.imp("containers.jerrycan_metal_green", "gp_jerrycan", Matrix.Translation((0.75, 0.55, g.floor_z)) @
          Matrix.Rotation(1.9, 4, "Z"), mult=(0.75, 0.75, 0.7), dust=0.4)
    ammo_box(B, "gp_ammo", (0.55, -0.62, g.floor_z), 0.3)
    B.imp("lighting.lantern_hurricane", "gp_lantern",
          Matrix.Translation((0.3, 0.02, g.roof_z(0.0) - 0.09 - 0.36)) @ Matrix.Rotation(0.5, 4, "Z"), variant="painted",
          dust=0.3)
    B.wires.append([Vector((0.3, 0.02, g.roof_z(0.0) - 0.1)), Vector((0.3, 0.02, g.roof_z(0.0) - 0.09 - 0.07))])


def ammo_box(B, name, foot, yaw):
    """A steel ammunition box, 0.30 x 0.15 x 0.19, olive paint, a carry handle and latch."""
    bm = bmesh.new()
    m = Matrix.Translation(foot) @ Matrix.Rotation(yaw, 4, "Z")
    pr.box(bm, m @ Matrix.Translation((0, 0, 0.085)), (0.30, 0.15, 0.17), bevel=0.006)
    pr.box(bm, m @ Matrix.Translation((0, 0, 0.18)), (0.31, 0.16, 0.025), bevel=0.004)          # lid
    pr.box(bm, m @ Matrix.Translation((0, 0, 0.198)), (0.12, 0.02, 0.012), bevel=0.003)         # handle
    pr.box(bm, m @ Matrix.Translation((0.158, 0, 0.15)), (0.012, 0.05, 0.06), bevel=0.002)      # latch
    B.obj(name, bm, B.mat("ammo"), smooth=35,
          attrs=lambda p, n: {"sun": max(0.0, n.z) * exposure(p), "wear": 0.0, "rust": 0.0})


# -------------------------------------------------------------------------------------- the gate
def build_gate(B, sign_img):
    b = M.GATE
    px, py = b.pivot
    white, red = B.mat("boom_white"), B.mat("boom_red")
    drum_at(B, "gate_drum", px, py, B.mat("drum_white"), bands=(B.mat("drum_red"), [(0.22, 0.44), (0.66, 0.88)]))
    pipe(B, "gate_pivot_post", (px, py, M.DRUM_H - 0.05), (px, py, b.pivot_z - 0.07), 0.09, B.mat("galv_dark"))
    bm = bmesh.new()                                                     # the fork the boom turns in
    for dx in (-0.075, 0.075):
        pr.box(bm, Matrix.Translation((px + dx, py, b.pivot_z - 0.02)), (0.012, 0.09, 0.2), bevel=0.002)
    pr.box(bm, Matrix.Translation((px, py, b.pivot_z - 0.115)), (0.17, 0.09, 0.014), bevel=0.002)
    B.obj("gate_fork", bm, B.mat("galv_dark"), smooth=30, attrs=lambda p, n: _paint_attrs(p, n))
    for dx in (-1.0, 1.0):
        B.bolts.append((Vector((px + dx * 0.082, py, b.pivot_z)), Vector((dx, 0, 0)), 0.045))
    # the boom: a straight gum pole painted in 0.5 m bands from the tip, worn to wood near the rest
    root = Vector((px, py + b.tail, b.pivot_z + 0.004))
    tip = Vector((px, py - b.length, b.pivot_z - b.droop))
    taper = (b.dia_root - b.dia_tip) / ((b.dia_root + b.dia_tip) / 2)

    def boom_attrs(p, n):
        d = (tip - p).dot((root - tip).normalized())
        d = -d
        k = d / b.band
        edge = abs(k - round(k)) * b.band
        chip = 0.35 * (1.0 - _smooth(0.0, 0.03, edge)) + 0.9 * (1.0 - _smooth(0.0, 0.12, abs(p.y - b.rest_y)))
        return _paint_attrs(p, n, wear=min(1.0, chip + 0.25 * max(0.0, -n.z)))
    o = B.pole("gate_boom", root, tip, (b.dia_root + b.dia_tip) / 2, taper=taper, crook=0.008, lump=0.02, seg_len=0.05,
               segs=14, material=white, attrs=boom_attrs)
    o.data.materials.append(red)
    for poly in o.data.polygons:
        c = o.matrix_world @ poly.center
        d = (c - tip).dot((root - tip).normalized())
        if int(d // b.band) % 2 == 0 and d < b.length:
            poly.material_index = 2
    # counterweight: three bags thrown over the tail, wired on
    tail = []
    for k, (dy, dz, yaw) in enumerate(((0.35, 0.0, 88.0), (0.62, 0.0, 93.0), (0.49, 0.13, 90.0))):
        tail.append(sb.Bag(px, py + dy, b.pivot_z + dz, yaw, M.BAG_LENGTH, M.BAG_WIDTH, M.BAG_HEIGHT, 0, "gate_cw",
                           1000 + k, "hessian", (0.0, 0.0), k == 2, False))

    def tail_support(x, y):
        x = np.ravel(x)
        return b.pivot_z + b.dia_root / 2 - 0.02 - 0.5 * np.clip(np.abs(x - px) - 0.05, 0.0, None)
    bags.build(tail, PREFIX + "gate_counterweight", tail_support, exposure=exposure, collection=B.coll,
               ground=lambda x, y: tail_support(x, y) - 5.0, material=bags.bag_material())
    for dy in (0.3, 0.68):
        B.wires.append([Vector((px + 0.3 * math.cos(a), py + dy, b.pivot_z + 0.08 + 0.2 * math.sin(a)))
                        for a in np.linspace(0.0, 2.0 * math.pi, 14)])
    # forked rest post
    zt = b.pivot_z - b.droop - b.dia_tip / 2 - 0.13
    B.pole("gate_rest", (px + 0.03, b.rest_y, -0.55), (px + 0.03, b.rest_y, zt), 0.11, crook=0.02)
    for dx in (-1.0, 1.0):
        B.pole("gate_rest_fork_%+d" % dx, (px + 0.03 + dx * 0.02, b.rest_y, zt - 0.04),
               (px + 0.03 + dx * 0.13, b.rest_y + 0.01, zt + 0.24), 0.05, taper=0.3, crook=0.006)
    # the sign: two gum posts, three boards, painted
    sx, sy = b.sign_xy
    w, h = b.sign_size
    for i, dx in enumerate((-w / 2 + 0.12, w / 2 - 0.12)):
        B.pole("sign_post_%d" % i, (sx + dx, sy + 0.05, -0.5), (sx + dx, sy + 0.05, b.sign_bottom_z + h + 0.1), 0.08,
               crook=0.012)
    boards = []
    for k in range(3):
        z = b.sign_bottom_z + h * (k + 0.5) / 3
        boards.append(B.member("sign_board_%d" % k, (sx - w / 2, sy, z), (sx + w / 2, sy, z), 0.025, h / 3 - 0.006,
                               depth_dir=(0, 0, 1), style="board"))
        for dx in (-w / 2 + 0.12, w / 2 - 0.12):
            for dz in (-0.05, 0.05):
                B.nail_on(boards[-1], (sx + dx, sy - 0.3, z + dz), (0, 1, 0), weep=0.06 if dz < 0 else None)
    bm = bmesh.new()
    uv = bm.loops.layers.uv.new("UVMap")
    yface = sy - 0.0125 - 0.0015

    def fn(u, v):
        x = sx - w / 2 + 0.01 + (w - 0.02) * u
        z = b.sign_bottom_z + 0.005 + (h - 0.01) * v
        k = min(2, int((z - b.sign_bottom_z) / (h / 3)))
        bow = 0.003 * math.sin(math.pi * u) + 0.002 * math.sin(math.pi * ((z - b.sign_bottom_z) / (h / 3) - k))
        return Vector((x, yface - bow, z))
    pr.grid_sheet(bm, 40, 21, fn, uv)
    o = hs.object_from_bmesh(PREFIX + "sign_paint", bm, B.coll, smooth_angle_deg=80)
    o.data.materials.append(paint.decal_material("mo_sign_paint", sign_img))
    B.objects.append(o)


def build_chicane(B):
    mats = [("grey_drum", None), ("drum_olive", None), ("drum_white", "drum_red"), ("blue_drum", None),
            ("grey_drum_green", None), ("drum_olive", None)]
    for i, (x, y, yaw, upright) in enumerate(M.CHICANE):
        base, band = mats[i % len(mats)]
        bands = (B.mat(band), [(0.30, 0.58)]) if band else None
        drum_at(B, "chicane_%d" % i, x, y, B.mat(base), upright=upright, yaw_deg=yaw, z=M.ground_z(x, y), bands=bands,
                top="cut" if i == 4 else "closed")


# --------------------------------------------------------------------------------- the watchtower
def build_tower(B, R, emblem_img):
    w = M.WT
    cx, cy = w.centre
    C = Vector((cx, cy, 0.0))
    top = w.leg_top
    legs = []
    for c in range(4):
        x0, y0 = w.leg_xy(c, -w.leg_bury)
        x1, y1 = w.leg_xy(c, top)
        legs.append(B.pole("wt_leg_%d" % c, (x0, y0, -w.leg_bury), (x1, y1, top + 0.06), w.leg_dia, taper=0.22,
                           crook=0.03, seg_len=0.2, lump=0.06))
    lr = w.leg_dia * 0.42

    def face_point(c, z, off):
        """A point on face c (from leg c to c+1) pushed ``off`` outward from the legs' axes."""
        a = Vector(w.leg_xy(c, z) + (z,))
        n = (c + 1) % 4
        b = Vector(w.leg_xy(n, z) + (z,))
        mid = (a + b) / 2
        out = Vector((mid.x - cx, mid.y - cy, 0.0)).normalized()
        return a + out * off, b + out * off, out
    # rings: front/back faces carry the joists (on top), the side rings sit a pole's width lower
    for zi, z in enumerate(w.ring_z):
        for c in range(4):
            zz = z if c in (0, 2) else z - 0.9 * w.ring_dia
            a, b, out = face_point(c, zz, lr + w.ring_dia / 2)
            d = (b - a).normalized()
            B.pole("wt_ring_%d_%d" % (zi, c), a - d * 0.16, b + d * 0.16, w.ring_dia, taper=0.12, crook=0.015)
            for p in (a, b):
                B.bolts.append((p + out * (w.ring_dia / 2 + 0.001), out, 0.05))
                lashing(B, p - out * (lr + w.ring_dia / 2), Vector((0, 0, 1)), w.leg_dia / 2 + 0.01, turns=2)
    # X-braces on every face, two tiers, one brace outside the other where they cross
    tiers = [(w.brace_z0, w.ring_z[0] - 0.1), (w.ring_z[0] + 0.1, w.ring_z[1] - 0.15)]
    for ti, (z0, z1) in enumerate(tiers):
        for c in range(4):
            for k, (za, zb) in enumerate(((z0, z1), (z1, z0))):
                off = lr + w.brace_dia * (0.5 + 1.0 * k)
                a0, b0, out = face_point(c, za, off)
                a1, b1, _o = face_point(c, zb, off)
                a, b = a0, b1
                d = (b - a).normalized()
                B.pole("wt_brace_%d_%d_%d" % (ti, c, k), a - d * 0.1, b + d * 0.1, w.brace_dia, taper=0.15, crook=0.012)
                for p in (a, b):
                    B.nails.append((p + out * (w.brace_dia / 2), out, "rusty"))
                    B.nails.append((p + out * (w.brace_dia / 2) + d * 0.04, out, "rusty"))
    # joists on the front and back rings, deck boards across them around the hatch, rim boards
    zj = w.ring_z[-1] + w.ring_dia / 2 + w.joist_d / 2
    jxs = [cx - 1.2 + i * 0.4 for i in range(7)]
    zt = w.deck_z
    (hx0, hy0), (hx1, hy1) = w.hatch
    trim = (cy - 0.13, cy + 0.53)                       # the hatch's trimmers (the opening is three boards wide)
    for i, x in enumerate(jxs):
        spans = [(cy - w.deck_half + 0.02, cy + w.deck_half - 0.02)]
        if cx + hx0 < x < cx + hx1:
            spans = [(spans[0][0], trim[0] - 0.025), (trim[1] + 0.025, spans[0][1])]
        for j, (ya, yb) in enumerate(spans):
            B.member("wt_joist_%d_%d" % (i, j), (x, ya, zj), (x, yb, zj), 0.05, w.joist_d, style="sawn")
    for k, y in enumerate(trim):
        B.member("wt_trimmer_%d" % k, (cx + 0.025, y, zj), (cx + 1.175, y, zj), 0.05, w.joist_d, style="sawn")
    H = w.deck_half
    r = tb.rng("wt_deck")
    for k in range(13):
        yk = -1.2 + 0.2 * k
        pieces = [(-H, H)]
        if hy0 < yk < hy1:
            pieces = [(-H, hx0), (hx1, H)]
        for j, (xa, xb) in enumerate(pieces):
            y = cy + yk + r.uniform(-0.006, 0.006)
            o = B.member("wt_board_%02d_%d" % (k, j), (cx + xa, y, zt - w.board_t / 2), (cx + xb, y, zt - w.board_t / 2),
                         0.19, w.board_t, style="board", extend=(r.uniform(0, 0.03), r.uniform(0, 0.03)))
            for x in jxs:
                if cx + xa + 0.03 < x < cx + xb - 0.03:
                    for dy in (-0.055, 0.055):
                        B.nail_on(o, (x + r.uniform(-0.008, 0.008), y + dy, zt + 0.2), (0, 0, -1))
    for side in (-1.0, 1.0):
        B.member("wt_rim_y%+d" % side, (cx - H - 0.02, cy + side * (H + 0.02), zt - 0.11),
                 (cx + H + 0.02, cy + side * (H + 0.02), zt - 0.11), 0.04, 0.2, style="sawn")
        B.member("wt_rim_x%+d" % side, (cx + side * (H + 0.02), cy - H, zt - 0.11),
                 (cx + side * (H + 0.02), cy + H, zt - 0.11), 0.04, 0.2, style="sawn")
    # parapet posts and rails, then corrugated cladding outside the rails
    P = w.parapet_half
    for i in (-1, 0, 1):
        for j in (-1, 0, 1):
            if i == 0 and j == 0:
                continue
            B.member("wt_ppost_%+d%+d" % (i, j), (cx + i * P, cy + j * P, zt - 0.3), (cx + i * P, cy + j * P, zt + w.rail_h + 0.04),
                     0.075, 0.075, depth_dir=(1, 0, 0), style="sawn")
    ro = P + 0.0375 + 0.025
    for zr, name in ((zt + w.rail_h - 0.05, "top"), (zt + 0.45, "mid")):
        for c, (a, b) in enumerate((((-ro, -ro), (ro, -ro)), ((ro, -ro), (ro, ro)), ((ro, ro), (-ro, ro)), ((-ro, ro), (-ro, -ro)))):
            B.member("wt_rail_%s_%d" % (name, c), (cx + a[0], cy + a[1], zr), (cx + b[0], cy + b[1], zr), 0.05, 0.10,
                     style="sawn", extend=(0.04, 0.04))
    oc = ro + 0.025 + 0.006
    ztop = zt + w.rail_h + 0.02
    hgt = ztop - (zt + w.cladding_bottom)
    purl = [0.07, ztop - (zt + 0.45), ztop - (zt - 0.11)]
    full = (-oc - 0.02, oc + 0.02)
    faces = {
        "front": ((cx + full[0], cy - oc, ztop), (cx + full[1], cy - oc, ztop), (0.0, -1.0), (cx + full[0], 1), (3, 3, 2),
                  (("R1", "PX", "G2", "R2"),)),
        "right": ((cx + oc, cy + full[0], ztop), (cx + oc, cy + full[1], ztop), (1.0, 0.0), (cy + full[0], 1), (3, 3, 2),
                  (("G2", "R2", "R1", "PX"),)),
        "left": ((cx - oc, cy + full[0], ztop), (cx - oc, cy + full[1], ztop), (-1.0, 0.0), (cy + full[0], 1), (3, 3, 2),
                 (("R2", "R1", "G2", "R1"),)),
        "back": ((cx + full[0], cy + oc, ztop), (cx + 0.25, cy + oc, ztop), (0.0, 1.0), (cx + full[0], 1), (2,),
                 (("PX", "R1"),)),
    }
    front = None
    for name, (a, b, fall, laid, laps, states) in faces.items():
        plane = sheet_plane("wt_clad_" + name, a, b, fall, 90.0, hgt, ((0.0, hgt),), laps, laid)
        fr, sheets = lay_sheets(R, plane, states, purl)
        if name == "front":
            front = (fr, sheets)
    fr, sheets = front
    decal_on_sheets(B, "wt_emblem", fr, sheets, (cx - 0.95, cx - 0.15), (0.12, 0.92), emblem_img, "mo_emblem_paint")
    # sandbags inside the front and left parapet, on the deck
    bmat = bags.bag_material()
    plan = sb.wall((cx - P + 0.32, cy - P + 0.2), (cx + P - 0.32, cy - P + 0.2), M.BAG_WIDTH, 2, outer=0, seed=21,
                   name="wt_front", double=False, z0=zt)
    plan += sb.wall((cx - P + 0.2, cy - P + 0.4), (cx - P + 0.2, cy + P - 0.35), M.BAG_WIDTH, 1, outer=0, seed=22,
                    name="wt_left", double=False, z0=zt)
    bags.build(plan, PREFIX + "wt_bags", lambda x, y: np.full(np.size(x), zt), exposure=exposure, collection=B.coll,
               ground=lambda x, y: np.full(np.size(x), zt - 5.0), material=bmat)
    # roof
    Rp = w.parapet_half - 0.12                        # inside the parapet's corner posts
    posts = [(cx + i * Rp, cy + j * Rp) for i, j in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    ys = [cy + d for d in (-1.48, -0.75, 0.0, 0.75, 1.48)]
    roof_structure(B, "wt", posts, zt - 0.3, 0.11, (cx - Rp, cx + Rp), (cy - w.roof_half_y + 0.04, cy + w.roof_half_y - 0.06),
                   w.roof_z, ys, w.roof_half_x, centre_x=cx, beam=(0.075, 0.15), purlin_dia=0.08)
    y0 = cy - w.roof_half_y
    c = math.cos(math.radians(w.roof_pitch_deg))
    slope = 2 * w.roof_half_y / c
    plane = sheet_plane("wt_roof", (cx - w.roof_half_x, y0, w.roof_z(y0)), (cx + w.roof_half_x, y0, w.roof_z(y0)),
                        (0.0, 1.0), w.roof_pitch_deg, slope, ((0.0, 1.65), (1.5, slope)), (2, 2, 1, 2),
                        (cx - w.roof_half_x - 0.05, 1))
    lay_sheets(R, plane, (("G2", "R1", "R2", "G2", "R1"), ("R1", "G2", "R1", "PX", "G2")), [(y - y0) / c for y in ys])
    for k, (dx, dy) in enumerate(((-1.2, -1.3), (0.9, -1.25), (-0.3, 1.2))):
        y = cy + dy
        B.stone_slab("wt_roof_stone_%d" % k, (cx + dx, y, w.roof_z(y) + SHEET_TOP + 0.05), (0.28, 0.22, 0.1), 40.0 * k)
    # ladder up through the hatch
    tx, ty, tz = w.ladder_top
    fy = cy + w.ladder_foot_y
    rails = []
    for i, dx in enumerate((-w.ladder_w / 2, w.ladder_w / 2)):
        rails.append(B.pole("wt_ladder_rail_%d" % i, (tx + dx, fy, -0.15), (tx + dx, ty + 0.02, tz + 0.9), 0.075,
                            taper=0.15, crook=0.015))
    n = int(tz / w.rung_step)
    for k in range(1, n + 1):
        z = k * w.rung_step
        y = fy + (ty - fy) * (z / tz)
        B.pole("wt_rung_%02d" % k, (tx - w.ladder_w / 2 - 0.05, y, z), (tx + w.ladder_w / 2 + 0.05, y, z), 0.04,
               taper=0.1, crook=0.004, seg_len=0.1)
        for dx in (-w.ladder_w / 2, w.ladder_w / 2):
            B.nails.append((Vector((tx + dx, y + 0.02, z + 0.02)), Vector((0, 0.7, 0.7)).normalized(), "rusty"))
    # hatch lid, hinged on the back edge of the opening, standing open and leaning back on a rope
    hb_y = cy + 0.5
    el = math.radians(82.0)
    vdir = Vector((0.0, math.cos(el), math.sin(el)))
    nrm = Vector((0.0, -math.sin(el), math.cos(el)))
    for k in range(3):
        x = cx + hx0 + 0.11 + k * 0.215
        a = Vector((x, hb_y, zt + 0.02)) + nrm * 0.015
        B.member("wt_hatch_board_%d" % k, a, a + vdir * 0.6, 0.205, 0.03, depth_dir=tuple(nrm), style="board")
    for k, t in enumerate((0.12, 0.48)):
        a = Vector((cx + hx0 + 0.02, hb_y, zt + 0.02)) + vdir * t - nrm * 0.02
        B.member("wt_hatch_cleat_%d" % k, a, a + Vector((hx1 - hx0 - 0.04, 0, 0)), 0.07, 0.025, depth_dir=tuple(nrm))
    # a tarp tied along the back rail where the cladding stops
    bm = bmesh.new()
    uv = bm.loops.layers.uv.new("UVMap")
    tx0, tx1 = cx + 0.22, cx + oc + 0.02
    yb = cy + oc + 0.012

    def tarp(u, v):
        x = tx0 + (tx1 - tx0) * u
        sag = 0.06 * math.sin(math.pi * u)
        z = ztop + 0.02 - v * (1.12 - 0.08 * u) - sag * v
        bulge = 0.03 * math.sin(math.pi * v) * (0.6 + 0.4 * noise.noise(Vector((u * 3.0, v * 2.0, 4.0))))
        fold = 0.012 * math.sin(u * 23.0 + v * 2.0) * v
        return Vector((x, yb + bulge + fold, z))
    pr.grid_sheet(bm, 30, 24, tarp, uv)
    B.obj("wt_tarp", bm, B.mat("tarp_olive"), smooth=80, solidify=0.002,
          attrs=lambda p, n: {"dirt": 1.0 - _smooth(zt - 0.2, zt + 0.3, p.z)})
    for u in (0.03, 0.5, 0.97):
        x = tx0 + (tx1 - tx0) * u
        lashing(B, (x, cy + ro, zt + w.rail_h - 0.05), (1.0, 0.0, 0.0), 0.06, turns=2)
    # on the deck: a monobloc chair, a jerrycan, an ammo box
    B.imp("furniture.chair_plastic", "wt_chair", Matrix.Translation((cx - 0.55, cy + 0.65, zt)) @ Matrix.Rotation(2.9, 4, "Z"),
          mult=(0.72, 0.66, 0.5), rough_add=0.2, dust=0.5)
    B.imp("containers.jerrycan_metal_green", "wt_jerrycan", Matrix.Translation((cx + 0.85, cy - 0.8, zt)) @
          Matrix.Rotation(0.3, 4, "Z"), mult=(0.75, 0.75, 0.7), dust=0.4)
    ammo_box(B, "wt_ammo", (cx - 0.2, cy + 1.0, zt), 1.4)


# ----------------------------------------------------------------------------------------- views
def build_all(scene):
    """Every detailed part; returns the builders (their objects are in ``mo_outpost``)."""
    t0 = time.time()
    B = MB(scene)
    R = roof_builder(scene)
    plans = _plans()
    spills = bags.spill_heights(plans["walls"] + plans["baffle"])
    build_ground(B, spills)
    build_guard_post(B, R, plans)
    print("  guard post %.1f s" % (time.time() - t0))
    build_gate(B, paint.sign_image())
    build_chicane(B)
    print("  gate %.1f s" % (time.time() - t0))
    build_tower(B, R, paint.emblem_image())
    print("  tower %.1f s" % (time.time() - t0))
    import compound
    compound.build(B, R)
    print("  compound %.1f s" % (time.time() - t0))
    import fence
    fence.build(B)
    print("  fence %.1f s" % (time.time() - t0))
    import jeep
    j = M.JEEP
    jeep.build_detailed(B, j.centre[0], j.centre[1], j.yaw_deg, base_ground)
    print("  vehicle %.1f s" % (time.time() - t0))
    B.finish_fixings()
    rf.build_nails(R)
    return B, R


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--draft", action="store_true", help="half size, 32 samples")
    ap.add_argument("--views", default="hero,tower,post,gate")
    ap.add_argument("--samples", type=int, default=None)
    args = ap.parse_args(argv)
    renders = os.path.join(ob.out_dir(), "renders")
    os.makedirs(renders, exist_ok=True)
    t0 = time.time()
    scene = hs.reset_scene()
    B, R = build_all(scene)
    objs = [o for o in bpy.data.collections[COLLECTION].all_objects if o.type == "MESH"]
    print("built %d objects, %d faces in %.1f s" % (len(objs), sum(len(o.data.polygons) for o in objs), time.time() - t0))
    res = (RESOLUTION[0] // 2, RESOLUTION[1] // 2) if args.draft else RESOLUTION
    hs.setup_cycles(scene, "preview", samples=args.samples or (32 if args.draft else SAMPLES), resolution=res)
    hs.clear_post(scene)
    light = hb.setup_lighting(scene)
    paths = []
    for name in args.views.split(","):
        cam = ob.add_camera(scene, name)
        path = os.path.join(renders, "detail_%s.png" % name)
        st = hs.render(scene, path, camera=cam)
        print("  %s: %.1f s, peak %.0f MiB -> %s" % (name, st["seconds"], st["peak_memory_mb"], path))
        paths.append(path)
    if len(paths) > 1:
        print("sheet", hs.contact_sheet(paths, os.path.join(renders, "detail_sheet.jpg"), columns=2),
              "| exposure %.2f EV" % light["exposure"])
    print("saved", hs.save_blend(os.path.join(ob.out_dir(), "outpost.blend")))
    print("total %.1f s" % (time.time() - t0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
