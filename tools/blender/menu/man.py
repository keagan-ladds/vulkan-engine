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
    # (sun and rain: big faded areas, and runs down from them)
    tall = n.new("ShaderNodeMapping")
    tall.inputs["Scale"].default_value = (1.0, 1.0, 0.22)
    link(where, tall.inputs[0])
    runs = n.new("ShaderNodeTexNoise")
    runs.inputs["Scale"].default_value, runs.inputs["Detail"].default_value = 16.0, 6
    link(tall.outputs[0], runs.inputs["Vector"])
    base = mix("MULTIPLY", mottle * 0.7, base, mix("MIX", ramp(runs.outputs[0], 0.42, 0.62), (0.70, 0.66, 0.62), (1.12, 1.12, 1.10)))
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
def crumple(p, normal, seed, amount, size, stretch=(1.0, 1.0, 0.62)):
    """Folds along the normals: creased noise, longest along the axis ``stretch`` is smallest on."""
    out = p.copy()
    for i, (q, n) in enumerate(zip(p, normal)):
        v = Vector((q[0] / size * stretch[0] + seed * 7.1, q[1] / size * stretch[1], q[2] / size * stretch[2]))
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


def simulate(obj, hold, extra, pressure=0.0, frames=45, bending=0.4, mass=0.25, against=()):
    """Let a piece settle as cloth. hold: how firmly each point stays put (0..1). extra: spare cloth, as a share of its
    size, which is what makes the folds. pressure: how hard its filling pushes out. against: what it lies on."""
    scene = bpy.context.scene
    group = obj.vertex_groups.new(name="pin")
    for v in np.nonzero(hold > 0.01)[0]:
        group.add([int(v)], float(hold[v]), "REPLACE")
    for o in against:
        o.modifiers.new("Collision", "COLLISION")
        o.collision.thickness_outer, o.collision.cloth_friction = 0.002, 15
    m = obj.modifiers.new("Cloth", "CLOTH")
    s, c = m.settings, m.collision_settings
    s.quality, s.mass, s.air_damping = 7, mass, 3.0
    s.tension_stiffness = s.compression_stiffness = 25
    s.shear_stiffness, s.bending_stiffness, s.bending_damping = 8, bending, 0.4
    s.vertex_group_mass, s.shrink_min = "pin", -extra
    if pressure:
        s.use_pressure, s.uniform_pressure_force = True, pressure
    c.use_collision, c.collision_quality, c.distance_min, c.use_self_collision = bool(against), 3, 0.003, False
    m.point_cache.frame_start, m.point_cache.frame_end = 1, frames
    scene.frame_start, scene.frame_end = 1, frames
    for f in range(1, frames + 1):
        scene.frame_set(f)
    after = B.points_of(obj)
    obj.modifiers.remove(m)
    obj.vertex_groups.clear()
    for o in against:
        o.modifiers.remove(o.modifiers["Collision"])
    scene.frame_set(1)
    obj.data.vertices.foreach_set("co", after.astype(np.float32).ravel())
    obj.data.update()
    return after


