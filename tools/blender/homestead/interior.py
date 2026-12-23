"""Furnish the homestead's one room for the game: scanned furniture, cloth, lamps, the room's probes.

``game_export.py`` bakes the house itself; the room it leaves holds what the look-dev frame shows through
the windows (bed, table, shelf, ladder). This script adds what a player standing in it sees::

    python3 interior.py --models   # download the scans (Poly Haven, CC0) into sandbox/assets/models/interior
    python3 interior.py --soft     # build the cloth and the fittings (bpy): models/interior/soft.gltf
    python3 interior.py --clear    # take the old bedding and jacket out of models/homestead/props.gltf
    python3 interior.py            # all three

and gives ``game_scene.py`` the room's objects (:func:`objects`): every piece is a ModelInstance of its
own, so it can be moved in the editor. All positions are layout points (``layout.py``: x to the west,
y to the back, z up, metres), yaw in degrees turning a piece that faces the front (-y) counterclockwise
seen from above.

A scan is stored as it comes (its glTF, textures as JPEG), less the nodes the room doesn't use. Run it
again after changing ``PIECES``: files already there are kept.
"""
import argparse
import json
import math
import os
import shutil
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import fetch_assets as fetch   # noqa: E402
import layout as L             # noqa: E402

ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
FOLDER = "models/interior"
CACHE = os.path.join(HERE, ".cache", "interior")

FLOOR = L.Z_FLOOR
WEST, BACK = L.FACE_IN_X, L.FACE_IN_Y      # the inner wall faces (east and front: negated)
TABLE = (0.90, 1.35, FLOOR + 0.75)         # the baked table's middle and top
CUPBOARD_TOP = FLOOR + 1.18
STAND_TOP = FLOOR + 0.62
BULB = (1.00, 0.10, 2.72)                  # the lamp holder's ceiling rose; the wire goes up to the tie beam
BED = (2.33, -0.80, FLOOR + 0.43)          # the mattress's middle and underside
BED_SIZE = (0.82, 1.80)
TIE_SOFFIT = 3.545

# The scans: id -> (texture size, nodes to leave out)
SCANS = {
    "painted_wooden_cabinet": ("2k", ()),
    "painted_wooden_cabinet_02": ("2k", ()),
    "painted_wooden_nightstand": ("1k", ()),
    "painted_wooden_chair_02": ("1k", ()),
    "painted_wooden_stool": ("1k", ()),
    "Rockingchair_01": ("2k", ()),
    "wooden_crate_02": ("2k", ()),
    "ornate_mirror_01": ("1k", ()),
    "hanging_picture_frame_03": ("1k", ()),
    "vintage_suitcase": ("1k", ("vintage_suitcase_01",)),
    "throw_pillows_01": ("1k", ()),
    "Lantern_01": ("1k", ()),
    "vintage_oil_lamp": ("1k", ("vintage_oil_lamp_flame",)),
    "pull_chain_light_socket": ("1k", ()),
    "brass_pot_01": ("1k", ()),
    "brass_pan_01": ("1k", ()),
    "metal_jug": ("1k", ()),
    "jug_01": ("1k", ()),
    "wooden_bowl_01": ("1k", ()),
    "sweet_potato": ("1k", ()),
    "yellow_onion": ("1k", ()),
    "plastic_thermos": ("1k", ()),
    "alarm_clock_01": ("1k", ()),
    "wicker_basket_02": ("1k", ()),
}

# The glass in the scans is transmission, or an alpha their JPEGs don't hold: the engine's own glass instead.
GLASS = {"Lantern_01": "Lantern_01_glass", "vintage_oil_lamp": "vintage_oil_lamp_glass",
         "alarm_clock_01": "alarm_clock_01_Glass", "hanging_picture_frame_03": "hanging_picture_frame_03_glass"}
GLASS_MATERIAL = "materials/interior_glass.material"

