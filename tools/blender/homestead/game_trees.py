"""The look-dev's thorn trees as game models for the engine's sandbox.

    python3 game_trees.py [--assets DIR] [--cache DIR] [--only NAME]

For every tree of ``TREES`` the look-dev tree is built (``environment.build_thorn_tree`` with the same
seed: the same crown pads, limbs and leaf sprays) and turned into ``models/homestead/<name>.gltf``:

* the wood as tubes with UVs along and round them, for a bark photo that repeats (a baked atlas would
  give a 10 m tree a few texels to the centimetre),
* every leaf spray the look-dev scatters as one card, mapped to its spray's picture in a 2 x 2 atlas and
  coloured by vertex colours the way the look-dev material varies sprays (the look-dev draws 150 quads a
  spray; a tree of the yard has twelve thousand sprays),
* three levels: ``<name>_LOD1`` and ``_LOD2`` keep fewer, larger cards and the thicker wood,
* ``<name>_COL``, a box round the trunk.

Textures go to ``textures/homestead``: ``thorn_bark_*`` and ``weaver_nest_*`` are Poly Haven photos (CC0),
``thorn_leaves_albedo.png`` is drawn here from the spray meshes. Materials: ``materials/homestead/
homestead_thorn_bark`` / ``_thorn_leaves`` / ``_weaver_nest``. ``game_scene.py`` places the trees.
Needs ``bpy`` 5.x, ``numpy`` and ``Pillow``.
"""
import argparse
import json
import math
import os
import random
import sys
from types import SimpleNamespace

import bpy
import bmesh
import numpy as np
from mathutils import Vector
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import common as hs          # noqa: E402
import environment as E      # noqa: E402
import layout as L           # noqa: E402
from game_ground import fetch                           # noqa: E402

ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))

# Photos: (name, Poly Haven texture, linear multiplier of its colour: the look-dev's tints)
PHOTOS = (("thorn_bark", "bark_brown_02", E.BARK_TINT), ("weaver_nest", "riet_01", E.NEST_TINT))
BARK_TILE_M = 1.0             # the bark photo's height on the trunk
NEST_TILE_M = 0.25

LEAF_ATLAS_PX = 1024          # 2 x 2 sprays
LEAF_DRAW_SCALE = 4           # drawn this much larger and reduced: smooth edges of 6 mm leaflets
LEAF_CUTOFF = 0.5             # with the atlas's alphaCoverage setting: the crown stays as open in the distance as it is close up
LEAF_TINT = (1.0, 0.98, 0.62)   # under the engine's blue sky light the look-dev's olive reads too cool: less blue
LEAF_TRANSLUCENCY = 0.45
LEAF_THROUGH_RGB = (0.95, 1.0, 0.52)      # the look-dev's translucent tint (1.1, 1.15, 0.6), within 0..1
CARD_MARGIN_M = 0.004         # round a spray's box
TWIG_RGB = (0.09, 0.07, 0.05)  # environment._twig_material

# Levels: (share of the cards kept, their size, tube sides per kind, every n-th point of a tube, kinds left out)
LEVELS = (
    (1.0, 1.0, {"trunk": 14, "limb": 9, "branch": 5, "twig": 3}, 1, ()),
    (0.38, 1.6, {"trunk": 8, "limb": 6, "branch": 4}, 2, ("twig",)),
    (0.11, 3.0, {"trunk": 6, "limb": 4, "branch": 3}, 3, ("twig",)),
)
THIN_BRANCH_M = (0.0, 0.0, 0.035)     # a level leaves out branches thinner than this at their foot


def _spec(height, crown, depth, trunk, fork, seed, limbs, density=E.FOLIAGE_DENSITY, spray_scale=1.0, nests=0):
    return SimpleNamespace(height=height, crown_dia=crown, crown_depth=depth, trunk_dia=trunk, fork_height=fork, seed=seed,
                           n_limbs=limbs, density=density, spray_scale=spray_scale, nests=nests)


def _small(k):
    """One of the look-dev's template acacias of the plain (environment._far_acacias), with larger, fewer sprays."""
    rng = random.Random(E.SEED + 900 + k)
    h = rng.uniform(4.0, 6.5)
    crown, fork = h * rng.uniform(1.2, 1.6), h * rng.uniform(0.25, 0.4)
    return _spec(h, crown, h * 0.33, 0.055 * h, fork, E.SEED + 900 + k, rng.choice((2, 3, 4)), E.FOLIAGE_DENSITY * 0.9, E.SPRAY_SCALE_SMALL)


