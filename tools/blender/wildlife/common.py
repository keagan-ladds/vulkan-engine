"""Shared by the animals: smooth profiles, lofted bodies, fins, texture helpers and the export to the game.

An animal is built in metres in Blender's axes looking along +Y (the game's -Z), Z up, at rest: a fish straight, a
bird with its wings spread level. No skeleton: ``creature.vert`` moves it (docs/26-wildlife.md).
"""
import json
import os

import bpy
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.abspath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))


def profile(keys):
    """A smooth curve through ``keys`` [(x, y), ...] that never overshoots them (monotone cubic)."""
    x, y = np.array([k[0] for k in keys], float), np.array([k[1] for k in keys], float)
    d = np.diff(y) / np.diff(x)
    m = np.concatenate([[d[0]], np.where(d[:-1] * d[1:] > 0, 2 * d[:-1] * d[1:] / np.where(d[:-1] + d[1:] == 0, 1, d[:-1] + d[1:]), 0), [d[-1]]])

    def at(q):
        q = np.clip(np.asarray(q, float), x[0], x[-1])
        i = np.clip(np.searchsorted(x, q) - 1, 0, len(x) - 2)
        h = x[i + 1] - x[i]
        t = (q - x[i]) / h
        return ((2 * t**3 - 3 * t**2 + 1) * y[i] + (t**3 - 2 * t**2 + t) * h * m[i] + (-2 * t**3 + 3 * t**2) * y[i + 1] + (t**3 - t**2) * h * m[i + 1])
    return at


def smoothstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def value_noise(shape, cells, seed, octaves=4):
    """Smooth noise 0..1 of an image, ``cells`` = (down, across) of the first octave."""
    rng = np.random.default_rng(seed)
    out, weight = np.zeros(shape), 0.0
    for o in range(octaves):
        c = (max(1, int(cells[0] * 2**o)), max(1, int(cells[1] * 2**o)))
        g = rng.random((c[0] + 2, c[1] + 2))
        y, x = np.linspace(0, c[0], shape[0], endpoint=False), np.linspace(0, c[1], shape[1], endpoint=False)
        yi, xi = y.astype(int), x.astype(int)
        fy, fx = (y - yi)[:, None], (x - xi)[None, :]
        fy, fx = fy * fy * (3 - 2 * fy), fx * fx * (3 - 2 * fx)
        a, b = g[np.ix_(yi, xi)], g[np.ix_(yi, xi + 1)]
        c0, d = g[np.ix_(yi + 1, xi)], g[np.ix_(yi + 1, xi + 1)]
        out += 0.5**o * ((a * (1 - fx) + b * fx) * (1 - fy) + (c0 * (1 - fx) + d * fx) * fy)
        weight += 0.5**o
    return out / weight


def srgb(a):
    a = np.clip(a, 0, 1)
    return np.where(a <= 0.0031308, a * 12.92, 1.055 * a ** (1 / 2.4) - 0.055)


def normal_map(height, metres_per_px, tilt=None):
    """A tangent-space normal map (OpenGL, +Y up the image) from heights in metres. tilt: extra slopes (dx, dy)."""
    dy, dx = np.gradient(height, metres_per_px[0], metres_per_px[1])
    if tilt is not None:
        dx, dy = dx + tilt[0], dy + tilt[1]
    n = np.stack([-dx, dy, np.ones_like(dx)], -1)       # (rows run down, V runs up)
    return n / np.linalg.norm(n, axis=-1, keepdims=True) * 0.5 + 0.5


