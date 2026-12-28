#!/usr/bin/env python3
"""The camp on the hill of the menu's scene: ``models/menu/leanto.gltf``, ``camp_chair.gltf``, the lantern's flame, a bedroll, a rope and a map.

    python3 camp.py

A lean-to of poles and rusty iron with torn cloth hung from it, and a folding canvas chair, built from the village kit
(tools/blender/village/kit.py: its trim sheet and iron) and one cloth (rough_linen, Poly Haven, CC0). Needs ``bpy``.
"""
import argparse
import json
import math
import os
import random
import sys

import bpy
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [os.path.join(HERE, "..", "village")]
import kit
sys.path[:0] = [HERE, os.path.join(HERE, "..", "wildlife")]
from common import ASSETS

CLOTH, FLAME, MAP = "menu_cloth", "lantern_flame", "camp_map"


def cloth_maps():
    from man import haven
    folder = haven("texture", "rough_linen", ("Diffuse", "nor_gl", "arm"))
    out = os.path.join(ASSETS, "textures", "menu")
    os.makedirs(out, exist_ok=True)
    rng = np.random.default_rng(3)
    a = np.asarray(Image.open(os.path.join(folder, "Diffuse.jpg")).convert("RGB"), np.float32) / 255
    a = np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)
    grey = a @ (0.2126, 0.7152, 0.0722)
    grey /= grey.mean()
    # Stains: soft noise that tiles.
    stain = np.zeros_like(grey)
    for cells, weight in ((3, 0.5), (7, 0.3), (17, 0.2)):
        g = rng.random((cells, cells))
        big = Image.fromarray((np.tile(g, (3, 3)) * 255).astype(np.uint8)).resize((grey.shape[1] * 3, grey.shape[0] * 3), Image.BICUBIC)
        n = grey.shape
        stain += weight * np.asarray(big, np.float32)[n[0]:2 * n[0], n[1]:2 * n[1]] / 255
    s = np.clip((stain - 0.35) / 0.3, 0, 1)[..., None]
    c = grey[..., None] * (np.array([0.100, 0.080, 0.052]) * (1 - s) + np.array([0.200, 0.163, 0.112]) * s)
    c = np.clip(c, 0, 1)
    c = np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)
    Image.fromarray((c * 255).astype(np.uint8)).save(os.path.join(out, "cloth_albedo.jpg"), quality=92)
    Image.open(os.path.join(folder, "nor_gl.jpg")).convert("RGB").save(os.path.join(out, "cloth_normal.jpg"), quality=92)
    path = os.path.join(ASSETS, "materials", "menu", CLOTH + ".material")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        json.dump({"version": 1, "mode": "Cutout", "alphaCutoff": 0.0, "albedo": "textures/menu/cloth_albedo.jpg", "normal": "textures/menu/cloth_normal.jpg", "roughness": 0.92,
                   "metallic": 0.0, "normalStrength": 1.0, "translucency": 0.35, "translucencyColor": [1.0, 0.85, 0.65],
                   "vertexColorWeight": 0.0}, f, indent=2)
        f.write("\n")


