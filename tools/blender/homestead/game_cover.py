"""The look-dev's ground cover as game assets: grass tufts, weeds, twigs and stones, and where they stand.

The look-dev scatters scanned plants and stones over the yard with density maps (``environment.py``:
``build_ground_cover``, ``build_stones``): tufts along the deck's edge and round everything that stands on the
ground, a green patch at the tap, pebbles in the drip trenches, stones along the path. This builds that
scatter without rendering it and writes

* ``models/homestead/<set>.gltf``: the scans it uses, each one a variant with three levels of detail;
* ``textures/homestead/<name>_albedo`` (its alpha cuts the plants out), ``_normal``, ``_orm`` and the
  materials that use them;
* ``models/homestead/cover.json``: every model's variants in file order and, per foliage layer, the
  instances the look-dev has near the house (layout x, y, yaw, scale, variant).

``game_scene.py`` turns ``cover.json`` into foliage layers and hand-placed instances::

    python3 game_cover.py [--assets DIR]

Runs in Blender's Python (``bpy``); needs the look-dev's download cache (``common.py``).
"""
import argparse
import json
import math
import os
import random
import sys

import bpy
import bmesh
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import common as hs          # noqa: E402
import environment as E      # noqa: E402
from game_trees import bleed, game_material             # noqa: E402

ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))

# The game's models: name -> (the look-dev's source collection (environment._src), LOD0 triangles at most, "plant",
# "tuft" or "solid"). A plant is thinned by whole blades and leaves; a tuft too, and its last level is two crossed
# cards with its picture (blades a pixel wide don't survive as triangles); a solid is reduced by edge collapse.
SETS = {
    "tufts": ("tufts", 6500, "tuft"),                   # dry grass: five tall tufts, three low ones (every blade of the scans)
    "grass_green": ("grass_green", 500, "plant"),
    "weeds": ("weeds", 500, "plant"),
    "weeds_green": ("weeds_green", 600, "plant"),
    "twigs": ("twigs", 260, "solid"),
    "yard_rocks": ("rocks", 420, "solid"),
    "yard_pebbles": ("pebbles", 160, "solid"),
}
LOD_SHARE = (1.0, 0.34, 0.1)            # each level's triangles, of LOD0's
LOD_WIDEN = (1.0, 1.25, 1.7)            # a plant's blades are this much wider in the coarser levels: fewer, but the tuft stays as full
TUFT_SHARE = (1.0, 0.45)                # a tuft's two mesh levels; the third is its cards
TUFT_WIDEN = (1.0, 1.3)
CARD_TILE_PX = 256                      # a tuft's picture from one side
CARD_GRID = 4                           # tiles a side of the card atlas: eight tufts from two sides
CARD_MARGIN = 1.06                      # a tile is this much larger than the tuft
CARD_SAMPLES = 32
CARD_UP = 0.75                          # how far a card's normals lean to the sky: lit like the ground it stands on, from both sides
# Texture sets: the look-dev source collection whose material it is -> the game's name for it.
TEXTURES = {"grass_tall": "tuft_tall", "grass_low": "tuft_low", "grass_green": "grass_green", "weeds": "weed_dry",
            "weeds_green": "weed_green", "twigs": "twigs", "rocks": "yard_rocks", "pebbles": "yard_pebbles"}
PLANT_CUTOFF = 0.5
# The plain's tufts are grass layers (ve::GrassLayer: they sway, and a layer takes one model): a tuft each of its own file.
# file name -> the scan
FIELD_TUFTS = {"veld_tuft_tall": "grass_medium_02_e", "veld_tuft_mid": "grass_medium_02_c", "veld_tuft_low": "grass_medium_01_large_b_LOD0"}
FIELD_TUFT_BUDGET = 2600                # a veld tuft's first level: a grass layer draws thousands of them, none as near as the yard's
ALPHA_FLOOR = 0.25                      # alpha below this is cleared: it would count in the smaller mips' coverage
PLANT_TRANSLUCENCY = {"tuft_tall": 0.45, "tuft_low": 0.45, "tuft_cards": 0.45, "grass_green": 0.4, "weed_dry": 0.35,
                      "weed_green": 0.4}                                # the look-dev's
PLANT_THROUGH_RGB = (1.0, 1.0, 0.85)    # common.add_leaf_translucency's tint
PLANT_ROUGHNESS = 1.0
# The path tracer's blades are also lit by each other and by the sunlit ground below them, which makes the look-dev's
# tufts half again as bright as their scans under the sun alone, and warmer. The engine has no such bounce between
# blades: the materials' base colour makes up for it (measured on the hero frame's sunlit yard, look-dev over engine).
PLANT_GAIN = {"tuft_tall": (1.5, 1.4, 1.25), "tuft_low": (1.35, 1.5, 1.1), "grass_green": (1.3, 1.45, 1.1),
              "weed_dry": (1.4, 1.35, 1.2), "weed_green": (1.3, 1.45, 1.1)}
