#!/usr/bin/env python3
"""The man on the hill of the menu's scene: ``models/menu/man.gltf`` with its textures.

    python3 man.py [--again] [--sculpt FILE]

He is built as a sculpt first (a posed body, simulated clothes, a pack, belt, cap and boots: man_body.py and the pieces
below, a million triangles with tiling cloth), which is then baked onto one light mesh with one set of 2k maps. He stands
at the origin and looks along the game's -Z. Needs ``bpy``, numpy, Pillow; downloads its sources (CC0) to the cache.
"""
import argparse
import json
import math
import os
import pickle
import sys
import urllib.request

import bpy
import numpy as np
from mathutils import Vector, noise
from mathutils.bvhtree import BVHTree

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "wildlife")]
import human
import man_body as B
from common import ASSETS

CACHE = human.CACHE
ATLAS = 2048
RNG = np.random.default_rng(12)


# ---- sources ------------------------------------------------------------------------------------
def haven(kind, name, files):
    """Fetch a Poly Haven asset's 1k files (CC0) into the cache; returns its folder."""
    folder = os.path.join(CACHE, name)
    if not os.path.exists(os.path.join(folder, "done")):
        def get(url):
            return urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "asset-fetcher/1.0"}), timeout=120).read()
        listing = json.loads(get("https://api.polyhaven.com/files/" + name))
        if kind == "model":
            g = listing["gltf"]["1k"]["gltf"]
            wanted = {"model.gltf": g["url"], **{k: v["url"] for k, v in g["include"].items()}}
        else:
            wanted = {f + ".jpg": listing[f]["1k"]["jpg"]["url"] for f in files}
        for path, url in wanted.items():
            assert ".." not in path
            path = os.path.join(folder, path)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(get(url))
        open(os.path.join(folder, "done"), "w").close()
    return folder


# ---- sculpt materials ----------------------------------------------------------------------------
def shader(name, colour, source=None, size=0.35, relief=0.6, roughness=0.85, metal=0.0, dust=0.25, wear=0.35, mottle=0.3):
    """A sculpt material: a scan projected from the sides, tinted to ``colour`` (linear), with dust in its folds and worn, paler edges."""
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    t = m.node_tree
    n, link = t.nodes, t.links.new
    out = n["Principled BSDF"]
    where = n.new("ShaderNodeTexCoord").outputs["Object"]
    scale = n.new("ShaderNodeMapping")
    scale.inputs["Scale"].default_value = [1 / size] * 3
    link(where, scale.inputs[0])

    def mix(kind, fac, a, b):
        x = n.new("ShaderNodeMix")
        x.data_type, x.blend_type = "RGBA", kind
        for s, v in ((x.inputs[0], fac), (x.inputs[6], a), (x.inputs[7], b)):
            if hasattr(v, "is_linked"):
                link(v, s)
            else:
                s.default_value = v if isinstance(v, (int, float)) else (*v, 1.0)
        return x.outputs[2]

    def ramp(v, a, b):
        r = n.new("ShaderNodeMapRange")
        r.inputs[1].default_value, r.inputs[2].default_value = a, b
        link(v, r.inputs[0])
        return r.outputs[0]

    def times(v, k):
        x = n.new("ShaderNodeMath")
        x.operation = "MULTIPLY"
        link(v, x.inputs[0])
        x.inputs[1].default_value = k
        return x.outputs[0]

    def noisy(scale_, detail=5):
        x = n.new("ShaderNodeTexNoise")
        x.inputs["Scale"].default_value, x.inputs["Detail"].default_value = scale_, detail
        link(where, x.inputs["Vector"])
        return x.outputs["Fac"] if "Fac" in x.outputs else x.outputs[0]
    base = colour
    if source:
        def picture(key, data):
            x = n.new("ShaderNodeTexImage")
            x.image = bpy.data.images.load(os.path.join(haven("texture", source, ("Diffuse", "nor_gl", "arm")), key + ".jpg"), check_existing=True)
            x.projection, x.projection_blend = "BOX", 0.25
            if data:
                x.image.colorspace_settings.name = "Non-Color"
            link(scale.outputs[0], x.inputs[0])
            return x
        scan = picture("Diffuse", False)
        px = np.empty(len(scan.image.pixels), np.float32)
        scan.image.pixels.foreach_get(px)
        mean = float((np.where(px <= 0.04045, px / 12.92, ((px + 0.055) / 1.055) ** 2.4).reshape(-1, 4)[:, :3] @ (0.2126, 0.7152, 0.0722)).mean())
        grey = n.new("ShaderNodeRGBToBW")
        link(scan.outputs[0], grey.inputs[0])
        share = times(grey.outputs[0], 1 / mean)
        base = mix("MULTIPLY", 1.0, share, colour)
        bump = n.new("ShaderNodeBump")
        bump.inputs["Strength"].default_value, bump.inputs["Distance"].default_value = relief, 0.0012
        link(share, bump.inputs["Height"])
        link(bump.outputs[0], out.inputs["Normal"])
    blotch = ramp(noisy(5.0), 0.38, 0.68)
    base = mix("MULTIPLY", mottle, base, mix("MIX", blotch, (0.62, 0.60, 0.58), (1.25, 1.22, 1.18)))
    edge = n.new("ShaderNodeNewGeometry").outputs["Pointiness"]
    base = mix("MIX", times(ramp(edge, 0.505, 0.57), wear), base, tuple(min(1.0, 2.1 * c + 0.03) for c in colour))
    base = mix("MULTIPLY", times(ramp(edge, 0.495, 0.43), 0.75), base, (0.35, 0.32, 0.30))
    height = n.new("ShaderNodeSeparateXYZ")
    link(where, height.inputs[0])
    low = ramp(height.outputs[2], 0.75, 0.0)
    dusty = n.new("ShaderNodeMath")
    dusty.operation = "MULTIPLY_ADD"
    link(low, dusty.inputs[0])
    link(ramp(noisy(9.0), 0.3, 0.7), dusty.inputs[1])
    dusty.inputs[2].default_value = 0.0
    base = mix("MIX", times(dusty.outputs[0], dust * 2), base, (0.24, 0.135, 0.07))
    link(base, out.inputs["Base Color"])
    out.inputs["Roughness"].default_value, out.inputs["Metallic"].default_value = roughness, metal
    return m