def stuffed(made, name, centre, size, material, axes, square=4.6, n=30, seed=0, target=600, taper=0.0, sag=0.0, extra=0.06, pressure=2.0, cinch=(), piping=None):
    """A bag of cloth with something in it: a pillow whose back is sewn on and whose front hangs, bulges and creases.

    cinch: where straps press into its front, (across, half width) in metres. piping: a material for the cord along its front edge.
    """
    obj = pillow(name, centre, size, material, axes, square, n, 0.0, seed=seed, target=target, taper=taper, sag=sag)
    p = B.points_of(obj)
    local = (p - centre) @ axes
    hold = np.clip((-local[:, 1] / size[1] - 0.30) / 0.12, 0, 1)
    for a, w in cinch:
        k = np.clip(1.6 - np.abs(local[:, 0] - a) / w, 0, 1) * (local[:, 1] > 0)
        local[:, 1] -= 0.016 * k
        hold = np.maximum(hold, 0.9 * k)
    # (Uneven filling: the cloth starts off lumpy, and creases where there is too much of it.)
    lumps = np.array([noise.noise(Vector(q / 0.07) + Vector((seed * 3.7, 0, 0))) for q in local])
    local += 0.006 * lumps[:, None] * local / np.linalg.norm(local, axis=1)[:, None] * (1 - hold)[:, None]
    obj.data.vertices.foreach_set("co", (local @ axes.T + centre).astype(np.float32).ravel())
    p = simulate(obj, hold, extra, pressure)
    made.append(obj)
    if piping:
        # The seam round the front: where the box the bag was made from had its front edges.
        g = 0.93 * np.stack([np.cos(t := np.linspace(0, 2 * math.pi, 72, endpoint=False)), np.sin(t)], 1)
        g /= np.maximum(np.abs(g) ** 12 @ (1, 1), 1e-9)[:, None] ** (1 / 12) * 1.0
        tree = BVHTree.FromPolygons([Vector(q) for q in p], [list(f.vertices) for f in obj.data.polygons])
        path, out = [], []
        for a, c in g:
            way = axes @ np.array([a * size[0], 0.9 * size[1], c * size[2]])
            start = centre + axes @ np.array([a * size[0] * 0.62, 0.42 * size[1], c * size[2] * 0.62])
            hit = tree.find_nearest(Vector(start))[0]
            path.append(np.array(hit))
            out.append(way / np.linalg.norm(way))
        path = np.array(path)
        for _ in range(2):
            path = 0.5 * path + 0.25 * (np.roll(path, 1, 0) + np.roll(path, -1, 0))
        made.append(ribbon(name + " piping", path + np.array(out) * 0.001, np.array(out), 0.007, 0.0035, piping, closed=True, target=150))
    return obj


def sheet(made, name, rows, material, against=None, hold=None, extra=0.05, thick=0.004, target=400, edge=None, frames=40):
    """A flap: a grid of points (rows x columns x 3) that hangs over ``against``, with a bound edge. hold(i, j) in 0..1 of each."""
    rows = np.asarray(rows, float)
    h, w = rows.shape[:2]
    faces = [(i * w + j, i * w + j + 1, (i + 1) * w + j + 1, (i + 1) * w + j) for i in range(h - 1) for j in range(w - 1)]
    obj = B.mesh_object(name, rows.reshape(-1, 3), faces)
    obj.data.materials.append(material)
    obj["target"] = target
    p = rows.reshape(-1, 3)
    if hold is not None:
        i, j = np.meshgrid(np.linspace(0, 1, h), np.linspace(0, 1, w), indexing="ij")
        p = simulate(obj, hold(i, j).ravel(), extra, frames=frames, against=against or ())
    grid = p.reshape(h, w, 3)
    normals = np.cross(np.gradient(grid, axis=1), np.gradient(grid, axis=0))
    normals /= np.maximum(np.linalg.norm(normals, axis=2, keepdims=True), 1e-9)
    if against:
        middle = np.mean([np.mean(B.points_of(o), axis=0) for o in against], axis=0)
        if ((grid - middle) * normals).sum() < 0:
            normals = -normals
            obj.data.flip_normals()
    B.apply(obj, "SOLIDIFY", thickness=thick, offset=1.0 if not against else -1.0)
    made.append(obj)
    if edge:
        rim = [(i, 0) for i in range(h)] + [(h - 1, j) for j in range(1, w)] + [(i, w - 1) for i in range(h - 2, -1, -1)]
        made.append(ribbon(name + " binding", [grid[k] + normals[k] * 0.0005 for k in rim], [normals[k] for k in rim], 0.012, 0.003, edge, target=200))
    return grid, normals