STONE_BASE_SHADE = 0.4                  # a stone's colour where it meets the ground, of its own: the shade it stands in
STONE_BASE_REACH = 0.45                 # ...fading out by this share of its height
# A tuft's blades stand in each other's shade towards its foot, which neither the engine's grass shader (lit as the ground
# is) nor its shadow maps show: the tufts carry it as vertex colours, their cards in the picture.
TUFT_FOOT_SHADE = 0.38                  # a tuft's colour at its foot, of its own
TUFT_FOOT_REACH = 0.6                   # ...fading out by this share of its height
# The sky's light and the ground's bounce reach a blade past the tuft's other blades: deep in a tuft next to none of
# either arrives, which is what gives the look-dev's tufts their dark insides. Rays from each vertex measure it, and
# the vertex colours' alpha carries it: the game's tuft materials read alpha as occlusion ("vertexOcclusion"), which
# dims the fill light there and leaves the sun to the shadow maps.
TUFT_OCCLUSION_RAYS = 64
TUFT_OCCLUSION_LOW = -0.35              # the lowest ray's sine (20 degrees below level): the ground around lights a blade too
TUFT_BLADE_OPACITY = 0.8                # how much of the light a blade in the way keeps (its alpha map leaves about that much of it)
TUFT_SHADED_GROUND = 0.25               # the light from the ground under the tuft itself, of open ground's
# The look-dev's scatters: host -> (model, foliage layer, hand-placed within this many metres of HOUSE or None for all).
SCATTERS = {
    "grass_strip": ("tufts", "Tufts", None),
    "grass_field": ("tufts", "Tufts", 22.0),            # beyond: the layer's own rule (game_scene.py)
    "grass_green": ("grass_green", "Green grass", None),
    "weeds": ("weeds", "Weeds", 22.0),
    "weeds_green": ("weeds_green", "Green weeds", None),
    "pebbles_trench": ("yard_pebbles", "Trench pebbles", None),
    "stones": ("yard_rocks", "Yard rocks", None),
    "litter": ("twigs", "Twigs", None),
}
HOUSE = (-1.5, -1.0)                    # layout x, y: the middle of the house and its yard
PLACED_STONES = "Yard stones"           # the layout's loose stones and the path's edging: rocks and pebbles, one layer
STONE_SETS = ("yard_rocks", "yard_pebbles")


# ------------------------------------------------------------------------------------------- the look-dev
def scatter_surface(plan):
    """The invisible sheet the look-dev scatters on (environment.build_terrain's third object), without the ground."""
    x0, x1, y0, y1 = E.TERRAIN_FINE
    xs = np.array(E._lines(x0, x1, E.TERRAIN_CELL, E.TERRAIN_FAR, E.TERRAIN_GROWTH))
    ys = np.array(E._lines(y0, y1, E.TERRAIN_CELL, E.TERRAIN_FAR, E.TERRAIN_GROWTH))
    X, Y = np.meshgrid(xs, ys)
    co = np.stack([X, Y, E._terrain_heights(X, Y)], axis=-1).reshape(-1, 3)
    surface = E._grid_object(E.PREFIX + "scatter_surface", co, len(ys), len(xs))
    E._density_attributes(surface, plan, X.ravel(), Y.ravel())
    return surface


def scattered(hosts):
    """host name (without the look-dev's prefix) -> [(source object name, x, y, yaw, scale)] of its instances."""
    depsgraph = bpy.context.evaluated_depsgraph_get()
    depsgraph.update()
    names = {h.name: h.name[len(E.PREFIX):] for h in hosts}
    out = {n: [] for n in names.values()}
    for inst in depsgraph.object_instances:
        if not inst.is_instance or inst.parent is None or inst.parent.original.name not in names:
            continue
        loc, rot, scale = inst.matrix_world.decompose()
        out[names[inst.parent.original.name]].append((inst.object.original.name, loc.x, loc.y, rot.to_euler("ZYX").z, scale.x))
    return out


def source_objects(key):
    return sorted(bpy.data.collections[E.PREFIX + "src_" + key].objects, key=lambda o: o.name)


def texture_set(obj):
    """Which of TEXTURES an imported scan's material is: by the source collection it came in."""
    for key in TEXTURES:
        coll = bpy.data.collections.get(E.PREFIX + "src_" + key)
        if coll is not None and obj.name in coll.objects:
            return TEXTURES[key]
    raise KeyError(obj.name)


# ------------------------------------------------------------------------------------------------ textures
def image_behind(socket):
    """The image texture a material input reads, through whatever stands between (None: a plain value)."""
    seen, queue = set(), [link.from_node for link in socket.links]
    while queue:
        node = queue.pop(0)
        if node.name in seen:
            continue
        seen.add(node.name)
        if node.bl_idname == "ShaderNodeTexImage" and node.image is not None:
            return node.image
        for inp in node.inputs:
            queue.extend(link.from_node for link in inp.links)
    return None


def pixels(image):
    """A Blender image as rows from the top: float32 (h, w, 4), its stored values (sRGB for colour)."""
    w, h = image.size
    data = np.empty(w * h * 4, np.float32)
    image.pixels.foreach_get(data)
    return data.reshape(h, w, 4)[::-1]