def pictured(name, path, tint=(1, 1, 1), roughness=0.6):
    """A sculpt material with a picture by the mesh's own texture coordinates."""
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    n, link = m.node_tree.nodes, m.node_tree.links.new
    out, x, k = n["Principled BSDF"], n.new("ShaderNodeTexImage"), n.new("ShaderNodeMix")
    x.image = bpy.data.images.load(path)
    k.data_type, k.blend_type = "RGBA", "MULTIPLY"
    k.inputs[0].default_value, k.inputs[7].default_value = 1.0, (*tint, 1)
    link(x.outputs[0], k.inputs[6])
    link(k.outputs[2], out.inputs["Base Color"])
    out.inputs["Roughness"].default_value = roughness
    return m


# ---- shapes ---------------------------------------------------------------------------------------
def crumple(p, normal, seed, amount, size):
    """Folds along the normals: creased noise, longer across than along gravity."""
    out = p.copy()
    for i, (q, n) in enumerate(zip(p, normal)):
        v = Vector((q[0] / size + seed * 7.1, q[1] / size, q[2] / size * 0.62))
        a = 1 - 2.2 * abs(noise.noise(v))
        b = 1 - 2.2 * abs(noise.noise(v * 2.3 + Vector((3.3, 0, seed))))
        out[i] += n * amount * (0.65 * a + 0.35 * b - 0.35)
    return out


def finish(name, points, faces, material, amount=0.0, size=0.12, seed=0, target=None):
    obj = B.mesh_object(name, points, faces)
    if amount:
        nn = np.empty(len(points) * 3, np.float32)
        obj.data.vertices.foreach_get("normal", nn)
        obj.data.vertices.foreach_set("co", crumple(np.asarray(points, float), nn.reshape(-1, 3), seed, amount, size).astype(np.float32).ravel())
        obj.data.update()
    obj.data.materials.append(material)
    obj["target"] = target or 400
    return obj


def frame(out, up=(0, 0, 1)):
    """Axes (3x3, columns: across, out, up) of something that faces ``out``."""
    o = np.array(out, float) / np.linalg.norm(out)
    x = np.cross(o, up)
    x /= np.linalg.norm(x)
    return np.stack([x, o, np.cross(x, o)], 1)


def pillow(name, centre, size, material, axes=None, square=5.0, n=26, amount=0.004, crease=0.10, seed=0, target=400, taper=0.0, sag=0.0):
    """A stuffed bag: a box with round edges. size: whole width, depth (along ``out``), height. taper: narrower at the top."""
    g = np.linspace(-1, 1, n)
    points, faces, at = [], [], {}

    def corner(p):
        k = tuple(np.round(p, 5))
        if k not in at:
            at[k] = len(points)
            points.append(p)
        return at[k]
    for axis in range(3):
        for side in (-1, 1):
            u, v = [k for k in range(3) if k != axis]
            for i in range(n - 1):
                for j in range(n - 1):
                    quad = []
                    for a, b in ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1)):
                        p = np.zeros(3)
                        p[axis], p[u], p[v] = side, g[a], g[b]
                        quad.append(corner(p))
                    flip = (side > 0) == (axis != 1)
                    faces.append(quad if flip else quad[::-1])
    p = np.array(points)
    p = p / (np.abs(p) ** square).sum(1)[:, None] ** (1 / square)
    p[:, :2] *= (1 - taper * (p[:, 2:] * 0.5 + 0.5))
    p[:, 1] += sag * np.where(p[:, 1] > 0, 1, 0) * (0.5 - 0.5 * p[:, 2]) * (1 - p[:, 0] ** 2)
    p = p * np.array(size) / 2
    p = p @ (np.eye(3) if axes is None else axes).T + np.array(centre)
    return finish(name, p, faces, material, amount, crease, seed, target)


def ribbon(name, path, normals, width, thick, material, closed=False, amount=0.0, seed=0, target=200, sides=(0.0,)):
    """A strap along ``path``, flat against ``normals``."""
    path, normals = np.asarray(path, float), np.asarray(normals, float)
    # Finely divided.
    q = np.concatenate([path, path[:1]]) if closed else path
    m = np.concatenate([normals, normals[:1]]) if closed else normals
    s = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(q, axis=0), axis=1))])
    t = np.linspace(0, s[-1], max(4, int(s[-1] / 0.012)))
    q, m = (np.stack([np.interp(t, s, a[:, k]) for k in range(3)], 1) for a in (q, m))
    for _ in range(3):
        q[1:-1] = 0.5 * q[1:-1] + 0.25 * (q[:-2] + q[2:])
        m[1:-1] = 0.5 * m[1:-1] + 0.25 * (m[:-2] + m[2:])
    along = np.gradient(q, axis=0)
    along /= np.linalg.norm(along, axis=1)[:, None]
    side = np.cross(along, m)
    side /= np.linalg.norm(side, axis=1)[:, None]
    up = np.cross(side, along)
    section = [(-1, 0), (-0.94, 0.8), (-0.6, 1), (0, 0.92), (0.6, 1), (0.94, 0.8), (1, 0), (0.6, -0.2), (-0.6, -0.2)]
    k = len(section)
    points = np.concatenate([q + side * (a * width / 2) + up * (b * thick) for a, b in section]).reshape(k, len(q), 3).transpose(1, 0, 2).reshape(-1, 3)
    faces = [(i * k + j, i * k + (j + 1) % k, (i + 1) * k + (j + 1) % k, (i + 1) * k + j) for i in range(len(q) - 1) for j in range(k)]
    if not closed:
        faces += [tuple(range(k))[::-1], tuple((len(q) - 1) * k + j for j in range(k))]
    return finish(name, points, faces, material, amount, 0.08, seed, target)