def patch(made, name, tree, centre, axes, width, height, material, off=0.004, corner=0.25, n=22, target=160, belly=0.0, tip=0.0):
    """Cloth sewn flat onto the clothes: a pocket, a flap. axes: across, out, up. corner: how round its lower corners are.
    belly: how far (m) its middle stands off. tip: how far its lower edge runs down to a point."""
    x, o, u = axes.T
    points = []
    for i in range(n):
        for j in range(n):
            a, c = 2 * j / (n - 1) - 1, 1 - 2 * i / (n - 1)
            inset = 1 - corner * max(0.0, -c - 0.55) ** 2 / 0.2
            q = centre + x * (a * inset * width / 2) + u * (c * height / 2 - tip * (1 - abs(a)) * (0.5 - 0.5 * c))
            hit = tree.ray_cast(Vector(q + o * 0.12), Vector(-o), 0.25)[0]
            rim = min(1.0, 6 * min(1 - abs(a), 1 - abs(c)))                         # (its edges are stitched down)
            points.append((np.array(hit) if hit else q) + o * (off * (0.25 + 0.75 * rim) + belly * (1 - a * a) * (1 - c * c)))
    faces = [(i * n + j, i * n + j + 1, (i + 1) * n + j + 1, (i + 1) * n + j) for i in range(n - 1) for j in range(n - 1)]
    made.append(finish(name, points, faces, material, 0.0016, 0.05, len(made), target))
    return np.array(points).reshape(n, n, 3)