def to_bytes(a):
    return np.clip(a * 255.0 + 0.5, 0, 255).astype(np.uint8)


def write_textures(name, mat, assets, plant):
    """A look-dev scan material's maps as textures/homestead/<name>_*; returns the game material's fields."""
    out = os.path.join(assets, "textures", "homestead")
    os.makedirs(out, exist_ok=True)
    bsdf = next(n for n in mat.node_tree.nodes if n.bl_idname == "ShaderNodeBsdfPrincipled")
    colour = image_behind(bsdf.inputs["Base Color"])
    rgb = pixels(colour)[..., :3]
    base = "textures/homestead/" + name
    fields = {"version": 1, "mode": "Opaque", "roughness": PLANT_ROUGHNESS, "metallic": 0.0, "normalStrength": 1.0}
    if plant:
        cut = image_behind(bsdf.inputs["Alpha"])
        alpha = pixels(cut)[..., 0] if cut is not None and cut != colour else pixels(colour)[..., 3]
        if alpha.shape != rgb.shape[:2]:
            alpha = np.asarray(Image.fromarray(to_bytes(alpha)).resize((rgb.shape[1], rgb.shape[0]), Image.LANCZOS), np.float32) / 255.0
        alpha = np.where(alpha < ALPHA_FLOOR, 0.0, alpha)             # the scans' faint smears between the blades: never drawn
        fields.update(plant_texture(assets, name, rgb, alpha))
        fields.update(baseColor=list(PLANT_GAIN.get(name, (1.0, 1.0, 1.0))) + [1.0])
    else:
        Image.fromarray(to_bytes(rgb)).save(os.path.join(out, name + "_albedo.jpg"), quality=88, optimize=True)
        fields.update(albedo=base + "_albedo.jpg")
    normal = image_behind(bsdf.inputs["Normal"])
    if normal is not None:
        Image.fromarray(to_bytes(pixels(normal)[..., :3])).save(os.path.join(out, name + "_normal.jpg"), quality=86, subsampling=0,
                                                                 optimize=True)
        fields.update(normal=base + "_normal.jpg")
    rough = image_behind(bsdf.inputs["Roughness"])
    if rough is not None:                                               # Poly Haven's packed map: occlusion, roughness, metal
        Image.fromarray(to_bytes(pixels(rough)[..., :3])).save(os.path.join(out, name + "_orm.jpg"), quality=84, optimize=True)
        fields.update(metallicRoughness=base + "_orm.jpg", occlusion=base + "_orm.jpg")
    return fields, rgb.reshape(-1, 3).mean(0)


def plant_texture(assets, name, rgb, alpha):
    """Write textures/homestead/<name>_albedo.png (rgb with alpha, both float rows from the top) and its settings."""
    out = os.path.join(assets, "textures", "homestead")
    os.makedirs(out, exist_ok=True)
    rgb = bleed(rgb, (alpha > 0.3).astype(np.float32))               # no dark fringes in the smaller mips
    image = Image.fromarray(to_bytes(rgb)).convert("RGBA")
    image.putalpha(Image.fromarray(to_bytes(alpha)))
    image.save(os.path.join(out, name + "_albedo.png"), optimize=True)
    with open(os.path.join(out, name + "_albedo.png.texture"), "w") as f:          # blades thinner than a texel stay a tuft
        json.dump({"type": "Color", "alphaCoverage": PLANT_CUTOFF}, f)
        f.write("\n")
    return {"version": 1, "mode": "Cutout", "albedo": "textures/homestead/%s_albedo.png" % name, "alphaCutoff": PLANT_CUTOFF,
            "roughness": PLANT_ROUGHNESS, "metallic": 0.0, "normalStrength": 1.0, "translucency": PLANT_TRANSLUCENCY[name],
            "translucencyColor": list(PLANT_THROUGH_RGB)}


def write_material(assets, name, fields):
    folder = os.path.join(assets, "materials", "homestead")
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, name + ".material"), "w") as f:
        json.dump(fields, f, indent=2)
        f.write("\n")


def to_linear(c):
    c = np.asarray(c, np.float64)
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


# -------------------------------------------------------------------------------------------------- meshes
def triangles(obj):
    return sum(len(p.vertices) - 2 for p in obj.data.polygons)


def islands(bm):
    """The mesh's connected pieces: lists of vertices."""
    seen, out = set(), []
    for start in bm.verts:
        if start.index in seen:
            continue
        seen.add(start.index)
        piece, stack = [], [start]
        while stack:
            v = stack.pop()
            piece.append(v)
            for e in v.link_edges:
                o = e.other_vert(v)
                if o.index not in seen:
                    seen.add(o.index)
                    stack.append(o)
        out.append(piece)
    return out