def tube(name, path, radii, material, sides=24, amount=0.0, crease=0.05, seed=0, target=300, caps=True):
    path = np.asarray(path, float)
    radii = np.broadcast_to(radii, len(path))
    along = np.gradient(path, axis=0)
    along /= np.linalg.norm(along, axis=1)[:, None]
    ref = np.cross(along[0], (0.3, 0.9, 0.2))
    points = []
    for p, a, r in zip(path, along, radii):
        ref = ref - a * (ref @ a)
        ref /= np.linalg.norm(ref)
        o = np.cross(a, ref)
        points += [p + r * (ref * math.cos(t) + o * math.sin(t)) for t in np.linspace(0, 2 * math.pi, sides, endpoint=False)]
    faces = [(i * sides + j, i * sides + (j + 1) % sides, (i + 1) * sides + (j + 1) % sides, (i + 1) * sides + j) for i in range(len(path) - 1) for j in range(sides)]
    if caps:
        faces += [tuple(range(sides))[::-1], tuple((len(path) - 1) * sides + j for j in range(sides))]
    return finish(name, points, faces, material, amount, crease, seed, target)


def ring(tree, centre, axis, radius, count=64, off=0.004, start=(0, -1, 0)):
    """Points round a limb or the waist where rays from outside hit the clothes, and the ways out there."""
    axis = np.asarray(axis, float) / np.linalg.norm(axis)
    u = np.asarray(start, float) - axis * (np.asarray(start, float) @ axis)
    u /= np.linalg.norm(u)
    v = np.cross(axis, u)
    points, out = [], []
    for t in np.linspace(0, 2 * math.pi, count, endpoint=False):
        d = u * math.cos(t) + v * math.sin(t)
        hit = tree.ray_cast(Vector(centre + d * radius), Vector(-d), radius)[0]
        points.append((np.array(hit) if hit else centre + d * radius * 0.5) + d * off)
        out.append(d)
    points = np.array(points)
    r = np.linalg.norm(points - centre, axis=1)
    for _ in range(6):                                         # (a strap spans the hollows)
        r = np.maximum(r, 0.5 * (np.roll(r, 1) + np.roll(r, -1)))
    return centre + np.array(out) * r[:, None], np.array(out)


def surface(tree, point, off=0.0):
    hit, normal, _, _ = tree.find_nearest(Vector(point))
    d = np.array(point) - np.array(hit)
    n = np.array(normal)
    return np.array(hit) + n * off, n