def hang(m, a, b, drop, rng, folds=6, depth=0.05, torn=0.3, cell=0.03, slack=0.05):
    """A torn sheet hung along ``a`` -> ``b``: it falls in folds; its lower edge is ragged and it has split into strips."""
    a, b = np.array(a, float), np.array(b, float)
    length = np.linalg.norm(b - a)
    x = (b - a) / length
    out = np.array([x[1], -x[0], 0.0])
    out /= np.linalg.norm(out)
    nu, nv = int(length / cell), int(drop / cell)
    seed = rng.uniform(0, 50)

    # How far down each thread reaches, and where the cloth has split into strips: (column, from how far down).
    reach = [1 - torn * min(1, max(0, 0.45 + 1.6 * kit.fbm(i / nu * length, 0.3, seed + 8, 0.22, 5) + 0.5 * kit.fbm(i / nu * length, 0.1, seed + 9, 0.05, 2))) for i in range(nu + 1)]
    splits = {rng.randrange(2, nu - 2): rng.uniform(0.35, 0.85) for _ in range(int(length / 0.16))}

    def point(i, j, side=0):
        u, v = i / nu, j / nv * reach[i]
        f = 2 * math.pi * folds * (u + 0.05 * kit.fbm(u * 3, v, seed, 0.6))
        way = depth * (0.35 + 0.65 * v) * (math.sin(f) + 0.3 * math.sin(2.3 * f + seed)) + 0.05 * v * kit.fbm(u * length, v * drop, seed + 3, 0.5)
        sag = slack * (1 - (2 * ((u * 4) % 1) - 1) ** 2) * (1 - v)
        gape = 0.0
        if i in splits and v > splits[i]:                       # (the two lips of a split hang apart)
            gape = side * (0.008 + 0.05 * (v - splits[i]))
            way += side * 0.03 * (v - splits[i]) * math.sin(seed + i)
        p = a + x * (length * u + 0.02 * math.cos(f) * v + gape) + out * way
        return p + np.array([0, 0, -drop * v - sag])

    for i in range(nu):
        for j in range(nv):
            corners = [(i, j, 1), (i, j + 1, 1), (i + 1, j + 1, -1), (i + 1, j, -1)]
            m.face(CLOTH, [point(*c) for c in corners], [(c[0] / nu * length * 1.6 + seed, -c[1] / nv * reach[c[0]] * drop * 1.6) for c in corners], None, True)


def pole(m, a, b, rng, width=0.10):
    m.beam(a, b, width, width * rng.uniform(0.85, 1.05), "beam", rng, up=(0.2, 1, 0), dirt=0.25, ground=0.0)


def leanto():
    """Origin: the foot of its near right post. X right, Y into the picture; the roof falls to the right."""
    m, rng = kit.Mesh(), random.Random(7)
    low, high, wide, deep = 1.98, 2.72, 2.9, 2.3
    slope = (high - low) / wide
    for x, y, top in ((0, 0, low), (0, deep, low), (-wide, 0, high), (-wide, deep, high)):
        pole(m, (x, y, -0.5), (x + rng.uniform(-0.03, 0.03), y, top), rng, 0.115 if x == 0 else 0.10)
    for x, z in ((0.0, low), (-wide / 2, (low + high) / 2), (-wide, high)):         # along the picture's depth, and the rafters across
        m.beam((x, -0.35, z + 0.05), (x, deep + 0.35, z + 0.05), 0.09, 0.10, "beam", rng, dirt=0.3)
    for y in (-0.12, 0.75, 1.6, deep + 0.12):
        m.beam((0.38, y, low + 0.14 - 0.38 * slope), (-wide - 0.25, y, high + 0.14 + 0.25 * slope), 0.06, 0.08, "beam", rng, dirt=0.3)
    # A brace at the front post, and one shelf rail.
    m.beam((0.0, 0.03, 1.35), (-0.62, 0.03, low + 0.10), 0.05, 0.07, "beam", rng, up=(0, 1, 0))
    m.beam((-wide, deep, 0.95), (0.0, deep, 0.98), 0.06, 0.08, "planks", rng)
    down = np.array([1.0, 0.0, -slope])
    down /= np.linalg.norm(down)
    for k in range(4):
        m.sheet((-wide - 0.32 + rng.uniform(-0.05, 0.05), -0.42 + 0.80 * k, high + 0.20 + 0.32 * slope + 0.011 * (k % 2)), (0, 1, 0), down, 0.88, (wide + 0.78) / down[0] + rng.uniform(-0.12, 0.10),
                rng, metres=4.0, ridges=52, amplitude=0.011, bend=0.10 if k == 1 else 0.03)
    # What hangs from it: a windbreak at the back, a rag on the front beam, one by the post.
    hang(m, (-wide + 0.05, deep - 0.06, 2.45), (-0.95, deep - 0.06, 2.12), 1.95, rng, 7, 0.05, 0.30)
    hang(m, (-1.75, -0.06, 2.42), (-0.55, -0.06, 2.10), 1.70, rng, 5, 0.06, 0.42)
    hang(m, (-0.60, 0.02, 2.08), (-0.16, 0.02, 1.98), 0.75, rng, 3, 0.05, 0.55)
    # Lashings.
    for x, y, z in ((0, 0, low - 0.02), (0, deep, low - 0.02), (-wide, 0, high - 0.02)):
        for k in range(4):
            t = np.linspace(0, 2 * math.pi, 9)
            m.tube([(x + 0.072 * math.cos(q), y + 0.072 * math.sin(q), z - 0.018 * k) for q in t], 0.008, "beam", 5, caps=False)
    return m