def thin(obj, target, widen, seed):
    """Take whole blades and leaves out at random until about ``target`` triangles are left; widen the rest."""
    bm = bmesh.new()
    bm.from_mesh(obj.data)
    bm.verts.ensure_lookup_table()
    bm.verts.index_update()
    pieces = islands(bm)
    rng = random.Random(seed)
    rng.shuffle(pieces)
    left = sum(len(f.verts) - 2 for f in bm.faces)
    doomed = []
    for piece in pieces[3:]:                    # (three stay whatever happens)
        if left <= target:
            break
        faces = {f for v in piece for f in v.link_faces}
        left -= sum(len(f.verts) - 2 for f in faces)
        doomed.extend(piece)
    gone = {v.index for v in doomed}
    if widen != 1.0:
        for piece in pieces:
            if piece[0].index in gone:
                continue
            cx = sum(v.co.x for v in piece) / len(piece)
            cy = sum(v.co.y for v in piece) / len(piece)
            foot = min(v.co.z for v in piece)
            for v in piece:                     # about the blade's own axis, and less at its foot: the tuft's base stays put
                k = 1.0 + (widen - 1.0) * min(1.0, (v.co.z - foot) / 0.05 + 0.3)
                v.co.x, v.co.y = cx + (v.co.x - cx) * k, cy + (v.co.y - cy) * k
    bmesh.ops.delete(bm, geom=doomed, context="VERTS")
    bm.to_mesh(obj.data)
    bm.free()


def collapse(obj, target):
    count = triangles(obj)
    if count <= target:
        return
    bm = bmesh.new()                    # a scan comes split along its UV seams: welded, or nothing collapses across them
    bm.from_mesh(obj.data)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-5)
    bm.to_mesh(obj.data)
    bm.free()
    mod = obj.modifiers.new("Decimate", "DECIMATE")
    mod.ratio = target / count
    mod.use_collapse_triangulate = True
    bpy.context.view_layer.objects.active = obj
    for o in bpy.context.selected_objects:
        o.select_set(False)
    obj.select_set(True)
    bpy.ops.object.modifier_apply(modifier=mod.name)


def dust(obj, grade, mean_rgb):
    """Vertex colours that settle the yard's dust on a stone's upward faces, as environment._grade_scans does in its
    material: the game's material multiplies the scan by them."""
    mult, amount = grade
    lit = np.maximum(to_linear(mean_rgb) * np.array(mult), 1e-4)                  # the scan's graded colour, linear
    layer = obj.data.color_attributes.new("Col", "BYTE_COLOR", "CORNER")
    mesh = obj.data
    heights = [v.co.z for v in mesh.vertices]
    foot, tall = min(heights), max(max(heights) - min(heights), 1e-4)
    for poly in mesh.polygons:
        for loop in poly.loop_indices:
            nz = mesh.corner_normals[loop].vector.z
            k = amount * min(1.0, max(0.0, (nz - 0.5) / 0.45))
            rgb = np.array(mult) * ((1.0 - k) + k * np.array(E.SCAN_DUST_RGB) / lit)
            # (the path tracer shades a stone's foot by the ground it stands on; the engine's shadow maps are too coarse)
            up = min(1.0, max(0.0, (mesh.vertices[mesh.loops[loop].vertex_index].co.z - foot) / (STONE_BASE_REACH * tall)))
            rgb = rgb * (STONE_BASE_SHADE + (1.0 - STONE_BASE_SHADE) * up * up * (3.0 - 2.0 * up))
            layer.data[loop].color = (*np.clip(rgb, 0.0, 1.0), 1.0)                # linear, as the exporter writes them
    obj.data.color_attributes.active_color = layer


def foot_shade(up):
    """How bright a tuft is at a height, ``up`` = 0 at its foot .. 1 at TUFT_FOOT_REACH of its height and above."""
    up = np.clip(up, 0.0, 1.0)
    return TUFT_FOOT_SHADE + (1.0 - TUFT_FOOT_SHADE) * up * up * (3.0 - 2.0 * up)


def openness(mesh, source):
    """Per vertex of ``mesh`` (a level of the tuft ``source``): how much of the light from around, the sky's and the
    bounce of the ground about the tuft, reaches it past the tuft's blades. 1 in the open .. about 0.2 deep inside."""
    bm = bmesh.new()
    bm.from_mesh(source.data)
    tree = BVHTree.FromBMesh(bm)
    lo = Vector((min(v.co.x for v in bm.verts), min(v.co.y for v in bm.verts), min(v.co.z for v in bm.verts)))
    hi = Vector((max(v.co.x for v in bm.verts), max(v.co.y for v in bm.verts), max(v.co.z for v in bm.verts)))
    bm.free()
    centre, reach = 0.5 * (lo + hi), 0.4 * max(hi.x - lo.x, hi.y - lo.y)       # the ground the tuft shades: most of its footprint
    rays = []
    for i in range(TUFT_OCCLUSION_RAYS):                                        # evenly over the sky and a band below level
        z = TUFT_OCCLUSION_LOW + (1.0 - TUFT_OCCLUSION_LOW) * (i + 0.5) / TUFT_OCCLUSION_RAYS
        r = math.sqrt(max(0.0, 1.0 - z * z))
        rays.append(Vector((r * math.cos(i * 2.399963229728653), r * math.sin(i * 2.399963229728653), z)))
    out = np.empty(len(mesh.vertices))
    for i, v in enumerate(mesh.vertices):
        light = 0.0
        for d in rays:
            start = v.co + d * 0.003                                            # (clear of the blade the vertex is on)
            if tree.ray_cast(start, d, 3.0)[0] is not None:
                light += 1.0 - TUFT_BLADE_OPACITY
            elif d.z < 0.0:
                ground = start + d * ((lo.z - start.z) / d.z)
                light += TUFT_SHADED_GROUND if math.hypot(ground.x - centre.x, ground.y - centre.y) < reach else 1.0
            else:
                light += 1.0
        out[i] = light / len(rays)
    return out