# name, scan, position, yaw, scale, solid (furniture stops the player, small things don't)
PIECES = (
    ("Kitchen cupboard", "painted_wooden_cabinet", (-2.16, BACK - 0.30, FLOOR), 0, 1.0, True),
    ("Dresser", "painted_wooden_cabinet_02", (-WEST + 0.34, 0.0, FLOOR), 90, 1.0, True),
    ("Night stand", "painted_wooden_nightstand", (2.54, 0.44, FLOOR), -90, 1.0, True),
    ("Chair", "painted_wooden_chair_02", (0.98, 0.74, FLOOR), 196, 0.85, True),
    ("Stool", "painted_wooden_stool", (0.05, 1.52, FLOOR), 12, 0.9, True),
    ("Rocking chair", "Rockingchair_01", (-1.72, -1.02, FLOOR - 0.095), 128, 0.95, True),
    ("Trunk", "wooden_crate_02", (2.52, 1.24, FLOOR + 0.01), 0, 0.98, True),
    ("Suitcase", "vintage_suitcase", (-2.62, -0.45, FLOOR), 90, 1.0, True),
    ("Mirror", "ornate_mirror_01", (WEST - 0.004, -0.55, 2.22), -90, 1.15, False),
    ("Portrait", "hanging_picture_frame_03", (WEST - 0.004, 0.45, 2.20), -90, 0.8, False),
    ("Pillows", "throw_pillows_01", (2.34, -0.10, FLOOR + 0.62), 0, 0.72, False),
    ("Hurricane lantern", "Lantern_01", (2.56, 0.52, STAND_TOP), -70, 1.0, False),
    ("Alarm clock", "alarm_clock_01", (2.50, 0.29, STAND_TOP), -75, 0.8, False),
    ("Oil lamp", "vintage_oil_lamp", (1.34, 1.52, TABLE[2] + 0.004), 0, 0.72, False),
    ("Lamp holder", "pull_chain_light_socket", BULB, 40, 1.0, False),
    ("Pot", "brass_pot_01", (-2.44, 1.52, CUPBOARD_TOP), 20, 0.85, False),
    ("Pan", "brass_pan_01", (-1.92, 1.50, CUPBOARD_TOP), -60, 1.0, False),
    ("Milk churn", "metal_jug", (-1.28, 1.58, FLOOR), 30, 1.7, True),
    ("Jug", "jug_01", (-2.50, 0.22, FLOOR + 1.135), 70, 0.9, False),
    ("Dresser bowl", "wooden_bowl_01", (-2.50, -0.20, FLOOR + 1.135), 80, 0.8, False),
    ("Bowl", "wooden_bowl_01", (1.02, 1.26, TABLE[2] + 0.004), 35, 0.9, False),
    ("Sweet potato 1", "sweet_potato", (0.99, 1.27, TABLE[2] + 0.075), 25, 1.2, False),
    ("Sweet potato 2", "sweet_potato", (1.06, 1.22, TABLE[2] + 0.070), 140, 1.1, False),
    ("Onion", "yellow_onion", (0.80, 1.17, TABLE[2] + 0.004), 0, 1.0, False),
    ("Flask", "plastic_thermos", (0.42, 1.54, TABLE[2] + 0.004), 25, 0.9, False),
    ("Basket", "wicker_basket_02", (2.50, 1.38, FLOOR + 0.445), 200, 1.1, False),
)
LYING = {"Sweet potato 1", "Sweet potato 2"}     # turned onto their side

# name, position, colour, intensity, range
LAMPS = (
    ("Bulb light", (BULB[0], BULB[1], BULB[2] - 0.135), (1.0, 0.76, 0.50), 6.0, 9.0),
    ("Lantern light", (2.56, 0.52, STAND_TOP + 0.10), (1.0, 0.58, 0.27), 1.6, 5.0),
    ("Oil lamp light", (1.34, 1.52, TABLE[2] + 0.365), (1.0, 0.60, 0.29), 2.0, 6.0),
)


# Mirrors: scan -> the normal map whose flat parts are made exactly flat (flatten)
MIRRORS = {"ornate_mirror_01": "textures/ornate_mirror_01_nor_gl_1k.jpg"}