def chair():
    """A folding chair: crossed legs, canvas seat and back. It faces -Y."""
    m, rng = kit.Mesh(), random.Random(3)
    for x in (-0.27, 0.27):
        m.beam((x, -0.24, 0.0), (x, 0.22, 0.46), 0.022, 0.036, "beam", rng, up=(0, 0.7, 0.7), dirt=0.3)
        m.beam((x * 0.93, 0.26, 0.0), (x * 0.93, -0.22, 0.46), 0.022, 0.036, "beam", rng, up=(0, -0.7, 0.7), dirt=0.3)
        m.beam((x, 0.18, 0.40), (x, 0.34, 0.92), 0.022, 0.036, "beam", rng, up=(0, 1, 0), dirt=0.2)
        m.beam((x, -0.26, 0.66), (x, 0.26, 0.68), 0.045, 0.022, "beam", rng, dirt=0.2)
        m.beam((x, -0.22, 0.45), (x, -0.22, 0.66), 0.022, 0.03, "beam", rng, dirt=0.2)
    for y in (-0.22, 0.22):
        m.beam((-0.28, y, 0.46), (0.28, y, 0.46), 0.03, 0.03, "beam", rng)

    def cloth(corner, right, up, sag):
        n = 10
        right, up, corner = (np.array(v, float) for v in (right, up, corner))
        normal = np.cross(right, up)
        normal /= np.linalg.norm(normal)
        p = lambda i, j: corner + right * i / n + up * j / n - normal * sag * (1 - (2 * i / n - 1) ** 2)
        for i in range(n):
            for j in range(n):
                q = [(i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1)]
                m.face(CLOTH, [p(*c) for c in q], [(c[0] / n * 0.8, c[1] / n * 0.7) for c in q], None, True)
    cloth((-0.27, -0.22, 0.475), (0.54, 0, 0), (0, 0.44, 0), 0.05)
    cloth((-0.27, 0.235, 0.60), (0.54, 0, 0), (0, 0.10, 0.32), 0.035)
    return m


def flame():
    """The lantern's flame: a drop of light 4 cm tall on its wick."""
    m, rings = kit.Mesh(), ((0.0, 0.003), (0.006, 0.007), (0.014, 0.0085), (0.024, 0.006), (0.034, 0.0025), (0.042, 0.0003))
    ring = lambda k, i: (rings[k][1] * math.cos(i * math.tau / 8), rings[k][1] * math.sin(i * math.tau / 8), rings[k][0])
    for k in range(len(rings) - 1):
        for i in range(8):
            m.face(FLAME, [ring(k, i), ring(k, i + 1), ring(k + 1, i + 1), ring(k + 1, i)], [(0, 0), (1, 0), (1, 1), (0, 1)], None, True)
    return m