# ---- the man ---------------------------------------------------------------------------------------
def sculpt(again=False):
    path = os.path.join(CACHE, "dressed.pkl")
    if again or not os.path.exists(path):
        result = B.dress()
        with open(path, "wb") as f:
            pickle.dump(result, f)
        bpy.ops.wm.read_factory_settings(use_empty=True)
    with open(path, "rb") as f:
        pieces, bones = pickle.load(f)
    human.fetch()
    cotton = shader("cotton", (0.150, 0.118, 0.070), "rough_linen", 0.30, 0.5, 0.88, dust=0.15, mottle=0.45)
    twill = shader("twill", (0.090, 0.080, 0.050), "denim_fabric", 0.28, 0.6, 0.9, dust=0.5, mottle=0.45)
    canvas = shader("canvas", (0.105, 0.083, 0.046), "rough_linen", 0.42, 0.9, 0.86, dust=0.12, wear=0.6, mottle=0.5)
    wool = shader("wool", (0.075, 0.062, 0.045), "rough_linen", 0.16, 1.0, 0.95, mottle=0.5)
    leather = shader("leather", (0.055, 0.028, 0.013), "brown_leather", 0.35, 0.5, 0.52, dust=0.2, wear=0.7)
    boot = shader("boot", (0.060, 0.033, 0.017), "brown_leather", 0.25, 0.5, 0.55, dust=0.9, wear=0.7)
    brass = shader("brass", (0.36, 0.25, 0.11), None, roughness=0.42, metal=1.0, dust=0.0)
    vest = shader("vest", (0.10, 0.09, 0.075), "rough_linen", 0.2)
    skin = pictured("skin", os.path.join(human.FOLDER, "textures", "skin_young_caucasian_male.jpg"), (0.74, 0.60, 0.50), 0.55)
    made = []

    def piece(name, material, target, keep=None):
        p, f, fu, uv = pieces[name]
        if keep is not None:
            k = keep(p[f].mean(1), f)
            f, fu = f[k], fu[k]
        o = B.mesh_object(name, p, f, fu, uv)
        o.data.materials.append(material)
        o["target"] = target
        made.append(o)
        return o
    neck, arms = bones["neck01"][0], pieces["Arms"]
    piece("Body", skin, 5200, lambda c, f: (c[:, 2] > neck[2] - 0.06) | arms[f].any(1))
    shirt = piece("Shirt", cotton, 4600)
    trousers = piece("Trousers", twill, 4400)
    shoes = piece("shoes_shoes01", boot, 1700)
    B.apply(shoes, "SUBSURF", levels=1, render_levels=1)

    def tree_of(*objects):
        points, faces = [], []
        for o in objects:
            base = len(points)
            points += [v.co.copy() for v in o.data.vertices]
            faces += [[base + i for i in p.vertices] for p in o.data.polygons]
        return BVHTree.FromPolygons(points, faces)
    clothes = tree_of(shirt, trousers)
    trouser_tree = tree_of(trousers)
    everything = tree_of(*made)

    # The belt, with pouches and a sheath.
    spine = bones["spine04"][0]
    middle = np.array([0.0, spine[1] - 0.005, 1.055])
    loop, out = ring(clothes, middle, (0, 0, 1), 0.45, off=0.003)
    made.append(ribbon("Belt", loop, out, 0.052, 0.005, leather, closed=True, target=420))
    for k, (angle, w, d, h, mat) in enumerate(((62, 0.095, 0.060, 0.135, canvas), (98, 0.075, 0.055, 0.12, leather), (-70, 0.10, 0.065, 0.14, canvas), (-104, 0.08, 0.055, 0.115, canvas))):
        i = int(round((angle % 360) / 360 * len(loop))) % len(loop)
        axes = frame(out[i])
        at = loop[i] + out[i] * (d / 2 + 0.004) - np.array([0, 0, 0.035])
        made.append(pillow(f"Pouch {k}", at, (w, d, h), mat, axes, 4.5, 18, 0.0025, 0.06, k, 260))
        made.append(pillow(f"Pouch flap {k}", at + out[i] * (d * 0.47) + np.array([0, 0, h * 0.24]), (w * 1.04, 0.012, h * 0.55), mat, axes, 5, 14, 0.0015, 0.06, k + 9, 90))
        made.append(pillow(f"Pouch stud {k}", at + out[i] * (d * 0.47 + 0.007) + np.array([0, 0, h * 0.02]), (0.013, 0.008, 0.013), brass, axes, 2, 7, 0, target=24))
    # Pockets on the thighs.
    for s, x in (("R", 1), ("L", -1)):
        hip, knee = bones[f"upperleg01.{s}"][0], bones[f"lowerleg01.{s}"][0]
        centre = hip * 0.36 + knee * 0.64
        d = np.array([x, -0.28, 0.02])
        hit, normal = trouser_tree.ray_cast(Vector(centre + d * 0.4), Vector(-d))[:2]
        n = 0.5 * np.array(normal) + 0.5 * d / np.linalg.norm(d)
        axes = frame(n, hip - knee)
        p = np.array(hit)
        n = axes[:, 1]
        made.append(pillow(f"Cargo {s}", p + n * 0.006, (0.165, 0.046, 0.19), twill, axes, 5, 22, 0.004, 0.07, 3 + x, 420))
        made.append(pillow(f"Cargo flap {s}", p + n * 0.030 + axes[:, 2] * 0.068, (0.175, 0.013, 0.070), twill, axes, 5, 18, 0.002, 0.06, 5 + x, 130))
    # The sleeves, rolled above... below the elbow.
    for s in "LR":
        a, b = bones[f"lowerarm01.{s}"][0], bones[f"wrist.{s}"][0]
        axis = (b - a) / np.linalg.norm(b - a)
        c = a + (b - a) * 0.27
        r = ring(everything, c, axis, 0.13, 32, 0.0)[0]
        r = float(np.median(np.linalg.norm(r - c, axis=1)))
        for k in range(3):                     # three turns of cloth, one over the other
            at = a + (b - a) * (0.16 + 0.055 * k)
            path = [at + axis * t for t in np.linspace(-0.024, 0.024, 9)]
            bulge = np.sqrt(np.clip(1 - np.linspace(-1, 1, 9) ** 2, 0, 1))
            made.append(tube(f"Cuff {s}{k}", path, r - 0.004 + 0.013 * bulge + 0.002 * (k % 2), cotton, 40, 0.005, 0.045, k + 4 * (s == "L"), 200, caps=False))
    # A scarf round the neck.
    c = neck + np.array([0, 0.000, 0.052])
    for k, (z, r, thick) in enumerate(((-0.030, 0.094, 0.034), (0.004, 0.080, 0.030), (-0.055, 0.112, 0.028))):
        t = np.linspace(0, 2 * math.pi, 49)
        path = np.stack([r * 0.98 * np.cos(t), r * 1.02 * np.sin(t) + 0.004, z + 0.014 * np.sin(t + 0.6 + k) - 0.020 * np.sin(t)], 1) + c
        made.append(tube(f"Scarf {k}", path, thick * (1 + 0.15 * np.sin(3 * t + k)), wool, 20, 0.010, 0.045, 20 + k, 480, caps=False))

    pack(made, bones, clothes, canvas, leather, brass, wool)
    cap(made, pieces, bones, canvas)
    hair = B.mesh_object("Hair", *pieces["hair_short04"])
    return made, hair, bones