def buckle(made, name, centre, axes, width, height, brass):
    """A square buckle with its bar and tongue."""
    x, o, u = axes.T
    t = np.linspace(0, 2 * math.pi, 32, endpoint=False)
    k = (np.abs(np.cos(t)) ** 6 + np.abs(np.sin(t)) ** 6) ** (-1 / 6)
    path = [centre + x * (width / 2 * a * r) + u * (height / 2 * b * r) for a, b, r in zip(np.cos(t), np.sin(t), k)]
    made.append(ribbon(name, path, [o] * len(path), 0.006, 0.004, brass, closed=True, target=90))
    made.append(ribbon(name + " tongue", [centre + u * (height * c) + o * 0.003 for c in (0.5, 0.2, -0.1, -0.45)], [o] * 4, 0.0045, 0.003, brass, target=20))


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
    cotton = shader("cotton", (0.255, 0.185, 0.108), "rough_linen", 0.30, 0.5, 0.88, dust=0.25, wear=0.5, mottle=0.75)
    twill = shader("twill", (0.165, 0.132, 0.080), "denim_fabric", 0.28, 0.6, 0.9, dust=0.7, wear=0.5, mottle=0.75)
    canvas = shader("canvas", (0.175, 0.125, 0.066), "rough_linen", 0.42, 0.9, 0.86, dust=0.12, wear=0.8, mottle=0.85)
    wool = shader("wool", (0.150, 0.092, 0.062), "rough_linen", 0.16, 1.0, 0.95, mottle=0.5)
    dark = shader("binding", (0.085, 0.058, 0.032), "rough_linen", 0.2, 0.9, 0.85, dust=0.1, wear=0.9)
    drill = shader("drill", (0.190, 0.140, 0.075), "denim_fabric", 0.16, 0.5, 0.9, dust=0.0, wear=0.8, mottle=0.7)
    leather = shader("leather", (0.080, 0.040, 0.018), "brown_leather", 0.35, 0.5, 0.52, dust=0.2, wear=0.7)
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
    shirt = piece("Shirt", cotton, 6200)
    trousers = piece("Trousers", twill, 7600)
    # What the simulation is too coarse for: creases across the legs and round the arms, slanting.
    for o, amount, size, seed in ((trousers, 0.0100, 0.105, 3), (shirt, 0.0065, 0.085, 8)):
        B.apply(o, "SUBSURF", levels=1, render_levels=1)
        q, m = np.empty(len(o.data.vertices) * 3, np.float32), np.empty(len(o.data.vertices) * 3, np.float32)
        o.data.vertices.foreach_get("co", q)
        o.data.vertices.foreach_get("normal", m)
        q, m = q.reshape(-1, 3).astype(float), m.reshape(-1, 3).astype(float)
        slant = q @ np.array([[1, 0, 0.35 * 1.0], [0, 1, 0.2], [0, 0, 1]])
        where = np.array([0.5 + 0.5 * noise.noise(Vector(v / 0.22) + Vector((seed, 0, 0))) for v in q])      # (in places)
        moved = crumple(slant, m, seed, amount, size, (0.5, 0.5, 1.15)) - slant
        o.data.vertices.foreach_set("co", (q + moved * (0.35 + 0.95 * where)[:, None]).astype(np.float32).ravel())
        o.data.update()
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
    middle = np.array([0.0, spine[1] - 0.005, 1.012])
    loop, out = ring(clothes, middle, (0, 0, 1), 0.45, off=0.003)
    made.append(ribbon("Belt", loop, out, 0.052, 0.005, leather, closed=True, target=420))
    for k, (angle, w, d, h, mat) in enumerate(((62, 0.095, 0.060, 0.135, canvas), (98, 0.075, 0.055, 0.12, leather), (-70, 0.10, 0.065, 0.14, canvas), (-104, 0.08, 0.055, 0.115, canvas))):
        i = int(round((angle % 360) / 360 * len(loop))) % len(loop)
        axes = frame(out[i])
        at = loop[i] + out[i] * (d / 2 + 0.004) - np.array([0, 0, 0.035])
        bag = stuffed(made, f"Pouch {k}", at, (w, d, h), mat, axes, 4.5, 20, k, 330, sag=0.15, extra=0.03 if mat is leather else 0.05, pressure=4.0)
        flap(made, f"Pouch {k}", bag, at, axes, w * 1.04, d, h, mat, dark, brass, leather, k)
    for angle in (180, 150, 212, 35, -35):                                # the loops that hold it
        i = int(round((angle % 360) / 360 * len(loop))) % len(loop)
        made.append(ribbon(f"Belt loop {angle}", [loop[i] + out[i] * e + np.array([0, 0, z]) for z, e in ((0.036, 0.001), (0.028, 0.008), (0.0, 0.009), (-0.028, 0.008), (-0.040, 0.001))], [out[i]] * 5, 0.013, 0.003, twill, target=30))
    # Pockets on the thighs.
    for s, x in (("R", 1), ("L", -1)):
        hip, knee = bones[f"upperleg01.{s}"][0], bones[f"lowerleg01.{s}"][0]
        centre = hip * 0.38 + knee * 0.62
        d = np.array([x, -0.30, 0.02])
        hit, normal = trouser_tree.ray_cast(Vector(centre + d * 0.4), Vector(-d))[:2]
        n = 0.5 * np.array(normal) + 0.5 * d / np.linalg.norm(d)
        axes = frame(n, hip - knee)
        p = np.array(hit) + axes[:, 1] * 0.008
        bag = stuffed(made, f"Cargo {s}", p, (0.178, 0.056, 0.205), twill, axes, 5, 26, 14 + x, 620, sag=0.30, extra=0.05, pressure=5.0)
        rows = np.array([[p + axes @ np.array([(2 * j / 19 - 1) * 0.088, 0.016 + 0.018 * min(1, i / 4), 0.112 - 0.082 * i / 13 - 0.010 * (1 - abs(2 * j / 19 - 1)) * (i / 13)]) for j in range(20)] for i in range(14)])
        grid, out_ = sheet(made, f"Cargo flap {s}", rows, twill, [bag], lambda i, j: np.clip(1 - i / 0.2, 0.15, 1), extra=0.06, target=240, edge=twill, frames=30)
        for j in (4, 15):
            made.append(pillow(f"Cargo stud {s}{j}", grid[11, j] + out_[11, j] * 0.004, (0.012, 0.006, 0.012), brass, frame(out_[11, j]), 2, 7, target=20))
        # The leg's outer and inner seams, and one below the seat.
        ankle = bones[f"foot.{s}"][0]
        for name, way in (("outer", np.array([x, -0.10, 0])), ("inner", np.array([-x, -0.25, 0]))):
            path, n = [], []
            for z in np.linspace(1.0 if name == "outer" else 0.74, 0.13, 40):
                c = knee + (hip - knee) * ((z - knee[2]) / (hip[2] - knee[2])) if z > knee[2] else ankle + (knee - ankle) * ((z - ankle[2]) / (knee[2] - ankle[2]))
                w = way / np.linalg.norm(way)
                got = trouser_tree.ray_cast(Vector(c), Vector(w), 0.30)[0]
                if got:
                    path.append(np.array(got) + w * 0.0015)
                    n.append(w)
            made.append(ribbon(f"Seam {name} {s}", path, n, 0.011, 0.0022, twill, target=160))
        # A back pocket with its flap.
        turn = frame((0.25 * x, -1, 0.10))
        seat = np.array([x * 0.088, 0, 0.905])
        patch(made, f"Back pocket {s}", trouser_tree, seat + (0, -0.12, 0), turn, 0.135, 0.150, twill, 0.0045, 0.35, target=260, belly=0.004, tip=0.012)
        patch(made, f"Back flap {s}", trouser_tree, seat + (0, -0.12, 0.062), turn, 0.145, 0.055, twill, 0.0100, 0.4, target=140, tip=0.012)
        made.append(pillow(f"Back stud {s}", np.array(trouser_tree.ray_cast(Vector(seat + (0, -0.5, 0.040)), Vector((0, 1, 0)))[0]) + (0, -0.012, 0), (0.012, 0.006, 0.012), brass, turn, 2, 7, target=20))
    seat = [np.array(q) for q in (trouser_tree.ray_cast(Vector((0.0, -0.6, z)), Vector((0, 1, 0)))[0] for z in np.linspace(1.0, 0.80, 14)) if q]
    made.append(ribbon("Seam seat", [q + (0, -0.0015, 0) for q in seat], [np.array([0, -1.0, 0.1])] * len(seat), 0.011, 0.0022, twill, target=50))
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
    rng = np.random.default_rng(5)
    for k in range(8):
        q = k / 7                                                          # (from close under the hair to wide on the shoulders)
        t = np.linspace(0, 2 * math.pi, 73)
        wave = sum(a * np.sin(m * t + rng.uniform(0, 6.28)) for m, a in ((2, 0.007), (3, 0.005), (5, 0.003)))
        r_ = 0.074 + 0.048 * q ** 1.2 + 0.6 * wave
        z = 0.028 - 0.092 * q + 0.012 * np.sin(t + 0.5 * k) - 0.022 * np.sin(t) * (0.4 + q) + wave
        path = np.stack([r_ * np.cos(t), r_ * 1.02 * np.sin(t) + 0.004, z], 1) + c
        path[-1] = path[0]
        made.append(tube(f"Scarf {k}", path, (0.017 + 0.004 * q) * (1 + 0.12 * np.sin(4 * t + 2.3 * k)), wool, 18, 0.0050, 0.045, 20 + k, 330, caps=False))

    pack(made, bones, clothes, canvas, leather, brass, dark)
    cap(made, pieces, bones, drill, dark, brass)
    hair = B.mesh_object("Hair", *pieces["hair_short04"])
    return made, hair, bones