def bedroll():
    """A blanket rolled up and tied twice, lying along X on the ground: 0.62 m wide."""
    m, turns, wide = kit.Mesh(), 4.5, 0.31
    n = int(turns * 22)

    def spiral(i, layer=0.0):
        t = i / n
        a = t * turns * math.tau
        r = 0.022 + 0.078 * t + layer
        return r * math.cos(a) * 1.06, 0.098 + r * math.sin(a) * 0.94
    along = [-wide + 2 * wide * k / 14 for k in range(15)]
    slack = lambda x: 1 + 0.05 * math.sin(11 * x) - 0.10 * sum(math.exp(-((x - s) / 0.03) ** 2) for s in (-0.17, 0.16))
    for i in range(n - 44, n):                                         # (only the outer turns show from the side)
        for x0, x1 in zip(along, along[1:]):
            c = [(x, *spiral(j)) for x, j in ((x0, i), (x1, i), (x1, i + 1), (x0, i + 1))]
            m.face(CLOTH, [(x, y * slack(x), 0.098 + (z - 0.098) * slack(x)) for x, y, z in c], [(x * 1.7, j / 22 * 0.9) for x, j in ((x0, i), (x1, i), (x1, i + 1), (x0, i + 1))], None, True)
    for x in (-wide, wide):                                            # its ends: the roll seen edge on
        for i in range(n - 22):
            c = [(x, *spiral(j, w)) for j, w in ((i, 0.0), (i + 1, 0.0), (i + 1, 0.013), (i, 0.013))]
            m.face(CLOTH, c, [(j / 22 * 0.9, w * 8) for j, w in ((i, 0), (i + 1, 0), (i + 1, 1 / 8), (i, 1 / 8))], None, True)
    for x in (-0.17, 0.16):
        ring = [(x + 0.004 * math.sin(3 * a), 0.095 * math.cos(a), 0.098 + 0.088 * math.sin(a)) for a in np.linspace(0, math.tau, 25)]
        m.tube(ring, 0.006, "beam", 6, caps=False)
        m.tube([ring[6], (x + 0.02, 0.03, 0.195), (x + 0.05, 0.075, 0.165), (x + 0.045, 0.105, 0.11)], 0.005, "beam", 6)
    return m


def rope():
    """A coil of rope, 0.34 m across, thrown down flat; one end trails off."""
    m, rng = kit.Mesh(), random.Random(11)
    points = []
    for k in range(7 * 20):
        a, t = k / 20 * math.tau, k / 140
        r = 0.135 + 0.022 * math.sin(2.7 * t * math.tau) + rng.uniform(-0.003, 0.003)
        points.append((r * math.cos(a), r * 0.92 * math.sin(a), 0.011 + 0.052 * t + 0.006 * math.sin(3 * a + 5 * t)))
    points += [(0.17, 0.02, 0.05), (0.21, 0.07, 0.02), (0.24, 0.14, 0.010), (0.21, 0.22, 0.010), (0.25, 0.28, 0.010)]
    m.tube(points, 0.0095, "planks", 7)
    return m


