#!/usr/bin/env python3
"""Filled sandbags as geometry: each bag of a sandbags.py plan becomes a pillow that rests on the
real tops of the bags (or the ground) under it, with one material for every bag (ART 3.1).

    import bags
    obj = bags.build(plan, "gp_walls", support=ground_z, exposure=exposure_fn)

A bag is a superellipsoid: a squared footprint with round corners, a flattened seat, a domed top
that is pulled down at the corners, the tied end (+X of the bag) folded flatter, creases from the
corners and a fine wrinkle. Every vertex of its seat is lifted onto the highest surface below it
(the domes of the course underneath, or the ground), and the bag's thickness is carried above
that, so a bag sags into the joint of the two it lies on instead of floating on a flat line.

Per-vertex attributes for the material: ``tone`` (per bag, 0..1), ``poly`` (1 for woven
polypropylene), ``sun`` (bleaching: up and sun-facing, out from under cover), ``dirt`` (red splash,
bottom 0.45 m), ``dust`` (settled on tops), ``seam`` (the stitched edges), ``earth`` (spilt earth on
split bags), ``damp`` (the bottom 0.12 m).
"""
from __future__ import annotations

import math
import os
import sys
from typing import Callable, List, Optional

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
HOMESTEAD = os.path.join(os.path.dirname(HERE), "homestead")
for p in (HERE, HOMESTEAD):
    if p not in sys.path:
        sys.path.insert(0, p)

import bpy  # noqa: E402
from mathutils import Vector, noise  # noqa: E402

import common as hs  # noqa: E402
import layout as L  # noqa: E402  (the project sun)
import sandbags as sb  # noqa: E402

N_AROUND = 32                 # vertices round the footprint
N_RINGS = 12                  # bottom to top
E_FOOT = 0.28                 # superellipse exponent of the footprint (small = squarer)
E_SIDE = 0.55                 # of the side profile (pressed flat by the courses above: squarer than a lens)
SEAT = 0.18                   # how flat the seat is (z below the middle is scaled by this)
SUN = np.array(L.SUN_VECTOR)

_MAT = {}


def _sgnpow(w, e):
    return np.sign(w) * np.abs(w) ** e


