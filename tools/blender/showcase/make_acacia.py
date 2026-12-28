#!/usr/bin/env python3
"""Umbrella thorn acacias for the showcase scene: modelled here, not scanned (Poly Haven has no acacia).

    python3 tools/blender/showcase/make_acacia.py [--cache <dir>]

Writes sandbox/assets/models/showcase/acacia_<a|b|c>.gltf (three trees, each with _LOD0 / _LOD1 / _LOD2 and a trunk
_COL box), their textures (acacia_bark_*: a CC0 Poly Haven bark photo; acacia_leaves_albedo.png: sprays of bipinnate
leaves drawn here, cut out by alpha) and prefabs/showcase/acacia_*.prefab.

The tree: a short trunk that forks into a few rising limbs, each forking again and again while levelling out, so the
twigs end in one flat layer; the leaves are near-horizontal cards on the twig ends, layered a little, which is what
gives the species its table top. Needs `pip install bpy pillow`.
"""
import argparse
import json
import math
import os
import random
import sys
import urllib.request

import bpy  # (first: it provides bmesh and mathutils)
import bmesh
from mathutils import Matrix, Vector
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
MODELS = os.path.join(ASSETS, "models", "showcase")
PREFABS = os.path.join(ASSETS, "prefabs", "showcase")
BARK = "bark_brown_02"  # Poly Haven texture (CC0)

# name: (seed, trunk height, canopy height, canopy radius, trunk radius)
TREES = {
    "acacia_a": (11, 2.6, 6.4, 6.2, 0.34),
    "acacia_b": (23, 2.0, 5.2, 5.0, 0.27),
    "acacia_c": (37, 3.2, 7.6, 7.4, 0.42),
}


def fetch(url, path):
    if os.path.exists(path) and os.path.getsize(path) > 0:
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    req = urllib.request.Request(url, headers={"User-Agent": "showcase-asset-tool/1.0"})
    with urllib.request.urlopen(req, timeout=120) as r, open(path + ".part", "wb") as f:
        f.write(r.read())
    os.replace(path + ".part", path)


def bark_textures(cache):
    """The bark photo as acacia_bark_albedo / _normal / _orm (1K)."""
    folder = os.path.join(cache, "textures", BARK)
    fetch("https://api.polyhaven.com/files/" + BARK, os.path.join(folder, "files.json"))
    with open(os.path.join(folder, "files.json")) as f:
        files = json.load(f)
    maps = {}
    for key in ("Diffuse", "nor_gl", "Rough", "AO"):
        url = files[key]["1k"]["jpg"]["url"]
        maps[key] = os.path.join(folder, os.path.basename(url))
        fetch(url, maps[key])
    # (Greyer and lighter than the photo: thorn bark is pale.)
    albedo = Image.open(maps["Diffuse"]).convert("RGB")
    grey = albedo.convert("L").convert("RGB")
    Image.blend(albedo, grey, 0.45).point(lambda v: min(255, int(v * 1.25 + 8))).save(os.path.join(MODELS, "acacia_bark_albedo.jpg"), quality=88)
    Image.open(maps["nor_gl"]).convert("RGB").save(os.path.join(MODELS, "acacia_bark_normal.jpg"), quality=86, subsampling=0)
    rough = Image.open(maps["Rough"]).convert("L")
    ao = Image.open(maps["AO"]).convert("L").resize(rough.size)
    Image.merge("RGB", (ao, rough, Image.new("L", rough.size, 0))).save(os.path.join(MODELS, "acacia_bark_orm.jpg"), quality=84)


