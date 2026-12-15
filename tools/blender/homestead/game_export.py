"""Bake the look-dev homestead into game assets for the engine's sandbox.

The look-dev materials are procedural (object coordinates, vertex masks, no UV maps), layered and in
places displaced; the engine draws standard PBR with an albedo, a normal and an occlusion / roughness /
metallic map. This script turns one part of the house at a time into that::

    python3 game_export.py --part walls|structure|roof|openings|props [--scale 0.5] [--preview DIR] [--assets DIR]

For the part it

1. builds the whole house (``scene.build_scene``) and applies the modifiers,
2. gives every object a second UV map (Smart UV Project), sizes every island by its area and by how
   much of the surface can be seen (rays against the house: buried and covered faces get few texels)
   and packs the objects into the part's atlases,
3. bakes, object by object with Cycles, the base colour, roughness, metallic, opacity and the
   tangent-space normal the look-dev material has at every texel (true displacement is baked as
   bump),
4. joins copies of the objects into the game mesh, heavy ones thinned first, bakes its ambient
   occlusion against the rest of the house, and thins the mesh twice more for the coarser levels,
5. writes ``sandbox/assets/models/homestead/<part>.gltf`` (nodes ``<part>_LOD0/1/2``), the textures
   in ``models/homestead/tex/`` and a material file per atlas in ``materials/homestead/``.

``--scale 0.5`` halves every atlas (quick tests). ``--preview DIR`` also path-traces the baked game
mesh from the hero camera, to compare with the look-dev frame. ``game_scene.py`` writes the scene that
places the parts. Needs ``bpy`` 5.x, ``numpy`` and ``Pillow``; the bakes of one part take 10-40
minutes on 4 cores, and several parts can be baked at once in separate processes.
"""
import argparse
import json
import math
import os
import re
import sys
import time

import bpy
import bmesh
import numpy as np
from mathutils.bvhtree import BVHTree
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import blockout as bo      # noqa: E402
import common as hs        # noqa: E402
import layout as L         # noqa: E402
import scene as S          # noqa: E402

ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
MODEL_DIR = TEXTURE_DIR = MATERIAL_DIR = ""


def set_assets(root):
    """Where the models, textures and materials are written: a game's ``assets`` folder."""
    global ASSETS, MODEL_DIR, TEXTURE_DIR, MATERIAL_DIR
    ASSETS = os.path.abspath(root)
    MODEL_DIR = os.path.join(ASSETS, "models", "homestead")
    TEXTURE_DIR = os.path.join(MODEL_DIR, "tex")
    MATERIAL_DIR = os.path.join(ASSETS, "materials", "homestead")


set_assets(ASSETS)

HOUSE_PARTS = ("walls", "structure", "roof", "openings", "props")
MODEL_NAME = {"walls": "walls", "structure": "timber", "roof": "roof", "openings": "openings", "props": "props"}

# ------------------------------------------------------------------------------------------- the atlases
# An object goes into the first atlas of its part whose pattern its name matches; objects with a
# see-through material (glass, cloth, paper) go into the part's "<part>_alpha" atlas instead, which
# keeps opacity in the albedo's alpha channel and is saved as PNG.
ATLASES = {
    "walls": (("walls_int", 4096, r"_inside|_floor"), ("walls_ext", 4096, r"")),
    "structure": (("timber_deck", 4096, r"_(deck|joist|bearer|pier|stump|tread|stringer|stair|rim|trimmer|ledger|packer|gap)"),
                  ("timber_frame", 4096, r"")),
    "roof": (("roof_main", 4096, r"_main_"), ("roof_lean", 4096, r"")),
    "openings": (("openings", 2048, r""),),
    "props": (("props", 4096, r""),),
}
ALPHA_ATLAS_SIZE = 1024
PACK_MARGIN_PX = 3            # between islands

# Share of texels, on top of the visibility weight: surfaces that are rarely looked at closely.
MATERIAL_WEIGHT = {"hs_roof_underside": 0.6, "hs_tb_gap_dust": 0.3, "hs_walls_render_inside": 0.85, "hs_walls_floor": 0.85,
                   "hs_walls_plinth_mortar": 0.7, "hs_pr_thorn": 0.5, "hs_pr_thatch": 0.6, "hs_pr_daub": 0.6}
SMART_PROJECT_ANGLE = {"roof": 89.0}       # degrees; thin corrugated sheets: one island a side
SMART_PROJECT_ANGLE_DEFAULT = 66.0

# Visibility: rays from a face over its hemisphere; the share that gets EXPOSURE_REACH_M away.
EXPOSURE_REACH_M = 0.4
EXPOSURE_RAYS = 12
EXPOSURE_FACES = 700          # faces sampled per object
HIDDEN_WEIGHT = 0.12          # islands no ray escapes from

# Triangles: LOD0 keeps an object as modelled unless it has more than this per square metre of
# (visibility-weighted) surface; LOD1 / LOD2 thin the joined mesh and drop the smallest objects.
TRIANGLES_PER_M2 = {"roof": 800.0}
TRIANGLES_PER_M2_DEFAULT = 1400.0
OBJECT_MIN_TRIANGLES = 600
LOD_RATIO = (1.0, 0.3, 0.07)
LOD_DROP_BELOW_M = (0.0, 0.07, 0.45)       # objects whose longest side is shorter are left out

