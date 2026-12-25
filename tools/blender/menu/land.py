#!/usr/bin/env python3
"""The valley of the main menu's scene: its heights, and the mountain and ranges behind them.

    python3 land.py [--preview FILE]

Writes ``terrain/menu_valley.png`` (the 1.5 km the scene's Terrain covers), ``models/menu/mountain.gltf`` and
``models/menu/ranges.gltf`` (what lies beyond it) with their textures. The scene is composed for one camera
(``layout.py``): everything here is placed by where it stands in that picture. Needs numpy, Pillow and ``bpy``.
"""
import argparse
import json
import math
import os
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "wildlife")]
import layout as L
from common import ASSETS, normal_map, save, smoothstep, srgb

SEED = 11


def fbm(x, z, size, seed, octaves=5, ridged=False, gain=0.5):
    """Noise at world points, features of ``size`` metres: about -1..1 (ridged: 0..1, crests at 1)."""
    out, weight, amp = np.zeros(np.broadcast(x, z).shape), 0.0, 1.0
    rng = np.random.default_rng(seed)
    for o in range(octaves):
        g = rng.random((256, 256)) * 2 - 1
        a = rng.uniform(0, 6.28)
        u = (np.cos(a) * x - np.sin(a) * z) / size * 2**o + rng.uniform(0, 256)
        v = (np.sin(a) * x + np.cos(a) * z) / size * 2**o + rng.uniform(0, 256)
        i, j = np.floor(u).astype(int), np.floor(v).astype(int)
        f, h = u - i, v - j
        f, h = f**3 * (f * (f * 6 - 15) + 10), h**3 * (h * (h * 6 - 15) + 10)
        n = (g[i % 256, j % 256] * (1 - f) + g[(i + 1) % 256, j % 256] * f) * (1 - h) + (g[i % 256, (j + 1) % 256] * (1 - f) + g[(i + 1) % 256, (j + 1) % 256] * f) * h
        out += amp * ((1 - np.abs(n) * 1.6) if ridged else n)
        weight += amp
        amp *= gain
    return out / weight


def river_distance(x, z):
    """Metres to the river's middle, and its half width there."""
    p = np.array([(q[0], q[1], q[2]) for q in L.river_points()])
    best, half = np.full(x.shape, 1e9), np.zeros(x.shape)
    # (finely divided: the nearest of its points is near enough)
    fine = []
    for a, b in zip(p, p[1:]):
        n = max(2, int(np.hypot(*(b - a)[:2]) / 12))
        fine += [a + (b - a) * k / n for k in range(n)]
    for q in np.array(fine):
        d = np.hypot(x - q[0], z - q[1])
        half = np.where(d < best, q[2] / 2, half)
        best = np.minimum(best, d)
    return best, half


def heights(x, z):
    """The land without the mountain: metres at world points."""
    d = np.hypot(x - L.EYE[0], z - L.EYE[2])
    h = L.VALLEY + 1.4 * fbm(x, z, 70, SEED)
    # Rolling ground: long swells cut by dry gullies, higher the further away they are, so that each shows over the last.
    swell = fbm(x, z, 210, SEED + 1, 4)
    gully = 1 - fbm(x + 25 * fbm(x, z, 120, SEED + 7, 2), z, 150, SEED + 6, 3, ridged=True)
    h += smoothstep(60, 480, d) * (L.SWELLS * np.maximum(swell + 0.12, -0.25) * 2.0 - 5.0 * np.clip(gully - 0.45, 0, 1))
    h += smoothstep(420, 1500, d) * (34 * np.maximum(fbm(x, z, 560, SEED + 2, 5), -0.15) + 5)
    h = L.RIVER_LEVEL + 1.4 + np.logaddexp(0, (h - L.RIVER_LEVEL - 1.4) * 1.5) / 1.5     # (nothing lies lower than its banks)
    # The river's flats.
    if np.ndim(x) == 2:
        away, half = river_distance(x, z)
        flat = 1 - smoothstep(half + 5, half + 34 + 0.05 * d, away)
        h = h * (1 - flat) + (L.RIVER_LEVEL + 1.3 + 0.5 * fbm(x, z, 30, SEED + 3)) * flat
    # The house's yard.
    yard = np.hypot(x - L.HOUSE[0], z - L.HOUSE[2])
    flat = 1 - smoothstep(20, 46, yard)
    h = h * (1 - flat) + L.HOUSE[1] * flat
    # The hill the camp is on: steep towards the valley, running on behind the camera.
    u, v = x - L.HILL[0], z - L.HILL[1]
    v = np.where(v > 0, v * 0.35, v)
    u = np.where(u < 0, u * 0.55, u)
    r = np.hypot(u, v) * (1 + 0.16 * fbm(x, z, 40, SEED + 4))
    top = L.CAMP_LEVEL + 0.5 * fbm(x, z, 14, SEED + 5) * smoothstep(3, 12, r) + 0.02 * np.clip(r, 0, 60)
    rise = 1 - smoothstep(L.HILL_FLAT, L.HILL_FOOT, r)
    rise = rise**1.15
    return h + (np.maximum(top, h) - h) * rise