def shade_tuft(obj, source):
    """A tuft's vertex colours. Colour: darker towards its foot (the game's materials and its grass layers multiply by
    it). Alpha: how much of the fill light reaches the vertex (``openness``; the materials' vertexOcclusion reads it)."""
    mesh = obj.data
    layer = mesh.color_attributes.new("Col", "BYTE_COLOR", "CORNER")
    z = np.empty(len(mesh.vertices) * 3)
    mesh.vertices.foreach_get("co", z)
    z = z[2::3]
    corner = np.empty(len(mesh.loops), np.int64)
    mesh.loops.foreach_get("vertex_index", corner)
    k = foot_shade((z[corner] - z.min()) / (TUFT_FOOT_REACH * max(z.max() - z.min(), 1e-4)))
    layer.data.foreach_set("color", np.column_stack([k, k, k, openness(mesh, source)[corner]]).ravel())   # linear, as the exporter writes them
    mesh.color_attributes.active_color = layer


def foot_and_top(obj):
    """A tuft level's occlusion (its vertex colours' alpha) over its lowest third and over its highest."""
    mesh = obj.data
    colour = np.empty(len(mesh.loops) * 4)
    mesh.color_attributes.active_color.data.foreach_get("color", colour)
    corner = np.empty(len(mesh.loops), np.int64)
    mesh.loops.foreach_get("vertex_index", corner)
    z = np.empty(len(mesh.vertices) * 3)
    mesh.vertices.foreach_get("co", z)
    z = z[2::3][corner]
    up = (z - z.min()) / max(z.max() - z.min(), 1e-4)
    return float(colour[3::4][up < 1.0 / 3.0].mean()), float(colour[3::4][up > 2.0 / 3.0].mean())


def level(source, name, target, kind, widen, seed, material, grade, mean_rgb, foot=False):
    obj = source.copy()
    obj.data = source.data.copy()
    obj.name = obj.data.name = name
    obj.location = (0.0, 0.0, 0.0)
    bpy.context.scene.collection.objects.link(obj)
    for attr in list(obj.data.color_attributes):
        obj.data.color_attributes.remove(attr)
    if kind == "plant":
        if triangles(obj) > target or widen != 1.0:
            thin(obj, target, widen, seed)
        if triangles(obj) > 1.3 * target:       # one big piece (a weed's stem with its leaves): edge collapse does the rest
            collapse(obj, target)
    else:
        collapse(obj, target)
    obj.data.materials.clear()
    obj.data.materials.append(material)
    if grade is not None:
        dust(obj, grade, mean_rgb)
    elif foot:
        shade_tuft(obj, source)
    return obj


# ---------------------------------------------------------------------------------------------- tuft cards
def flat_material(mat, gain):
    """A look-dev scan material as its colour alone (times ``gain``, the game material's base colour), cut out by its
    alpha: what a card's picture is taken with."""
    bsdf = next(n for n in mat.node_tree.nodes if n.bl_idname == "ShaderNodeBsdfPrincipled")
    colour, cut = image_behind(bsdf.inputs["Base Color"]), image_behind(bsdf.inputs["Alpha"])
    flat = bpy.data.materials.new(mat.name + "_flat")
    flat.use_nodes = True
    tree = flat.node_tree
    tree.nodes.clear()
    out = tree.nodes.new("ShaderNodeOutputMaterial")
    mix = tree.nodes.new("ShaderNodeMixShader")
    clear = tree.nodes.new("ShaderNodeBsdfTransparent")
    glow = tree.nodes.new("ShaderNodeEmission")
    tex = tree.nodes.new("ShaderNodeTexImage")
    tex.image = colour
    gained = tree.nodes.new("ShaderNodeVectorMath")
    gained.operation = "MULTIPLY"
    gained.inputs[1].default_value = tuple(gain)
    tree.links.new(tex.outputs["Color"], gained.inputs[0])
    tree.links.new(gained.outputs["Vector"], glow.inputs["Color"])
    alpha = tex.outputs["Alpha"]
    if cut is not None and cut != colour:
        mask = tree.nodes.new("ShaderNodeTexImage")
        mask.image = cut
        alpha = mask.outputs["Color"]
    tree.links.new(alpha, mix.inputs["Fac"])
    tree.links.new(clear.outputs["BSDF"], mix.inputs[1])
    tree.links.new(glow.outputs["Emission"], mix.inputs[2])
    tree.links.new(mix.outputs["Shader"], out.inputs["Surface"])
    return flat