def trees():
    """{model name: what to build}: the layout's two trees as environment.build_trees makes them, three small ones."""
    t1, t2 = (t for t in L.TREES if t.kind == "umbrella thorn")
    nests = L.yard()["weaver_nests"]
    out = {}
    for k, t in enumerate((t1, t2)):
        count = random.Random(E.SEED).randint(*nests["count"]) if t.key == nests["tree"] else 0
        out["thorn_" + t.key.lower()] = _spec(t.height, t.crown_dia, t.crown_depth, t.trunk_dia, t.fork_height, E.SEED + 101 * (k + 1),
                                              4 if k == 0 else 5, nests=count)
    for k, letter in enumerate("abc"):
        out["thorn_small_" + letter] = _small(k)
    return out


TREES = trees()


# ---------------------------------------------------------------------------------------------- textures
def to_srgb(x):
    x = np.clip(np.asarray(x, np.float64), 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * np.power(x, 1.0 / 2.4) - 0.055)


def photos(assets, cache):
    """The bark and nest photos as <name>_albedo / _normal / _orm (1K) in textures/homestead."""
    out = os.path.join(assets, "textures", "homestead")
    os.makedirs(out, exist_ok=True)
    for name, asset, _ in PHOTOS:
        folder = os.path.join(cache, asset)
        fetch("https://api.polyhaven.com/files/" + asset, os.path.join(folder, "files.json"))
        with open(os.path.join(folder, "files.json")) as f:
            files = json.load(f)
        maps = {}
        for key in ("Diffuse", "nor_gl", "Rough", "AO"):
            url = files[key]["1k"]["jpg"]["url"]
            maps[key] = os.path.join(folder, os.path.basename(url))
            fetch(url, maps[key])
        Image.open(maps["Diffuse"]).convert("RGB").save(os.path.join(out, name + "_albedo.jpg"), quality=88, optimize=True)
        Image.open(maps["nor_gl"]).convert("RGB").save(os.path.join(out, name + "_normal.jpg"), quality=86, subsampling=0, optimize=True)
        rough = Image.open(maps["Rough"]).convert("L")
        ao = Image.open(maps["AO"]).convert("L").resize(rough.size)
        Image.merge("RGB", (ao, rough, Image.new("L", rough.size, 0))).save(os.path.join(out, name + "_orm.jpg"), quality=84, optimize=True)


def spray_colour(r):
    """The look-dev leaf material's colour of the spray whose random number is r (linear RGB; environment._leaf_material)."""
    a, b = np.array(E.LEAF_RGB_A), np.array(E.LEAF_RGB_B)
    return (a + (b - a) * (0.175 + 0.65 * r)) * (0.78 + 0.45 * ((r * 7.31) % 1.0))


LEAF_WHITE = np.max([spray_colour(r) for r in np.linspace(0.0, 1.0, 400, endpoint=False)], axis=0)   # the atlas's leaf colour


def spray_boxes(sprays):
    """Per spray mesh: (x0, y0, x1, y1, mean z) of its vertices, with CARD_MARGIN_M round them."""
    out = []
    for o in sprays:
        co = np.array([v.co[:] for v in o.data.vertices])
        m = CARD_MARGIN_M
        out.append((co[:, 0].min() - m, co[:, 1].min() - m, co[:, 0].max() + m, co[:, 1].max() + m, float(co[:, 2].mean())))
    return out