def pack(made, bones, clothes, canvas, leather, brass, wool):
    """The rucksack, against his back (its own axes: it faces away from him, -Y)."""
    back = min(np.array(clothes.ray_cast(Vector((x, -1, z)), Vector((0, 1, 0)))[0])[1] for x in (-0.05, 0.05) for z in (1.15, 1.25, 1.35, 1.42))
    axes = frame((0, -1, 0.06))
    x, o, u = axes.T
    origin = np.array([0.0, back + 0.02, 1.275])
    at = lambda a, b, c: origin + x * a + o * b + u * c
    made.append(pillow("Pack", at(0, 0.105, 0), (0.345, 0.215, 0.50), canvas, axes, 4.6, 46, 0.010, 0.13, 1, 1500, taper=0.10, sag=0.16))
    made.append(pillow("Pack lid", at(0, 0.115, 0.262), (0.36, 0.27, 0.105), canvas, axes, 3.6, 36, 0.008, 0.11, 2, 700))
    made.append(pillow("Pack flap", at(0, 0.243, 0.165), (0.315, 0.020, 0.21), canvas, axes, 6, 30, 0.005, 0.10, 3, 420))
    made.append(pillow("Pack pocket", at(0, 0.262, -0.120), (0.235, 0.085, 0.205), canvas, axes, 4.2, 30, 0.006, 0.09, 4, 600, sag=0.2))
    made.append(pillow("Pack pocket flap", at(0, 0.310, -0.055), (0.245, 0.016, 0.090), canvas, axes, 6, 24, 0.003, 0.08, 5, 180))
    for s in (-1, 1):
        made.append(pillow(f"Pack side {s}", at(s * 0.205, 0.105, -0.085), (0.095, 0.155, 0.250), canvas, axes, 4.0, 28, 0.006, 0.08, 7 + s, 480, sag=0.15))
        made.append(pillow(f"Pack side flap {s}", at(s * 0.215, 0.110, 0.030), (0.100, 0.165, 0.050), canvas, axes, 4, 20, 0.003, 0.08, 9 + s, 180))
        # Straps down over the lid to buckles on the pocket's flap.
        n = [u, (u + o) / 1.41, o, o, o]
        made.append(ribbon(f"Pack strap {s}", [at(s * 0.085, 0.10, 0.320), at(s * 0.085, 0.235, 0.275), at(s * 0.085, 0.262, 0.16), at(s * 0.085, 0.268, 0.02), at(s * 0.085, 0.318, -0.075)],
                           n, 0.026, 0.004, leather, target=170))
        made.append(pillow(f"Pack buckle {s}", at(s * 0.085, 0.268, 0.045), (0.038, 0.010, 0.030), brass, axes, 6, 9, 0, target=60))
        made.append(ribbon(f"Pack tie {s}", [at(s * 0.262, 0.05, -0.07), at(s * 0.268, 0.105, -0.07), at(s * 0.235, 0.19, -0.075), at(s * 0.150, 0.240, -0.08)],
                           [x * s, x * s, (x * s + o) / 1.41, o], 0.020, 0.004, leather, target=90))
    # A blanket rolled up and strapped on underneath.
    w = np.linspace(-0.225, 0.225, 24)
    made.append(tube("Blanket", [at(a, 0.125 + 0.004 * math.sin(9 * a), -0.305 - 0.012 * (a / 0.2) ** 2) for a in w], 0.066 * (1 - 0.10 * (np.abs(w) / 0.225) ** 6), wool, 40, 0.006, 0.06, 31, 520))
    for a in (-0.12, 0.12):
        t = np.linspace(0, 2 * math.pi, 28, endpoint=False)
        n = [o * math.cos(k) + u * math.sin(k) for k in t]
        made.append(ribbon(f"Blanket strap {a}", [at(a, 0.125, -0.307) + 0.066 * m for m in n], n, 0.024, 0.004, leather, closed=True, target=110))
    # The shoulder straps: from the pack's top over the shoulder, down the chest and back under the arm.
    for s, name in ((-1, "L"), (1, "R")):
        shoulder = bones[f"clavicle.{name}"][1] * np.array([0.72, 1, 1])
        way = [at(s * 0.075, 0.01, 0.215), shoulder + (0, -0.055, 0.05), shoulder + (0, 0.0, 0.075), shoulder + (0, 0.075, 0.04), shoulder + (s * 0.015, 0.13, -0.07),
               shoulder + (s * 0.03, 0.13, -0.18), shoulder + (s * 0.045, 0.06, -0.29), at(s * 0.17, 0.0, -0.17)]
        way = np.array([way[0]] + [surface(clothes, p, 0.007)[0] for p in way[1:-1]] + [way[-1]])
        t = np.linspace(0, len(way) - 1, 40)
        fine = np.stack([np.interp(t, range(len(way)), way[:, k]) for k in range(3)], 1)
        n = np.array([surface(clothes, p)[1] for p in fine])
        fine[4:-3] = [surface(clothes, p, 0.008)[0] for p in fine[4:-3]]
        made.append(ribbon(f"Shoulder strap {name}", fine, n, 0.058, 0.010, canvas, amount=0.002, seed=s, target=330))