SAMPLES_COLOR = 4
SAMPLES_NORMAL = 8
SAMPLES_AO = 96
AO_DISTANCE_M = 0.9
GLASS_OPACITY = 0.18          # clean glass; the look-dev's dirt on it adds to this

JPEG_QUALITY = {"albedo": 90, "normal": 92, "orm": 88}

_t0 = time.time()


def log(msg):
    print("[%6.0f s] %s" % (time.time() - _t0, msg), flush=True)


# ----------------------------------------------------------------------------------------- small helpers
def deselect_all():
    for o in list(bpy.context.selected_objects):
        o.select_set(False)


def select_only(objects, active=None):
    deselect_all()
    for o in objects:
        o.select_set(True)
    bpy.context.view_layer.objects.active = active or objects[0]


def triangle_count(me) -> int:
    n = len(me.polygons)
    if n == 0:
        return 0
    lt = np.empty(n, np.int32)
    me.polygons.foreach_get("loop_total", lt)
    return int((lt - 2).sum())


def world_scale(obj) -> float:
    """Linear scale of the object's matrix (the scenes here use uniform scales)."""
    return abs(obj.matrix_world.determinant()) ** (1.0 / 3.0)


def material_tree_nodes(mat, _seen=None):
    """Every node of the material, node groups included."""
    _seen = _seen if _seen is not None else set()
    out = []

    def walk(tree):
        if tree is None or tree.name in _seen:
            return
        _seen.add(tree.name)
        for n in tree.nodes:
            out.append(n)
            if n.type == "GROUP":
                walk(n.node_tree)
    walk(mat.node_tree)
    return out


def surface_nodes(mat):
    """(output node, Principled BSDF or None, has a Translucent BSDF) of a look-dev material.

    A surface without a Principled BSDF gives its first shader with a ``Color`` input instead.
    """
    out = next((n for n in mat.node_tree.nodes if n.type == "OUTPUT_MATERIAL" and n.is_active_output), None)
    principled, other, translucent = None, None, False
    todo = [out.inputs["Surface"].links[0].from_node] if out and out.inputs["Surface"].is_linked else []
    while todo:
        n = todo.pop(0)
        if n.type == "BSDF_PRINCIPLED" and principled is None:
            principled = n
        elif other is None and "Color" in n.inputs:
            other = n
        if n.type == "BSDF_TRANSLUCENT":
            translucent = True
        for i in n.inputs:
            if i.type == "SHADER" and i.is_linked:
                todo.append(i.links[0].from_node)
    return out, principled or other, translucent


def material_class(mat) -> str:
    """'glass' (transmission), 'cloth' (translucent or cut out) or 'opaque'."""
    _, p, translucent = surface_nodes(mat)
    if p is not None and p.type == "BSDF_PRINCIPLED":
        t = p.inputs.get("Transmission Weight")
        if t is not None and (t.is_linked or t.default_value > 0.05):
            return "glass"
        a = p.inputs.get("Alpha")
        if a is not None and (a.is_linked or a.default_value < 0.999):
            return "cloth"
    return "cloth" if translucent else "opaque"


# ------------------------------------------------------------------------------------------- preparation
def build_house():
    """The five house parts, detailed, modifiers applied. Returns {part: [mesh objects]}."""
    with hs.quiet_output():
        built = S.build_scene(HOUSE_PARTS)
    house = {}
    for part in HOUSE_PARTS:
        objs = []
        for o in built.get(part, []):
            if o is None or o.type != "MESH":
                continue
            for m in list(o.modifiers):                      # (true displacement is baked as bump)
                if m.type == "SUBSURF" and m.use_adaptive_subdivision:
                    o.modifiers.remove(m)
            if o.modifiers:
                hs.apply_modifiers(o, keep_adaptive_subdivision=False)
            if len(o.data.polygons) == 0 or not any(s.material for s in o.material_slots):
                continue
            objs.append(o)
        house[part] = objs
    for part, objs in built.items():
        if part not in HOUSE_PARTS:                          # grey proxies of the environment
            for o in objs:
                if o is not None:
                    bpy.data.objects.remove(o)
    bo._remove_rig(bpy.context.scene)
    return house


def add_ground():
    """A plane at the ground datum: it shadows what is buried (visibility, occlusion)."""
    me = bpy.data.meshes.new("hs_game_ground")
    r = 60.0
    me.from_pydata([(-r, -r, L.Z_GROUND), (r, -r, L.Z_GROUND), (r, r, L.Z_GROUND), (-r, r, L.Z_GROUND)], [], [(0, 1, 2, 3)])
    obj = bpy.data.objects.new("hs_game_ground", me)
    hs.link_object(obj)
    return obj


def world_triangles(obj):
    """(vertices in world space (n, 3) float64, triangles (m, 3) int32) of a mesh object."""
    me = obj.data
    me.calc_loop_triangles()
    co = np.empty(len(me.vertices) * 3, np.float64)
    me.vertices.foreach_get("co", co)
    mw = np.array(obj.matrix_world)
    co = co.reshape(-1, 3) @ mw[:3, :3].T + mw[:3, 3]
    tri = np.empty(len(me.loop_triangles) * 3, np.int32)
    me.loop_triangles.foreach_get("vertices", tri)
    return co, tri.reshape(-1, 3)