def tuft_cards(sources, assets, folder):
    """A picture of every tuft from two sides, one atlas: textures/homestead/tuft_cards_albedo.png.

    Returns, per tuft, ``(tile side in metres, centre x, centre y, foot z)``: view k of tuft i is tile ``2 * i + k`` of the
    atlas (rows from the bottom), a square of that side standing on the foot, centred on the tuft.
    """
    assert 2 * len(sources) <= CARD_GRID * CARD_GRID
    scene = bpy.data.scenes.new("hs_tuft_cards")
    flats, frames, talls = {}, [], []
    for i, src in enumerate(sources):
        co = np.array([v.co[:] for v in src.data.vertices])
        lo, hi = co.min(0), co.max(0)
        side = float(max(hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2])) * CARD_MARGIN
        cx, cy, foot = float(0.5 * (lo[0] + hi[0])), float(0.5 * (lo[1] + hi[1])), float(lo[2]) - 0.01 * side
        frames.append((side, cx, cy, foot))
        talls.append(float(hi[2] - lo[2]))
        mat = src.data.materials[0]
        if mat.name not in flats:
            flats[mat.name] = flat_material(mat, PLANT_GAIN.get(texture_set(src), (1.0, 1.0, 1.0)))
        for view in range(2):
            tile = 2 * i + view
            obj = bpy.data.objects.new("hs_card_src_%d_%d" % (i, view), src.data.copy())
            obj.data.materials.clear()
            obj.data.materials.append(flats[mat.name])
            scene.collection.objects.link(obj)
            k = 1.0 / side
            turn = -0.5 * math.pi * view            # the second view looks along the tuft's x: its y runs across the picture
            c, sn = math.cos(turn), math.sin(turn)
            obj.rotation_euler = (0.0, 0.0, turn)
            obj.scale = (k, k, k)
            px, py = (cx * c - cy * sn) * k, (cx * sn + cy * c) * k     # where the tuft's centre lands
            obj.location = ((tile % CARD_GRID) + 0.5 - px, -py, (tile // CARD_GRID) - foot * k)
    cam = bpy.data.objects.new("hs_card_camera", bpy.data.cameras.new("hs_card_camera"))
    cam.data.type = "ORTHO"
    cam.data.ortho_scale = float(CARD_GRID)
    cam.location = (0.5 * CARD_GRID, -10.0, 0.5 * CARD_GRID)
    cam.rotation_euler = (0.5 * math.pi, 0.0, 0.0)
    cam.data.clip_start, cam.data.clip_end = 0.1, 50.0
    scene.collection.objects.link(cam)
    scene.camera = cam
    scene.world = bpy.data.worlds.new("hs_card_world")
    scene.world.use_nodes = True
    scene.world.node_tree.nodes["Background"].inputs["Strength"].default_value = 0.0
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = CARD_SAMPLES
    scene.cycles.use_denoising = False
    scene.cycles.max_bounces = 0
    scene.cycles.transparent_max_bounces = 64
    scene.render.film_transparent = True
    scene.render.resolution_x = scene.render.resolution_y = CARD_GRID * CARD_TILE_PX
    scene.render.resolution_percentage = 100
    scene.view_settings.view_transform = "Standard"
    scene.view_settings.look = "None"
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGBA"
    scene.render.filepath = os.path.join(folder, "tuft_cards.png")
    with hs.quiet_output():
        bpy.ops.render.render(write_still=True, scene=scene.name)
    shot = np.asarray(Image.open(scene.render.filepath).convert("RGBA"), np.float32) / 255.0
    alpha = shot[..., 3]
    rgb = shot[..., :3] / np.maximum(alpha, 1e-4)[..., None]            # (stored colour is not premultiplied; be safe for either)
    rgb = np.where(alpha[..., None] > 1e-3, np.clip(shot[..., :3], 0.0, 1.0), 0.0)
    rows = (CARD_TILE_PX - 0.5 - np.arange(CARD_TILE_PX)) / CARD_TILE_PX       # a tile's rows as heights, 0 at its foot .. 1
    for i, (side, _, _, _) in enumerate(frames):
        shade = foot_shade((rows * side - 0.01 * side) / (TUFT_FOOT_REACH * talls[i]))
        for tile in (2 * i, 2 * i + 1):
            x0, y1 = (tile % CARD_GRID) * CARD_TILE_PX, rgb.shape[0] - (tile // CARD_GRID) * CARD_TILE_PX
            part = to_linear(rgb[y1 - CARD_TILE_PX:y1, x0:x0 + CARD_TILE_PX]) * shade[:, None, None]
            rgb[y1 - CARD_TILE_PX:y1, x0:x0 + CARD_TILE_PX] = np.where(part <= 0.0031308, part * 12.92, 1.055 * part ** (1.0 / 2.4) - 0.055)
    fields = plant_texture(assets, "tuft_cards", rgb, np.where(alpha < ALPHA_FLOOR, 0.0, alpha))
    fields.update(vertexOcclusion=1.0)                                  # (card_level: the cards carry their tuft's)
    write_material(assets, "homestead_tuft_cards", fields)
    for obj in list(scene.collection.objects):
        bpy.data.objects.remove(obj, do_unlink=True)
    bpy.data.scenes.remove(scene)
    return frames, float(alpha.mean())


def card_level(name, index, frame, material, tall, occlusion):
    """Two crossed squares with a tuft's two pictures (tuft_cards' tiles), their normals leaning to the sky. Their vertex
    colours' alpha runs from the tuft's occlusion at its foot to that at its top, ``tall`` metres up (``occlusion``:
    foot_and_top of its first level), so the fill light on a tuft is the same on its cards as on its blades."""
    side, cx, cy, foot = frame
    low, high = occlusion
    bm = bmesh.new()
    uv = bm.loops.layers.uv.new("UVMap")
    colour = bm.loops.layers.color.new("Col")
    for view in range(2):
        tile = 2 * index + view
        u0, v0 = (tile % CARD_GRID) / CARD_GRID, (tile // CARD_GRID) / CARD_GRID
        ax = (1.0, 0.0) if view == 0 else (0.0, 1.0)                 # the picture's across: the tuft's x, then its y
        corners = [(-0.5, 0.0), (0.5, 0.0), (0.5, 1.0), (-0.5, 1.0)]
        verts = [bm.verts.new((cx + ax[0] * a * side, cy + ax[1] * a * side, foot + b * side)) for a, b in corners]
        face = bm.faces.new(verts)
        for loop, (a, b) in zip(face.loops, corners):
            loop[uv].uv = (u0 + (a + 0.5) / CARD_GRID, v0 + b / CARD_GRID)
            loop[colour] = (1.0, 1.0, 1.0, min(1.0, low + (high - low) * b * side / max(tall, 1e-4)))
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    mesh.color_attributes.active_color = mesh.color_attributes["Col"]
    mesh.color_attributes.render_color_index = 0                    # (a layer made in a bmesh is not the one exported until told)
    normals = []
    for poly in mesh.polygons:
        n = poly.normal
        lean = (n.x * (1.0 - CARD_UP), n.y * (1.0 - CARD_UP), CARD_UP)
        length = math.sqrt(sum(c * c for c in lean))
        normals.extend([tuple(c / length for c in lean)] * len(poly.loop_indices))
    mesh.normals_split_custom_set(normals)
    mesh.materials.append(material)
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    return obj


def variant_order(path):
    """A written glTF's variants in the order the engine lists them: by each one's first level node (LodModel.cpp)."""
    with open(path) as f:
        nodes = json.load(f)["nodes"]
    order = []
    for node in nodes:
        base, _, lod = node["name"].rpartition("_LOD")
        if base and lod.isdigit() and base not in order:
            order.append(base)
    return order


def export_set(name, assets, scratch):
    key, budget, kind = SETS[name]
    sources = source_objects(key)
    made, report, materials = [], [], {}
    frames = None
    if kind == "tuft":
        frames, cover = tuft_cards(sources, assets, scratch)
        cards = game_material("homestead_tuft_cards")
        print("tuft cards: %d px, %.0f %% of the atlas is grass" % (CARD_GRID * CARD_TILE_PX, cover * 100.0), flush=True)
    for i, src in enumerate(sources):
        tex = texture_set(src)
        if tex not in materials:
            fields, mean_rgb = write_textures(tex, src.data.materials[0], assets, kind != "solid")
            grade = E.SCAN_GRADE.get(key)
            if grade is not None or kind == "tuft":
                fields.update(vertexColorWeight=1.0)
            if kind == "tuft":
                fields.update(vertexOcclusion=1.0)
            write_material(assets, "homestead_" + tex, fields)
            materials[tex] = (game_material("homestead_" + tex), grade, mean_rgb)
        material, grade, mean_rgb = materials[tex]
        top = min(budget, triangles(src))
        counts = []
        shares = zip(TUFT_SHARE, TUFT_WIDEN) if kind == "tuft" else zip(LOD_SHARE, LOD_WIDEN)
        for lod, (share, widen) in enumerate(shares):
            obj = level(src, "%s_%02d_LOD%d" % (name, i, lod), max(12, int(top * share)), "solid" if kind == "solid" else "plant", widen,
                        100 * i + lod, material, grade, mean_rgb, foot=kind == "tuft")
            made.append(obj)
            counts.append(triangles(obj))
        if kind == "tuft":
            made.append(card_level("%s_%02d_LOD%d" % (name, i, len(counts)), i, frames[i], cards, src.dimensions.z,
                                   foot_and_top(made[-len(counts)])))
            counts.append(triangles(made[-1]))
        report.append((src.name, counts))
    folder = os.path.join(assets, "models", "homestead")
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, name + ".gltf")

    def write(objects, to):
        for o in bpy.context.selected_objects:
            o.select_set(False)
        for o in objects:
            o.select_set(True)
        bpy.context.view_layer.objects.active = objects[0]
        with hs.quiet_output():
            bpy.ops.export_scene.gltf(filepath=to, export_format="GLTF_SEPARATE", use_selection=True, export_yup=True, export_apply=True,
                                      export_extras=True, export_animations=False, export_tangents=True, export_cameras=False,
                                      export_lights=False, export_vertex_color="NONE" if kind == "plant" else "ACTIVE",
                                      export_all_vertex_colors=False, export_image_format="NONE")

    write(made, path)
    field = {}
    if kind == "tuft":
        for file, scan in FIELD_TUFTS.items():
            i = [src.name for src in sources].index(scan)
            levels = [o for o in made if o.name.startswith("%s_%02d_LOD" % (name, i))]
            counts = report[i][1]
            if counts[0] > FIELD_TUFT_BUDGET:       # the yard's tuft has every blade; the field's gets its own, lighter mesh levels
                src, (material, grade, mean_rgb) = sources[i], materials[texture_set(sources[i])]
                lighter = [level(src, "%s_%02d_LOD%d" % (file, i, lod), max(12, int(FIELD_TUFT_BUDGET * share)), "plant", widen,
                                 100 * i + lod, material, grade, mean_rgb, foot=True)
                           for lod, (share, widen) in enumerate(zip(TUFT_SHARE, TUFT_WIDEN))]
                made.extend(lighter)
                card, kept = levels[-1], levels[-1].name
                card.name = "%s_%02d_LOD%d" % (file, i, len(lighter))       # one chain: the levels of a model share a name
                levels = lighter + [card]
                counts = [triangles(o) for o in levels]
                write(levels, os.path.join(folder, file + ".gltf"))
                card.name = kept
            else:
                write(levels, os.path.join(folder, file + ".gltf"))
            field[file] = {"scan": scan, "height": round(sources[i].dimensions.z, 3), "triangles": counts}
    order = [int(v.rsplit("_", 1)[1]) for v in variant_order(path)]
    for o in made:
        bpy.data.objects.remove(o, do_unlink=True)
    print("%s.gltf: %d variants; triangles %s" % (name, len(sources), ", ".join("/".join(str(c) for c in counts) for _, counts in report)),
          flush=True)
    out = {"variants": [sources[i].name for i in order], "triangles": [report[i][1] for i in order],
           "size": [[round(d, 3) for d in sources[i].dimensions] for i in order]}
    if field:
        out["field"] = field
        print("field tufts: " + ", ".join("%s (%s)" % (f, d["scan"]) for f, d in field.items()), flush=True)
    return out


# ---------------------------------------------------------------------------------------------- placements
def placements(found, stones, models):
    """Per foliage layer: {"model", "items": [[x, y, yaw, scale, variant]]} in layout coordinates."""
    layers = {}
    for host, (model, layer, reach) in SCATTERS.items():
        index = {n: i for i, n in enumerate(models[model]["variants"])}
        items = layers.setdefault(layer, {"model": model, "items": []})["items"]
        for source, x, y, yaw, scale in found.get(host, ()):
            if reach is not None and math.hypot(x - HOUSE[0], y - HOUSE[1]) > reach:
                continue
            items.append([round(x, 3), round(y, 3), round(yaw, 3), round(scale, 3), index[source]])
    # The layout's stones are copies of a rock or a big pebble: one layer over both models.
    by_mesh, variants = {}, []
    for model in STONE_SETS:
        for n in models[model]["variants"]:
            by_mesh[bpy.data.objects[n].data.name] = len(variants)
            variants.append((model, models[model]["variants"].index(n)))
    items = []
    for o in stones:
        items.append([round(o.location.x, 3), round(o.location.y, 3), round(o.rotation_euler.z, 3), round(o.scale.x, 3), by_mesh[o.data.name]])
    layers[PLACED_STONES] = {"models": list(STONE_SETS), "variants": variants, "items": items}
    return layers


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=ASSETS, help="assets folder to write into instead of sandbox/assets")
    ap.add_argument("--only", action="append", choices=sorted(SETS), help="write only this model (may repeat); cover.json keeps the others")
    ap.add_argument("--scratch", default=os.path.join(os.path.expanduser("~"), ".cache", "homestead_cover"),
                    help="folder for the renders the card atlas is made from")
    args = ap.parse_args(argv)
    hs.reset_scene()
    E._MATS.clear()
    plan = E._plan()
    surface = scatter_surface(plan)
    with hs.quiet_output():
        hosts = E.build_ground_cover(surface)
        stones = E.build_stones(plan)
    found = scattered(hosts)
    path = os.path.join(args.assets, "models", "homestead", "cover.json")
    models = {}
    if os.path.isfile(path):
        with open(path) as f:
            models = json.load(f).get("models", {})
    for name in SETS:
        if not args.only or name in args.only or name not in models:
            os.makedirs(args.scratch, exist_ok=True)
            models[name] = export_set(name, args.assets, args.scratch)
    layers = placements(found, stones, models)
    with open(path, "w") as f:
        json.dump({"models": models, "layers": layers}, f, separators=(",", ":"))
        f.write("\n")
    for layer, data in layers.items():
        print("%-16s %5d placed" % (layer, len(data["items"])), flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