# ------------------------------------------------------------------------------------------- the scans
def flatten(path):
    """Makes the flat parts of a normal map one value. JPEG leaves them stepping between 127 and 128 from block to
    block: half a degree, which in a mirror cuts the reflection into squares."""
    import numpy as np
    from PIL import Image
    pixels = np.array(Image.open(path).convert("RGB"))
    flat = (np.abs(pixels[..., :2].astype(int) - 128) <= 2).all(axis=-1) & (pixels[..., 2] >= 250)
    pixels[flat] = (128, 128, 255)
    Image.fromarray(pixels).save(path, quality=95, subsampling=0)


def fetch_models(assets):
    for scan, (size, left_out) in SCANS.items():
        listing = json.loads(fetch_url("%s/files/%s" % (fetch.API_URL, scan)))
        main = listing["gltf"][size]["gltf"]
        files = dict(main["include"], **{scan + ".gltf": main})
        target = os.path.join(assets, FOLDER, scan)
        total = 0
        for name, entry in sorted(files.items()):
            cached = safe_join(os.path.join(CACHE, size, scan), name)
            if not (os.path.exists(cached) and md5(cached) == entry["md5"]):
                os.makedirs(os.path.dirname(cached), exist_ok=True)
                data = fetch_url(entry["url"])
                with open(cached, "wb") as f:
                    f.write(data)
                if md5(cached) != entry["md5"]:
                    raise SystemExit("%s: %s does not match its checksum" % (scan, name))
            out = safe_join(target, name)
            os.makedirs(os.path.dirname(out), exist_ok=True)
            if name.endswith(".gltf"):
                with open(cached) as f:
                    doc = json.load(f)
                trim(doc, left_out)
                with open(out, "w") as f:
                    json.dump(doc, f, indent=1)
                    f.write("\n")
                used = {image["uri"] for image in doc.get("images", ())} | {b["uri"] for b in doc["buffers"]} | {name}
        for name in files:                       # (textures only a node that was left out used)
            out = safe_join(target, name)
            if name in used and not name.endswith(".gltf"):
                shutil.copyfile(safe_join(os.path.join(CACHE, size, scan), name), out)
            total += os.path.getsize(out) if os.path.exists(out) else 0
        if scan in MIRRORS:
            flatten(safe_join(target, MIRRORS[scan]))
        print("%-28s %5.1f MB" % (scan, total / 1e6))
        if scan in GLASS:
            write_json(os.path.join(target, scan + ".gltf.model"), {"materials": {GLASS[scan]: GLASS_MATERIAL}})
    write_json(os.path.join(assets, GLASS_MATERIAL), {
        "version": 1, "mode": "Transparent", "glass": True, "baseColor": [0.75, 0.8, 0.78, 0.04], "roughness": 0.06, "metallic": 0.0})


def write_json(path, data):
    with open(path, "w") as f:
        json.dump(data, f, indent=2)
        f.write("\n")


def fetch_url(url):
    import urllib.request
    from urllib.parse import urlparse
    if urlparse(url).scheme != "https" or urlparse(url).netloc not in fetch.ALLOWED_HOSTS:
        raise SystemExit("not a Poly Haven address: " + url)
    request = urllib.request.Request(url, headers={"User-Agent": fetch.USER_AGENT})
    with urllib.request.urlopen(request, timeout=fetch.TIMEOUT_S) as reply:
        return reply.read()


def md5(path):
    import hashlib
    with open(path, "rb") as f:
        return hashlib.md5(f.read()).hexdigest()


def safe_join(folder, name):
    path = os.path.normpath(os.path.join(folder, name))
    if not path.startswith(os.path.normpath(folder) + os.sep):
        raise SystemExit("a file outside its folder: " + name)
    return path


def trim(doc, left_out):
    """Drop the scene's nodes whose names start with one of `left_out`, and the materials and images only they used."""
    if not left_out:
        return
    scene = doc["scenes"][doc.get("scene", 0)]
    scene["nodes"] = [n for n in scene["nodes"] if not doc["nodes"][n].get("name", "").startswith(tuple(left_out))]
    keep = [doc["nodes"][n] for n in scene["nodes"]]
    if any("children" in n for n in keep):
        raise SystemExit("trim: only flat scenes")
    meshes = sorted({n["mesh"] for n in keep if "mesh" in n})
    for n in keep:
        if "mesh" in n:
            n["mesh"] = meshes.index(n["mesh"])
    doc["nodes"], doc["meshes"] = keep, [doc["meshes"][m] for m in meshes]
    scene["nodes"] = list(range(len(keep)))
    remap(doc, "materials", [p for m in doc["meshes"] for p in m["primitives"]], "material")
    refs = []
    for m in doc["materials"]:
        pbr = m.get("pbrMetallicRoughness", {})
        refs += [t for t in (pbr.get("baseColorTexture"), pbr.get("metallicRoughnessTexture"), m.get("normalTexture"),
                             m.get("occlusionTexture"), m.get("emissiveTexture")) if t]
    remap(doc, "textures", refs, "index")
    remap(doc, "images", doc["textures"], "source")