def occluder_tree(objects):
    verts, tris, base = [], [], 0
    for o in objects:
        co, tri = world_triangles(o)
        verts.append(co)
        tris.append(tri + base)
        base += len(co)
    return BVHTree.FromPolygons(np.concatenate(verts).tolist(), np.concatenate(tris).tolist(), all_triangles=True)


def _hemisphere(n):
    """n cosine-weighted directions around +Z."""
    k = np.arange(n) + 0.5
    r, phi = np.sqrt(k / n), k * 2.399963
    return np.stack([r * np.cos(phi), r * np.sin(phi), np.sqrt(1.0 - k / n)], 1)


def face_exposure(obj, tree, rng):
    """Per polygon: the share of hemisphere rays that travel EXPOSURE_REACH_M (-1 = not sampled)."""
    me = obj.data
    n = len(me.polygons)
    centre = np.empty(n * 3, np.float64)
    normal = np.empty(n * 3, np.float64)
    area = np.empty(n, np.float64)
    me.polygons.foreach_get("center", centre)
    me.polygons.foreach_get("normal", normal)
    me.polygons.foreach_get("area", area)
    mw = np.array(obj.matrix_world)
    centre = centre.reshape(-1, 3) @ mw[:3, :3].T + mw[:3, 3]
    normal = normal.reshape(-1, 3) @ np.linalg.inv(mw[:3, :3])
    normal /= np.maximum(np.linalg.norm(normal, axis=1, keepdims=True), 1e-12)
    pick = np.arange(n) if n <= EXPOSURE_FACES else rng.choice(n, EXPOSURE_FACES, replace=False, p=area / area.sum())
    out = np.full(n, -1.0)
    hemi = _hemisphere(EXPOSURE_RAYS)
    for f in pick:
        nz = normal[f]
        t = np.cross(nz, (0.0, 0.0, 1.0) if abs(nz[2]) < 0.9 else (1.0, 0.0, 0.0))
        t /= np.linalg.norm(t)
        b = np.cross(nz, t)
        a = rng.uniform(0.0, 6.2832)
        ca, sa = math.cos(a), math.sin(a)
        dirs = np.outer(hemi[:, 0] * ca - hemi[:, 1] * sa, t) + np.outer(hemi[:, 0] * sa + hemi[:, 1] * ca, b) + np.outer(hemi[:, 2], nz)
        origin = (centre[f] + nz * 0.003).tolist()
        free = 0
        for d in dirs.tolist():
            if tree.ray_cast(origin, d, EXPOSURE_REACH_M)[0] is None:
                free += 1
        out[f] = free / EXPOSURE_RAYS
    return out


def uv_islands(me, uv):
    """Island index per polygon for the (loops, 2) UV array ``uv``."""
    n = len(me.polygons)
    lt = np.empty(n, np.int32)
    me.polygons.foreach_get("loop_total", lt)
    lv = np.empty(len(me.loops), np.int64)
    me.loops.foreach_get("vertex_index", lv)
    poly = np.repeat(np.arange(n, dtype=np.int64), lt)
    q = np.round(uv * 65536.0).astype(np.int64)
    order = np.lexsort((q[:, 1], q[:, 0], lv))
    same = (lv[order][1:] == lv[order][:-1]) & (q[order][1:] == q[order][:-1]).all(1)
    a, b = poly[order][:-1][same].tolist(), poly[order][1:][same].tolist()
    parent = list(range(n))

    def find(i):
        root = i
        while parent[root] != root:
            root = parent[root]
        while parent[i] != root:
            parent[i], i = root, parent[i]
        return root

    for i, j in zip(a, b):
        ri, rj = find(i), find(j)
        if ri != rj:
            parent[rj] = ri
    labels = np.fromiter((find(i) for i in range(n)), np.int64, n)
    return np.unique(labels, return_inverse=True)[1]