def cap(made, pieces, bones, canvas):
    """A washed-out field cap, pulled down on his head."""
    p = pieces["Body"][0]
    neck, top = bones["head"]
    turn = human.rotation((0, 0, 1), math.radians(-32))                    # (as the pose turns the head)
    head = p[p[:, 2] > neck[2] + 0.075]
    local = (head - neck) @ turn
    low, high = local.min(0), local.max(0)
    brow = high[2] - 0.098
    ringed = local[np.abs(local[:, 2] - brow) < 0.02]
    c = np.array([0.0, (np.percentile(ringed[:, 1], 2) + np.percentile(ringed[:, 1], 98)) / 2, brow])
    a, b = np.percentile(np.abs(ringed[:, 0]), 96) * 1.0 + 0.012, (np.percentile(ringed[:, 1], 98) - np.percentile(ringed[:, 1], 2)) / 2 + 0.012
    rise = high[2] - brow + 0.016
    points, faces, rows, cols = [], [], 22, 96
    for i in range(rows + 1):
        q = i / rows                                                        # 0 the band's lower edge .. 1 the crown
        for j in range(cols):
            t = 2 * math.pi * j / cols
            if q < 0.22:
                r, z = 1.0 + 0.01 * math.sin(q / 0.22 * math.pi), -0.012 + 0.036 * q / 0.22
            else:
                f = (q - 0.22) / 0.78 * math.pi / 2
                r, z = 1.012 * math.cos(f) ** 0.72 if f < math.pi / 2 else 0.0, 0.024 + (rise - 0.024) * math.sin(f) ** 1.15
            seam = -0.0022 * math.exp(-((((t / (math.pi / 3)) % 1) - 0.5) * 2 / 0.05) ** 2) if q > 0.22 else 0
            tilt = -0.010 * math.sin(t)                                     # lower at the back
            points.append(((a + seam) * r * math.cos(t), (b + seam) * r * math.sin(t), z - tilt * -1.0 * (1 - q)))
    faces = [(i * cols + j, i * cols + (j + 1) % cols, (i + 1) * cols + (j + 1) % cols, (i + 1) * cols + j) for i in range(rows) for j in range(cols)]
    place = lambda q: (np.asarray(q) + c) @ turn.T + neck
    made.append(finish("Cap", place(points), faces, canvas, 0.0035, 0.05, 40, 900))
    # The peak: curved down at its sides.
    points, across, deep = [], 40, 14
    for side in (0.0, 1.0):
        for i in range(deep + 1):
            for j in range(across + 1):
                t = math.radians(90 + 62 * (2 * j / across - 1))
                far = 0.070 * (i / deep) * math.sin(math.pi * (0.13 + 0.74 * j / across)) ** 0.7
                px, py = a * 0.99 * math.cos(t), b * 0.99 * math.sin(t) + far
                points.append((px, py, 0.000 - 0.020 * (px / a) ** 2 - 0.20 * far - 0.004 * side))
    w, half = across + 1, (deep + 1) * (across + 1)
    faces = [(i * w + j, i * w + j + 1, (i + 1) * w + j + 1, (i + 1) * w + j)[::-1] for i in range(deep) for j in range(across)]
    faces += [tuple(half + k for k in f[::-1]) for f in faces]
    rim = [i * w for i in range(deep + 1)] + [deep * w + j for j in range(1, across + 1)] + [i * w + across for i in range(deep - 1, -1, -1)]
    faces += [(p0, p1, half + p1, half + p0) for p0, p1 in zip(rim, rim[1:])]
    made.append(finish("Cap peak", place(points), faces, canvas, 0.001, 0.05, 41, 260))


# ---- baking -----------------------------------------------------------------------------------------
def only(*objects, active=None):
    for o in bpy.context.scene.objects:
        o.select_set(o in objects)
    bpy.context.view_layer.objects.active = active or objects[0]


def triangles(obj):
    obj.data.calc_loop_triangles()
    return len(obj.data.loop_triangles)


def light_mesh(made, share=1.0):
    """The pieces cut down to their ``target`` triangles each, as one mesh with its own unwrap."""
    copies = []
    for o in made:
        c = o.copy()
        c.data = o.data.copy()
        bpy.context.scene.collection.objects.link(c)
        have = triangles(c)
        if have > o["target"] * share:
            B.apply(c, "DECIMATE", ratio=o["target"] * share / have)
        while c.data.uv_layers:
            c.data.uv_layers.remove(c.data.uv_layers[0])
        copies.append(c)
    only(*copies)
    bpy.ops.object.join()
    low = bpy.context.view_layer.objects.active
    low.data.materials.clear()
    only(low)
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.mesh.quads_convert_to_tris()
    bpy.ops.uv.smart_project(angle_limit=math.radians(72), island_margin=0.0022, area_weight=0.2)
    bpy.ops.object.mode_set(mode="OBJECT")
    low.data.polygons.foreach_set("use_smooth", np.ones(len(low.data.polygons), bool))
    return low