def remap(doc, key, users, field):
    used = sorted({u[field] for u in users})
    for u in users:
        u[field] = used.index(u[field])
    doc[key] = [doc[key][i] for i in used]


# ------------------------------------------------------------------------------- cloth and fittings (bpy)
FABRICS = {        # name -> (Poly Haven texture, its colour map, metres a tile, tint)
    "sheet": ("fabric_pattern_05", "col_01", 0.50, (0.86, 0.82, 0.74)),
    "blanket": ("wool_boucle", "Diffuse", 0.32, (0.95, 0.72, 0.60)),
    "tablecloth": ("fabric_pattern_07", "col_2", 0.40, (0.80, 0.80, 0.76)),
    "mat": ("hessian_230", "Diffuse", 0.27, (0.78, 0.62, 0.46)),
}


def build_soft(assets):
    import bpy
    import bmesh
    from mathutils import Vector, noise
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    out_dir = os.path.join(assets, FOLDER)
    tex_dir = os.path.join(CACHE, "fabric")
    os.makedirs(tex_dir, exist_ok=True)

    def image(fabric, key, name, colour):
        listing = json.loads(fetch_url("%s/files/%s" % (fetch.API_URL, fabric)))
        entry = listing[key]["1k"]["jpg"]
        path = os.path.join(tex_dir, "%s_%s.jpg" % (fabric, name))
        if not (os.path.exists(path) and md5(path) == entry["md5"]):
            with open(path, "wb") as f:
                f.write(fetch_url(entry["url"]))
        img = bpy.data.images.load(path)
        img.colorspace_settings.name = "sRGB" if colour else "Non-Color"
        return img

    def principled(name):
        m = bpy.data.materials.new("interior_" + name)
        m.use_nodes = True
        return m, m.node_tree, m.node_tree.nodes["Principled BSDF"]

    def fabric(name):
        tex, colour_key, _tile, tint = FABRICS[name]
        m, tree, bsdf = principled(name)
        m.use_backface_culling = False
        base = tree.nodes.new("ShaderNodeTexImage")
        base.image = image(tex, colour_key, "diff", True)
        mix = tree.nodes.new("ShaderNodeMix")          # (exported as baseColorFactor)
        mix.data_type, mix.blend_type = "RGBA", "MULTIPLY"
        mix.inputs["Factor"].default_value = 1.0
        mix.inputs[7].default_value = (*tint, 1.0)
        tree.links.new(base.outputs["Color"], mix.inputs[6])
        tree.links.new(mix.outputs[2], bsdf.inputs["Base Color"])
        arm = tree.nodes.new("ShaderNodeTexImage")
        arm.image = image(tex, "arm", "arm", False)
        split = tree.nodes.new("ShaderNodeSeparateColor")
        tree.links.new(arm.outputs["Color"], split.inputs["Color"])
        tree.links.new(split.outputs["Green"], bsdf.inputs["Roughness"])
        tree.links.new(split.outputs["Blue"], bsdf.inputs["Metallic"])
        nor = tree.nodes.new("ShaderNodeTexImage")
        nor.image = image(tex, "nor_gl", "nor", False)
        nmap = tree.nodes.new("ShaderNodeNormalMap")
        tree.links.new(nor.outputs["Color"], nmap.inputs["Color"])
        tree.links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])
        return m

    def grid(name, sx, sy, nx, ny, tile, z, at=(0, 0), fringe=0.0):
        """A sheet of cloth in the layout's axes, its weave mapped in metres."""
        bm = bmesh.new()
        uv = bm.loops.layers.uv.new("UVMap")
        rows = [[bm.verts.new((at[0] + (i / nx - 0.5) * sx, at[1] + (j / ny - 0.5) * sy, z)) for i in range(nx + 1)] for j in range(ny + 1)]
        for j in range(ny):
            for i in range(nx):
                f = bm.faces.new((rows[j][i], rows[j][i + 1], rows[j + 1][i + 1], rows[j + 1][i]))
                f.smooth = True
                for loop, (u, v) in zip(f.loops, ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1))):
                    loop[uv].uv = (u / nx * sx / tile, v / ny * sy / tile)
        me = bpy.data.meshes.new(name)
        bm.to_mesh(me)
        bm.free()
        o = bpy.data.objects.new(name, me)
        scene.collection.objects.link(o)
        return o

    def solid_box(name, centre, size, bevel):
        bm = bmesh.new()
        bmesh.ops.create_cube(bm, size=1.0)
        for v in bm.verts:
            v.co = Vector((v.co.x * size[0] + centre[0], v.co.y * size[1] + centre[1], v.co.z * size[2] + centre[2]))
        bmesh.ops.bevel(bm, geom=bm.edges[:], offset=bevel, segments=4, profile=0.6, affect="EDGES")
        for f in bm.faces:
            f.smooth = True
        me = bpy.data.meshes.new(name)
        bm.to_mesh(me)
        bm.free()
        o = bpy.data.objects.new(name, me)
        scene.collection.objects.link(o)
        return o

    def drape(cloth, frames, stiffness=6.0, mass=0.35):
        m = cloth.modifiers.new("cloth", "CLOTH")
        m.settings.quality = 8
        m.settings.mass = mass
        m.settings.tension_stiffness = m.settings.compression_stiffness = 18.0
        m.settings.bending_stiffness = stiffness
        m.settings.air_damping = 2.0
        m.collision_settings.distance_min = 0.006
        m.collision_settings.use_self_collision = True
        m.collision_settings.self_distance_min = 0.004
        m.point_cache.frame_start, m.point_cache.frame_end = 1, frames
        for f in range(1, frames + 1):
            scene.frame_set(f)
        me = bpy.data.meshes.new_from_object(cloth.evaluated_get(bpy.context.evaluated_depsgraph_get()))
        cloth.modifiers.clear()
        cloth.data = me

    def collide(o):
        o.modifiers.new("collision", "COLLISION")
        o.collision.thickness_outer = 0.004
        o.collision.cloth_friction = 12.0

    def thicken(o, by):
        m = o.modifiers.new("thick", "SOLIDIFY")
        m.thickness, m.offset = by, 1.0

    keep = []
    x, y, z = BED
    w, d = BED_SIZE
    # The mattress: a stuffed pad, sagging a little where people sit.
    mattress = solid_box("mattress", (x, y, z + 0.075), (w, d, 0.15), 0.045)
    sub = mattress.modifiers.new("sub", "SUBSURF")
    sub.levels = sub.render_levels = 3
    sub.subdivision_type = "SIMPLE"
    mattress.data = bpy.data.meshes.new_from_object(mattress.evaluated_get(bpy.context.evaluated_depsgraph_get()))
    mattress.modifiers.clear()
    uv = mattress.data.uv_layers.new(name="UVMap")
    for v in mattress.data.vertices:
        up = max(0.0, (v.co.z - z) / 0.15)
        sag = math.exp(-(((v.co.x - x) / 0.35) ** 2 + ((v.co.y - y + 0.15) / 0.55) ** 2))
        v.co.z += up * (-0.028 * sag + 0.008 * noise.noise(Vector((v.co.x * 5, v.co.y * 5, 1.0))))
    for poly in mattress.data.polygons:
        n = poly.normal
        for li in poly.loop_indices:
            p = mattress.data.vertices[mattress.data.loops[li].vertex_index].co
            t = FABRICS["sheet"][2]
            uv.data[li].uv = (p.x / t, p.y / t) if abs(n.z) > 0.6 else ((p.y / t, p.z / t) if abs(n.x) > abs(n.y) else (p.x / t, p.z / t))
        poly.use_smooth = True
    mattress.data.materials.append(fabric("sheet"))
    collide(mattress)
    keep.append(mattress)
    floor = solid_box("floor", (0.0, 0.0, FLOOR - 0.05), (6.0, 4.0, 0.1), 0.001)
    collide(floor)
    # The blanket: thrown over the lower two thirds, a corner pulled back, falling to the open side.
    blanket = grid("blanket", 1.42, 1.32, 74, 68, FABRICS["blanket"][2], z + 0.26, (x - 0.14, y - 0.24))
    for v in blanket.data.vertices:
        u, t = (v.co.x - x), (v.co.y - y)
        v.co.z += 0.05 * noise.noise(Vector((u * 3.0, t * 3.0, 4.0))) + 0.03 * noise.noise(Vector((u * 9.0, t * 6.0, 2.0)))
        v.co.y += 0.10 * u + 0.03 * noise.noise(Vector((u * 2.0, 0.0, 7.0)))
        if x + u > WEST - 0.03:                        # (tucked down along the wall)
            v.co.x = WEST - 0.03
    drape(blanket, 45)
    blanket.data.materials.append(fabric("blanket"))
    thicken(blanket, 0.007)
    keep.append(blanket)
    # The table cloth: over the middle of the baked table, hanging at the front.
    top = solid_box("table", (TABLE[0], TABLE[1], TABLE[2] - 0.017), (1.20, 0.60, 0.03), 0.004)
    collide(top)
    cloth = grid("tablecloth", 0.98, 0.92, 70, 64, FABRICS["tablecloth"][2], TABLE[2] + 0.012, (TABLE[0] + 0.04, TABLE[1] - 0.17))
    for v in cloth.data.vertices:
        v.co.z += 0.004 * noise.noise(Vector((v.co.x * 6, v.co.y * 6, 0.0)))
    drape(cloth, 40, stiffness=1.2, mass=0.2)
    for v in cloth.data.vertices:                      # (flat where things stand on it)
        if abs(v.co.y - TABLE[1]) < 0.29 and v.co.z > TABLE[2] - 0.004:
            v.co.z = TABLE[2] + 0.0035
    cloth.data.materials.append(fabric("tablecloth"))
    keep.append(cloth)
    # The floor mat by the bed: woven, curling at its corners.
    mat = grid("mat", 1.75, 1.05, 60, 36, FABRICS["mat"][2], FLOOR + 0.006, (0.62, -0.62))
    c, s = math.cos(math.radians(7)), math.sin(math.radians(7))
    for v in mat.data.vertices:
        u, t = v.co.x - 0.62, v.co.y + 0.62
        edge = max(abs(u) / 0.875, abs(t) / 0.525)
        corner = max(0.0, abs(u) / 0.875 + abs(t) / 0.525 - 1.75)
        v.co.z += 0.004 * (1 + noise.noise(Vector((u * 4, t * 4, 3.0)))) + 0.07 * corner ** 1.5 + 0.004 * edge ** 6
        u += 0.012 * noise.noise(Vector((t * 5, 1.0, 9.0))) * edge
        v.co.x, v.co.y = 0.62 + u * c - t * s, -0.62 + u * s + t * c
    mat.data.materials.append(fabric("mat"))
    thicken(mat, 0.006)
    keep.append(mat)

    # The lamp's wire, and what glows: a filament, two flames.
    def plain(name, colour, rough, glow=0.0):
        m, _tree, bsdf = principled(name)
        bsdf.inputs["Base Color"].default_value = (*colour, 1.0)
        bsdf.inputs["Roughness"].default_value = rough
        if glow:
            bsdf.inputs["Emission Color"].default_value = (*colour, 1.0)
            bsdf.inputs["Emission Strength"].default_value = glow
        return m

    def lathe(name, profile, at, material, segments=16):
        bm = bmesh.new()
        rings = []
        for r, h in profile:
            rings.append([bm.verts.new((at[0] + r * math.cos(2 * math.pi * k / segments), at[1] + r * math.sin(2 * math.pi * k / segments), at[2] + h))
                          for k in range(segments)])
        for a, b in zip(rings, rings[1:]):
            for k in range(segments):
                f = bm.faces.new((a[k], a[(k + 1) % segments], b[(k + 1) % segments], b[k]))
                f.smooth = True
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
        me = bpy.data.meshes.new(name)
        bm.to_mesh(me)
        bm.free()
        me.uv_layers.new(name="UVMap")
        o = bpy.data.objects.new(name, me)
        o.data.materials.append(material)
        scene.collection.objects.link(o)
        keep.append(o)

    flame = [(0.0002, 0.0), (0.0045, 0.004), (0.0060, 0.011), (0.0045, 0.022), (0.0018, 0.034), (0.0002, 0.042)]
    lathe("wire", [(0.0035, 0.0), (0.0035, TIE_SOFFIT - BULB[2] + 0.02)], BULB, plain("wire", (0.03, 0.028, 0.025), 0.6), 8)
    bulb = [(0.013 if k in (0, 8) else 0.010 + 0.0205 * math.sin(math.pi * min(1.0, (k + 1.2) / 9.2)), -0.052 - 0.0078 * k) for k in range(9)] + [(0.0004, -0.122)]
    lathe("bulb_glow", bulb, BULB, plain("bulb_glow", (1.0, 0.66, 0.34), 0.3, 60.0), 24)
    for lamp, (_n, at, colour, _i, _r) in zip(("lantern_flame", "oil_flame"), LAMPS[1:]):
        lathe(lamp, flame, (at[0], at[1], at[2] - 0.018), plain(lamp, colour, 0.5, 18.0), 12)

    for o in list(scene.objects):
        if o not in keep:
            bpy.data.objects.remove(o)
    # (the exporter turns z up into y up: the model's axes are the layout's as every part of the house has them)
    path = os.path.join(out_dir, "soft.gltf")
    os.makedirs(out_dir, exist_ok=True)
    scene.frame_set(1)
    bpy.ops.export_scene.gltf(filepath=path, export_format="GLTF_SEPARATE", export_texture_dir="soft", export_apply=True, export_animations=False,
                              export_image_format="JPEG", export_yup=True)
    print(path, sum(len(o.data.polygons) for o in keep), "faces")