def unwrap(obj, part, tree, rng):
    """Add the ``bake`` UV map: islands sized in metres times their weight. Returns the weighted area (m2)."""
    me = obj.data
    if not me.uv_layers:                              # (materials that read "UV" keep getting zeros)
        me.uv_layers.new(name="UVMap", do_init=False).data.foreach_set("uv", np.zeros(len(me.loops) * 2, np.float32))
    render_name = next(l.name for l in me.uv_layers if l.active_render)
    me.uv_layers.new(name="bake", do_init=False)
    me.uv_layers.active = me.uv_layers["bake"]
    me.uv_layers[render_name].active_render = True
    select_only([obj])
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.uv.smart_project(angle_limit=math.radians(SMART_PROJECT_ANGLE.get(part, SMART_PROJECT_ANGLE_DEFAULT)), island_margin=0.0,
                             area_weight=0.0, correct_aspect=True, scale_to_bounds=False)
    bpy.ops.object.mode_set(mode="OBJECT")
    me = obj.data
    n = len(me.polygons)
    uv = np.empty(len(me.loops) * 2, np.float64)
    me.uv_layers["bake"].data.foreach_get("uv", uv)
    uv = uv.reshape(-1, 2)
    island = uv_islands(me, uv)
    count = int(island.max()) + 1

    area3 = np.empty(n, np.float64)
    me.polygons.foreach_get("area", area3)
    area3 *= world_scale(obj) ** 2
    me.calc_loop_triangles()
    nt = len(me.loop_triangles)
    tl = np.empty(nt * 3, np.int32)
    tp = np.empty(nt, np.int32)
    me.loop_triangles.foreach_get("loops", tl)
    me.loop_triangles.foreach_get("polygon_index", tp)
    p = uv[tl].reshape(-1, 3, 2)
    e1, e2 = p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]
    area2 = np.bincount(tp, 0.5 * np.abs(e1[:, 0] * e2[:, 1] - e1[:, 1] * e2[:, 0]), n)

    exposure = face_exposure(obj, tree, rng)
    seen = exposure >= 0.0
    mean = float((exposure[seen] * area3[seen]).sum() / max(area3[seen].sum(), 1e-12)) if seen.any() else 1.0
    isl_seen = np.bincount(island[seen], area3[seen], count)
    isl_exp = np.where(isl_seen > 0, np.bincount(island[seen], exposure[seen] * area3[seen], count) / np.maximum(isl_seen, 1e-12), mean)
    weight = np.where(isl_exp < 0.03, HIDDEN_WEIGHT, 0.4 + 0.6 * np.minimum(1.0, isl_exp / 0.5))

    mi = np.empty(n, np.int32)
    me.polygons.foreach_get("material_index", mi)
    slot_weight = np.array([MATERIAL_WEIGHT.get(s.material.name, 1.0) if s.material else 1.0 for s in obj.material_slots] or [1.0])
    isl_a3 = np.bincount(island, area3, count)
    weight *= np.bincount(island, area3 * slot_weight[np.minimum(mi, len(slot_weight) - 1)], count) / np.maximum(isl_a3, 1e-12)

    isl_a2 = np.bincount(island, area2, count)
    factor = np.where(isl_a2 > 0, np.sqrt(isl_a3 / np.maximum(isl_a2, 1e-20)) * weight, 0.0)
    lt = np.empty(n, np.int32)
    me.polygons.foreach_get("loop_total", lt)
    loop_island = np.repeat(island, lt)
    cnt = np.maximum(np.bincount(loop_island, None, count), 1)
    centre = np.stack([np.bincount(loop_island, uv[:, 0], count) / cnt, np.bincount(loop_island, uv[:, 1], count) / cnt], 1)
    uv = centre[loop_island] + (uv - centre[loop_island]) * factor[loop_island][:, None]
    me.uv_layers["bake"].data.foreach_set("uv", uv.astype(np.float32).ravel())
    obj["hs_game_area"] = float(isl_a3.sum())
    obj["hs_game_weighted_area"] = float((isl_a3 * weight).sum())
    obj["hs_game_texel_area"] = float((isl_a3 * weight * weight).sum())
    return obj["hs_game_weighted_area"]


def bake_uv_area(obj) -> float:
    me = obj.data
    me.calc_loop_triangles()
    nt = len(me.loop_triangles)
    tl = np.empty(nt * 3, np.int32)
    me.loop_triangles.foreach_get("loops", tl)
    uv = np.empty(len(me.loops) * 2, np.float64)
    me.uv_layers["bake"].data.foreach_get("uv", uv)
    p = uv.reshape(-1, 2)[tl].reshape(-1, 3, 2)
    e1, e2 = p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]
    return float(0.5 * np.abs(e1[:, 0] * e2[:, 1] - e1[:, 1] * e2[:, 0]).sum())


def pack(objects, size):
    """Pack the ``bake`` islands of ``objects`` into the unit square. Returns texels per metre of a weight-1 face."""
    before = sum(bake_uv_area(o) for o in objects)
    select_only(objects)
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.uv.select_all(action="SELECT")
    bpy.ops.uv.pack_islands(rotate=True, margin_method="FRACTION", margin=PACK_MARGIN_PX / float(size), shape_method="AABB", scale=True)
    bpy.ops.object.mode_set(mode="OBJECT")
    after = sum(bake_uv_area(o) for o in objects)
    return size * math.sqrt(after / before), after