def map_picture():
    """The map's sheet: an invented stretch of hills and a river, folded many times, without a name on it."""
    rng = np.random.default_rng(21)
    h, w = 512, 768
    y, x = np.mgrid[0:h, 0:w]
    land = np.zeros((h, w))
    for cells, weight in ((3, 1.0), (6, 0.5), (13, 0.2)):
        g = (rng.random((cells, cells + 2)) * 255).astype(np.uint8)
        land += weight * np.asarray(Image.fromarray(g).resize((w, h), Image.BICUBIC), np.float32) / 255
    slope = np.hypot(*np.gradient(land)) + 1e-5
    lines = np.clip(1.2 - np.abs((land * 14 + 0.5) % 1 - 0.5) / (slope * 14), 0, 1)
    paper = np.ones((h, w, 3)) * (0.80, 0.72, 0.55)
    paper = np.where((land > np.quantile(land, 0.62))[..., None], paper * (0.96, 0.90, 0.80), paper)
    paper = np.where((land < np.quantile(land, 0.25))[..., None], paper * (0.86, 0.94, 0.80), paper)
    paper *= 1 - lines[..., None] * np.array([0.25, 0.42, 0.55])
    river = np.abs(y - (h * 0.55 + 70 * np.sin(x / 95.0) + 26 * np.sin(x / 31.0 + 1)))
    paper = np.where((river < 5)[..., None], (0.36, 0.50, 0.58), paper)
    road = np.abs(x - (w * 0.42 + 60 * np.sin(y / 80.0)))
    paper = np.where(((road < 2.2) & (y % 22 < 15))[..., None], (0.50, 0.20, 0.13), paper)
    grid = np.minimum(x % 96, y % 96) < 1.0
    paper = np.where(grid[..., None], paper * 0.86, paper)
    edge = np.minimum.reduce([x, y, w - 1 - x, h - 1 - y])
    paper = np.where((edge < 22)[..., None], (0.82, 0.75, 0.60), paper)
    for at, across in ((w / 4, x), (w / 2, x), (3 * w / 4, x), (h / 2, y)):       # creases, worn pale and dirty beside
        d = np.abs(across - at)
        paper = paper * (1 - 0.16 * np.exp(-d / 9.0))[..., None] + 0.20 * (d < 1.3)[..., None]
    paper *= (0.86 + 0.14 * np.asarray(Image.fromarray((rng.random((9, 13)) * 255).astype(np.uint8)).resize((w, h), Image.BICUBIC), np.float32) / 255)[..., None]
    Image.fromarray((np.clip(paper, 0, 1) * 255).astype(np.uint8)).save(os.path.join(ASSETS, "textures", "menu", MAP + ".jpg"), quality=90)
    with open(os.path.join(ASSETS, "materials", "menu", MAP + ".material"), "w") as f:
        json.dump({"version": 1, "mode": "Cutout", "alphaCutoff": 0.0, "albedo": f"textures/menu/{MAP}.jpg", "roughness": 0.85, "metallic": 0.0, "translucency": 0.2,
                   "translucencyColor": [1.0, 0.9, 0.7], "vertexColorWeight": 0.0}, f, indent=2)
        f.write("\n")


def map_sheet():
    """An unfolded map, 0.60 x 0.40 m, lying down; its creases stand up a little and two corners curl."""
    m, nx, ny = kit.Mesh(), 24, 16

    def point(i, j):
        u, v = i / nx, j / ny
        z = 0.004 + 0.010 * (1 - abs((u * 4) % 2 - 1)) + 0.006 * (1 - abs(2 * v - 1))
        z += 0.10 * max(0.0, u + v - 1.70) ** 1.5 * 3 + 0.08 * max(0.0, (1 - u) + (1 - v) - 1.76) ** 1.5 * 3
        return (0.60 * (u - 0.5), 0.40 * (v - 0.5), z)
    for i in range(nx):
        for j in range(ny):
            q = [(i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1)]
            m.face(MAP, [point(*c) for c in q], [(c[0] / nx, c[1] / ny) for c in q], None, True)
    return m


def main():
    args = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    args.parse_args()
    cloth_maps()
    map_picture()
    files = {CLOTH: f"materials/menu/{CLOTH}.material", "village_trim": "materials/village/village_trim_dark.material",
             "village_roof_rust": "materials/village/village_roof_rust.material", FLAME: f"materials/menu/{FLAME}.material", MAP: f"materials/menu/{MAP}.material"}
    with open(os.path.join(ASSETS, "materials", "menu", FLAME + ".material"), "w") as f:
        json.dump({"version": 1, "roughness": 1.0, "metallic": 0.0, "baseColor": [1.0, 0.8, 0.5, 1.0], "emissive": [1.0, 0.55, 0.18], "emissiveIntensity": 60.0,
                   "vertexColorWeight": 0.0}, f, indent=2)
        f.write("\n")
    os.makedirs(os.path.join(ASSETS, "models", "menu"), exist_ok=True)
    for name, make in (("leanto", leanto), ("camp_chair", chair), (FLAME, flame), ("bedroll", bedroll), ("rope_coil", rope), (MAP, map_sheet)):
        bpy.ops.wm.read_factory_settings(use_empty=True)
        obj = kit.build(make(), name)
        print(name, len(obj.data.polygons), "triangles, open %.2f" % kit.bake_occlusion(obj, samples=32))
        kit.export(obj, os.path.join(ASSETS, "models", "menu", name + ".gltf"), files)


if __name__ == "__main__":
    main()