# --------------------------------------------------------------------- the baked props this replaces
def clear_props(assets):
    """Take the look-dev's mattress, blanket and jacket out of the baked props: their triangles only, the atlas stays."""
    path = os.path.join(assets, "models", "homestead", "props.gltf")
    with open(path) as f:
        text = f.read()
    doc = json.loads(text)
    binary = os.path.join(os.path.dirname(path), doc["buffers"][0]["uri"])
    with open(binary, "rb") as f:
        data = bytearray(f.read())
    x, y, _z = BED
    # (in the model's axes: x, z, -y.) Whole pieces inside a box and at least so wide: the pad and the
    # blanket, no rail or spring; the jacket on its nail, which the cupboard stands in front of.
    old = (((x - 0.50, FLOOR + 0.30, -(y + 0.83)), (x + 0.50, FLOOR + 0.60, -(y - 0.95)), (0.7, 0.0, 1.0)),
           ((-1.80, 1.48, -BACK - 0.05), (-1.20, 2.36, -BACK + 0.16), (0.3, 0.5, 0.0)))
    sheet = 0
    for mesh in doc["meshes"]:
        for prim in mesh["primitives"]:
            pos, idx = doc["accessors"][prim["attributes"]["POSITION"]], doc["accessors"][prim["indices"]]
            if "material" not in prim:
                continue
            points = read_floats(doc, data, pos)
            view = doc["bufferViews"][idx["bufferView"]]
            start = view.get("byteOffset", 0) + idx.get("byteOffset", 0)
            code, size = {5123: ("H", 2), 5125: ("I", 4)}[idx["componentType"]]
            index = list(struct.unpack_from("<%d%s" % (idx["count"], code), data, start))
            islands = components(index, points)
            kept = []
            for t in range(0, len(index), 3):
                box = islands[t // 3]
                gone = any(all(lo[k] <= box[0][k] and box[1][k] <= hi[k] and box[1][k] - box[0][k] >= wide[k] for k in range(3)) for lo, hi, wide in old)
                if gone:
                    sheet += 1
                else:
                    kept += index[t:t + 3]
            struct.pack_into("<%d%s" % (len(kept), code), data, start, *kept)
            idx["count"] = len(kept)
            for k in ("min", "max"):
                idx.pop(k, None)
    with open(binary, "wb") as f:
        f.write(data)
    tab = "\t" if "\n\t" in text else 1 if "\n" in text else None
    with open(path, "w") as f:
        json.dump(doc, f, indent=tab, separators=(",", ":"))
    print("props.gltf: %d triangles of the old bedding and jacket taken out" % sheet)


def read_floats(doc, data, accessor):
    view = doc["bufferViews"][accessor["bufferView"]]
    start, stride = view.get("byteOffset", 0) + accessor.get("byteOffset", 0), view.get("byteStride", 12)
    return [struct.unpack_from("<3f", data, start + stride * i) for i in range(accessor["count"])]


def components(index, points):
    """For each triangle the bounds of the connected piece it belongs to (vertices joined by place)."""
    parent, at = {}, {}

    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a

    key = [at.setdefault(tuple(round(c, 4) for c in points[i]), i) for i in range(len(points))]
    for i in index:
        parent.setdefault(key[i], key[i])
    for t in range(0, len(index), 3):
        a, b, c = (find(key[i]) for i in index[t:t + 3])
        parent[b] = a
        parent[find(c)] = a
    bounds = {}
    for i in index:
        lo, hi = bounds.setdefault(find(key[i]), ([1e9] * 3, [-1e9] * 3))
        for k in range(3):
            lo[k], hi[k] = min(lo[k], points[i][k]), max(hi[k], points[i][k])
    return [bounds[find(key[index[t]])] for t in range(0, len(index), 3)]


# --------------------------------------------------------------------------------- for game_scene.py
def objects(game_object, comp, model_axes, quat_y):
    """The room's objects, children of the Homestead object. The arguments are game_scene.py's helpers."""
    out = [game_object("Cloth and fittings", components=[comp("ModelInstance", path=FOLDER + "/soft.gltf", staticColliders=False)])]
    for name, scan, at, yaw, scale, is_solid in PIECES:
        turn = quat_y(math.radians(yaw))
        if name in LYING:                              # (a quarter turn about x first)
            s = math.sqrt(0.5)
            turn = [round(turn[3] * s, 6), round(turn[1] * s, 6), round(-turn[1] * s, 6), round(turn[3] * s, 6)]
        o = game_object(name, [round(v, 4) for v in model_axes(at)], turn,
                        components=[comp("ModelInstance", path="%s/%s/%s.gltf" % (FOLDER, scan, scan), staticColliders=is_solid)])
        o["scale"] = [scale] * 3
        out.append(o)
    for name, at, colour, intensity, reach in LAMPS:
        out.append(game_object(name, [round(v, 4) for v in model_axes(at)], components=[comp(
            "PointLight", color=list(colour), intensity=intensity, range=reach, castShadows=True, sourceRadius=0.03)]))
    # What the room reflects: a box of its inner faces, captured from the middle at eye height.
    top = L.Z_PLATE_TOP
    size = (2.0 * WEST, top - FLOOR, 2.0 * BACK)
    middle = model_axes((0.0, 0.0, 0.5 * (FLOOR + top)))
    capture = model_axes((-0.35, -0.35, 2.25))
    out.append(game_object("Room reflections", [round(v, 4) for v in middle], components=[comp(
        "ReflectionProbe", size=[round(v, 3) for v in size], fade=0.25, captureOffset=[round(capture[k] - middle[k], 3) for k in range(3)])]))
    return game_object("Interior", children=out)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=ASSETS, help="the game's assets folder")
    ap.add_argument("--models", action="store_true", help="download the scans")
    ap.add_argument("--soft", action="store_true", help="build the cloth and the fittings")
    ap.add_argument("--clear", action="store_true", help="take the old bedding and jacket out of the baked props")
    args = ap.parse_args(argv)
    every = not (args.models or args.soft or args.clear)
    if args.models or every:
        fetch_models(args.assets)
    if args.clear or every:
        clear_props(args.assets)
    if args.soft or every:
        build_soft(args.assets)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
