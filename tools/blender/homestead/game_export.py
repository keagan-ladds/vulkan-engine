"""Bake the look-dev homestead into game assets for the engine's sandbox.

The look-dev materials are procedural (object coordinates, vertex masks, no UV maps), layered and in
places displaced; the engine draws standard PBR with an albedo, a normal and an occlusion / roughness /
metallic map. This script turns one part of the house at a time into that::

    python3 game_export.py --part walls|structure|roof|openings|props|plants [--scale 0.5] [--preview DIR] [--assets DIR]
    python3 game_export.py --part <one of those> --occlusion-only [--assets DIR]
    python3 game_export.py --part walls --height-only [--assets DIR]
    python3 game_export.py --part hills [--assets DIR]

For a part of the house (``plants``: the aloes and the pawpaw beside it) it

1. builds the whole house (``scene.build_scene``) and applies the modifiers,
2. gives every object a second UV map (Smart UV Project), sizes every island by its area and by how
   much of the surface can be seen (rays against the house: buried and covered faces get few texels),
   keeps an object's islands together in one rectangle and packs the rectangles into the part's atlases,
3. bakes, object by object with Cycles, the base colour, roughness, metallic, opacity and the
   tangent-space normal the look-dev material has at every texel (true displacement is baked as
   bump). Each object is baked alone in the scene into an image of its own rectangle, which is then
   pasted onto the atlas: a bake costs time for every material in the scene and every texel of the
   image it writes to, so a thousand objects baked straight into a 4096 px atlas take hours,
4. joins copies of the objects into the game mesh, heavy ones thinned first, bakes its ambient
   occlusion against the rest of the house (at half the atlas's size; not against the ground, which
   the engine counts as a source of light: its bounce), and thins the mesh twice more for the coarser
   levels,
5. writes ``sandbox/assets/models/homestead/<part>.gltf`` (nodes ``<part>_LOD0/1/2`` and, the part's
   blockout boxes, ``<part>_COL`` to collide with), the textures in ``models/homestead/tex/`` and a
   material file per atlas in ``materials/homestead/``.

``--occlusion-only`` bakes step 4's occlusion again for a part that is already exported, on the mesh of
its glTF file, and puts it into the part's occlusion / roughness / metallic maps. Everything else stays
as it is, in a fifth of the time. (It cannot unwrap the part again instead: the atlases are not packed
the same way twice.)

The walls' look-dev is truly displaced: the render stands 20 mm proud of the brick it has fallen from, the
joints lie 12 mm deeper. That relief is baked as a height map too (RELIEF), which the engine's parallax
occlusion carves back into the flat mesh. ``--height-only`` bakes just that for a part already exported.

``--part hills`` bakes the hill ridge 800 m out as one backdrop model (``hills.gltf``): the slopes the
yard can see, mapped along and across the ridge.

``--scale 0.5`` halves every atlas (quick tests). ``--preview DIR`` also path-traces the baked game
mesh from the hero camera, to compare with the look-dev frame. ``game_scene.py`` writes the scene that
places the parts. Needs ``bpy`` 5.x, ``numpy`` and ``Pillow``; a part takes 2-10 minutes on 4 cores and
about 5 GB of memory, and parts can be baked at once in separate processes if the memory is there.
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
from mathutils import Matrix, Vector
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


def set_assets(root, folder="homestead"):
    """Where the models, textures and materials are written: a game's ``assets`` folder, under
    ``models/<folder>`` and ``materials/<folder>``."""
    global ASSETS, MODEL_DIR, TEXTURE_DIR, MATERIAL_DIR
    ASSETS = os.path.abspath(root)
    MODEL_DIR = os.path.join(ASSETS, "models", folder)
    TEXTURE_DIR = os.path.join(MODEL_DIR, "tex")
    MATERIAL_DIR = os.path.join(ASSETS, "materials", folder)


set_assets(ASSETS)

HOUSE_PARTS = ("walls", "structure", "roof", "openings", "props")
ENVIRONMENT_PARTS = {"plants": ("plants",)}       # a part of ours -> what environment.build builds for it (aloes, pawpaw)
MODEL_NAME = {"walls": "walls", "structure": "timber", "roof": "roof", "openings": "openings", "props": "props", "plants": "plants"}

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
    "plants": (("plants", 1024, r""),),
}
ALPHA_ATLAS_SIZE = 1024       # at most: the atlas of a part's see-through things is as small as ALPHA_DENSITY allows
ALPHA_DENSITY = 400.0         # texels per metre
PACK_MARGIN_PX = 3            # between islands
PACK_PAD_PX = 2               # round an object's rectangle

# Share of texels, on top of the visibility weight: surfaces that are rarely looked at closely.
RELIEF = {"walls": "walls_ext"}     # a part -> its atlas whose materials are truly displaced: it gets a height map
RELIEF_REACH_M = 0.03         # the exported mesh lies this near the look-dev's surface (thinning moves it a little)
RELIEF_DEEPEST = 0.2          # percent of the texels that may lie deeper than the height map's 0

MATERIAL_WEIGHT = {"hs_roof_underside": 0.6, "hs_tb_gap_dust": 0.3, "hs_walls_render_inside": 0.85, "hs_walls_floor": 0.85,
                   "hs_walls_plinth_mortar": 0.7, "hs_pr_thorn": 0.5, "hs_pr_thatch": 0.6, "hs_pr_daub": 0.6}
SMART_PROJECT_ANGLE = {"roof": 89.0}       # degrees; thin corrugated sheets: one island a side
SMART_PROJECT_ANGLE_DEFAULT = 66.0

# Visibility: rays from a face over its hemisphere; the share that gets EXPOSURE_REACH_M away.
EXPOSURE_REACH_M = 0.4
EXPOSURE_RAYS = 12
EXPOSURE_FACES = 700          # faces sampled per object
HIDDEN_WEIGHT = 0.12          # islands no ray escapes from
# Which side is out (orient): faces sampled per open piece, rays a side, and how much more the back must see.
ORIENT_FACES = 12
ORIENT_RAYS = 8
ORIENT_MARGIN = 0.25
ORIENT_PIECES = 3000          # open pieces tested per object at most (a mat of loose fibres is left as it is)

# Triangles: LOD0 keeps an object as modelled unless it has more than this per square metre of
# (visibility-weighted) surface; LOD1 / LOD2 thin the joined mesh and drop the smallest objects.
TRIANGLES_PER_M2 = {"roof": 800.0}
TRIANGLES_PER_M2_DEFAULT = 1400.0
OBJECT_MIN_TRIANGLES = 600
LOD_RATIO = (1.0, 0.3, 0.07)
LOD_DROP_BELOW_M = (0.0, 0.07, 0.45)       # objects whose longest side is shorter are left out

SAMPLES_COLOR = 4
SAMPLES_NORMAL = 8
SAMPLES_AO = 48
AO_DISTANCE_M = 0.9
AO_SCALE = 0.5                # the occlusion is baked at this fraction of the atlas's size: it has no fine detail
CONTEXT_REACH_M = 0.3         # further than any Ambient Occlusion node of the materials reaches (walls.py: 0.18 m)
GLASS_OPACITY = 0.0           # clean glass: the engine's glass shows by what mirrors in it; the look-dev's dirt adds to this

JPEG_QUALITY = {"albedo": 90, "normal": 92, "orm": 88, "height": 90}

# The hill ridge (environment.build_hills), a backdrop 800 m out.
HILLS_TEXTURE = (4096, 2048)  # texels along the ridge and across it: about what the hero lens resolves
HILLS_NEAR_M = 450.0          # the sheet starts here (the sandbox's terrain reaches 512 m)
HILLS_BEHIND_CREST_M = 120.0  # and ends this far behind the crest: the yard never sees the back slopes
HILLS_SINK_M = 1.5            # its flat foot lies this far under the yard
HILLS_KEEP = 0.5              # of its triangles
HILLS_AO_DISTANCE_M = 60.0    # gullies and the feet of crags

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
def prepared(built):
    """The mesh objects among ``built`` that carry a material, modifiers applied (true displacement is baked as bump)."""
    objs = []
    for o in built:
        if o is None or o.type != "MESH":
            continue
        for m in list(o.modifiers):
            if m.type == "SUBSURF" and m.use_adaptive_subdivision:
                o.modifiers.remove(m)
        if o.modifiers:
            hs.apply_modifiers(o, keep_adaptive_subdivision=False)
        if len(o.data.polygons) == 0 or not any(s.material for s in o.material_slots):
            continue
        objs.append(o)
    return objs


def build_house(extra=None):
    """The five house parts, detailed, modifiers applied; with ``extra`` also that ENVIRONMENT_PARTS part.

    Returns {part: [mesh objects]}.
    """
    with hs.quiet_output():
        built = S.build_scene(HOUSE_PARTS)
    house = {part: prepared(built.get(part, [])) for part in HOUSE_PARTS}
    for part, objs in built.items():
        if part not in HOUSE_PARTS:                          # grey proxies of the environment
            for o in objs:
                if o is not None:
                    bpy.data.objects.remove(o)
    if extra:
        import environment as E
        with hs.quiet_output():
            house[extra] = prepared(E.build(bpy.context.scene, parts=ENVIRONMENT_PARTS[extra]))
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


def orient(obj, tree):
    """Turn the faces of ``obj`` that have their backs to the open air; returns how many were turned.

    Cycles shades both sides of a face alike, so the look-dev never minded which way a poster or the
    skin of a lathed cob faced. The engine lights the side the normal is on, culls the other of an
    opaque surface, and the occlusion is baked on the normal's side: a sheet with its back to the room
    came out black. An open piece (a sheet) is turned when rays from its back get further than rays
    from its front (``tree``: the house, EXPOSURE_REACH_M); a closed one when its volume is negative,
    unless its front is plainly the open side (the lining of a room).
    """
    me = obj.data
    bm = bmesh.new()
    bm.from_mesh(me)
    mw = obj.matrix_world
    rot = mw.to_3x3().inverted_safe().transposed()
    mirrored = mw.determinant() < 0.0
    hemi = _hemisphere(ORIENT_RAYS)

    def open_sides(piece):
        """The share of rays that get away from the front and from the back of some of the piece's faces."""
        free = [0, 0]
        some = piece[::max(1, len(piece) // ORIENT_FACES)][:ORIENT_FACES]
        for f in some:
            c = mw @ f.calc_center_median()
            n = (rot @ f.normal).normalized()
            t = n.cross((0.0, 0.0, 1.0) if abs(n.z) < 0.9 else (1.0, 0.0, 0.0)).normalized()
            b = n.cross(t)
            for side in (0, 1):
                sign = 1.0 - 2.0 * side
                origin = c + n * (0.003 * sign)
                for h in hemi:
                    if tree.ray_cast(origin, t * float(h[0]) + b * float(h[1]) + n * (float(h[2]) * sign), EXPOSURE_REACH_M)[0] is None:
                        free[side] += 1
        rays = float(ORIENT_RAYS * len(some))
        return free[0] / rays, free[1] / rays

    for f in bm.faces:
        f.tag = False
    turn, tested = [], 0
    for seed in bm.faces:
        if seed.tag:
            continue
        piece, i, is_open = [seed], 0, False
        seed.tag = True
        while i < len(piece):
            for e in piece[i].edges:
                faces = e.link_faces
                if len(faces) != 2:
                    is_open = True
                for g in faces:
                    if not g.tag:
                        g.tag = True
                        piece.append(g)
            i += 1
        if is_open:
            if tested < ORIENT_PIECES:
                tested += 1
                front, back = open_sides(piece)
                if back - front > ORIENT_MARGIN:
                    turn += piece
        else:
            volume = sum(f.calc_center_median().dot(f.normal) * f.calc_area() for f in piece)       # (3 x, by the divergence theorem)
            if (volume < 0.0) != mirrored:
                front, back = open_sides(piece)
                if front - back <= ORIENT_MARGIN:
                    turn += piece
    if turn:
        bmesh.ops.reverse_faces(bm, faces=turn)
        bm.to_mesh(me)
        me.update()
    bm.free()
    return len(turn)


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
    # (No correct_aspect: it squashes the islands by the shape of whatever image the material has active, and
    # each wall's damage masks are an image many times wider than high.)
    bpy.ops.uv.smart_project(angle_limit=math.radians(SMART_PROJECT_ANGLE.get(part, SMART_PROJECT_ANGLE_DEFAULT)), island_margin=0.0,
                             area_weight=0.0, correct_aspect=False, scale_to_bounds=False)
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


def bake_uv(obj):
    uv = np.empty(len(obj.data.loops) * 2, np.float64)
    obj.data.uv_layers["bake"].data.foreach_get("uv", uv)
    return uv.reshape(-1, 2)


def set_bake_uv(obj, uv):
    obj.data.uv_layers["bake"].data.foreach_set("uv", np.ascontiguousarray(uv, np.float32).ravel())


def pack_alone(obj, density):
    """Lay one object's islands out next to each other, the corner of their box at the origin.

    Returns the box's (width, height) in island units (metres times the island's weight). ``density`` is
    roughly how many texels a unit will get: the gap between the islands is PACK_MARGIN_PX of them.
    """
    area = bake_uv_area(obj)
    if area <= 0.0:
        set_bake_uv(obj, np.zeros((len(obj.data.loops), 2)))
        return 0.0, 0.0
    k = math.sqrt(0.6 / area)                       # the packer scales the islands to fill the unit square: by about this
    for _ in range(2):
        select_only([obj])
        bpy.ops.object.mode_set(mode="EDIT")
        bpy.ops.mesh.select_all(action="SELECT")
        bpy.ops.uv.select_all(action="SELECT")
        bpy.ops.uv.pack_islands(rotate=True, margin_method="FRACTION", margin=min(0.1, PACK_MARGIN_PX * k / density),
                                shape_method="AABB", scale=True)
        bpy.ops.object.mode_set(mode="OBJECT")
        was, k = k, math.sqrt(bake_uv_area(obj) / area)
        if abs(k / was - 1.0) < 0.3:
            break
    uv = bake_uv(obj)
    lo, hi = uv.min(0), uv.max(0)
    set_bake_uv(obj, (uv - lo) / k)
    return float(hi[0] - lo[0]) / k, float(hi[1] - lo[1]) / k


PACK_ORDERS = (lambda s: (-max(s), -min(s)), lambda s: (-s[0] * s[1], -max(s)), lambda s: (-min(s), -max(s)),
               lambda s: (-(s[0] + s[1]), -max(s)))       # longest side, area, shortest side, perimeter first


def pack_rectangles(sizes, side, first=PACK_ORDERS[0]):
    """Skyline packing of (width, height) rectangles into a square of ``side``, each either way up.

    ``first`` is the key the rectangles are sorted by before they are placed one by one. Returns
    [(x, y, turned)] in the order given, or None when they do not fit.
    """
    order = sorted(range(len(sizes)), key=lambda i: first(sizes[i]))
    skyline = [[0, 0, side]]                        # x, level, width: left to right
    out = [None] * len(sizes)
    for i in order:
        best = None
        for turned in (False, True):
            w, h = (sizes[i][1], sizes[i][0]) if turned else sizes[i]
            if w > side or h > side or (turned and w == h):
                continue
            for k in range(len(skyline)):
                x = skyline[k][0]
                if x + w > side:
                    break
                y, j, reach = 0, k, x
                while reach < x + w:                # the highest level under the rectangle
                    y = max(y, skyline[j][1])
                    reach = skyline[j][0] + skyline[j][2]
                    j += 1
                if y + h <= side and (best is None or (y + h, x) < best[0]):
                    best = ((y + h, x), x, y, w, h, turned)
        if best is None:
            return None
        _, x, y, w, h, turned = best
        out[i] = (x, y, turned)
        left = [[sx, sy, min(sw, x - sx)] for sx, sy, sw in skyline if sx < x]
        right = [[max(sx, x + w), sy, sx + sw - max(sx, x + w)] for sx, sy, sw in skyline if sx + sw > x + w]
        skyline = [(left + [[x, y + h, w]] + right)[0]]
        for seg in (left + [[x, y + h, w]] + right)[1:]:
            if seg[1] == skyline[-1][1]:
                skyline[-1][2] += seg[2]
            else:
                skyline.append(seg)
    return out


def pack(objects, size):
    """Give every object a rectangle of the atlas.

    An object's islands stay together (``pack_alone``) so that it can be baked into an image of its own
    rectangle: a bake costs time for every texel of the image it writes to, whichever the object covers.
    Sets ``hs_game_rect`` (x, y, width, height in texels, y up) on the objects, leaves the ``bake`` UVs as
    the ones over that rectangle and returns (texels per metre of a weight-1 face, share of the atlas the
    islands cover, {object name: UVs over the atlas}).
    """
    total = sum(bake_uv_area(o) for o in objects)
    guess = size * math.sqrt(0.5 / max(total, 1e-9))
    boxes = [pack_alone(o, guess) for o in objects]
    pad = PACK_PAD_PX

    def texels(d):
        return [(int(math.ceil(w * d)) + 2 * pad, int(math.ceil(h * d)) + 2 * pad) for w, h in boxes]
    lo, hi, placed = 0.0, size / math.sqrt(max(sum(w * h for w, h in boxes), 1e-9)), None
    for _ in range(16):
        mid = 0.5 * (lo + hi)
        fit = next((f for f in (pack_rectangles(texels(mid), size, key) for key in PACK_ORDERS) if f is not None), None)
        if fit is None:
            hi = mid
        else:
            lo, placed = mid, fit
    if placed is None:
        raise RuntimeError("%d objects do not fit a %d px atlas" % (len(objects), size))
    final = {}
    for o, (w, h), (rw, rh), (x, y, turned) in zip(objects, boxes, texels(lo), placed):
        uv = bake_uv(o)
        if turned:                                  # a quarter turn, not a mirror: the tangents keep their sense
            uv = np.stack([h - uv[:, 1], uv[:, 0]], 1)
            rw, rh = rh, rw
        px = uv * lo + pad
        o["hs_game_rect"] = (x, y, rw, rh)
        set_bake_uv(o, px / (rw, rh))
        final[o.name] = (px + (x, y)) / size
    return lo, total * lo * lo / float(size * size), final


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


def aim(materials, image):
    """Make ``image`` what a bake of these materials writes to (their active image node)."""
    for m in materials:
        nt = m.node_tree
        node = nt.nodes.get("hs_game_bake") or nt.nodes.new("ShaderNodeTexImage")
        node.name = "hs_game_bake"
        node.image = image
        for n in nt.nodes:
            n.select = False
        node.select = True
        nt.nodes.active = node


def bake_image(width, height, rgb=(0.0, 0.0, 0.0)):
    """A float image to bake into, of one colour with alpha 0: a bake leaves alpha 1 in the texels it writes."""
    image = bpy.data.images.new("hs_game_bake", width, height, alpha=True, float_buffer=True)
    image.colorspace_settings.name = "Non-Color"
    px = np.empty((width * height, 4), np.float32)
    px[:] = (*rgb, 0.0)
    image.pixels.foreach_set(px.ravel())
    return image


def image_rows(image):
    """(height, width, 4) texels of an image, bottom row first."""
    px = np.empty(image.size[0] * image.size[1] * 4, np.float32)
    image.pixels.foreach_get(px)
    return px.reshape(image.size[1], image.size[0], 4)


def bake(objects, kind, samples, **options):
    scene = bpy.context.scene
    scene.cycles.samples = samples
    select_only(objects)
    with hs.quiet_output():
        bpy.ops.object.bake(type=kind, margin=0, use_clear=False, use_selected_to_active=False, target="IMAGE_TEXTURES", **options)


class Aside:
    """Objects taken out of the scene for a while.

    Every bake prepares all the scene holds - each object, each of their materials, every image those
    read - so one object's bake costs seconds in the whole house and a fraction of one on its own.
    """

    def __init__(self, objects):
        self.homes = {o.name: list(o.users_collection) for o in objects}
        self.objects = list(objects)
        for o in objects:
            for c in self.homes[o.name]:
                c.objects.unlink(o)

    def bring(self, obj):
        """Link one of them back (``leave`` takes it out again)."""
        for c in self.homes[obj.name]:
            c.objects.link(obj)

    def leave(self, obj):
        for c in list(obj.users_collection):
            c.objects.unlink(obj)

    def restore(self):
        for o in self.objects:
            for c in self.homes[o.name]:
                if o.name not in c.objects:
                    c.objects.link(o)


class Plain:
    """Objects given one plain material for a while: what only shadows a bake needs no shading of its own."""

    def __init__(self, objects):
        self.material = bpy.data.materials.new("hs_game_plain")
        self.undo = []
        for o in objects:
            for i, slot in enumerate(o.material_slots):
                self.undo.append((o, i, slot.material))
                slot.material = self.material

    def restore(self):
        for o, i, material in reversed(self.undo):       # (objects that share a mesh: the first one's entry has the real one)
            o.material_slots[i].material = material
        bpy.data.materials.remove(self.material)


def world_box(obj):
    """(min, max) corners of an object's vertices in the world."""
    co = np.empty(len(obj.data.vertices) * 3, np.float64)
    obj.data.vertices.foreach_get("co", co)
    m = np.array(obj.matrix_world)
    co = co.reshape(-1, 3) @ m[:3, :3].T + m[:3, 3]
    return co.min(0), co.max(0)


def neighbours(objects, others, reach):
    """{name of each of ``objects``: the ``others`` whose boxes come within ``reach`` metres of its box}."""
    boxes = {o.name: world_box(o) for o in others if len(o.data.vertices)}
    near = {}
    for o in objects:
        lo, hi = world_box(o)
        near[o.name] = [n for n in others if n != o and n.name in boxes
                        and (boxes[n.name][0] <= hi + reach).all() and (boxes[n.name][1] >= lo - reach).all()]
    return near


def bake_pass(objects, size, kind, samples, clear=(0.0, 0.0, 0.0), aside=None, near=None, **options):
    """One bake of every object of an atlas, each into an image of its own rectangle.

    Each is baked alone in the scene (``aside`` holds everything), with ``near`` ({name: [objects]})
    beside those of its neighbours. Returns the atlas (size, size, 3) and the mask of the texels the
    objects cover, top row first.
    """
    canvas = np.empty((size, size, 3), np.float32)
    canvas[:] = clear
    mask = np.zeros((size, size), bool)
    for o in objects:
        x, y, w, h = (int(v) for v in o["hs_game_rect"])
        image = bake_image(w, h, clear)
        aim([s.material for s in o.material_slots if s.material], image)
        beside = near.get(o.name, []) if near else []
        for b in [o] + beside:
            aside.bring(b)
        bake([o], kind, samples, **options)
        for b in [o] + beside:
            aside.leave(b)
        px = image_rows(image)
        bpy.data.images.remove(image)
        ok = px[..., 3] > 0.5
        canvas[y:y + h, x:x + w][ok] = px[..., :3][ok]
        mask[y:y + h, x:x + w] |= ok
    return canvas[::-1], mask[::-1]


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
    """Give every texel outside the islands the colour of the nearest ones (pull-push over the mip chain).

    The image's sides are powers of two.
    """
    levels = [(image * valid[..., None], valid.astype(np.float32))]
    while max(levels[-1][0].shape[:2]) > 1:
        c, w = levels[-1]
        fy, fx = min(2, c.shape[0]), min(2, c.shape[1])
        h, wd = c.shape[0] // fy, c.shape[1] // fx
        levels.append((c.reshape(h, fy, wd, fx, -1).sum((1, 3)), w.reshape(h, fy, wd, fx).sum((1, 3))))
    c, w = levels[-1]
    coarse = c / np.maximum(w, 1e-8)[..., None]
    for c, w in reversed(levels[:-1]):
        up = np.repeat(np.repeat(coarse, c.shape[0] // coarse.shape[0], 0), c.shape[1] // coarse.shape[1], 1)
        coarse = np.where((w > 0)[..., None], c / np.maximum(w, 1e-8)[..., None], up)
    return coarse


def to_srgb(x):
    x = np.clip(x, 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * np.power(x, 1.0 / 2.4) - 0.055)


def to_bytes(x):
    return (np.clip(x, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)


def save_image(array, path, size, kind):
    img = Image.fromarray(array)
    if size is not None and img.size[0] != size:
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
    mat["material"] = "%s/%s.material" % (os.path.relpath(MATERIAL_DIR, ASSETS).replace(os.sep, "/"), name)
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


def collider(part, name):
    """The part's blockout boxes joined as its collision mesh (node ``<name>_COL``); None for a part without any."""
    if part not in bo.PARTS:
        return None
    with hs.quiet_output():
        boxes = [o for o in bo.build_blockout([part], bpy.context.scene).get(part, []) if o is not None and o.type == "MESH"]
    if not boxes:
        return None
    for o in boxes:
        if o.modifiers:
            hs.apply_modifiers(o, keep_adaptive_subdivision=False)
    base = bpy.data.objects.new(name + "_COL", bpy.data.meshes.new(name + "_COL"))
    hs.link_object(base)
    select_only(boxes + [base], base)
    bpy.ops.object.join()
    me = base.data
    me.materials.clear()
    while me.uv_layers:
        me.uv_layers.remove(me.uv_layers[0])
    return base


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
    if mode == "Transparent":
        data.update(glass=True)                              # alpha thins the pane's body; it still mirrors the sky
    os.makedirs(MATERIAL_DIR, exist_ok=True)
    with open(os.path.join(MATERIAL_DIR, name + ".material"), "w") as f:
        json.dump(data, f, indent=2)
        f.write("\n")


# ---------------------------------------------------------------------------------------------- the part
def exported_lod0(part, house, option):
    """The exported part's LOD0 mesh, from its glTF file, standing where the house's part stands."""
    model = MODEL_NAME[part]
    known = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=os.path.join(MODEL_DIR, model + ".gltf"))
    added = [o for o in bpy.data.objects if o not in known]
    lod0 = next((o for o in added if o.type == "MESH" and o.name.split(".")[0] == model + "_LOD0"), None)
    if lod0 is None:
        raise SystemExit("%s: %s.gltf has no %s_LOD0" % (option, model, model))
    for o in added:
        if o is not lod0:
            bpy.data.objects.remove(o, do_unlink=True)

    def box(objects):
        """The lowest and highest corner of the world-space box round some objects."""
        corners = np.concatenate([(np.array([tuple(c) + (1.0,) for c in o.bound_box]) @ np.array(o.matrix_world).T)[:, :3] for o in objects])
        return np.concatenate([corners.min(0), corners.max(0)])

    off = float(np.abs(box(house[part]) - box([lod0])).max())
    if off > 0.25:                                                   # (thinning moves a corner by centimetres)
        raise SystemExit("%s: %s.gltf does not stand where the house's %s stands (off by %.2f m)" % (option, model, part, off))
    lod0.data.uv_layers.active = lod0.data.uv_layers[0]
    return lod0


def atlas_of(material):
    """The atlas an exported material reads."""
    return re.sub(r"_(cutout|glass)$", "", material.name.split(".")[0][len("homestead_"):])


def bake_height(part, house):
    """The relief of a part's displaced materials as a height map in the exported part's texture coordinates, and
    its material set to show it (parallax occlusion).

    White is the flat mesh's surface (the finish coat; the little that stands proud of it is cut off), black
    ``parallaxDepth`` metres below. Read off the look-dev's objects by rays from the exported mesh, whose
    texture coordinates no second unwrap would give again.
    """
    atlas = RELIEF[part]
    lod0 = exported_lod0(part, house, "--height-only")
    # Only the triangles of that atlas.
    keep = {i for i, slot in enumerate(lod0.material_slots) if atlas_of(slot.material) == atlas}
    bm = bmesh.new()
    bm.from_mesh(lod0.data)
    bmesh.ops.delete(bm, geom=[f for f in bm.faces if f.material_index not in keep], context="FACES")
    bm.to_mesh(lod0.data)
    bm.free()
    sources = house[part]
    for m in {slot.material for o in sources for slot in o.material_slots if slot.material}:
        nt = m.node_tree
        out, _, _ = surface_nodes(m)
        em = nt.nodes.new("ShaderNodeEmission")
        em.inputs["Color"].default_value = (0.5, 0.5, 0.5, 1.0)       # 0.5 + 10 x metres
        if out.inputs["Displacement"].is_linked:
            disp = out.inputs["Displacement"].links[0].from_node
            scaled = nt.nodes.new("ShaderNodeMath")
            scaled.operation = "MULTIPLY_ADD"
            scaled.inputs[1].default_value, scaled.inputs[2].default_value = 10.0, 0.5
            nt.links.new(disp.inputs["Height"].links[0].from_socket, scaled.inputs[0])
            nt.links.new(scaled.outputs[0], em.inputs["Color"])
        nt.links.new(em.outputs[0], out.inputs["Surface"])
        m.displacement_method = "BUMP"
    path = os.path.join(TEXTURE_DIR, atlas + "_height.jpg")
    size = Image.open(os.path.join(TEXTURE_DIR, atlas + "_normal.jpg")).size[0]
    image = bake_image(size, size, (0.5, 0.5, 0.5))
    aim([lod0.material_slots[i].material for i in keep], image)
    for objs in house.values():
        for o in objs:
            o.hide_render = objs is not sources
    scene = bpy.context.scene
    scene.cycles.samples = SAMPLES_COLOR
    select_only(sources + [lod0], lod0)
    with hs.quiet_output():
        bpy.ops.object.bake(type="EMIT", margin=0, use_clear=False, use_selected_to_active=True, target="IMAGE_TEXTURES",
                            cage_extrusion=RELIEF_REACH_M, max_ray_distance=2.0 * RELIEF_REACH_M)
    px = image_rows(image)[::-1]
    covered = px[..., 3] > 0.5
    metres = (fill_holes(px[..., :1], covered)[..., 0] - 0.5) / 10.0
    seen = metres[covered]
    depth = round(float(-np.percentile(seen, RELIEF_DEEPEST)), 3)
    log("%s: relief from %.1f to %.1f mm (0.2 %% lie below %.1f), %.0f %% of it more than 10 mm deep"
        % (atlas, seen.min() * 1e3, seen.max() * 1e3, -depth * 1e3, 100.0 * np.mean(seen < -0.010)))
    save_image(to_bytes(1.0 + metres / depth), path, size, "height")
    for name in sorted({lod0.material_slots[i].material.name.split(".")[0] for i in keep}):
        file = os.path.join(MATERIAL_DIR, name + ".material")
        with open(file) as f:
            data = json.load(f)
        data.update(height=os.path.relpath(path, ASSETS).replace(os.sep, "/"), parallaxDepth=depth, parallaxShadow=1.0)
        with open(file, "w") as f:
            json.dump(data, f, indent=2)
            f.write("\n")
    log("height map written, %.1f MB" % (os.path.getsize(path) / 1e6))


def occlusion_again(part, house):
    """``--occlusion-only``: the exported part's ambient occlusion, baked again on the exported mesh.

    The atlases are not packed the same way twice, so a second unwrap does not fit the maps on disk: the
    mesh comes from the part's glTF file, with the texture coordinates its maps were baked for.
    """
    model = MODEL_NAME[part]
    lod0 = exported_lod0(part, house, "--occlusion-only")
    for objs in house.values():
        for o in objs:
            o.hide_render = objs is house[part]                      # the rest of the house shadows the part
    targets = {}
    for slot in lod0.material_slots:
        atlas = atlas_of(slot.material)
        if atlas not in targets:
            path = os.path.join(TEXTURE_DIR, atlas + "_orm.jpg")
            size = Image.open(path).size[0]
            targets[atlas] = (bake_image(*[max(256, int(size * AO_SCALE))] * 2, rgb=(1.0, 1.0, 1.0)), path, size)
        aim([slot.material], targets[atlas][0])
    log("%s.gltf: %d triangles, %s" % (model, triangle_count(lod0.data), ", ".join(sorted(targets))))
    bake([lod0], "AO", SAMPLES_AO)
    log("ambient occlusion baked")
    for atlas, (image, path, size) in targets.items():
        ao = image_rows(image)[::-1]
        covered = ao[..., 3] > 0.5
        ao = fill_holes(ao[..., :1], covered)[..., 0]
        old = np.asarray(Image.open(path).convert("RGB"))
        before = np.asarray(Image.fromarray(old[..., 0]).resize(ao.shape[::-1], Image.BILINEAR), np.float32) / 255.0
        log("%s: occlusion %.3f -> %.3f on average; %.1f %% of the texels more than 0.2 darker, %.1f %% more than 0.2 lighter"
            % (atlas, before[covered].mean(), ao[covered].mean(), 100.0 * np.mean(ao[covered] < before[covered] - 0.2),
               100.0 * np.mean(ao[covered] > before[covered] + 0.2)))
        ao = np.asarray(Image.fromarray(ao.astype(np.float32), "F").resize((size, size), Image.BILINEAR))
        save_image(np.dstack([to_bytes(ao), old[..., 1:3]]), path, size, "orm")           # beside their roughness and metallic
    log("occlusion written into the part's maps")


def export_part(part, scale=1.0, threads=4, preview=None, occlusion_only=False, height_only=False):
    rng = np.random.default_rng(7)
    house = build_house(part if part in ENVIRONMENT_PARTS else None)
    ground = add_ground()
    objects = house[part]
    log("built the house: %s" % ", ".join("%s %d" % (p, len(o)) for p, o in house.items()))
    scene = setup_bake_scene(threads)
    if occlusion_only:
        ground.hide_render = True                                    # (see the occlusion bake below)
        occlusion_again(part, house)
        return

    if height_only:
        bake_height(part, house)
        return

    all_objects = [o for objs in house.values() for o in objs]
    solid = (lambda model: collider(part, model))
    preview_fn = (lambda lod0: render_preview(lod0, all_objects, part, preview)) if preview else None
    bake_model(objects, all_objects, ground, MODEL_NAME[part], ATLASES[part], part, rng, scale,
               preview_fn=preview_fn, collider_fn=solid)
    if part in RELIEF:
        bake_height(part, house)


def bake_model(objects, all_objects, ground, model, atlas_specs, key, rng, scale=1.0, preview_fn=None, collider_fn=None,
               variants=None, material_prefix="homestead_"):
    """Bake ``objects`` (look-dev meshes, modifiers applied) into atlases and write ``<model>.gltf`` with LOD0..2,
    its textures and materials. ``all_objects`` (a superset) and ``ground`` shadow and orient them; ``atlas_specs``
    are (name, size, pattern) as ATLASES; ``key`` picks the unwrap angle and triangle budget. ``variants``
    ({name: ([objects], offset)}) joins each group into its own ``<name>_LOD0..2`` (variants of one instanced
    model), built ``offset`` metres aside so they do not shadow each other and moved back to the origin;
    ``collider_fn(model)`` may return a ``_COL`` mesh. Used by the homestead's parts and by other look-devs
    (tools/blender/militia/game_models.py, homestead/fence_wood.py)."""
    tree = occluder_tree(all_objects + [ground])
    log("occluders ready")
    turned = {o.name: n for o in objects for n in [orient(o, tree)] if n}
    if turned:
        log("faced %d faces of %d objects outwards: %s" % (sum(turned.values()), len(turned), ", ".join(
            "%s %d" % (k.replace("hs_", ""), v) for k, v in sorted(turned.items(), key=lambda kv: -kv[1])[:12])))
    for o in objects:
        unwrap(o, key, tree, rng)
    del tree
    log("unwrapped %d objects: %.0f m2 of surface, worth %.0f m2 of texels after the visibility weights"
        % (len(objects), sum(o["hs_game_area"] for o in objects), sum(o["hs_game_texel_area"] for o in objects)))

    # --- which atlas each object goes into
    classes = {m.name: material_class(m) for o in objects for m in (s.material for s in o.material_slots) if m}
    atlases = {}                                                     # name -> {"size", "alpha", "objects"}
    for o in objects:
        kinds = {classes[s.material.name] for s in o.material_slots if s.material}
        if kinds - {"opaque"}:
            name, size, alpha = model + "_alpha", ALPHA_ATLAS_SIZE, True
        else:
            name, size = next((n, s) for n, s, pattern in atlas_specs if re.search(pattern, o.name))
            alpha = False
        atlases.setdefault(name, {"size": max(256, int(size * scale)), "alpha": alpha, "objects": []})["objects"].append(o)
        o["hs_game_atlas"] = name

    for atlas in atlases.values():
        if atlas["alpha"]:                                           # (a lone cobweb does not get 1024 px)
            need = ALPHA_DENSITY * math.sqrt(sum(bake_uv_area(o) for o in atlas["objects"]) / 0.45)
            atlas["size"] = min(atlas["size"], max(64, 1 << int(math.ceil(math.log2(max(need, 1.0))))))

    needs_context = any(n.type == "AMBIENT_OCCLUSION" for o in objects for s in o.material_slots if s.material
                        for n in material_tree_nodes(s.material))
    for o in all_objects:
        o.hide_render = False
    for m in {s.material for o in objects for s in o.material_slots if s.material}:
        if m.displacement_method != "BUMP":
            m.displacement_method = "BUMP"

    os.makedirs(TEXTURE_DIR, exist_ok=True)
    report = {"atlases": {}, "triangles": []}
    material_of, results, final_uv = {}, {}, {}
    for name, atlas in atlases.items():
        objs, size = atlas["objects"], atlas["size"]
        density, cover, uvs = pack(objs, size)
        final_uv.update(uvs)
        mats = sorted({s.material for o in objs for s in o.material_slots if s.material}, key=lambda m: m.name)
        log("%s: %d objects, %d materials, %d px, %.0f px/m, %.0f %% of the atlas used%s"
            % (name, len(objs), len(mats), size, density, cover * 100.0, ", with what stands beside each" if needs_context else ""))
        report["atlases"][name] = {"size": size, "texelsPerMetre": round(density), "objects": len(objs)}

    def game_materials(name, mats):
        """The game materials of an atlas, by what the look-dev material is."""
        for m in mats:
            mode = {"opaque": "Opaque", "cloth": "Cutout", "glass": "Transparent"}[classes[m.name]]
            game_name = material_prefix + name + {"Opaque": "", "Cutout": "_cutout", "Transparent": "_glass"}[mode]
            if game_name not in bpy.data.materials:
                baked_material(game_name, mode)["hs_game_atlas"] = name
            material_of[(name, m.name)] = bpy.data.materials[game_name]

    # Every object is baked alone in the scene. Colour and roughness that read the surroundings (dirt in the
    # corners: an Ambient Occlusion node) are baked with what stands within CONTEXT_REACH_M, in a plain material.
    plain = Plain([o for o in all_objects if o not in objects]) if needs_context else None
    near = neighbours(objects, all_objects + [ground], CONTEXT_REACH_M) if needs_context else None
    aside = Aside(all_objects + [ground])
    for name, atlas in atlases.items():
        objs, size = atlas["objects"], atlas["size"]
        mats = sorted({s.material for o in objs for s in o.material_slots if s.material}, key=lambda m: m.name)
        files = {"albedo": os.path.join(TEXTURE_DIR, name + ("_albedo.png" if atlas["alpha"] else "_albedo.jpg")),
                 "normal": os.path.join(TEXTURE_DIR, name + "_normal.jpg"), "orm": os.path.join(TEXTURE_DIR, name + "_orm.jpg")}
        emit = Emit(mats, ["Roughness", "Metallic", "Alpha"])
        rma, valid = bake_pass(objs, size, "EMIT", SAMPLES_COLOR, aside=aside, near=near)
        emit.restore()
        rma = to_bytes(fill_holes(rma, valid))
        emit = Emit(mats, ["Base Color"])
        base, valid = bake_pass(objs, size, "EMIT", SAMPLES_COLOR, aside=aside, near=near)
        emit.restore()
        albedo = to_bytes(to_srgb(fill_holes(base, valid)))
        del base
        if atlas["alpha"]:
            albedo = np.dstack([albedo, rma[..., 2]])
        save_image(albedo, files["albedo"], size, "albedo")
        del albedo
        results[name] = {"rm": rma[..., :2].copy(), "files": files}
        del rma
        log("%s: colour, roughness, metallic and opacity baked" % name)
    if plain is not None:
        plain.restore()
    for name, atlas in atlases.items():
        objs, size = atlas["objects"], atlas["size"]
        mats = sorted({s.material for o in objs for s in o.material_slots if s.material}, key=lambda m: m.name)
        normal, valid = bake_pass(objs, size, "NORMAL", SAMPLES_NORMAL, clear=(0.5, 0.5, 1.0), aside=aside, normal_space="TANGENT")
        n = fill_holes(normal, valid) * 2.0 - 1.0
        del normal
        n /= np.maximum(np.linalg.norm(n, axis=2, keepdims=True), 1e-6)
        save_image(to_bytes(n * 0.5 + 0.5), results[name]["files"]["normal"], size, "normal")
        del n
        for m in mats:
            node = m.node_tree.nodes.get("hs_game_bake")
            if node is not None:
                m.node_tree.nodes.remove(node)
        log("%s: normals baked" % name)
        game_materials(name, mats)
    aside.restore()
    for o in objects:
        set_bake_uv(o, final_uv[o.name])            # from the object's rectangle to the atlas

    # --- the game mesh and its ambient occlusion
    copies = {o.name: game_copy(o, key, material_of) for o in objects}
    groups = {model: (objects, (0.0, 0.0, 0.0))} if not variants else variants
    heads = {n: join([copies[o.name] for o in objs], n + "_LOD0") for n, (objs, _off) in groups.items()}
    log("joined %d objects: %d triangles (the look-dev's: %d)" % (len(objects), sum(triangle_count(h.data) for h in heads.values()),
                                                                sum(triangle_count(o.data) for o in objects)))
    for o in all_objects:
        o.hide_render = o in objects                                 # the rest of the house shadows the part
    # The ground does not: the engine's ambient light takes what is below the horizon as the sunlit ground's
    # bounce (and takes that bounce away where a material's occlusion is under 0.7), and what stands on the
    # ground is darkened there by the screen-space occlusion. Baked in, the ground left every wall's foot and
    # every drum with half its fill light and no bounce.
    ground.hide_render = True
    targets = {name: bake_image(*[max(256, int(atlas["size"] * AO_SCALE))] * 2, rgb=(1.0, 1.0, 1.0)) for name, atlas in atlases.items()}
    for h in heads.values():
        for slot in h.material_slots:
            aim([slot.material], targets[slot.material["hs_game_atlas"]])
        h.data.uv_layers.active = h.data.uv_layers["UVMap"]
    bake(list(heads.values()), "AO", SAMPLES_AO)
    log("ambient occlusion baked")

    for name, atlas in atlases.items():
        r, size = results[name], atlas["size"]
        files = r["files"]
        ao = image_rows(targets[name])[::-1]
        bpy.data.images.remove(targets[name])
        covered = ao[..., 3] > 0.5
        ao = fill_holes(ao[..., :1], covered)[..., 0]
        if ao.shape[0] != size:
            ao = np.asarray(Image.fromarray(ao.astype(np.float32), "F").resize((size, size), Image.BILINEAR))
        save_image(np.dstack([to_bytes(ao), r["rm"]]), files["orm"], size, "orm")
        for mat in bpy.data.materials:
            if mat.get("hs_game_atlas") == name:
                for node in [x for x in mat.node_tree.nodes if x.name == "hs_game_bake"]:
                    mat.node_tree.nodes.remove(node)
                write_material(mat.name, mat["hs_game_mode"], files)
                preview_material(mat, files, mat["hs_game_mode"])
        report["atlases"][name]["megabytes"] = round(sum(os.path.getsize(f) for f in files.values()) / 1e6, 1)
    log("textures and materials written")

    lods = []
    for n, h in heads.items():
        off = groups[n][1]
        if any(off):                                 # a variant is built aside; its levels stand at the origin
            h.data.transform(Matrix.Translation(-Vector(off)))
        lods += [h] + [coarser(h, "%s_LOD%d" % (n, i), LOD_RATIO[i], LOD_DROP_BELOW_M[i]) for i in (1, 2)]
    report["triangles"] = [sum(triangle_count(o.data) for o in lods[i::3]) for i in range(3)]
    if variants:
        report["variants"] = sorted(heads)
    if preview_fn:
        preview_fn(lods[0])
    solid = collider_fn(model) if collider_fn else None   # what the player walks on and into: the blockout's boxes
    if solid is not None:
        report["colliderTriangles"] = triangle_count(solid.data)
    export_gltf(lods + ([solid] if solid is not None else []), os.path.join(MODEL_DIR, model + ".gltf"))
    with open(os.path.join(MODEL_DIR, model + ".json"), "w") as f:
        json.dump(report, f, indent=1)
        f.write("\n")
    log("%s.gltf: LOD0 %d, LOD1 %d, LOD2 %d triangles; %s"
        % (model, *report["triangles"], ", ".join("%s %d px %d px/m %.1f MB" % (n, a["size"], a["texelsPerMetre"], a["megabytes"])
                                                  for n, a in report["atlases"].items())))
    return report


def export_hills(threads=4):
    """The look-dev's hill ridge as one backdrop model: ``hills.gltf`` and its textures."""
    import environment as E
    hs.reset_scene()
    with hs.quiet_output():
        hills = E.build(None, parts=("hills",))[0]
    scene = setup_bake_scene(threads)
    scene.world.light_settings.distance = HILLS_AO_DISTANCE_M
    me = hills.data
    log("built the hills: %d triangles" % triangle_count(me))

    # --- the part the yard sees, and a map over it: along the ridge, across it
    co = np.empty(len(me.vertices) * 3, np.float64)
    me.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3)
    r, az = np.hypot(co[:, 0], co[:, 1]), np.degrees(np.arctan2(co[:, 1], co[:, 0]))
    columns, column = np.unique(np.round(az, 3), return_inverse=True)
    crest = np.array([E._crest(a)[0] for a in columns])[column]
    far = float((crest + HILLS_BEHIND_CREST_M).max())
    uv = np.stack([1.0 - (az - az.min()) / (az.max() - az.min()), (r - HILLS_NEAR_M) / (far - HILLS_NEAR_M)], 1)
    loops = np.empty(len(me.loops), np.int64)
    me.loops.foreach_get("vertex_index", loops)
    while me.uv_layers:
        me.uv_layers.remove(me.uv_layers[0])
    me.uv_layers.new(name="UVMap", do_init=False).data.foreach_set("uv", uv[loops].astype(np.float32).ravel())
    bm = bmesh.new()
    bm.from_mesh(me)
    bm.verts.ensure_lookup_table()
    drop = np.nonzero((r < HILLS_NEAR_M) | (r > crest + HILLS_BEHIND_CREST_M))[0]
    bmesh.ops.delete(bm, geom=[bm.verts[i] for i in drop.tolist()], context="VERTS")
    for v in bm.verts:
        v.co.z -= HILLS_SINK_M
    bm.normal_update()
    down = [f for f in bm.faces if f.normal.z < 0.0]             # the engine lights the side a face looks to: all look up
    if down:
        bmesh.ops.reverse_faces(bm, faces=down)
    bm.to_mesh(me)
    bm.free()
    me.update()
    log("kept %d triangles between %.0f m and %.0f m behind the crest, %d of their faces turned to look up"
        % (triangle_count(me), HILLS_NEAR_M, HILLS_BEHIND_CREST_M, len(down)))

    # --- colour, roughness and normal of the look-dev material; occlusion at half size
    mats = [s.material for s in hills.material_slots if s.material]
    width, height = HILLS_TEXTURE
    os.makedirs(TEXTURE_DIR, exist_ok=True)
    files = {k: os.path.join(TEXTURE_DIR, "hills_%s.jpg" % k) for k in ("albedo", "normal", "orm")}

    def whole(kind, samples, clear=(0.0, 0.0, 0.0), size=(width, height), **options):
        image = bake_image(*size, rgb=clear)
        aim(mats, image)
        bake([hills], kind, samples, **options)
        px = image_rows(image)[::-1]
        bpy.data.images.remove(image)
        return fill_holes(px[..., :3], px[..., 3] > 0.5)
    emit = Emit(mats, ["Base Color"])
    save_image(to_bytes(to_srgb(whole("EMIT", SAMPLES_COLOR))), files["albedo"], None, "albedo")
    emit.restore()
    emit = Emit(mats, ["Roughness", "Metallic", "Alpha"])
    rm = to_bytes(whole("EMIT", SAMPLES_COLOR))[..., :2]
    emit.restore()
    n = whole("NORMAL", SAMPLES_NORMAL, clear=(0.5, 0.5, 1.0), normal_space="TANGENT") * 2.0 - 1.0
    n /= np.maximum(np.linalg.norm(n, axis=2, keepdims=True), 1e-6)
    save_image(to_bytes(n * 0.5 + 0.5), files["normal"], None, "normal")
    del n
    ao = whole("AO", SAMPLES_AO, clear=(1.0, 1.0, 1.0), size=(width // 2, height // 2))[..., 0]
    ao = np.asarray(Image.fromarray(ao.astype(np.float32), "F").resize((width, height), Image.BILINEAR))
    save_image(np.dstack([to_bytes(ao), rm]), files["orm"], None, "orm")
    log("textures baked")

    # --- the game mesh
    game = baked_material("homestead_hills", "Opaque")
    write_material(game.name, "Opaque", files)
    me.materials.clear()
    me.materials.append(game)
    for name in [a.name for a in me.attributes if not a.is_internal and not a.is_required and a.name not in {"position", "UVMap"}
                 and a.data_type in {"FLOAT", "FLOAT_COLOR", "BYTE_COLOR", "FLOAT_VECTOR"}]:
        me.attributes.remove(me.attributes[name])
    thin(hills, HILLS_KEEP)
    hills.name = hills.data.name = "hills"
    export_gltf([hills], os.path.join(MODEL_DIR, "hills.gltf"))
    import hills_skirt
    log("skirt under the near edge: %d triangles" % hills_skirt.add_skirt(os.path.join(MODEL_DIR, "hills.gltf")))
    log("hills.gltf: %d triangles, %d x %d px, %.1f MB" % (triangle_count(hills.data), width, height,
                                                           sum(os.path.getsize(f) for f in files.values()) / 1e6))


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
    ap.add_argument("--part", required=True, choices=HOUSE_PARTS + ("timber",) + tuple(ENVIRONMENT_PARTS) + ("hills",))
    ap.add_argument("--scale", type=float, default=1.0, help="atlas size factor (0.5 = half size, for quick tests)")
    ap.add_argument("--threads", type=int, default=int(os.environ.get("HOMESTEAD_THREADS", "0")) or os.cpu_count() or 4)
    ap.add_argument("--preview", metavar="DIR", help="also render the baked LOD0 from the hero camera into DIR")
    ap.add_argument("--assets", metavar="DIR", help="write into this assets folder instead of sandbox/assets")
    ap.add_argument("--occlusion-only", action="store_true",
                    help="bake only the ambient occlusion again, into the exported part's occlusion / roughness / metallic maps")
    ap.add_argument("--height-only", action="store_true",
                    help="bake only the relief again (walls), into the exported part's height map")
    args = ap.parse_args(argv)
    if args.height_only and args.part not in RELIEF:
        ap.error("--height-only: only for " + ", ".join(RELIEF))
    if args.assets:
        set_assets(args.assets)
    if args.part == "hills":
        export_hills(args.threads)
    else:
        export_part("structure" if args.part == "timber" else args.part, args.scale, args.threads, args.preview, args.occlusion_only, args.height_only)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