def terrain():
    n = int(L.TERRAIN_SIZE) + 1
    a = np.linspace(-L.TERRAIN_SIZE / 2, L.TERRAIN_SIZE / 2, n)
    x, z = np.meshgrid(a, a)
    h = heights(x, z)
    lo, hi = L.HEIGHT_RANGE
    print("terrain %.1f .. %.1f m, under the man %.2f" % (h.min(), h.max(), h[int(round(L.MAN[2] - a[0])), int(round(L.MAN[0] - a[0]))]))
    assert lo < h.min() and h.max() < hi
    path = os.path.join(ASSETS, "terrain", "menu_valley.png")
    Image.fromarray(((h - lo) / (hi - lo) * 65535 + 0.5).astype(np.uint16)).save(path, optimize=True)
    print("wrote", path)
    return x, z, h


def erode(h, cell, drops, steps=70, seed=3):
    """Rain on a height grid: drops run downhill, take rock where they are fast and leave it where they slow down."""
    rng = np.random.default_rng(seed)
    n = h.shape[0]
    h = h.copy()
    for batch in range(max(1, drops // 40000)):
        p = rng.uniform(2, n - 4, (40000, 2))
        v, load, water = np.zeros((40000, 2)), np.zeros(40000), np.ones(40000)
        for _ in range(steps):
            i = p.astype(int)
            f = p - i
            a, b, c, d = h[i[:, 0], i[:, 1]], h[i[:, 0], i[:, 1] + 1], h[i[:, 0] + 1, i[:, 1]], h[i[:, 0] + 1, i[:, 1] + 1]
            g = np.stack([(c - a) * (1 - f[:, 1]) + (d - b) * f[:, 1], (b - a) * (1 - f[:, 0]) + (d - c) * f[:, 0]], 1) / cell
            old = (a * (1 - f[:, 1]) + b * f[:, 1]) * (1 - f[:, 0]) + (c * (1 - f[:, 1]) + d * f[:, 1]) * f[:, 0]
            v = v * 0.75 - g
            speed = np.linalg.norm(v, axis=1) + 1e-6
            q = np.clip(p + v / speed[:, None], 2, n - 4)
            j = q.astype(int)
            e = q - j
            new = (h[j[:, 0], j[:, 1]] * (1 - e[:, 1]) + h[j[:, 0], j[:, 1] + 1] * e[:, 1]) * (1 - e[:, 0]) + (
                h[j[:, 0] + 1, j[:, 1]] * (1 - e[:, 1]) + h[j[:, 0] + 1, j[:, 1] + 1] * e[:, 1]) * e[:, 0]
            fall = old - new
            can = np.clip(fall, 0, 3) * np.minimum(speed, 3) * water * 0.9
            move = np.where(fall < 0, -np.minimum(load, -fall), np.where(load > can, -(load - can) * 0.25, np.minimum((can - load) * 0.12, np.maximum(fall, 0) * 0.4)))
            for oy, ox, w in ((0, 0, (1 - f[:, 0]) * (1 - f[:, 1])), (0, 1, (1 - f[:, 0]) * f[:, 1]), (1, 0, f[:, 0] * (1 - f[:, 1])), (1, 1, f[:, 0] * f[:, 1])):
                np.add.at(h, (i[:, 0] + oy, i[:, 1] + ox), -move * w * 0.5)
            load += move
            water *= 0.975
            p = q
    return h


def mountain_heights(size, n):
    """The inselberg on a grid of ``size`` metres: granite, jointed in blocks, gullied slopes, a skirt of scree."""
    a = np.linspace(-size / 2, size / 2, n)
    x, z = np.meshgrid(a, a)
    wx, wz = x + 28 * fbm(x, z, 160, 21), z + 28 * fbm(x, z, 160, 22)
    peaks = L.MOUNTAIN_PEAKS                                  # (x, z, height, half width) m
    h = np.zeros_like(x)
    for px, pz, top, half in peaks:
        r = np.hypot((wx - px), (wz - pz) * 0.8) / half
        # Steep shoulders over a long concave foot.
        body = top * (0.62 * np.exp(-(r / 0.62) ** 2.4) + 0.38 * np.exp(-r * 1.25))
        h = np.maximum(h, body) + 0.10 * np.minimum(h, body)
    high = h / max(p[2] for p in peaks)
    h += (30 * high**0.8) * (fbm(wx, wz, 120, 23, 6, ridged=True) - 0.62)
    h = erode(h, size / (n - 1), 240000)
    # Bare domes and blocks where it is high and steep: cells with a rounded top each.
    for cell, amount, seed in ((46, 13.0, 31), (21, 6.0, 32), (10, 2.6, 33)):
        rng = np.random.default_rng(seed)
        jitter = rng.random((64, 64, 3))
        cx, cz = (wx * 0.9 + wz * 0.35) / cell, (wz * 0.9 - wx * 0.35) / cell
        near, second, lift = np.full(x.shape, 9.0), np.full(x.shape, 9.0), np.zeros(x.shape)
        for oy in (-1, 0, 1):
            for ox in (-1, 0, 1):
                iy, ix = np.floor(cz).astype(int) + oy, np.floor(cx).astype(int) + ox
                j = jitter[iy % 64, ix % 64]
                dist = np.hypot(cx - ix - j[..., 0], cz - iy - j[..., 1])
                closer = dist < near
                second = np.where(closer, near, np.minimum(second, dist))
                lift = np.where(closer, j[..., 2], lift)
                near = np.where(closer, dist, near)
        dome = np.clip(second - near, 0, 0.5) * 2
        dome = np.sqrt(np.clip(dome * (2 - dome), 0, 1)) * (0.45 + 0.75 * lift)
        where = smoothstep(0.24, 0.52, high + 0.12 * fbm(x, z, 60, seed + 5))
        h += amount * where * (dome - 0.45)
    h += 0.9 * fbm(x, z, 9, 41, 3)
    edge = 1 - smoothstep(0.36, 0.5, np.hypot(x, z) / size)
    return x, z, (h - 1.5) * edge - 4 * (1 - edge), high


def box_down(a, k):
    n = a.shape[0] // k
    return a[:n * k, :n * k].reshape(n, k, n, k).mean((1, 3))


def mesh_object(name, x, y, z, uv, material, normals=None):
    """A grid of world points as a Blender object: the game's x, y, z are Blender's x, z, -y."""
    import bpy
    rows, cols = x.shape
    i = np.arange(rows * cols).reshape(rows, cols)
    faces = np.stack([i[:-1, :-1], i[1:, :-1], i[1:, 1:], i[:-1, 1:]], -1).reshape(-1, 4)
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(np.stack([x, -z, y], -1).reshape(-1, 3).tolist(), [], faces.tolist())
    layer = mesh.uv_layers.new(name="UVMap")
    layer.data.foreach_set("uv", uv.reshape(-1, 2)[faces.ravel()].astype(np.float32).ravel())
    mesh.materials.append(material)
    mesh.polygons.foreach_set("use_smooth", np.ones(len(faces), bool))
    mesh.update()
    if sum(p.normal.z for p in mesh.polygons[:200]) < 0:
        mesh.flip_normals()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    return obj


def simplify(obj, ratio, name=None):
    """A copy of the object with ``ratio`` of its triangles."""
    import bpy
    copy = obj.copy()
    copy.data = obj.data.copy()
    if name:
        copy.name = copy.data.name = name
    bpy.context.scene.collection.objects.link(copy)
    d = copy.modifiers.new("fewer", "DECIMATE")
    d.ratio = ratio
    bpy.context.view_layer.objects.active = copy
    for o in bpy.context.scene.objects:
        o.select_set(o is copy)
    bpy.ops.object.modifier_apply(modifier=d.name)
    return copy


def export(name, objects):
    import bpy
    path = os.path.join(ASSETS, "models", "menu", name + ".gltf")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    for o in bpy.context.scene.objects:
        o.select_set(o in objects)
    bpy.context.view_layer.objects.active = objects[0]
    bpy.ops.export_scene.gltf(filepath=path, export_format="GLTF_SEPARATE", use_selection=True, export_yup=True, export_tangents=True, export_normals=True,
                              export_materials="EXPORT", export_image_format="NONE", export_extras=True, export_animations=False, export_vertex_color="NONE")
    for o in objects:
        o.data.calc_loop_triangles()
        print(o.name, len(o.data.loop_triangles), "triangles")


def material(name, **fields):
    import bpy
    m = bpy.data.materials.new(name)
    m["material"] = f"materials/menu/{name}.material"
    path = os.path.join(ASSETS, "materials", "menu", name + ".material")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        json.dump({"version": 1, "mode": "Opaque", "roughness": 0.95, "metallic": 0.0, "normalStrength": 1.0, **fields}, f, indent=2)
        f.write("\n")
    return m


def rock_and_scrub(x, z, slope, hollow, high, scale=1.0):
    """What the land looks like from far off, linear colour: scrub on what is flat, bare rock on what is steep."""
    n = fbm(x, z, 55 * scale, 51)[..., None]
    grass = np.array([0.150, 0.105, 0.045]) * (1 + 0.25 * n)
    dots = smoothstep(0.10, 0.34, fbm(x, z, 17 * scale, 52, 3) + 0.25 * fbm(x, z, 90 * scale, 53, 2))[..., None]
    ground = grass * (1 - 0.72 * dots) + np.array([0.030, 0.036, 0.014]) * 0.72 * dots
    streak = fbm(x, z, 14 * scale, 54, 4)[..., None]
    rock = np.array([0.255, 0.180, 0.130]) * (1 + 0.30 * streak + 0.15 * n)
    bare = smoothstep(0.55, 0.95, slope + 0.5 * (high - 0.35) + 0.20 * streak[..., 0])[..., None]
    c = ground * (1 - bare) + rock * bare
    return np.clip(c * (1 - 0.55 * np.clip(hollow, 0, 1))[..., None], 0.005, 1)


def hollows(h, cell):
    """How deep in a cleft each point lies, 0..1 (its height against its surroundings')."""
    out = np.zeros_like(h)
    for k in (3, 8, 20):
        pad = np.pad(h, k, mode="edge")
        c = np.cumsum(np.cumsum(np.pad(pad, ((1, 0), (1, 0))), 0), 1)
        w = 2 * k + 1
        mean = (c[w:, w:] - c[:-w, w:] - c[w:, :-w] + c[:-w, :-w]) / w**2
        out += np.clip((mean - h) / (k * cell * 0.45), 0, 1) / 3 * 1.6
    return out


def mountain():
    size, n = L.MOUNTAIN_SIZE, 1025
    x, z, h, high = mountain_heights(size, n)
    cell = size / (n - 1)
    gz, gx = np.gradient(h, cell)
    slope = np.hypot(gx, gz)
    colour = rock_and_scrub(x, z, slope, hollows(h, cell), high)
    folder = os.path.join(ASSETS, "textures", "menu")
    save(os.path.join(folder, "mountain_albedo.jpg"), srgb(colour[:-1, :-1]))
    # The mesh has every fourth height; the map holds what that leaves out.
    k = 4
    coarse = h[::k, ::k]
    t = np.arange(n) / k
    i = np.clip(t.astype(int), 0, coarse.shape[0] - 2)
    f = t - i
    rows = coarse[i] * (1 - f)[:, None] + coarse[i + 1] * f[:, None]
    smooth = rows[:, i] * (1 - f)[None] + rows[:, i + 1] * f[None]
    save(os.path.join(folder, "mountain_normal.jpg"), normal_map((h - smooth)[:-1, :-1], (cell, cell)))
    m = material("mountain", albedo="textures/menu/mountain_albedo.jpg", normal="textures/menu/mountain_normal.jpg")
    xx, zz = x[::k, ::k], z[::k, ::k]
    uv = np.stack([xx / size + 0.5, 0.5 - zz / size], -1)
    full = mesh_object("mountain_full", xx, coarse, zz, uv, m)
    export("mountain", [simplify(full, 0.42, "mountain_LOD0"), simplify(full, 0.10, "mountain_LOD1")])
    return h


def ranges():
    """The plain from the terrain's edge on, and the ranges on the horizon: a sheet round the camera, thin where it is near."""
    around = np.radians(np.linspace(-L.RANGES_TO_SIDE, L.RANGES_TO_SIDE, 1100))
    r = L.RANGES_FROM * (L.RANGES_TO / L.RANGES_FROM) ** np.linspace(0, 1, 260)
    rr, aa = np.meshgrid(r, around, indexing="ij")
    x, z = L.EYE[0] + rr * np.sin(aa), L.EYE[2] - rr * np.cos(aa)
    h = heights(x, z)
    half = L.TERRAIN_SIZE / 2
    inside = np.minimum(half - np.abs(x), half - np.abs(z))        # m inside the terrain's edge
    h -= 7 * smoothstep(5, 60, inside)
    tops = np.zeros_like(h)
    for at, deep, high, size, seed in L.RANGES:                    # (distance, half depth, height, feature size)
        wall = np.exp(-((rr - at * (1 + 0.10 * fbm(np.sin(aa) * 4000, np.cos(aa) * 4000, 1500, seed + 1))) / deep) ** 2)
        # Its skyline: summits and saddles, sharp along the top; below it spurs and gullies.
        along = aa * at
        crest = 0.30 + 0.70 * np.clip(0.5 + 1.1 * fbm(along, rr * 0.3, size * 1.5, seed, 3), 0, 1.2) * (0.45 + 0.75 * fbm(along, rr * 0.4, size * 0.6, seed + 3, 4, ridged=True))
        folds = fbm(x, z, size * 0.5, seed + 2, 6, ridged=True, gain=0.55) - 0.55
        tops = np.maximum(tops, high * wall * (crest + 0.5 * folds))
    h += tops
    dr, da = np.gradient(h)
    slope = np.hypot(dr / np.gradient(rr, axis=0), da / (rr * (around[1] - around[0])))
    colour = rock_and_scrub(x, z, slope * 1.6, np.zeros_like(h), tops / 260, 2.2)
    folder = os.path.join(ASSETS, "textures", "menu")
    save(os.path.join(folder, "ranges_albedo.jpg"), srgb(colour[::-1]))
    m = material("ranges", albedo="textures/menu/ranges_albedo.jpg")
    uv = np.stack(np.meshgrid(np.linspace(0, 1, len(around)), np.linspace(0, 1, len(r))), -1)
    full = mesh_object("ranges_full", x, h, z, uv, m)
    export("ranges", [simplify(full, 0.18, "ranges_LOD0")])


def main():
    args = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    args.add_argument("--only", choices=("terrain", "mountain", "ranges"))
    args.add_argument("--preview", help="a shaded picture of the terrain")
    options = args.parse_args()
    import bpy
    bpy.ops.wm.read_factory_settings(use_empty=True)
    if options.only in (None, "terrain"):
        x, z, h = terrain()
        if options.preview:
            gz, gx = np.gradient(h)
            Image.fromarray((np.clip(0.55 - 0.9 * gx + 0.5 * gz, 0, 1) * 255).astype(np.uint8)).save(options.preview)
    if options.only in (None, "mountain"):
        h = mountain()
        if options.preview:
            gz, gx = np.gradient(h, L.MOUNTAIN_SIZE / (h.shape[0] - 1))
            Image.fromarray((np.clip(0.5 - 0.45 * gx + 0.2 * gz, 0, 1) * 255).astype(np.uint8)).save(options.preview.replace(".", "_mountain."))
    if options.only in (None, "ranges"):
        ranges()


if __name__ == "__main__":
    main()