def save(path, image, quality=94):
    """Writes a float image 0..1 (already encoded: sRGB for colours)."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    a = (np.clip(image, 0, 1) * 255 + 0.5).astype(np.uint8)
    im = Image.fromarray(a)
    im.save(path, **({"quality": quality, "subsampling": 0} if path.endswith(".jpg") else {"optimize": True}))
    print("wrote", os.path.relpath(path, ASSETS), im.size)


class Mesh:
    """Triangles and quads with a texture coordinate a corner."""

    def __init__(self):
        self.points, self.faces, self.uvs = [], [], []

    def grid(self, points, uvs, flip=False):
        """A sheet of quads through points[rows][columns] (arrays of 3), uvs the same shape of 2. Shares its corners."""
        points, uvs = np.asarray(points, float), np.asarray(uvs, float)
        rows, cols = points.shape[:2]
        first = len(self.points)
        self.points += [tuple(p) for p in points.reshape(-1, 3)]
        flat = uvs.reshape(-1, 2)
        for r in range(rows - 1):
            for c in range(cols - 1):
                q = [r * cols + c, r * cols + c + 1, (r + 1) * cols + c + 1, (r + 1) * cols + c]
                if flip:
                    q.reverse()
                # (a side of no length: a triangle)
                kept = [k for n, k in enumerate(q) if np.linalg.norm(points.reshape(-1, 3)[k] - points.reshape(-1, 3)[q[n - 1]]) > 1e-6]
                if len(kept) < 3:
                    continue
                self.faces.append(tuple(first + k for k in kept))
                self.uvs += [tuple(flat[k]) for k in kept]

    def object(self, name, material, weld=1e-5):
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata(self.points, [], self.faces)
        layer = mesh.uv_layers.new(name="UVMap")
        layer.data.foreach_set("uv", np.array(self.uvs, np.float32).ravel())
        mesh.materials.append(material)
        mesh.polygons.foreach_set("use_smooth", np.ones(len(mesh.polygons), bool))
        obj = bpy.data.objects.new(name, mesh)
        bpy.context.scene.collection.objects.link(obj)
        if weld:
            import bmesh
            b = bmesh.new()
            b.from_mesh(mesh)
            bmesh.ops.remove_doubles(b, verts=b.verts, dist=weld)
            b.to_mesh(mesh)
            b.free()
        mesh.update()
        return obj


def material(name, textures, cutoff=0.4):
    """A Blender material showing the game's textures (for the look-dev), with the game's material file as its ``material``
    property. textures: albedo (with alpha), normal, orm: file paths."""
    m = bpy.data.materials.new(name)
    m["material"] = f"materials/wildlife/{name}.material"
    if not m.node_tree:
        m.use_nodes = True
    tree = m.node_tree
    shader = next(n for n in tree.nodes if n.type == "BSDF_PRINCIPLED")

    def image(key, colour):
        node = tree.nodes.new("ShaderNodeTexImage")
        node.image = bpy.data.images.load(textures[key], check_existing=True)
        node.image.colorspace_settings.name = "sRGB" if colour else "Non-Color"
        return node
    albedo, normal, orm = image("albedo", True), image("normal", False), image("orm", False)
    tree.links.new(albedo.outputs["Color"], shader.inputs["Base Color"])
    cut = tree.nodes.new("ShaderNodeMath")
    cut.operation, cut.inputs[1].default_value = "GREATER_THAN", cutoff
    tree.links.new(albedo.outputs["Alpha"], cut.inputs[0])
    tree.links.new(cut.outputs[0], shader.inputs["Alpha"])
    split = tree.nodes.new("ShaderNodeSeparateColor")
    tree.links.new(orm.outputs["Color"], split.inputs[0])
    tree.links.new(split.outputs["Green"], shader.inputs["Roughness"])
    tree.links.new(split.outputs["Blue"], shader.inputs["Metallic"])
    bump = tree.nodes.new("ShaderNodeNormalMap")
    tree.links.new(normal.outputs["Color"], bump.inputs["Color"])
    tree.links.new(bump.outputs["Normal"], shader.inputs["Normal"])
    return m


def game_material(name, **fields):
    """The game's material file: ``materials/wildlife/<name>.material``."""
    path = os.path.join(ASSETS, "materials", "wildlife", name + ".material")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    base = {"version": 1, "mode": "Cutout", "alphaCutoff": 0.4, "albedo": f"textures/wildlife/{name}_albedo.png",
            "normal": f"textures/wildlife/{name}_normal.jpg", "metallicRoughness": f"textures/wildlife/{name}_orm.jpg",
            "occlusion": f"textures/wildlife/{name}_orm.jpg", "roughness": 1.0, "metallic": 1.0, "normalStrength": 1.0}
    with open(path, "w") as f:
        json.dump({**base, **fields}, f, indent=2)
        f.write("\n")


def export(name, objects):
    """``models/wildlife/<name>.gltf`` from the objects ``<name>_LOD0``, ``_LOD1``..."""
    path = os.path.join(ASSETS, "models", "wildlife", name + ".gltf")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    for o in bpy.context.scene.objects:
        o.select_set(o in objects)
    bpy.context.view_layer.objects.active = objects[0]
    bpy.ops.export_scene.gltf(filepath=path, export_format="GLTF_SEPARATE", use_selection=True, export_yup=True, export_tangents=True,
                              export_normals=True, export_materials="EXPORT", export_image_format="NONE", export_extras=True,
                              export_animations=False, export_vertex_color="NONE")
    for o in objects:
        o.data.calc_loop_triangles()
        print(o.name, len(o.data.loop_triangles), "triangles")


def lookdev(objects, out, views, size=(1600, 700), sun=(50, 0, 35)):
    """Cycles renders of the first level: views = [(name, camera position, target, lens mm)]."""
    from mathutils import Vector
    scene = bpy.context.scene
    for o in objects[1:]:
        o.hide_render = True
    world = scene.world or bpy.data.worlds.new("World")
    scene.world = world
    world.use_nodes = True
    sky = world.node_tree.nodes["Background"]
    ramp, coords, split = (world.node_tree.nodes.new(k) for k in ("ShaderNodeValToRGB", "ShaderNodeTexCoord", "ShaderNodeSeparateXYZ"))
    ramp.color_ramp.elements[0].position, ramp.color_ramp.elements[0].color = 0.45, (0.16, 0.15, 0.12, 1)
    ramp.color_ramp.elements[1].position, ramp.color_ramp.elements[1].color = 0.62, (0.55, 0.72, 0.95, 1)
    maths = world.node_tree.nodes.new("ShaderNodeMapRange")
    maths.inputs[1].default_value, maths.inputs[2].default_value = -1, 1
    links = world.node_tree.links
    links.new(coords.outputs["Generated"], split.inputs[0])
    links.new(split.outputs["Z"], maths.inputs[0])
    links.new(maths.outputs[0], ramp.inputs[0])
    links.new(ramp.outputs[0], sky.inputs[0])
    light = bpy.data.objects.new("Sun", bpy.data.lights.new("Sun", "SUN"))
    light.data.energy, light.data.angle = 4.0, 0.02
    light.rotation_euler = [np.radians(a) for a in sun]
    scene.collection.objects.link(light)
    camera = bpy.data.objects.new("Camera", bpy.data.cameras.new("Camera"))
    camera.data.clip_start = 0.01
    scene.collection.objects.link(camera)
    scene.camera = camera
    scene.render.engine = "CYCLES"
    scene.cycles.device, scene.cycles.samples, scene.cycles.use_denoising = "CPU", 48, False
    scene.render.resolution_x, scene.render.resolution_y = size
    for name, position, target, lens in views:
        camera.location, camera.data.lens = position, lens
        camera.rotation_euler = (Vector(target) - Vector(position)).to_track_quat("-Z", "Y").to_euler()
        scene.render.filepath = os.path.join(out, name + ".png")
        bpy.ops.render.render(write_still=True)