# ------------------------------------------------------------------------------------------------ baking
class Emit:
    """Temporarily make every given material emit some of its Principled inputs (so they can be baked)."""

    def __init__(self, materials, inputs):
        self.undo = []
        for m in materials:
            nt = m.node_tree
            out, p, _ = surface_nodes(m)
            if out is None:
                continue
            old = out.inputs["Surface"].links[0].from_socket if out.inputs["Surface"].is_linked else None
            em = nt.nodes.new("ShaderNodeEmission")
            made = [em]
            if p is None or p.type != "BSDF_PRINCIPLED":         # a plain diffuse / translucent surface
                if len(inputs) == 1 and p is not None:
                    self._feed(nt, p.inputs["Color"], em.inputs["Color"])
                else:
                    em.inputs["Color"].default_value = (0.5, 0.5, 0.5, 1.0) if len(inputs) == 1 else (0.8, 0.0, 1.0, 1.0)
            elif len(inputs) == 1:
                self._feed(nt, p.inputs[inputs[0]], em.inputs["Color"])
            else:
                cc = nt.nodes.new("ShaderNodeCombineColor")
                made.append(cc)
                for k, name in enumerate(inputs):
                    if name == "Alpha":
                        made += self._opacity(nt, p, cc.inputs[k])
                    else:
                        self._feed(nt, p.inputs[name], cc.inputs[k])
                nt.links.new(cc.outputs[0], em.inputs["Color"])
            nt.links.new(em.outputs[0], out.inputs["Surface"])
            self.undo.append((nt, out, old, made))

    @staticmethod
    def _feed(nt, source, target):
        if source.is_linked:
            nt.links.new(source.links[0].from_socket, target)
        elif target.type == "RGBA":
            target.default_value = list(source.default_value)[:3] + [1.0]
        else:
            target.default_value = float(source.default_value)

    def _opacity(self, nt, p, target):
        """Alpha, and for glass how little gets through: alpha * (1 - (1 - GLASS_OPACITY) * transmission)."""
        t = p.inputs.get("Transmission Weight")
        if t is None or not (t.is_linked or t.default_value > 0.05):
            self._feed(nt, p.inputs["Alpha"], target)
            return []
        keep = nt.nodes.new("ShaderNodeMath")
        keep.operation = "MULTIPLY_ADD"                      # 1 - (1 - g) * t
        self._feed(nt, t, keep.inputs[0])
        keep.inputs[1].default_value = -(1.0 - GLASS_OPACITY)
        keep.inputs[2].default_value = 1.0
        mul = nt.nodes.new("ShaderNodeMath")
        mul.operation = "MULTIPLY"
        nt.links.new(keep.outputs[0], mul.inputs[0])
        self._feed(nt, p.inputs["Alpha"], mul.inputs[1])
        nt.links.new(mul.outputs[0], target)
        return [keep, mul]

    def restore(self):
        for nt, out, old, made in self.undo:
            for n in made:
                nt.nodes.remove(n)
            if old is not None:
                nt.links.new(old, out.inputs["Surface"])
        self.undo = []


class Target:
    """The image the bakes write to: a float buffer shown to every material through an active image node."""

    def __init__(self, size):
        self.size = size
        self.image = bpy.data.images.new("hs_game_bake_%d" % size, size, size, alpha=True, float_buffer=True)
        self.image.colorspace_settings.name = "Non-Color"

    def attach(self, materials):
        for m in materials:
            nt = m.node_tree
            node = nt.nodes.get("hs_game_bake") or nt.nodes.new("ShaderNodeTexImage")
            node.name = "hs_game_bake"
            node.image = self.image
            for n in nt.nodes:
                n.select = False
            node.select = True
            nt.nodes.active = node

    def clear(self, rgb=(0.0, 0.0, 0.0)):
        px = np.empty((self.size * self.size, 4), np.float32)
        px[:] = (*rgb, 0.0)
        self.image.pixels.foreach_set(px.ravel())

    def read(self):
        px = np.empty(self.size * self.size * 4, np.float32)
        self.image.pixels.foreach_get(px)
        return px.reshape(self.size, self.size, 4)[::-1].copy()      # top row first

    def free(self):
        bpy.data.images.remove(self.image)


def bake(objects, kind, samples, **options):
    scene = bpy.context.scene
    scene.cycles.samples = samples
    select_only(objects)
    with hs.quiet_output():
        bpy.ops.object.bake(type=kind, margin=0, use_clear=False, use_selected_to_active=False, target="IMAGE_TEXTURES", **options)


def setup_bake_scene(threads):
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.use_adaptive_sampling = False
    scene.cycles.use_denoising = False
    scene.render.threads_mode = "FIXED"
    scene.render.threads = threads
    if scene.world is None:
        scene.world = bpy.data.worlds.new("hs_game_world")
    scene.world.light_settings.distance = AO_DISTANCE_M
    return scene


def fill_holes(image, valid):
    """Give every texel outside the islands the colour of the nearest ones (pull-push over the mip chain)."""
    levels = [(image * valid[..., None], valid.astype(np.float32))]
    while levels[-1][0].shape[0] > 1:
        c, w = levels[-1]
        h = c.shape[0] // 2
        levels.append((c.reshape(h, 2, h, 2, -1).sum((1, 3)), w.reshape(h, 2, h, 2).sum((1, 3))))
    c, w = levels[-1]
    coarse = c / np.maximum(w, 1e-8)[..., None]
    for c, w in reversed(levels[:-1]):
        up = np.repeat(np.repeat(coarse, 2, 0), 2, 1)
        coarse = np.where((w > 0)[..., None], c / np.maximum(w, 1e-8)[..., None], up)
    return coarse


def to_srgb(x):
    x = np.clip(x, 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * np.power(x, 1.0 / 2.4) - 0.055)