def _smooth(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def _local_shape(bag: sb.Bag):
    """Vertices (n x 3, bag frame: X along the bag, origin at the middle of its seat), faces, and the
    normalised (nx, ny, nz) of each vertex on the undeformed superellipsoid."""
    a, b = bag.length / 2.0, bag.width / 2.0
    c = bag.height / (1.0 + SEAT)
    th = np.linspace(0.0, 2.0 * np.pi, N_AROUND, endpoint=False)
    ph = np.linspace(-np.pi / 2, np.pi / 2, N_RINGS + 2)[1:-1]          # without the poles
    TH, PH = np.meshgrid(th, ph, indexing="xy")
    cphi = np.cos(PH)
    nx = _sgnpow(cphi, E_SIDE) * _sgnpow(np.cos(TH), E_FOOT)
    ny = _sgnpow(cphi, E_SIDE) * _sgnpow(np.sin(TH), E_FOOT)
    nz = _sgnpow(np.sin(PH), E_SIDE)
    nx, ny, nz = nx.ravel(), ny.ravel(), nz.ravel()
    # poles: middle of the seat and of the top
    nx = np.concatenate([nx, [0.0, 0.0]])
    ny = np.concatenate([ny, [0.0, 0.0]])
    nz = np.concatenate([nz, [-1.0, 1.0]])
    z = np.where(nz < 0.0, nz * SEAT, nz)
    corner = (nx * nx) * (ny * ny)
    top = np.clip(nz, 0.0, 1.0)
    z = z - top * (0.75 * corner + 0.30 * _smooth(0.5, 1.0, nx) * (1.0 - 0.5 * np.abs(ny)))    # pinched corners, tied end flatter
    z = z * (1.0 - 0.12 * top * _smooth(-0.6, 0.6, np.cos(3.0 * np.arctan2(ny, nx))))           # slumped, not domed
    x = nx * a * (1.0 + 0.06 * _smooth(0.85, 1.0, nx) * (1.0 - top))                # the folded end spreads at the seat
    y = ny * b * (1.0 - 0.10 * top * (nx * nx))                                      # domed top narrows toward the ends
    z = (z + SEAT) * c                                                               # seat at 0
    verts = np.stack([x, y, z], axis=1)
    n_ring = len(ph)
    faces = []
    for j in range(n_ring - 1):
        for i in range(N_AROUND):
            i2 = (i + 1) % N_AROUND
            faces.append((j * N_AROUND + i, j * N_AROUND + i2, (j + 1) * N_AROUND + i2, (j + 1) * N_AROUND + i))
    bottom, top_i = n_ring * N_AROUND, n_ring * N_AROUND + 1
    for i in range(N_AROUND):
        i2 = (i + 1) % N_AROUND
        faces.append((bottom, i2, i))
        faces.append((top_i, (n_ring - 1) * N_AROUND + i, (n_ring - 1) * N_AROUND + i2))
    return verts, faces, np.stack([nx, ny, nz], axis=1)


def _top_height(bag: sb.Bag, base: float, x, y):
    """World height of ``bag``'s top surface at world points (arrays); -inf outside its footprint."""
    ca, sa = math.cos(math.radians(bag.yaw_deg)), math.sin(math.radians(bag.yaw_deg))
    dx, dy = x - bag.x, y - bag.y
    u = (dx * ca + dy * sa) / (bag.length / 2.0)
    v = (-dx * sa + dy * ca) / (bag.width / 2.0)
    inside = (np.abs(u) < 1.0) & (np.abs(v) < 1.0)
    au, av = np.clip(np.abs(u), 0, 1), np.clip(np.abs(v), 0, 1)
    # matches _local_shape's top: superellipse dome, corners pulled down
    dome = (1.0 - au ** (2.0 / E_FOOT)) ** 0.35 * (1.0 - av ** (2.0 / E_FOOT)) ** 0.35
    h = bag.height * (0.32 + 0.68 * dome) - bag.height * 0.3 * (au * av) ** 2
    return np.where(inside, base + h, -np.inf)


def _wrinkle(p, seed):
    s = Vector((seed % 97, (seed // 97) % 89, 0.3))
    return noise.noise(Vector((p[0] / 0.045, p[1] / 0.045, p[2] / 0.045)) + s)


def build(plan: List[sb.Bag], name: str, support: Callable[[np.ndarray, np.ndarray], np.ndarray],
          exposure: Optional[Callable] = None, collection=None, ground: Optional[Callable] = None,
          material=None) -> bpy.types.Object:
    """One object holding every bag of ``plan``.

    support(x, y)   heights (arrays) of what the lowest course stands on
    exposure(p)     0 under cover .. 1 in the open, for the sun bleaching (default: all open)
    ground(x, y)    ground height for the splash band (default: ``support``)
    """
    ground = ground or support
    order = sorted(range(len(plan)), key=lambda i: (round(plan[i].z, 3), i))
    placed = []                    # (bag, base) of bags already laid, for support lookups
    all_v, all_f, attrs = [], [], {k: [] for k in ("tone", "poly", "sun", "dirt", "dust", "seam", "earth", "damp")}
    offset = 0
    for idx in order:
        bag = plan[idx]
        lv, faces, nrm = _local_shape(bag)
        ca, sa = math.cos(math.radians(bag.yaw_deg)), math.sin(math.radians(bag.yaw_deg))
        wx = bag.x + lv[:, 0] * ca - lv[:, 1] * sa
        wy = bag.y + lv[:, 0] * sa + lv[:, 1] * ca
        # what is under each vertex: the ground, or the tops of bags whose course lies below this one
        below = np.asarray(support(wx, wy), dtype=float)
        for other, obase in placed:
            if other.z < bag.z - 0.05 and abs(other.x - bag.x) < 0.7 and abs(other.y - bag.y) < 0.7:
                below = np.maximum(below, _top_height(other, obase, wx, wy))
        # the seat follows what is below it; where the bag overhangs (a battered face, a wall's end)
        # it sags at most 40 mm past the highest support instead of dropping to the ground
        below = np.maximum(below, below.max() - 0.04)
        seat = nrm[:, 2] < 0.0
        base = float(np.mean(below[seat])) if seat.any() else bag.z
        drape = 0.65 * (below - base)
        lift = base + np.where(seat | (nrm[:, 2] < 0.3), drape, drape * (1.0 - np.clip(nrm[:, 2], 0, 1)) * 0.6)
        wz = lv[:, 2] + lift
        # creases from the corners and a fine wrinkle, along the outward direction
        r = np.random.default_rng(bag.seed)
        ang = np.arctan2(nrm[:, 1], nrm[:, 0])
        cre = (0.0055 * np.sin(ang * r.integers(6, 11) + r.uniform(0, 6.3)) * (nrm[:, 0] ** 2)        # folds from the ends
               + 0.003 * np.sin(lv[:, 0] / 0.035 + r.uniform(0, 6.3)) * np.clip(nrm[:, 2], 0, 1) * (1 - nrm[:, 0] ** 2))
        wr = np.array([_wrinkle((x_, y_, z_), bag.seed) for x_, y_, z_ in zip(wx, wy, wz)]) * 0.0045
        out = np.stack([nrm[:, 0] * ca - nrm[:, 1] * sa, nrm[:, 0] * sa + nrm[:, 1] * ca, nrm[:, 2]], axis=1)
        out /= np.maximum(np.linalg.norm(out, axis=1)[:, None], 1e-6)
        lump = np.array([noise.noise(Vector((x_ / 0.11 + bag.seed % 13, y_ / 0.11, z_ / 0.11))) for x_, y_, z_ in zip(wx, wy, wz)])
        d = cre + wr + 0.007 * lump * (1.0 - 0.7 * (nrm[:, 2] < 0))                              # uneven fill
        wx, wy, wz = wx + out[:, 0] * d, wy + out[:, 1] * d, wz + out[:, 2] * d
        placed.append((bag, base))
        all_v.append(np.stack([wx, wy, wz], axis=1))
        all_f.extend(tuple(i + offset for i in f) for f in faces)
        offset += len(lv)
        # attributes
        n = len(lv)
        tone = r.uniform(0.0, 1.0)
        attrs["tone"].append(np.full(n, tone))
        attrs["poly"].append(np.full(n, 1.0 if bag.kind == "poly" else 0.0))
        expo = np.array([exposure((x_, y_, z_)) for x_, y_, z_ in zip(wx, wy, wz)]) if exposure else np.ones(n)
        sun = np.clip(0.75 * np.clip(out[:, 2], 0, 1) + 0.45 * np.clip(out @ SUN, 0, 1), 0, 1) * expo
        attrs["sun"].append(sun * (1.0 if bag.top else 0.75))
        gz = np.asarray(ground(wx, wy), dtype=float)
        hgt = wz - gz
        attrs["dirt"].append(1.0 - _smooth(0.04, 0.45, hgt))
        attrs["damp"].append(1.0 - _smooth(0.0, 0.12, hgt))
        attrs["dust"].append(_smooth(0.45, 0.9, out[:, 2]) * (0.5 + 0.5 * (1.0 - expo)))
        seam = np.maximum(_smooth(0.82, 0.97, np.abs(nrm[:, 1])) * _smooth(-0.3, 0.05, -np.abs(nrm[:, 2])),
                          _smooth(0.9, 0.99, nrm[:, 0]))
        attrs["seam"].append(seam)
        if bag.split:
            # split along the seam on its outer face: earth showing and run down the face
            on = (out[:, :2] @ np.array(bag.outer)) if bag.outer != (0.0, 0.0) else np.zeros(n)
            earth = _smooth(0.5, 0.9, on) * _smooth(0.4, 0.0, np.abs(nrm[:, 2] - 0.15)) * _smooth(0.85, 0.3, np.abs(nrm[:, 0]))
        else:
            earth = np.zeros(n)
        attrs["earth"].append(earth)
    verts = np.concatenate(all_v)
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts.tolist(), [], all_f)
    mesh.update()
    for k, chunks in attrs.items():
        a = mesh.attributes.new(k, "FLOAT", "POINT")
        a.data.foreach_set("value", np.concatenate(chunks).astype(np.float32).tolist())
    obj = bpy.data.objects.new(name, mesh)
    (collection or bpy.context.scene.collection).objects.link(obj)
    hs.shade_smooth_by_angle(obj, 80.0)
    hs.box_unwrap(obj)
    obj.data.materials.append(material or bag_material())
    return obj


def spill_heights(plan: List[sb.Bag]):
    """(x, y, outward normal) of every split bag's foot, for the earth spilt below it."""
    return [(b.x + b.outer[0] * (b.width / 2 + 0.05), b.y + b.outer[1] * (b.width / 2 + 0.05), b.outer) for b in plan if b.split]


# ------------------------------------------------------------------------------------------ material
def bag_material(name="mo_sandbag"):
    """Hessian and woven polypropylene bags (ART 3.1), driven by the attributes of :func:`build`."""
    if name in _MAT:
        return _MAT[name]
    mat, g = hs.new_material(name)
    attr = lambda k: hs.mask_attribute(g, k)  # noqa: E731
    hes = hs.pbr_layer(g, "misc.burlap", projection="box", space="object", tile_scale=1.0, random_offset=1.0,
                       random_flip=True, use_height=False, normal_strength=1.4)
    lum = g.node("ShaderNodeRGBToBW")
    g.link(hes.color, lum.inputs["Color"])
    k = g.math("DIVIDE", lum.outputs["Val"], 0.32)
    tone = attr("tone")
    hcol = g.mix(tone, (0.21, 0.13, 0.058, 1.0), (0.13, 0.085, 0.045, 1.0), "RGBA")          # new #a08a63 .. weathered #8f7a58 (scan mean ~1.0)
    hcol = g.vmath("SCALE", hcol, scale=g.math("MULTIPLY", k, g.map_range(tone, 0.0, 1.0, 1.15, 0.7)))   # some bags far older
    weave = hs.pbr_layer(g, "misc.canvas", projection="box", space="object", tile_scale=0.6, random_offset=1.0,
                         use_height=False, normal_strength=0.8)
    wl = g.node("ShaderNodeRGBToBW")
    g.link(weave.color, wl.inputs["Color"])
    wk = g.map_range(wl.outputs["Val"], 0.2, 0.8, 0.85, 1.12)
    pcol = g.mix(g.math("GREATER_THAN", tone, 0.55), (0.21, 0.19, 0.145, 1.0), (0.05, 0.055, 0.028, 1.0), "RGBA")   # dirty white / olive #6f7a5c
    pcol = g.vmath("SCALE", pcol, scale=wk)
    poly = attr("poly")
    col = g.mix(poly, hcol, pcol, "RGBA")
    rgh = g.mix(poly, 0.93, 0.55, "FLOAT")
    nrm = g.mix(poly, hes.normal, weave.normal, "VECTOR")
    mott = hs.mask_noise(g, scale_m=0.12, threshold=0.5, softness=0.45, space="object", per_object=False, seed=11)
    fine = hs.mask_noise(g, scale_m=0.025, threshold=0.5, softness=0.35, space="object", per_object=False, seed=12)
    # sun-rot bleaching toward #b7a483 (hessian) / chalky (poly)
    sun = g.math("MULTIPLY", attr("sun"), g.map_range(mott, 0.0, 1.0, 0.55, 1.15), clamp=True)
    col = g.mix(g.math("MULTIPLY", sun, g.math("SUBTRACT", 0.38, g.math("MULTIPLY", poly, 0.38))), col, (0.31, 0.23, 0.13, 1.0), "RGBA")
    col = g.mix(g.math("MULTIPLY", sun, g.math("MULTIPLY", poly, 0.22)), col, (0.40, 0.38, 0.32, 1.0), "RGBA")
    rgh = g.mix(sun, rgh, 0.97, "FLOAT")
    # stitched seams: darker, with a hard line
    seam = g.math("MULTIPLY", attr("seam"), hs.mask_levels(g, fine, 0.3, 0.7))
    col = g.mix(g.math("MULTIPLY", seam, 0.45), col, g.vmath("SCALE", col, scale=0.55), "RGBA")
    # red dust settled on tops, splash at the base, damp at the very bottom, spilt earth
    dust = g.math("MAXIMUM", g.math("MULTIPLY", attr("dust"), g.map_range(mott, 0.0, 1.0, 0.35, 0.95), clamp=True),
                  g.math("MULTIPLY", hs.mask_levels(g, mott, 0.4, 0.9), g.map_range(tone, 0.0, 1.0, 0.25, 0.65)))   # and a red grime from the filling, more on some bags
    col = g.mix(dust, col, (0.30, 0.17, 0.09, 1.0), "RGBA")
    dirt = g.math("MULTIPLY", attr("dirt"), g.map_range(fine, 0.2, 0.8, 0.45, 1.0), clamp=True)
    col = g.mix(dirt, col, (0.20, 0.10, 0.05, 1.0), "RGBA")
    damp = attr("damp")
    col = g.mix(g.math("MULTIPLY", damp, 0.6), col, g.vmath("SCALE", col, scale=0.55), "RGBA")
    rgh = g.mix(g.math("MULTIPLY", damp, 0.5), rgh, 0.8, "FLOAT")
    soil = hs.pbr_layer(g, "ground.dirt_red", projection="box", space="object", tile_scale=0.5, use_height=False,
                        tint=(0.75, 0.62, 0.55))
    earth = hs.mask_levels(g, g.math("MULTIPLY", attr("earth"), g.map_range(mott, 0.0, 1.0, 0.6, 1.4)), 0.35, 0.55)
    col = g.mix(earth, col, soil.color, "RGBA")
    rgh = g.mix(earth, rgh, 0.95, "FLOAT")
    nrm = g.vmath("NORMALIZE", g.mix(earth, nrm, soil.normal, "VECTOR"))
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rgh, normal=nrm), specular=0.35)
    _MAT[name] = mat
    return mat