def joined(objects):
    """Points and faces of several objects as one mesh."""
    points, faces = [], []
    for o in objects:
        base = len(points)
        points += list(B.points_of(o))
        faces += [[base + i for i in p.vertices] for p in o.data.polygons]
    return points, faces


def flap(made, name, bag, middle, axes, w, d, h, cloth, dark, brass, leather, seed):
    """A pocket's flap with its strap: from over its top edge down a third of the front."""
    x, o, u = axes.T
    tree = BVHTree.FromPolygons([Vector(q) for q in B.points_of(bag)], [list(f.vertices) for f in bag.data.polygons])
    rows, count, wide = [], 16, 18
    for i in range(count):
        t = i / (count - 1)
        turn = math.radians(min(1.0, t / 0.45) * 90)
        drop = max(0.0, t - 0.45) / 0.55
        row = []
        for j in range(wide):
            a = 2 * j / (wide - 1) - 1
            hub = middle + x * (a * w / 2 * (1 - 0.08 * drop ** 3 * a * a)) + u * (h * 0.30 - h * 0.30 * drop * (1 - 0.18 * max(0.0, abs(a) - 0.6) / 0.4))
            way = o * math.sin(turn) + u * math.cos(turn)
            hit = tree.ray_cast(Vector(hub + way * 0.2), Vector(-way), 0.25)[0]
            row.append((np.array(hit) if hit else hub + way * min(d, h) * 0.4) + way * 0.008)
        rows.append(row)
    rows = np.array(rows)
    for _ in range(3):
        rows[1:-1] = 0.5 * rows[1:-1] + 0.25 * (rows[:-2] + rows[2:])
        rows[:, 1:-1] = 0.5 * rows[:, 1:-1] + 0.25 * (rows[:, :-2] + rows[:, 2:])
    grid, out = sheet(made, name + " flap", rows, cloth, [bag], lambda i, j: np.maximum(np.clip(1 - i / 0.3, 0.2, 1), 0.8 * ((np.abs(j - 0.5) < 0.06) & (i > 0.6))), extra=0.035, target=260, edge=dark, frames=26)
    j = wide // 2
    path = [grid[i, j] + out[i, j] * 0.003 for i in (6, 9, 12, 15)]
    path += [path[-1] - u * 0.030 + o * 0.006, path[-1] - u * 0.055 + o * 0.004]
    made.append(ribbon(name + " strap", path, [out[i, j] for i in (6, 9, 12, 15)] + [o, o], 0.018, 0.003, leather, target=70))
    buckle(made, name + " buckle", grid[13, j] + out[13, j] * 0.008, frame(out[13, j]), 0.028, 0.024, brass)