def leaf_atlas(path, size=1024):
    """Four sprays (2 x 2 tiles) seen from above: a twig, pinnae off it, rows of tiny leaflets off those."""
    scale = 2  # drawn at twice the size, reduced for smooth edges
    tile = size * scale // 2
    img = Image.new("RGBA", (size * scale, size * scale), (88, 100, 46, 0))
    draw = ImageDraw.Draw(img)
    rng = random.Random(5)
    for t in range(4):
        ox, oy = (t % 2) * tile, (t // 2) * tile
        twigs = []
        # A main twig across the tile and two or three side twigs.
        start = Vector((ox + tile * 0.5, oy + tile * 0.97))
        main_dir = Vector((rng.uniform(-0.15, 0.15), -1.0)).normalized()
        twigs.append((start, main_dir, tile * 0.9, 4.0))
        for k in range(rng.randint(6, 7)):
            at = start + main_dir * tile * (0.06 + 0.1 * k + rng.uniform(0.0, 0.06))
            side = -1 if k % 2 else 1
            d = (Matrix.Rotation(side * rng.uniform(0.55, 1.15), 2) @ main_dir).normalized()
            twigs.append((at, d, tile * rng.uniform(0.3, 0.44) * (1.0 - 0.07 * k), 3.0))
        for at, d, length, width in twigs:
            end = at + d * length
            draw.line([tuple(at), tuple(end)], fill=(86, 70, 48, 255), width=int(width * scale))
            normal = Vector((-d.y, d.x))
            n = int(length / (tile * 0.055))
            for i in range(1, n + 1):
                base = at + d * (length * i / (n + 0.3))
                for side in (-1, 1):
                    pd = (d * rng.uniform(0.25, 0.5) + normal * side).normalized()
                    plen = tile * rng.uniform(0.095, 0.14) * (1.0 - 0.35 * i / n)
                    pend = base + pd * plen
                    draw.line([tuple(base), tuple(pend)], fill=(96, 92, 50, 255), width=scale)
                    pn = Vector((-pd.y, pd.x))
                    m = max(4, int(plen / (tile * 0.0085)))
                    g = rng.uniform(0.82, 1.12)
                    for j in range(1, m + 1):
                        c = base + pd * (plen * j / m)
                        for s2 in (-1, 1):
                            tip = c + (pn * s2 + pd * 0.35).normalized() * tile * 0.0135
                            shade = g * rng.uniform(0.85, 1.15)
                            colour = (int(94 * shade), int(110 * shade), int(44 * shade), 255)
                            draw.line([tuple(c), tuple(tip)], fill=colour, width=int(2.2 * scale))
    img = img.resize((size, size), Image.LANCZOS)
    # Colour bled under the transparent texels (no dark fringes in the mips); alpha kept crisp.
    rgb = img.convert("RGB")
    alpha = img.getchannel("A")
    bleed = Image.composite(rgb, rgb.filter(ImageFilter.GaussianBlur(6)), alpha.point(lambda a: 255 if a > 20 else 0))
    out = bleed.convert("RGBA")
    out.putalpha(alpha.point(lambda a: min(255, int(a * 1.35))))
    out.save(path, optimize=True)


class Tree:
    """Branch polylines [(points, radii)] and leaf pad places [(position, size)]."""

    def __init__(self, seed, trunk, canopy, radius, girth):
        self.rng = random.Random(seed)
        self.canopy, self.radius = canopy, radius
        self.branches, self.pads = [], []
        lean = Vector((self.rng.uniform(-0.12, 0.12), self.rng.uniform(-0.12, 0.12), 1.0)).normalized()
        self.grow(Vector((0, 0, -0.25)), lean, trunk + 0.25, girth, 0, None)

    def grow(self, start, direction, length, radius, depth, outward):
        rng = self.rng
        points, radii = [start.copy()], [radius * (1.5 if depth == 0 else 1.0)]
        steps = 5 if depth == 0 else 4
        d = direction.copy()
        p = start.copy()
        end_radius = radius * (0.8 if depth < 4 else 0.45)
        for i in range(1, steps + 1):
            # A little wander; limbs droop under their weight and curve back up at the ends.
            d = (d + Vector((rng.uniform(-1, 1), rng.uniform(-1, 1), rng.uniform(-0.6, 0.6))) * (0.2 if depth else 0.09)).normalized()
            p = p + d * (length / steps)
            points.append(p.copy())
            radii.append(radius + (end_radius - radius) * i / steps)
        self.branches.append((points, radii, depth))
        level = min(1.0, max(0.0, (p.z - 1.0) / (self.canopy - 1.0)))  # 0 near the ground .. 1 at the canopy
        if depth >= 5 or radius < 0.018:
            self.pads.append((p, 1.0))
            return
        if depth >= 3:
            self.pads.append((p, 0.8))  # leaves along the outer limbs too, not only at the tips
        forks = rng.choice((3, 4)) if depth == 0 else (rng.choice((2, 2, 3)) if depth < 4 else 2)
        base_angle = rng.uniform(0, math.tau)
        for k in range(forks):
            if depth == 0:
                a = base_angle + math.tau * k / forks + rng.uniform(-0.35, 0.35)
                out = Vector((math.cos(a), math.sin(a), 0.0))
            else:
                # Either side of the way the parent was heading, fanning out.
                spread = (k - (forks - 1) / 2) * rng.uniform(0.7, 1.05) + rng.uniform(-0.15, 0.15)
                out = (Matrix.Rotation(spread, 3, "Z") @ Vector((outward.x, outward.y, 0.0))).normalized()
            # Rising steeply from the trunk, levelling out as the canopy height nears.
            rise = max(0.04, (1.0 - level) * 1.15) * rng.uniform(0.8, 1.2)
            reach = math.hypot(p.x, p.y) / self.radius
            child = (out * (1.0 if reach < 1.0 else 0.4) + Vector((0, 0, rise))).normalized()
            remaining = max(self.canopy - p.z, 0.3)
            child_len = min(length * rng.uniform(0.62, 0.8) + 0.25, remaining / max(child.z, 0.22)) if depth < 4 else rng.uniform(0.7, 1.2)
            self.grow(p, child, max(child_len, 0.45), end_radius * (0.82 if forks == 2 else 0.72), depth + 1, out)


def tube(bm, uv, points, radii, sides, v0=0.0):
    """A tube along `points` (rings of `sides` vertices, parallel-transported), capped by a point at its end."""
    tangent = (points[1] - points[0]).normalized()
    side = tangent.cross(Vector((0, 0, 1)))
    if side.length < 1e-3:
        side = Vector((1, 0, 0))
    side.normalize()
    rings, v = [], v0
    for i, p in enumerate(points):
        if i:
            t = (points[min(i + 1, len(points) - 1)] - points[i - 1]).normalized()
            side = (side - t * side.dot(t)).normalized()
            v += (p - points[i - 1]).length / 1.6  # (a bark repeat per 1.6 m)
            tangent = t
        up = tangent.cross(side)
        ring = [bm.verts.new(p + (side * math.cos(math.tau * k / sides) + up * math.sin(math.tau * k / sides)) * radii[i]) for k in range(sides)]
        rings.append((ring, v))
    around = max(1.0, round(radii[0] * math.tau / 0.8))  # bark repeats around
    for (a, va), (b, vb) in zip(rings, rings[1:]):
        for k in range(sides):
            f = bm.faces.new((a[k], a[(k + 1) % sides], b[(k + 1) % sides], b[k]))
            f.smooth = True
            f.material_index = 0
            us = (k / sides * around, (k + 1) / sides * around)
            for loop, (u, vv) in zip(f.loops, ((us[0], va), (us[1], va), (us[1], vb), (us[0], vb))):
                loop[uv].uv = (u, vv)


def leaf_cards(bm, uv, rng, centre, size, count):
    """`count` near-horizontal cards around a twig end, layered a little, each one tile of the atlas."""
    for _ in range(count):
        half = size * rng.uniform(0.75, 1.25)
        yaw = rng.uniform(0, math.tau)
        tilt = Matrix.Rotation(rng.uniform(-0.3, 0.3), 3, "X") @ Matrix.Rotation(rng.uniform(-0.3, 0.3), 3, "Y")
        rot = Matrix.Rotation(yaw, 3, "Z") @ tilt
        at = centre + Vector((rng.uniform(-0.5, 0.5) * size, rng.uniform(-0.5, 0.5) * size, rng.uniform(-0.22, 0.28)))
        # (Bent along the middle: a shallow tent, so it has some body from the side.)
        corners = [(-half, -half, -0.12 * half), (0, -half, 0.05 * half), (half, -half, -0.12 * half),
                   (-half, half, -0.12 * half), (0, half, 0.05 * half), (half, half, -0.12 * half)]
        verts = [bm.verts.new(at + rot @ Vector(c)) for c in corners]
        tile = rng.randrange(4)
        u0, v0 = (tile % 2) * 0.5, (tile // 2) * 0.5
        uvs = [(u0, v0), (u0 + 0.25, v0), (u0 + 0.5, v0), (u0, v0 + 0.5), (u0 + 0.25, v0 + 0.5), (u0 + 0.5, v0 + 0.5)]
        for quad in ((0, 1, 4, 3), (1, 2, 5, 4)):
            f = bm.faces.new([verts[i] for i in quad])
            f.material_index = 1
            f.smooth = True
            for loop, i in zip(f.loops, quad):
                loop[uv].uv = uvs[i]


def build(name, tree, lod, materials):
    """LOD 0: everything; 1: fewer sides and cards; 2: the main limbs and a few big cards."""
    bm = bmesh.new()
    uv = bm.loops.layers.uv.new("UVMap")
    max_depth = (5, 4, 2)[lod]
    for points, radii, depth in tree.branches:
        if depth > max_depth:
            continue
        sides = max(3, (10, 6, 4)[lod] - depth * (1 if lod == 0 else 0) - (1 if depth > 1 else 0))
        pts, rad = (points, radii) if lod == 0 else (points[::2] + ([points[-1]] if len(points) % 2 == 0 else []),
                                                     radii[::2] + ([radii[-1]] if len(radii) % 2 == 0 else []))
        tube(bm, uv, pts, rad, sides)
    rng = random.Random(name)
    keep, count, grow = ((1.0, 5, 1.0), (0.55, 4, 1.3), (0.22, 3, 2.1))[lod]
    for position, size in tree.pads:
        if rng.random() <= keep:
            leaf_cards(bm, uv, rng, position, 0.85 * size * grow, count)
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    for m in materials:
        mesh.materials.append(m)
    # Leaf cards shade as one soft canopy: their normals lean outwards from its middle and up.
    middle = Vector((0, 0, tree.canopy - 1.2))
    normals = []
    card_verts = {v for p in mesh.polygons if p.material_index == 1 for v in p.vertices}
    mesh.calc_loop_triangles()
    vertex_normals = [v.normal.copy() for v in mesh.vertices]
    for loop in mesh.loops:
        v = loop.vertex_index
        if v in card_verts:
            normals.append(((mesh.vertices[v].co - middle).normalized() * 0.6 + Vector((0, 0, 1))).normalized())
        else:
            normals.append(vertex_normals[v])
    mesh.normals_split_custom_set(normals)
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    return obj


def material(name, image_path):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    bsdf = m.node_tree.nodes["Principled BSDF"]
    tex = m.node_tree.nodes.new("ShaderNodeTexImage")
    tex.image = bpy.data.images.load(image_path)
    m.node_tree.links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
    return m


def finish_gltf(path):
    """What the exporter can't say: the bark's normal / ORM maps, and leaves cut out by alpha, lit from both sides."""
    with open(path) as f:
        g = json.load(f)
    images, textures = g.setdefault("images", []), g.setdefault("textures", [])

    def texture(uri):
        images.append({"uri": uri})
        textures.append({"source": len(images) - 1, "sampler": 0} if g.get("samplers") else {"source": len(images) - 1})
        return {"index": len(textures) - 1}

    for m in g["materials"]:
        pbr = m.setdefault("pbrMetallicRoughness", {})
        if m["name"] == "acacia_bark":
            m["normalTexture"] = texture("acacia_bark_normal.jpg")
            orm = texture("acacia_bark_orm.jpg")
            pbr["metallicRoughnessTexture"] = orm
            m["occlusionTexture"] = dict(orm)
            pbr["metallicFactor"], pbr["roughnessFactor"] = 0.0, 1.0
            m.pop("doubleSided", None)
        else:
            m["alphaMode"], m["alphaCutoff"], m["doubleSided"] = "MASK", 0.35, True
            pbr["metallicFactor"], pbr["roughnessFactor"] = 0.0, 0.72
    with open(path, "w") as f:
        json.dump(g, f, indent=1)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cache", default=os.path.join(os.path.expanduser("~"), ".cache", "showcase_assets"))
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else None)
    os.makedirs(MODELS, exist_ok=True)
    os.makedirs(PREFABS, exist_ok=True)
    bark_textures(args.cache)
    leaves = os.path.join(MODELS, "acacia_leaves_albedo.png")
    leaf_atlas(leaves)
    for name, (seed, trunk, canopy, radius, girth) in TREES.items():
        bpy.ops.wm.read_factory_settings(use_empty=True)
        materials = [material("acacia_bark", os.path.join(MODELS, "acacia_bark_albedo.jpg")), material("acacia_leaves", leaves)]
        tree = Tree(seed, trunk, canopy, radius, girth)
        objects = [build(f"{name}_LOD{lod}", tree, lod, materials) for lod in range(3)]
        counts = [sum(len(p.vertices) - 2 for p in o.data.polygons) for o in objects]
        # Trunk collider: a box up to the first fork.
        bm = bmesh.new()
        bmesh.ops.create_cube(bm, size=1.0)
        for v in bm.verts:
            v.co = (v.co.x * girth * 2.2, v.co.y * girth * 2.2, 0.0 if v.co.z < 0 else trunk)
        col = bpy.data.meshes.new(f"{name}_COL")
        bm.to_mesh(col)
        bm.free()
        col_obj = bpy.data.objects.new(f"{name}_COL", col)
        bpy.context.scene.collection.objects.link(col_obj)
        objects.append(col_obj)
        for o in objects:
            o.select_set(True)
        path = os.path.join(MODELS, f"{name}.gltf")
        bpy.ops.export_scene.gltf(filepath=path, export_format="GLTF_SEPARATE", use_selection=True, export_yup=True, export_apply=True,
                                  export_extras=True, export_animations=False, export_tangents=True, export_cameras=False,
                                  export_lights=False, export_vertex_color="NONE", export_image_format="AUTO")
        finish_gltf(path)
        prefab = {"version": 1,
                  "object": {"type": "GameObject", "name": name.replace("_", " ").capitalize(), "active": True, "position": [0, 0, 0],
                             "rotation": [0, 0, 0, 1], "scale": [1, 1, 1],
                             "components": [{"type": "ModelInstance", "enabled": True,
                                             "fields": {"path": f"models/showcase/{name}.gltf", "staticColliders": True}}]},
                  "icon": {"size": 192, "yaw": 35.0, "pitch": 10.0}}
        with open(os.path.join(PREFABS, f"{name}.prefab"), "w") as f:
            json.dump(prefab, f, indent=2)
            f.write("\n")
        print(f"{name}: {len(tree.branches)} branches, {len(tree.pads)} leaf pads, triangles {counts}", flush=True)


if __name__ == "__main__":
    main()