def bake(made, low, out):
    """The sculpt's colour, relief, roughness, metal and occlusion on the light mesh's maps."""
    from PIL import Image, ImageFilter
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.samples = 8
    scene.render.bake.use_selected_to_active = True
    scene.render.bake.cage_extrusion, scene.render.bake.max_ray_distance = 0.012, 0.030
    scene.render.bake.margin = 6
    m = bpy.data.materials.new("bake")
    m.use_nodes = True
    low.data.materials.append(m)
    node = m.node_tree.nodes.new("ShaderNodeTexImage")
    m.node_tree.nodes.active = node
    maps = {}

    def run(name, kind, samples, data=True, **more):
        image = bpy.data.images.new(name, ATLAS, ATLAS, float_buffer=True, is_data=True)
        node.image = image
        scene.cycles.samples = samples
        only(low, *made, active=low)
        bpy.ops.object.bake(type=kind, **more)
        px = np.empty(ATLAS * ATLAS * 4, np.float32)
        image.pixels.foreach_get(px)
        maps[name] = px.reshape(ATLAS, ATLAS, 4)[::-1, :, :3]
    run("normal", "NORMAL", 4, normal_space="TANGENT")
    run("roughness", "ROUGHNESS", 2)
    if scene.world is None:
        scene.world = bpy.data.worlds.new("World")
    scene.world.light_settings.distance = 0.35
    # (metals have no diffuse colour: they are baked as if they had none)
    metals = [x for x in bpy.data.materials if x.use_nodes and "Principled BSDF" in x.node_tree.nodes and x.node_tree.nodes["Principled BSDF"].inputs["Metallic"].default_value > 0.5]
    for x in metals:
        x.node_tree.nodes["Principled BSDF"].inputs["Metallic"].default_value = 0.0
    run("colour", "DIFFUSE", 8, pass_filter={"COLOR"})
    run("ao", "AO", 24)
    for x in bpy.data.materials:
        if x.use_nodes and "Principled BSDF" in x.node_tree.nodes:
            s = x.node_tree.nodes["Principled BSDF"].inputs["Roughness"]
            s.default_value = 1.0 if x in metals else 0.0
    run("metal", "ROUGHNESS", 1)
    ao = np.asarray(Image.fromarray((np.clip(maps["ao"][..., 0], 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(1.2)), np.float32) / 255
    os.makedirs(out, exist_ok=True)
    c = np.clip(maps["colour"], 0, 1)
    c = np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)
    orm = np.stack([ao, np.clip(maps["roughness"][..., 0], 0.05, 1), (maps["metal"][..., 0] > 0.5).astype(np.float32)], -1)
    for name, image, quality in (("man_albedo.jpg", c, 93), ("man_normal.jpg", np.clip(maps["normal"], 0, 1), 93), ("man_orm.jpg", orm, 90)):
        Image.fromarray((image * 255 + 0.5).astype(np.uint8)).save(os.path.join(out, name), quality=quality, subsampling=0)
        print("wrote", name)
    low.data.materials.clear()


def hold_rifle(bones):
    """The rifle (Poly Haven's bolt_action_rifle_7_62 without its scope) in his right hand, muzzle low; writes its maps."""
    from PIL import Image
    folder = haven("model", "bolt_action_rifle_7_62", ())
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=os.path.join(folder, "model.gltf"))
    new = [o for o in bpy.data.objects if o not in before]
    parts = [o for o in new if o.type == "MESH" and not any(k in o.name for k in ("scope", "wrap", "bullet"))]
    only(*parts)
    bpy.ops.object.parent_clear(type="CLEAR_KEEP_TRANSFORM")
    bpy.ops.object.join()
    rifle = bpy.context.view_layer.objects.active
    bpy.ops.object.transform_apply()
    for o in [o for o in bpy.data.objects if o not in before and o != rifle]:      # (joining has removed some of ``new``)
        bpy.data.objects.remove(o)
    fist = np.mean([bones[f"finger{k}-1.R"][0] for k in (2, 3, 4)] + [bones[f"finger{k}-2.R"][1] for k in (2, 3, 4)] + [bones[f"finger{k}-3.R"][1] for k in (2, 3, 4)], axis=0)
    along = np.array(RIFLE_AIM) / np.linalg.norm(RIFLE_AIM)
    top = np.array([0.25, 1.0, 0.4])                                # (the bolt's side looks up and forward)
    top -= along * (top @ along)
    top /= np.linalg.norm(top)
    turn = np.stack([along, np.cross(top, along), top], 1)
    p = np.empty(len(rifle.data.vertices) * 3, np.float32)
    rifle.data.vertices.foreach_get("co", p)
    p = (p.reshape(-1, 3) - np.array(RIFLE_GRIP)) @ turn.T + fist
    rifle.data.vertices.foreach_set("co", p.astype(np.float32).ravel())
    rifle.data.update()
    print("rifle", triangles(rifle), "triangles, muzzle %.2f m over the ground" % p[:, 2].min())
    out = os.path.join(ASSETS, "textures", "menu")
    for key, name in (("diff", "albedo"), ("nor_gl", "normal"), ("arm", "orm")):
        Image.open(os.path.join(folder, "textures", f"bolt_action_rifle_7_62_{key}_1k.jpg")).convert("RGB").save(os.path.join(out, f"rifle_{name}.jpg"), quality=92)
    return rifle


RIFLE_AIM, RIFLE_GRIP = (0.30, 0.40, -0.86), (-0.27, 0.0, -0.015)     # where the muzzle points, and the point of the rifle in his fist


def trim_hair(hair, bones):
    """Hair under the cap would stick through it: only what shows below its rim stays."""
    from PIL import Image
    import bmesh
    neck = bones["head"][0]
    bm = bmesh.new()
    bm.from_mesh(hair.data)
    bmesh.ops.delete(bm, geom=[f for f in bm.faces if f.calc_center_median().z > neck[2] + HAIR_TO], context="FACES")
    bm.to_mesh(hair.data)
    bm.free()
    picture = Image.open(os.path.join(human.FOLDER, "textures", "hair_short04.png")).convert("RGBA").resize((1024, 1024), Image.LANCZOS)
    a = np.asarray(picture, np.float32)
    a[..., :3] = np.clip(a[..., :3] * np.array([0.95, 0.78, 0.62]) + 4, 0, 255)
    Image.fromarray(a.astype(np.uint8)).save(os.path.join(ASSETS, "textures", "menu", "man_hair.png"), optimize=True)


HAIR_TO = 0.135


def game_material(name, **fields):
    path = os.path.join(ASSETS, "materials", "menu", name + ".material")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        json.dump({"version": 1, "mode": "Opaque", **fields}, f, indent=2)
        f.write("\n")
    m = bpy.data.materials.new(name)
    m["material"] = f"materials/menu/{name}.material"
    return m