def leaf_atlas(sprays, boxes, path):
    """The four sprays seen from above, one a tile, cut out by alpha; each leaflet a little lighter or darker."""
    k = LEAF_DRAW_SCALE
    tile = LEAF_ATLAS_PX // 2 * k
    img = Image.new("RGB", (2 * tile, 2 * tile), (0, 0, 0))
    mask = Image.new("L", (2 * tile, 2 * tile), 0)
    draw, cover = ImageDraw.Draw(img), ImageDraw.Draw(mask)
    rng = random.Random(E.SEED)
    twig = np.array(TWIG_RGB) / np.maximum(spray_colour(0.5) / LEAF_WHITE, 1e-6)       # (shown through an average spray's tint)
    for i, (o, (x0, y0, x1, y1, _)) in enumerate(zip(sprays, boxes)):
        ox, oy = (i % 2) * tile, (1 - i // 2) * tile            # tile (0, 0) is the bottom left of the UV square
        for p in sorted(o.data.polygons, key=lambda p: -p.material_index):         # the twig first, leaflets over it
            pts = []
            for v in (o.data.vertices[j].co for j in p.vertices):
                pts.append((ox + (v.x - x0) / (x1 - x0) * tile, oy + (1.0 - (v.y - y0) / (y1 - y0)) * tile))
            if p.material_index == 1:
                rgb = twig
            else:
                rgb = LEAF_WHITE * (1.0 + 0.3 * (rng.random() - 0.5)) * np.array((1.0 + 0.1 * (rng.random() - 0.5), 1.0, 1.0))
            draw.polygon(pts, fill=tuple(int(round(c * 255.0)) for c in to_srgb(rgb)))
            cover.polygon(pts, fill=255)
    # Reduced as coverage-weighted colour, then the leaves' colour bled under the transparent texels (no dark
    # fringes in the smaller mips).
    n = LEAF_ATLAS_PX
    solid = (np.asarray(mask, np.float32) / 255.0).reshape(n, k, n, k)
    colour = (np.asarray(img, np.float32).reshape(n, k, n, k, 3) * solid[..., None]).sum((1, 3))
    alpha = solid.mean((1, 3))
    colour = bleed(colour / np.maximum(solid.sum((1, 3)), 1e-6)[..., None], (alpha > 0.0).astype(np.float32))
    out = Image.fromarray(np.clip(colour + 0.5, 0, 255).astype(np.uint8)).convert("RGBA")
    out.putalpha(Image.fromarray(np.clip(alpha * 255.0 + 0.5, 0, 255).astype(np.uint8)))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    out.save(path, optimize=True)
    return float(alpha.mean())


def bleed(image, weight):
    """Give the texels of weight 0 the colour of the nearest weighted ones (pull-push over the mip chain; sides: powers of two)."""
    levels = [(image * weight[..., None], weight.astype(np.float32))]
    while max(levels[-1][0].shape[:2]) > 1:
        c, w = levels[-1]
        h, wd = c.shape[0] // 2, c.shape[1] // 2
        levels.append((c.reshape(h, 2, wd, 2, -1).sum((1, 3)), w.reshape(h, 2, wd, 2).sum((1, 3))))
    c, w = levels[-1]
    coarse = c / np.maximum(w, 1e-8)[..., None]
    for c, w in reversed(levels[:-1]):
        up = np.repeat(np.repeat(coarse, 2, 0), 2, 1)
        coarse = np.where((w > 1e-3)[..., None], c / np.maximum(w, 1e-8)[..., None], up)
    return coarse


def write_materials(assets):
    folder = os.path.join(assets, "materials", "homestead")
    os.makedirs(folder, exist_ok=True)

    def photo(name, tint):
        t = "textures/homestead/" + name
        return {"version": 1, "mode": "Opaque", "albedo": t + "_albedo.jpg", "normal": t + "_normal.jpg", "metallicRoughness": t + "_orm.jpg",
                "occlusion": t + "_orm.jpg", "baseColor": list(tint) + [1.0], "roughness": 1.0, "metallic": 0.0, "normalStrength": 1.0}
    data = {"homestead_" + name: photo(name, tint) for name, _, tint in PHOTOS}
    data["homestead_thorn_leaves"] = {
        "version": 1, "mode": "Cutout", "albedo": "textures/homestead/thorn_leaves_albedo.png", "alphaCutoff": LEAF_CUTOFF,
        "baseColor": list(LEAF_TINT) + [1.0], "roughness": 0.5, "metallic": 0.0, "vertexColorWeight": 1.0,
        "translucency": LEAF_TRANSLUCENCY, "translucencyColor": list(LEAF_THROUGH_RGB)}
    for name, fields in data.items():
        with open(os.path.join(folder, name + ".material"), "w") as f:
            json.dump(fields, f, indent=2)
            f.write("\n")


# ------------------------------------------------------------------------------------------------ meshes
def game_material(name):
    mat = bpy.data.materials.get(name) or bpy.data.materials.new(name)
    mat["material"] = "materials/homestead/%s.material" % name
    return mat


def tube(bm, uv, col, pts, radii, sides, rng=None, flare=None, tile=BARK_TILE_M):
    """environment._tube with fewer sides and UVs: u round the tube, v along it in bark tiles.

    It takes the random numbers ``_tube`` takes, so a tree's wobbles and root flare are the look-dev's.
    """
    n = len(pts)
    t_prev = (pts[1] - pts[0]).normalized()
    ref = Vector((0.0, 0.0, 1.0)) if abs(t_prev.z) < 0.9 else Vector((1.0, 0.0, 0.0))
    nrm = t_prev.cross(ref).normalized()
    phase = rng.uniform(0.0, 6.28) if rng else 0.0
    around = max(1, round(2.0 * math.pi * radii[0] / tile))
    per_metre = around / (2.0 * math.pi * max(radii[0], 1e-4))        # v per metre: the bark keeps its proportions
    rings, v = [], 0.0
    for i, p in enumerate(pts):
        t = (pts[min(i + 1, n - 1)] - pts[max(i - 1, 0)]).normalized()
        nrm = t_prev.rotation_difference(t) @ nrm
        nrm = (nrm - t * nrm.dot(t)).normalized()
        t_prev = t
        b = t.cross(nrm)
        if i:
            v += (p - pts[i - 1]).length * per_metre
        ring = []
        for k in range(sides):
            a = 2.0 * math.pi * k / sides
            r = radii[i]
            if rng is not None:
                r *= 1.0 + 0.07 * math.sin(3.0 * a + phase + 0.7 * i) + 0.04 * math.sin(7.0 * a - phase)
            if flare is not None:
                z0, hgt, amount, lobes = flare
                r *= 1.0 + amount * math.exp(-max(p.z - z0, 0.0) / hgt) * (0.55 + 0.45 * math.cos(lobes * a + phase) ** 2)
            ring.append(bm.verts.new(p + (nrm * math.cos(a) + b * math.sin(a)) * r))
        rings.append((ring, v))
    for (r0, v0), (r1, v1) in zip(rings, rings[1:]):
        for k in range(sides):
            f = bm.faces.new((r0[k], r0[(k + 1) % sides], r1[(k + 1) % sides], r1[k]))
            f.smooth = True
            u0, u1 = k / sides * around, (k + 1) / sides * around
            for loop, st in zip(f.loops, ((u0, v0), (u1, v0), (u1, v1), (u0, v1))):
                loop[uv].uv = st
                loop[col] = (1.0, 1.0, 1.0, 1.0)


def skeleton(spec):
    """(branch tubes, crown pads) of the look-dev tree standing at the origin: environment.build_thorn_tree's."""
    rng = random.Random(spec.seed)
    radius = spec.crown_dia / 2.0
    pads = E._crown_pads(rng, 0.0, 0.0, spec.height, radius, spec.crown_depth)
    tubes = E._tree_skeleton(rng, 0.0, 0.0, 0.0, spec.height, radius, spec.crown_depth, spec.trunk_dia / 2.0, spec.fork_height, pads,
                             spec.n_limbs)
    return rng, tubes, pads


def build_level(name, spec, level, cards, boxes, nests):
    """One level of a tree as a mesh object: wood, leaf cards and (level 0 and 1) the nests."""
    keep, grow, sides, step, left_out = LEVELS[level]
    bm = bmesh.new()
    uv = bm.loops.layers.uv.new("UVMap")
    col = bm.loops.layers.float_color.new("Col")
    rng, tubes, _ = skeleton(spec)
    for pts, radii, _, kind in tubes:
        wobble = rng if kind in ("trunk", "limb") else None
        if kind in left_out or (kind == "branch" and radii[0] < THIN_BRANCH_M[level]):
            if wobble is not None:
                wobble.uniform(0.0, 6.28)                   # (keeps the later tubes' wobbles in step)
            continue
        if step > 1 and len(pts) > 3:
            pick = sorted(set(range(0, len(pts), step)) | {len(pts) - 1})
            pts, radii = [pts[i] for i in pick], [radii[i] for i in pick]
        tube(bm, uv, col, pts, radii, sides[kind], rng=wobble, flare=(0.0, 0.35, 0.65, 3) if kind == "trunk" else None)
    wood_faces = len(bm.faces)

    pick = random.Random(spec.seed + 7 * level)
    for matrix, spray, r in cards:
        if pick.random() > keep:
            continue
        x0, y0, x1, y1, z = boxes[spray]
        cx, cy = 0.5 * (x0 + x1), 0.5 * (y0 + y1)
        hx, hy = 0.5 * (x1 - x0) * grow, 0.5 * (y1 - y0) * grow
        corners = [(cx - hx, cy - hy), (cx + hx, cy - hy), (cx + hx, cy + hy), (cx - hx, cy + hy)]
        f = bm.faces.new([bm.verts.new(matrix @ Vector((x, y, z))) for x, y in corners])
        f.material_index = 1
        f.smooth = False
        u0, v0 = 0.5 * (spray % 2), 0.5 * (spray // 2)
        tint = tuple(spray_colour(r) / LEAF_WHITE) + (1.0,)
        for loop, st in zip(f.loops, ((u0, v0), (u0 + 0.5, v0), (u0 + 0.5, v0 + 0.5), (u0, v0 + 0.5))):
            loop[uv].uv = st
            loop[col] = tint
    card_faces = len(bm.faces) - wood_faces

    mesh = bpy.data.meshes.new("%s_LOD%d" % (name, level))
    bm.to_mesh(mesh)
    bm.free()
    mesh.materials.append(game_material("homestead_thorn_bark"))
    mesh.materials.append(game_material("homestead_thorn_leaves"))
    mesh.color_attributes.active_color = mesh.color_attributes["Col"]
    mesh.color_attributes.render_color_index = mesh.color_attributes.find("Col")
    obj = bpy.data.objects.new(mesh.name, mesh)
    hs.link_object(obj)
    parts = [obj]
    if nests is not None and level < 2:
        parts.append(nest_copy(nests, level))
    if len(parts) > 1:
        for o in bpy.context.selected_objects:
            o.select_set(False)
        for o in parts:
            o.select_set(True)
        bpy.context.view_layer.objects.active = obj
        bpy.ops.object.join()
    return obj, wood_faces, card_faces


def nest_copy(nests, level):
    """A copy of the look-dev's weaver nests with UVs for the straw photo (level 1: thinned)."""
    obj = nests.copy()
    obj.data = nests.data.copy()
    hs.link_object(obj)
    me = obj.data
    me.materials.clear()
    me.materials.append(game_material("homestead_weaver_nest"))
    for o in bpy.context.selected_objects:
        o.select_set(False)
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    if level:
        mod = obj.modifiers.new("thin", "DECIMATE")
        mod.ratio = 0.3
        bpy.ops.object.modifier_apply(modifier=mod.name)
        me = obj.data
    while me.uv_layers:
        me.uv_layers.remove(me.uv_layers[0])
    me.uv_layers.new(name="UVMap")
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.uv.smart_project(angle_limit=math.radians(66.0), island_margin=0.0, area_weight=0.0, correct_aspect=True, scale_to_bounds=False)
    bpy.ops.object.mode_set(mode="OBJECT")
    me = obj.data
    # ... in metres: the unwrap fills the unit square, whatever the nests' size
    n = len(me.polygons)
    area3 = np.empty(n, np.float64)
    me.polygons.foreach_get("area", area3)
    me.calc_loop_triangles()
    tl = np.empty(len(me.loop_triangles) * 3, np.int32)
    me.loop_triangles.foreach_get("loops", tl)
    st = np.empty(len(me.loops) * 2, np.float64)
    me.uv_layers["UVMap"].data.foreach_get("uv", st)
    st = st.reshape(-1, 2)
    p = st[tl].reshape(-1, 3, 2)
    e1, e2 = p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]
    area2 = float(0.5 * np.abs(e1[:, 0] * e2[:, 1] - e1[:, 1] * e2[:, 0]).sum())
    st *= math.sqrt(area3.sum() / max(area2, 1e-12)) / NEST_TILE_M
    me.uv_layers["UVMap"].data.foreach_set("uv", st.astype(np.float32).ravel())
    colour = me.color_attributes.new("Col", "FLOAT_COLOR", "CORNER")
    colour.data.foreach_set("color", np.ones(len(me.loops) * 4, np.float32))
    return obj


def collider(name, spec):
    """A box round the trunk, the ground to the fork."""
    half = 0.6 * spec.trunk_dia
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    for v in bm.verts:
        v.co = (v.co.x * 2.0 * half, v.co.y * 2.0 * half, -0.2 if v.co.z < 0 else spec.fork_height)
    mesh = bpy.data.meshes.new(name + "_COL")
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(mesh.name, mesh)
    hs.link_object(obj)
    return obj


def look_dev_tree(name, spec):
    """Build the look-dev tree at the origin; returns ([(matrix, spray index, random number)] of its sprays, nests or None)."""
    with hs.quiet_output():
        parts, pads = E.build_thorn_tree(E.PREFIX + name, 0.0, 0.0, spec.height, spec.crown_dia, spec.crown_depth, spec.trunk_dia,
                                         spec.fork_height, spec.seed, n_limbs=spec.n_limbs, density=spec.density, z0=0.0,
                                         spray_scale=spec.spray_scale)
    host = parts[2]
    depsgraph = bpy.context.evaluated_depsgraph_get()
    depsgraph.update()
    cards = []
    for inst in depsgraph.object_instances:
        if inst.is_instance and inst.parent is not None and inst.parent.original == host:
            spray = int(inst.object.original.name.rsplit("_", 1)[1])
            cards.append((inst.matrix_world.copy(), spray, (inst.random_id & 0xFFFFFF) / float(0x1000000)))
    nests = None
    if spec.nests:
        nests = E.build_weaver_nests(pads, SimpleNamespace(x=0.0, y=0.0, crown_dia=spec.crown_dia), spec.nests)
    return cards, nests


def export_tree(name, spec, assets, boxes):
    cards, nests = look_dev_tree(name, spec)
    levels, report = [], []
    for level in range(len(LEVELS)):
        obj, wood, leaves = build_level(name, spec, level, cards, boxes, nests)
        levels.append(obj)
        report.append(sum(len(p.vertices) - 2 for p in obj.data.polygons))
    solid = collider(name, spec)
    for o in bpy.context.selected_objects:
        o.select_set(False)
    for o in levels + [solid]:
        o.select_set(True)
    bpy.context.view_layer.objects.active = levels[0]
    folder = os.path.join(assets, "models", "homestead")
    os.makedirs(folder, exist_ok=True)
    with hs.quiet_output():
        bpy.ops.export_scene.gltf(filepath=os.path.join(folder, name + ".gltf"), export_format="GLTF_SEPARATE", use_selection=True,
                                  export_yup=True, export_apply=True, export_extras=True, export_animations=False, export_tangents=True,
                                  export_cameras=False, export_lights=False, export_vertex_color="ACTIVE",
                                  export_all_vertex_colors=False, export_image_format="NONE")
    print("%s: %.1f m tall, crown %.1f m, %d sprays, %d nests; triangles %s" % (name, spec.height, spec.crown_dia, len(cards), spec.nests,
                                                                             " / ".join(str(n) for n in report)), flush=True)
    return {"height": round(spec.height, 2), "crown": round(spec.crown_dia, 2), "sprays": len(cards), "triangles": report}


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=ASSETS, help="assets folder to write into instead of sandbox/assets")
    ap.add_argument("--cache", default=os.path.join(os.path.expanduser("~"), ".cache", "homestead_ground"), help="where the downloads are kept")
    ap.add_argument("--only", action="append", choices=sorted(TREES), help="build only this tree (may repeat)")
    args = ap.parse_args(argv)
    photos(args.assets, args.cache)
    write_materials(args.assets)
    report = {}
    for name, spec in TREES.items():
        if args.only and name not in args.only:
            continue
        hs.reset_scene()
        E._MATS.clear()
        sprays = sorted(E._leaf_sources().objects, key=lambda o: o.name)
        boxes = spray_boxes(sprays)
        if not report:
            atlas = os.path.join(args.assets, "textures", "homestead", "thorn_leaves_albedo.png")
            cover = leaf_atlas(sprays, boxes, atlas)
            with open(atlas + ".texture", "w") as f:       # the engine's texture settings: leaflets thinner than a texel stay a crown
                json.dump({"type": "Color", "alphaCoverage": LEAF_CUTOFF}, f)
                f.write("\n")
            print("leaf atlas: %d px, %.0f %% of it leaves" % (LEAF_ATLAS_PX, cover * 100.0), flush=True)
        report[name] = export_tree(name, spec, args.assets, boxes)
    path = os.path.join(args.assets, "models", "homestead", "trees.json")
    known = {}
    if os.path.isfile(path):
        with open(path) as f:
            known = json.load(f)
    known.update(report)
    with open(path, "w") as f:
        json.dump(known, f, indent=1)
        f.write("\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