def to_bytes(x):
    return (np.clip(x, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)


def save_image(array, path, size, kind):
    img = Image.fromarray(array)
    if img.size[0] != size:
        img = img.resize((size, size), Image.LANCZOS)
    if path.endswith(".png"):
        img.save(path, optimize=True)
    else:
        img.save(path, quality=JPEG_QUALITY[kind], subsampling=0, optimize=True)


# ------------------------------------------------------------------------------------------ the game mesh
def baked_material(name, mode):
    """The material a game mesh uses: named after its material file, with the atlas's AO bake target."""
    mat = bpy.data.materials.new(name)
    if mat.node_tree is None:
        mat.use_nodes = True
    mat["material"] = "materials/homestead/%s.material" % name
    mat["hs_game_mode"] = mode
    return mat


def preview_material(mat, files, mode):
    """Wire the saved textures into ``mat`` (a Cycles check of the bake; the engine reads the material file)."""
    nt = mat.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    p = nt.nodes.new("ShaderNodeBsdfPrincipled")
    uv = nt.nodes.new("ShaderNodeUVMap")
    uv.uv_map = "UVMap"

    def image(path, space):
        n = nt.nodes.new("ShaderNodeTexImage")
        n.image = bpy.data.images.load(path, check_existing=True)
        n.image.colorspace_settings.name = space
        nt.links.new(uv.outputs[0], n.inputs[0])
        return n
    a = image(files["albedo"], "sRGB")
    nt.links.new(a.outputs["Color"], p.inputs["Base Color"])
    if mode != "Opaque":
        nt.links.new(a.outputs["Alpha"], p.inputs["Alpha"])
    nm = nt.nodes.new("ShaderNodeNormalMap")
    nm.uv_map = "UVMap"
    nt.links.new(image(files["normal"], "Non-Color").outputs["Color"], nm.inputs["Color"])
    nt.links.new(nm.outputs[0], p.inputs["Normal"])
    sep = nt.nodes.new("ShaderNodeSeparateColor")
    nt.links.new(image(files["orm"], "Non-Color").outputs["Color"], sep.inputs[0])
    nt.links.new(sep.outputs[1], p.inputs["Roughness"])
    nt.links.new(sep.outputs[2], p.inputs["Metallic"])
    nt.links.new(p.outputs[0], out.inputs["Surface"])


def strip_mesh(me):
    """Keep positions, normals, the bake UV map (as ``UVMap``) and the materials; drop the look-dev's layers."""
    for name in [l.name for l in me.uv_layers if l.name != "bake"]:
        me.uv_layers.remove(me.uv_layers[name])
    me.uv_layers["bake"].name = "UVMap"
    for name in [a.name for a in me.attributes
                 if a.data_type in {"FLOAT", "FLOAT_COLOR", "BYTE_COLOR", "FLOAT_VECTOR"} and not a.is_internal and not a.is_required
                 and a.name not in {"position", "UVMap", "hs_game_size"} and a.domain in {"POINT", "CORNER", "FACE"}]:
        a = me.attributes.get(name)
        if a is not None:
            me.attributes.remove(a)


def thin(obj, ratio):
    mod = obj.modifiers.new("hs_game_decimate", "DECIMATE")
    mod.ratio = ratio
    hs.apply_modifiers(obj, keep_adaptive_subdivision=False)


SMALL_PARTS = re.compile(r"nails|bolts|wire|sisal|rust_weep|bird_lime")   # one object, hundreds of tiny pieces


def game_copy(obj, part, material_of):
    """A copy of a look-dev object with the baked materials, thinned to its triangle budget."""
    me = obj.data.copy()
    copy = bpy.data.objects.new(obj.name + "_game", me)
    copy.matrix_world = obj.matrix_world.copy()
    hs.link_object(copy)
    for i, slot in enumerate(obj.material_slots):
        me.materials[i] = material_of[(obj["hs_game_atlas"], slot.material.name)] if slot.material else None
    strip_mesh(me)
    small = SMALL_PARTS.search(obj.name) is not None
    size = me.attributes.new("hs_game_size", "FLOAT", "FACE")
    size.data.foreach_set("value", np.full(len(me.polygons), 0.02 if small else max(obj.dimensions), np.float32))
    tris = triangle_count(me)
    budget = max(OBJECT_MIN_TRIANGLES, TRIANGLES_PER_M2.get(part, TRIANGLES_PER_M2_DEFAULT) * obj.get("hs_game_weighted_area", 1.0))
    if small:
        if tris > 4000:
            thin(copy, 0.45)
    elif tris > 1.5 * budget:
        thin(copy, budget / tris)
    return copy


def join(copies, name):
    base = bpy.data.objects.new(name, bpy.data.meshes.new(name))      # (origin at the layout's origin)
    hs.link_object(base)
    select_only(copies + [base], base)
    bpy.ops.object.join()
    me = base.data                                                    # one slot per material
    names = [m.name if m else None for m in me.materials]
    unique = sorted({n for n in names if n})
    names = [n or unique[0] for n in names]                           # (an empty slot: nothing uses it)
    index = np.empty(len(me.polygons), np.int32)
    me.polygons.foreach_get("material_index", index)
    index = np.array([unique.index(n) for n in names], np.int32)[index]
    me.materials.clear()
    for n in unique:
        me.materials.append(bpy.data.materials[n])
    me.polygons.foreach_set("material_index", index)
    me.update()
    return base


def coarser(lod0, name, ratio, drop_below):
    obj = lod0.copy()
    obj.data = lod0.data.copy()
    obj.name = obj.data.name = name
    hs.link_object(obj)
    me = obj.data
    if drop_below > 0.0:
        size = np.empty(len(me.polygons), np.float32)
        me.attributes["hs_game_size"].data.foreach_get("value", size)
        bm = bmesh.new()
        bm.from_mesh(me)
        bm.faces.ensure_lookup_table()
        bmesh.ops.delete(bm, geom=[bm.faces[i] for i in np.nonzero(size < drop_below)[0].tolist()], context="FACES")
        bm.to_mesh(me)
        bm.free()
    thin(obj, ratio)
    return obj


def export_gltf(objects, path):
    for o in objects:
        a = o.data.attributes.get("hs_game_size")
        if a is not None:
            o.data.attributes.remove(a)
    select_only(objects)
    with hs.quiet_output():
        bpy.ops.export_scene.gltf(filepath=path, export_format="GLTF_SEPARATE", use_selection=True, export_yup=True, export_apply=True,
                                  export_extras=True, export_animations=False, export_tangents=True, export_cameras=False,
                                  export_lights=False, export_vertex_color="NONE", export_image_format="NONE")


def write_material(name, mode, files):
    rel = {k: os.path.relpath(v, ASSETS).replace(os.sep, "/") for k, v in files.items()}
    data = {"version": 1, "mode": mode, "albedo": rel["albedo"], "normal": rel["normal"], "metallicRoughness": rel["orm"],
            "occlusion": rel["orm"], "roughness": 1.0, "metallic": 1.0, "normalStrength": 1.0}
    if mode == "Cutout":
        data.update(alphaCutoff=0.4, translucency=0.35, translucencyColor=[1.0, 0.95, 0.85])
    os.makedirs(MATERIAL_DIR, exist_ok=True)
    with open(os.path.join(MATERIAL_DIR, name + ".material"), "w") as f:
        json.dump(data, f, indent=2)
        f.write("\n")


# ---------------------------------------------------------------------------------------------- the part
def export_part(part, scale=1.0, threads=4, preview=None):
    rng = np.random.default_rng(7)
    house = build_house()
    ground = add_ground()
    objects = house[part]
    log("built the house: %s" % ", ".join("%s %d" % (p, len(o)) for p, o in house.items()))
    scene = setup_bake_scene(threads)

    tree = occluder_tree([o for objs in house.values() for o in objs] + [ground])
    log("occluders ready")
    for o in objects:
        unwrap(o, part, tree, rng)
    del tree
    log("unwrapped %d objects: %.0f m2 of surface, worth %.0f m2 of texels after the visibility weights"
        % (len(objects), sum(o["hs_game_area"] for o in objects), sum(o["hs_game_texel_area"] for o in objects)))

    # --- which atlas each object goes into
    classes = {m.name: material_class(m) for o in objects for m in (s.material for s in o.material_slots) if m}
    atlases = {}                                                     # name -> {"size", "alpha", "objects"}
    for o in objects:
        kinds = {classes[s.material.name] for s in o.material_slots if s.material}
        if kinds - {"opaque"}:
            name, size, alpha = MODEL_NAME[part] + "_alpha", ALPHA_ATLAS_SIZE, True
        else:
            name, size = next((n, s) for n, s, pattern in ATLASES[part] if re.search(pattern, o.name))
            alpha = False
        atlases.setdefault(name, {"size": max(256, int(size * scale)), "alpha": alpha, "objects": []})["objects"].append(o)
        o["hs_game_atlas"] = name

    all_objects = [o for objs in house.values() for o in objs]
    needs_context = any(n.type in {"AMBIENT_OCCLUSION", "BEVEL"} for o in objects for s in o.material_slots if s.material
                        for n in material_tree_nodes(s.material))
    for o in all_objects:
        o.hide_render = not needs_context
    ground.hide_render = False
    for m in {s.material for o in objects for s in o.material_slots if s.material}:
        if m.displacement_method != "BUMP":
            m.displacement_method = "BUMP"

    os.makedirs(TEXTURE_DIR, exist_ok=True)
    report = {"atlases": {}, "triangles": []}
    material_of, results = {}, {}
    for name, atlas in atlases.items():
        objs, size = atlas["objects"], atlas["size"]
        density, cover = pack(objs, size)
        mats = sorted({s.material for o in objs for s in o.material_slots if s.material}, key=lambda m: m.name)
        log("%s: %d objects, %d materials, %d px, %.0f px/m, %.0f %% of the atlas used%s"
            % (name, len(objs), len(mats), size, density, cover * 100.0, ", with the rest of the house" if needs_context else ""))
        for o in objs:
            o.hide_render = False
        target = Target(size)
        target.attach(mats)
        target.clear()
        emit = Emit(mats, ["Base Color"])
        bake(objs, "EMIT", SAMPLES_COLOR)
        emit.restore()
        base = target.read()
        target.clear()
        emit = Emit(mats, ["Roughness", "Metallic", "Alpha"])
        bake(objs, "EMIT", SAMPLES_COLOR)
        emit.restore()
        rma = target.read()
        target.clear((0.5, 0.5, 1.0))
        bake(objs, "NORMAL", SAMPLES_NORMAL, normal_space="TANGENT")
        normal = target.read()
        target.free()
        for m in mats:
            m.node_tree.nodes.remove(m.node_tree.nodes["hs_game_bake"])
        if not needs_context:
            for o in objs:
                o.hide_render = True
        valid = base[..., 3] > 0.5
        results[name] = {"base": fill_holes(base[..., :3], valid), "rma": fill_holes(rma[..., :3], valid),
                         "normal": fill_holes(normal[..., :3], valid), "valid": valid}
        log("%s: colour, roughness / metallic / opacity and normals baked" % name)
        # the game materials of this atlas, by what the look-dev material is
        for m in mats:
            mode = {"opaque": "Opaque", "cloth": "Cutout", "glass": "Transparent"}[classes[m.name]]
            game_name = "homestead_" + name + {"Opaque": "", "Cutout": "_cutout", "Transparent": "_glass"}[mode]
            if game_name not in bpy.data.materials:
                baked_material(game_name, mode)["hs_game_atlas"] = name
            material_of[(name, m.name)] = bpy.data.materials[game_name]
        report["atlases"][name] = {"size": size, "texelsPerMetre": round(density), "objects": len(objs)}

    # --- the game mesh and its ambient occlusion
    copies = [game_copy(o, part, material_of) for o in objects]
    model = MODEL_NAME[part]
    lod0 = join(copies, model + "_LOD0")
    log("joined %d objects: %d triangles (the look-dev's: %d)" % (len(objects), triangle_count(lod0.data), sum(triangle_count(o.data) for o in objects)))
    for o in all_objects:
        o.hide_render = o in objects                                 # the rest of the house shadows the part
    ground.hide_render = False
    targets = {name: Target(atlas["size"]) for name, atlas in atlases.items()}
    for slot in lod0.material_slots:
        t = targets[slot.material["hs_game_atlas"]]
        t.attach([slot.material])
    for t in targets.values():
        t.clear((1.0, 1.0, 1.0))
    lod0.data.uv_layers.active = lod0.data.uv_layers["UVMap"]
    bake([lod0], "AO", SAMPLES_AO)
    log("ambient occlusion baked")

    for name, atlas in atlases.items():
        r, size = results[name], atlas["size"]
        ao = targets[name].read()
        ao = fill_holes(ao[..., :1], ao[..., 3] > 0.5)[..., 0]
        targets[name].free()
        files = {"albedo": os.path.join(TEXTURE_DIR, name + ("_albedo.png" if atlas["alpha"] else "_albedo.jpg")),
                 "normal": os.path.join(TEXTURE_DIR, name + "_normal.jpg"), "orm": os.path.join(TEXTURE_DIR, name + "_orm.jpg")}
        albedo = to_bytes(to_srgb(r["base"]))
        if atlas["alpha"]:
            albedo = np.dstack([albedo, to_bytes(r["rma"][..., 2])])
        save_image(albedo, files["albedo"], size, "albedo")
        n = r["normal"] * 2.0 - 1.0
        n /= np.maximum(np.linalg.norm(n, axis=2, keepdims=True), 1e-6)
        save_image(to_bytes(n * 0.5 + 0.5), files["normal"], size, "normal")
        save_image(to_bytes(np.dstack([ao, r["rma"][..., 0], r["rma"][..., 1]])), files["orm"], size, "orm")
        for mat in bpy.data.materials:
            if mat.get("hs_game_atlas") == name:
                for node in [x for x in mat.node_tree.nodes if x.name == "hs_game_bake"]:
                    mat.node_tree.nodes.remove(node)
                write_material(mat.name, mat["hs_game_mode"], files)
                preview_material(mat, files, mat["hs_game_mode"])
        report["atlases"][name]["megabytes"] = round(sum(os.path.getsize(f) for f in files.values()) / 1e6, 1)
    log("textures and materials written")

    lods = [lod0] + [coarser(lod0, "%s_LOD%d" % (model, i), LOD_RATIO[i], LOD_DROP_BELOW_M[i]) for i in (1, 2)]
    report["triangles"] = [triangle_count(o.data) for o in lods]
    if preview:
        render_preview(lods[0], all_objects, part, preview)
    export_gltf(lods, os.path.join(MODEL_DIR, model + ".gltf"))
    with open(os.path.join(MODEL_DIR, model + ".json"), "w") as f:
        json.dump(report, f, indent=1)
        f.write("\n")
    log("%s.gltf: LOD0 %d, LOD1 %d, LOD2 %d triangles; %s"
        % (model, *report["triangles"], ", ".join("%s %d px %d px/m %.1f MB" % (n, a["size"], a["texelsPerMetre"], a["megabytes"])
                                                  for n, a in report["atlases"].items())))
    return report


def render_preview(lod0, look_dev_objects, part, out_dir):
    """Path-trace the baked LOD0 from the hero camera, with the look-dev's light: the bake seen on its own."""
    for o in look_dev_objects:
        o.hide_render = True
    lod0.hide_render = False
    os.makedirs(out_dir, exist_ok=True)
    S.render_view(os.path.join(out_dir, "game_%s.png" % part), (), "S1", samples=48, resolution=(960, 540))
    bo._remove_rig(bpy.context.scene)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--part", required=True, choices=HOUSE_PARTS + ("timber",))
    ap.add_argument("--scale", type=float, default=1.0, help="atlas size factor (0.5 = half size, for quick tests)")
    ap.add_argument("--threads", type=int, default=int(os.environ.get("HOMESTEAD_THREADS", "0")) or os.cpu_count() or 4)
    ap.add_argument("--preview", metavar="DIR", help="also render the baked LOD0 from the hero camera into DIR")
    ap.add_argument("--assets", metavar="DIR", help="write into this assets folder instead of sandbox/assets")
    args = ap.parse_args(argv)
    if args.assets:
        set_assets(args.assets)
    export_part("structure" if args.part == "timber" else args.part, args.scale, args.threads, args.preview)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