def rig(low, bones):
    """Four bones and a 12 s loop: he breathes, shifts his weight a little and looks along the horizon."""
    scene = bpy.context.scene
    scene.render.fps = 30
    data = bpy.data.armatures.new("Man rig")
    arm = bpy.data.objects.new("Man rig", data)
    scene.collection.objects.link(arm)
    only(arm)
    bpy.ops.object.mode_set(mode="EDIT")
    neck = bones["neck02"][0]
    last = None
    spots = {"root": (0, 0, 0), "sway": (0, 0, 0.95), "chest": (0, bones["spine03"][0][1], 1.12), "head": tuple(neck)}
    for name, at in spots.items():
        b = data.edit_bones.new(name)
        b.head, b.tail = at, (at[0], at[1], at[2] + 0.2)
        b.parent, last = last, b
    bpy.ops.object.mode_set(mode="OBJECT")
    n = len(low.data.vertices)
    p = np.empty(n * 3, np.float32)
    low.data.vertices.foreach_get("co", p)
    p = p.reshape(-1, 3)
    step = lambda x, a, b: np.clip((x - a) / (b - a), 0, 1) ** 2 * (3 - 2 * np.clip((x - a) / (b - a), 0, 1))
    hand = np.abs(p[:, 0]) > 0.24                                    # (arms, hands and the rifle go with the chest)
    armed = np.where(hand & (p[:, 2] > 0.55), 1.0, 0.0)
    sway = step(p[:, 2], 0.05, 0.95)
    chest = np.maximum(step(p[:, 2], 1.02, 1.28), 0.0)
    chest = np.where(hand & (p[:, 2] < 1.28), np.maximum(chest, armed), chest)
    head = step(p[:, 2] + 0.25 * (np.hypot(p[:, 0] - neck[0], p[:, 1] - neck[1]) < 0.13), neck[2] + 0.245, neck[2] + 0.315) * step(-np.hypot(p[:, 0] - neck[0], p[:, 1] - neck[1] - 0.02), -0.17, -0.13)
    head *= p[:, 2] > neck[2] - 0.01
    w = {"head": head, "chest": (1 - head) * chest, "sway": (1 - head) * (1 - chest) * sway}
    w["root"] = 1 - sum(w.values())
    rifle = low.vertex_groups.get("rifle")
    held = {v.index for v in low.data.vertices for g in v.groups if rifle and g.group == rifle.index}
    if rifle:
        low.vertex_groups.remove(rifle)
    for v in held:
        for k in w:
            w[k][v] = float(k == "chest")
    for name, values in w.items():
        g = low.vertex_groups.new(name=name)
        for v in np.nonzero(values > 0.004)[0]:
            g.add([int(v)], float(values[v]), "REPLACE")
    low.parent = arm
    low.modifiers.new("Armature", "ARMATURE").object = arm
    only(arm)
    seconds = 12
    for f in range(0, seconds * 30 + 1, 6):
        t = 2 * math.pi * f / (seconds * 30)
        breath = 0.5 - 0.5 * math.cos(3 * t) + 0.12 * math.sin(6 * t)
        poses = arm.pose.bones
        for b in poses:
            b.rotation_mode = "XYZ"
        # (a bone's own axes: Y along it, up; X to his right... Z behind)
        poses["sway"].location = (0.006 * math.sin(t), 0.0, 0.003 * math.sin(2 * t + 1))
        poses["chest"].location = (0, 0.0045 * breath, 0)
        poses["chest"].rotation_euler = (math.radians(-0.9 * breath), math.radians(0.8 * math.sin(t + 0.7)), 0)
        poses["head"].rotation_euler = (math.radians(0.7 * breath + 1.2 * math.sin(2 * t)), math.radians(5.0 * math.sin(t) + 1.5 * math.sin(3 * t + 1)), 0)
        for name in ("sway", "chest"):
            poses[name].keyframe_insert("location", frame=f)
        for name in ("chest", "head"):
            poses[name].keyframe_insert("rotation_euler", frame=f)
    arm.animation_data.action.name = "Idle"
    scene.frame_start, scene.frame_end = 0, seconds * 30
    return arm


def main():
    args = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    args.add_argument("--again", action="store_true", help="simulate the clothes anew")
    args.add_argument("--sculpt", help="save the sculpt with his rifle as this .blend and stop")
    options = args.parse_args()
    bpy.ops.wm.read_factory_settings(use_empty=True)
    made, hair, bones = sculpt(options.again)
    print(len(made), "pieces,", sum(triangles(o) for o in made), "triangles")
    os.makedirs(os.path.join(ASSETS, "textures", "menu"), exist_ok=True)
    trim_hair(hair, bones)
    rifle = hold_rifle(bones)
    if options.sculpt:
        bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(options.sculpt))
        return
    low = light_mesh(made)
    print("light mesh", triangles(low), "triangles")
    bake(made, low, os.path.join(ASSETS, "textures", "menu"))
    maps = lambda n: {"albedo": f"textures/menu/{n}_albedo.jpg", "normal": f"textures/menu/{n}_normal.jpg", "metallicRoughness": f"textures/menu/{n}_orm.jpg",
                      "occlusion": f"textures/menu/{n}_orm.jpg", "roughness": 1.0, "metallic": 1.0, "normalStrength": 1.0}
    low.data.materials.append(game_material("man", **maps("man")))
    hair.data.materials.clear()
    hair.data.materials.append(game_material("man_hair", mode="Cutout", alphaCutoff=0.35, albedo="textures/menu/man_hair.png", roughness=0.55, metallic=0.0))
    rifle.data.materials.clear()
    rifle.data.materials.append(game_material("rifle", **maps("rifle")))
    rifle.data.polygons.foreach_set("material_index", np.zeros(len(rifle.data.polygons), np.int32))
    rifle.vertex_groups.new(name="rifle").add(range(len(rifle.data.vertices)), 1.0, "REPLACE")
    for o in (low, hair, rifle):
        o.data.uv_layers[0].name = "UVMap"
        while len(o.data.uv_layers) > 1:
            o.data.uv_layers.remove(o.data.uv_layers[-1])
    only(low, hair, rifle, active=low)
    bpy.ops.object.join()
    low.name = "Man"
    arm = rig(low, bones)
    only(low, arm, active=arm)
    path = os.path.join(ASSETS, "models", "menu", "man.gltf")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    bpy.ops.export_scene.gltf(filepath=path, export_format="GLTF_SEPARATE", use_selection=True, export_yup=True, export_tangents=True, export_normals=True,
                              export_materials="EXPORT", export_image_format="NONE", export_extras=True, export_animations=True, export_skins=True, export_vertex_color="NONE")
    print("wrote", path, triangles(low), "triangles")


if __name__ == "__main__":
    main()