def pack(made, bones, clothes, canvas, leather, brass, dark):
    """The rucksack, against his back (its own axes: it faces away from him, -Y): an old canvas one, half full."""
    back = min(np.array(clothes.ray_cast(Vector((x, -1, z)), Vector((0, 1, 0)))[0])[1] for x in (-0.05, 0.05) for z in (1.15, 1.25, 1.35, 1.42))
    axes = frame((0, -1, 0.05))
    x, o, u = axes.T
    origin = np.array([0.0, back + 0.02, 1.285])
    at = lambda a, b, c: origin + x * a + o * b + u * c
    straps = 0.082                                                    # the two that close it, off the middle
    body = stuffed(made, "Pack", at(0, 0.105, -0.01), (0.385, 0.235, 0.52), canvas, axes, 3.4, 48, 1, 2300, taper=0.16, sag=0.28, extra=0.045, pressure=6.0,
                   cinch=((-straps, 0.012), (straps, 0.012)), piping=dark)
    # Pockets: two on the front, one on each side.
    bags = [body]
    front = BVHTree.FromPolygons([Vector(q) for q in B.points_of(body)], [list(f.vertices) for f in body.data.polygons])
    for k, (name, a, c, w, d, h) in enumerate((("left", -0.086, -0.130, 0.150, 0.080, 0.225), ("right", 0.086, -0.135, 0.148, 0.078, 0.215))):
        way = -o
        hit = np.array(front.ray_cast(Vector(at(a, 0.6, c)), Vector(way))[0])
        turn = frame(o + 0.35 * np.sign(a) * x)
        middle = hit + turn[:, 1] * (d * 0.36)
        bag = stuffed(made, f"Pocket {name}", middle, (w, d, h), canvas, turn, 4.0, 26, 4 + k, 620, sag=0.3, extra=0.055, pressure=5.0, piping=None)
        flap(made, f"Pocket {name}", bag, middle, turn, w * 1.05, d, h, canvas, dark, brass, leather, k)
        bags.append(bag)
    for s, name in ((-1, "left"), (1, "right")):
        turn = frame(x * s + 0.12 * o)
        hit = np.array(front.ray_cast(Vector(at(s * 0.6, 0.105, -0.10)), Vector(-x * s))[0])
        w, d, h = 0.150, 0.085, 0.225
        middle = hit + turn[:, 1] * (d * 0.38)
        bag = stuffed(made, f"Side pocket {name}", middle, (w, d, h), canvas, turn, 3.8, 26, 8 + s, 620, sag=0.35, extra=0.06, pressure=5.0, piping=None)
        flap(made, f"Side pocket {name}", bag, middle, turn, w * 1.05, d, h, canvas, dark, brass, leather, 5 + s)
        bags.append(bag)
    # The lid: one sheet from his back over the top and down the front, held by two straps.
    whole = BVHTree.FromPolygons(*(lambda ps, fs: ([Vector(q) for q in ps], fs))(*joined(bags[:3])))
    rows, count, wide = [], 40, 34
    for i in range(count):
        t = i / (count - 1)
        turn = math.radians(-35 + 150 * min(1.0, t / 0.55))            # from behind the top to square on the front
        drop = max(0.0, t - 0.55) / 0.45
        row = []
        for j in range(wide):
            a = 2 * j / (wide - 1) - 1
            half = 0.176 + 0.012 * min(1.0, t / 0.5)
            half *= 1 - 0.10 * max(0.0, drop - 0.75) / 0.25 * (a * a)       # (round corners)
            low = 0.215 * drop - 0.030 * drop * max(0.0, abs(a) - 0.72) / 0.28
            way = o * math.sin(turn) + u * math.cos(turn) if drop == 0 else o
            hub = at(a * half, 0.115, 0.115 - low)
            hit = whole.ray_cast(Vector(hub + way * 0.5), Vector(-way), 0.5)[0]
            q = np.array(hit) if hit else hub + way * 0.115
            row.append(q + way * 0.012)
        rows.append(row)
    rows = np.array(rows)
    for _ in range(4):
        rows[1:-1] = 0.5 * rows[1:-1] + 0.25 * (rows[:-2] + rows[2:])
        rows[:, 1:-1] = 0.5 * rows[:, 1:-1] + 0.25 * (rows[:, :-2] + rows[:, 2:])

    def held(i, j):
        strap = np.minimum(np.abs(j - (0.5 - straps / 0.36)), np.abs(j - (0.5 + straps / 0.36))) < 0.03
        return np.maximum.reduce([np.clip(1 - i / 0.25, 0, 1), 0.85 * strap, np.full(strap.shape, 0.16)])
    grid, out = sheet(made, "Lid", rows, canvas, bags, held, extra=0.035, target=1500, edge=dark, frames=40)
    # Straps over the lid, through buckles, with loose ends.
    for s in (-1, 1):
        j = int(round((0.5 + s * straps / 0.36) * (wide - 1)))
        path = [grid[i, j] + out[i, j] * 0.003 for i in range(6, count, 3)] + [grid[-1, j] + out[-1, j] * 0.004]
        n = [out[i, j] for i in range(6, count, 3)] + [out[-1, j]]
        end = path[-1]
        path += [end - u * 0.035 + o * 0.012, end - u * 0.075 + o * 0.016 + x * 0.004 * s, end - u * 0.115 + o * 0.010 + x * 0.012 * s]
        n += [o, o, (o + 0.4 * u) / 1.08]
        made.append(ribbon(f"Lid strap {s}", path, n, 0.024, 0.0035, leather, target=260))
        buckle(made, f"Lid buckle {s}", grid[-4, j] + out[-4, j] * 0.010, frame(out[-4, j]), 0.040, 0.034, brass)
        for c in (0.30, 0.52):                                         # keepers
            i = int(c * count)
            made.append(ribbon(f"Lid keeper {s}{c}", [grid[i, j] + out[i, j] * 0.007 + x * e for e in (-0.018, -0.006, 0.006, 0.018)], [out[i, j]] * 4, 0.009, 0.003, dark, target=24))
    # The handle, and a cord that hangs from one side.
    top = grid[4, wide // 2]
    t = np.linspace(0, math.pi, 15)
    made.append(tube("Handle", [top + x * (0.062 * math.cos(k)) + u * (0.004 + 0.040 * math.sin(k)) - o * 0.022 for k in t], 0.0075 + 0.004 * np.sin(t) ** 2, leather, 12, target=130))
    for s in (-1, 1):                                                  # straps that pull its sides in
        hits = [np.array(whole.ray_cast(Vector(at(s * 0.5 * math.cos(k), 0.10 + 0.5 * math.sin(k), 0.055)), Vector(-(x * s * math.cos(k) + o * math.sin(k))))[0]) for k in np.linspace(-0.3, 1.1, 9)]
        outs = [x * s * math.cos(k) + o * math.sin(k) for k in np.linspace(-0.3, 1.1, 9)]
        made.append(ribbon(f"Side strap {s}", [h + n * 0.003 for h, n in zip(hits, outs)], outs, 0.018, 0.003, leather, target=90))
        buckle(made, f"Side buckle {s}", hits[4] + outs[4] * 0.007, frame(outs[4]) @ np.array([[0, 0, -1], [0, 1, 0], [1, 0, 0]], float), 0.030, 0.026, brass)
        a, w = hits[4], outs[4]
        made.append(ribbon(f"Side strap end {s}", [a + w * 0.008, a + w * 0.014 - u * 0.03, a + w * 0.012 - u * 0.075, a + w * 0.018 - u * 0.12], [w] * 4, 0.018, 0.003, leather, target=50))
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


def cap(made, pieces, bones, cloth, dark, brass):
    """A washed-out cap with an open back, pulled down on his head."""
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
    # The opening at the back, over the strap that sets its size.
    flat = np.array(points)
    arch = lambda q: (q[:, 1] < 0) & ((q[:, 0] / 0.040) ** 2 + ((q[:, 2] - 0.012) / 0.044) ** 2 < 1) & (q[:, 2] > 0.012)
    gone = arch(flat[np.array(faces)].mean(1))
    under = np.concatenate([flat[:cols * 14] * (0.965, 0.965, 1.0)])
    shade = bpy.data.materials.new("under the cap")
    shade.use_nodes = True
    shade.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.020, 0.013, 0.009, 1)
    made.append(finish("Hair under the cap", place(under), [f for f in faces if max(f) < len(under)], shade, 0.003, 0.02, 44, 200))
    faces = [f for f, g in zip(faces, gone) if not g]
    rim = []
    for t in np.linspace(math.pi, 0, 25):
        px, pz = 0.041 * math.cos(t), 0.012 + 0.045 * math.sin(t)
        near = np.argmin((flat[:, 0] - px) ** 2 + (flat[:, 2] - pz) ** 2 + 9 * (flat[:, 1] > 0))
        rim.append((px, flat[near, 1] - 0.001, pz))
    made.append(ribbon("Cap opening", place(rim), (np.tile([0, -1.0, 0.2], (25, 1))) @ turn.T, 0.011, 0.0028, cloth, target=90))
    band = [flat[k] for k in range(cols * 3, cols * 4) if flat[k][1] < 0 and abs(flat[k][0]) < 0.055]
    band = [band[k] for k in np.argsort([q[0] for q in band])]
    made.append(ribbon("Cap strap", place([q * (1.01, 1.012, 0) + (0, 0, 0.003) for q in band]), (np.tile([0, -1.0, 0.0], (len(band), 1))) @ turn.T, 0.020, 0.0022, dark, target=60))
    made.append(pillow("Cap button", place([(0, 0, rise + 0.001)])[0], (0.014, 0.014, 0.008), cloth, None, 2, 8, target=30))
    made.append(finish("Cap", place(points), faces, cloth, 0.0035, 0.05, 40, 1300))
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
    made.append(finish("Cap peak", place(points), faces, cloth, 0.001, 0.05, 41, 320))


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
    only(*made)                                                      # (one object bakes many times faster than a hundred)
    bpy.ops.object.join()
    made = [bpy.context.view_layer.objects.active]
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
