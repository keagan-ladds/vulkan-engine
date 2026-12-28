#!/usr/bin/env python3
"""Game trees out of scanned ones: Poly Haven's hero trees (CC0) turned into models a game can draw.

A hero tree is a scanned trunk with its limbs, some thousands of thin twigs as tubes and some tens of thousands
of leaves as geometry: one to two million triangles. What is kept of it here is its *structure*:

- **Wood.** The scanned trunk and limbs, decimated, with their own unwrapped bark photograph. The longest twigs,
  rebuilt as plain tubes.
- **Branch units.** Every leaf belongs to the long twig nearest it; a long twig with its leaves and its side
  twigs is a *unit*. Each unit becomes one card standing where the unit stood, along its twig, turned to the
  plane its leaves spread in.
- **Cards.** A few units are photographed from the scan itself (colour, normal, occlusion: ``bake``) and packed
  into an atlas; every unit's card shows the photographed unit nearest it in shape.

    python3 scans.py fetch                  download the scans of ``CARDS`` from Poly Haven (about 190 MB)
    python3 scans.py stats MODEL            what a scan is made of, and its units
    python3 scans.py bake                   photograph the units of ``CARDS`` (Blender, Cycles)
    python3 scans.py wood                   decimate the trunks of ``TREES`` (Blender)

``swamp.py`` builds its trees from these (``tree``). Everything made lands in ``.cache/scans`` (git-ignored).
"""
import math
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
MODELS = os.path.abspath(os.path.join(HERE, "..", "homestead", ".cache", "polyhaven", "models"))
CACHE = os.path.join(HERE, ".cache", "scans")

TRUNK, LEAF, TWIG = 0, 1, 2


# ------------------------------------------------------------------------------------------------ reading

def _components(nv, edges):
    """A label per vertex, the same for vertices joined by edges (the smallest vertex index of the piece)."""
    parent = np.arange(nv)
    a, b = edges[:, 0], edges[:, 1]
    while True:
        pa, pb = parent[a], parent[b]
        if not (pa != pb).any():
            return parent
        lo = np.minimum(pa, pb)
        np.minimum.at(parent, pa, lo)
        np.minimum.at(parent, pb, lo)
        for _ in range(8):
            parent = parent[parent]


def _role(material):
    n = material.lower()
    if n.endswith("leaves"):
        return LEAF
    if n.endswith(("branches", "branch", "twigs")):
        return TWIG
    return TRUNK


def _import(model):
    import bpy
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=os.path.join(MODELS, model, f"{model}_2k.gltf"))
    return sorted((o for o in bpy.data.objects if o.type == "MESH"), key=lambda o: o.name)


def _arrays(obj):
    """(co, tri, uv, role) of a Blender mesh object of triangles, in world space."""
    me = obj.data
    nv = len(me.vertices)
    co = np.zeros(nv * 3, dtype=np.float32)
    me.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3).astype(np.float64)
    w = np.array(obj.matrix_world)
    co = co @ w[:3, :3].T + w[:3, 3]
    me.calc_loop_triangles()
    nt = len(me.loop_triangles)
    tri = np.zeros(nt * 3, dtype=np.int32)
    me.loop_triangles.foreach_get("vertices", tri)
    loops = np.zeros(nt * 3, dtype=np.int32)
    me.loop_triangles.foreach_get("loops", loops)
    mi = np.zeros(nt, dtype=np.int32)
    me.loop_triangles.foreach_get("material_index", mi)
    uv = np.zeros(len(me.loops) * 2, dtype=np.float32)
    me.uv_layers[0].data.foreach_get("uv", uv)
    uv = uv.reshape(-1, 2)[loops].reshape(-1, 3, 2)
    roles = np.array([_role(s.name) for s in me.materials], dtype=np.int8)
    return co, tri.reshape(-1, 3), uv, roles[mi]


def read(model, part=0):
    """A scan as arrays (cached): ``co`` vertices (Z up, metres), ``tri`` vertex indices, ``uv`` per triangle
    corner, ``role`` per triangle (TRUNK, LEAF, TWIG), ``lab`` a label per vertex of the loose piece it is in,
    and the twigs as centre lines: ``tw_lab`` the piece, ``tw_start`` where its points begin in ``tw_p`` (centre)
    and ``tw_r`` (radius), from the thick end to the tip.

    part: which of the model's objects (a scan of several plants has one each), by name order.
    """
    path = os.path.join(CACHE, f"raw_{model}_{part}.npz")
    if os.path.exists(path):
        return dict(np.load(path))
    obj = _import(model)[part]
    co, tri, uv, role = _arrays(obj)
    e = np.concatenate([tri[:, [0, 1]], tri[:, [1, 2]], tri[:, [2, 0]]]).astype(np.int64)
    lab = _components(len(co), e)

    # twig centre lines: rings counted from the open (thick) end
    # (vertices are doubled along a tube's UV seam: weld them by place first, or the seam reads as an open edge)
    te = np.concatenate([tri[role == TWIG][:, [0, 1]], tri[role == TWIG][:, [1, 2]], tri[role == TWIG][:, [2, 0]]]).astype(np.int64)
    tv = np.unique(te)
    _, first, weld = np.unique(np.round(co[tv] * 1e5).astype(np.int64), axis=0, return_index=True, return_inverse=True)
    weld = weld.reshape(-1)
    welded = np.full(len(co), -1, dtype=np.int64)
    welded[tv] = weld
    nw = len(first)
    we = welded[te]
    we = we[we[:, 0] != we[:, 1]]
    key = np.minimum(we[:, 0], we[:, 1]) * nw + np.maximum(we[:, 0], we[:, 1])
    uniq, count = np.unique(key, return_counts=True)
    rim = uniq[count == 1]
    big = 10 ** 6
    wdist = np.full(nw, big, dtype=np.int64)
    wdist[rim // nw] = 0
    wdist[rim % nw] = 0
    both = np.concatenate([we, we[:, ::-1]])
    for _ in range(400):
        nd = wdist.copy()
        np.minimum.at(nd, both[:, 1], wdist[both[:, 0]] + 1)
        if (nd == wdist).all():
            break
        wdist = nd
    dist = np.full(len(co), big, dtype=np.int64)
    dist[tv] = wdist[weld]
    wlab = _components(nw, we)          # pieces of the welded twigs, named by a vertex of theirs
    lab = lab.copy()
    lab[tv] = tv[first][wlab[weld]]
    tv = tv[dist[tv] < big]
    ring = lab[tv] * 512 + np.minimum(dist[tv], 511)
    rk, inv = np.unique(ring, return_inverse=True)
    n = np.bincount(inv)
    centre = np.stack([np.bincount(inv, co[tv, c]) / n for c in range(3)], axis=1)
    radius = np.bincount(inv, np.linalg.norm(co[tv] - centre[inv], axis=1)) / n
    tw_lab, tw_start = np.unique(rk // 512, return_index=True)
    os.makedirs(CACHE, exist_ok=True)
    out = dict(co=co.astype(np.float32), tri=tri, uv=uv, role=role, lab=lab.astype(np.int32), tw_lab=tw_lab.astype(np.int32),
               tw_start=np.append(tw_start, len(rk)).astype(np.int32), tw_p=centre.astype(np.float32), tw_r=radius.astype(np.float32))
    np.savez(path, **out)
    return out


# -------------------------------------------------------------------------------------------------- units

class Units:
    """The branch units of a scan (see the module's text).

    long: a twig at least this long (m, at the scan's size) carries a unit. few: units of fewer leaves get no card.
    """

    def __init__(self, raw, long=0.14, few=6, reach=0.3):
        co, tri, role, lab = raw["co"].astype(np.float64), raw["tri"], raw["role"], raw["lab"]
        self.raw = raw
        self.centre = co.mean(axis=0)
        start, p, r = raw["tw_start"], raw["tw_p"].astype(np.float64), raw["tw_r"].astype(np.float64)
        seg = np.linalg.norm(np.diff(p, axis=0), axis=1)
        seg = np.append(seg, 0.0)
        seg[start[1:] - 1] = 0.0
        run = np.concatenate([[0.0], np.cumsum(seg)])
        self.tw_len = run[start[1:] - 1 + 0] - run[start[:-1]]
        self.tw_lab = raw["tw_lab"]
        self.tw_pts = [p[start[k]:start[k + 1]] for k in range(len(self.tw_lab))]
        self.tw_rad = [r[start[k]:start[k + 1]] for k in range(len(self.tw_lab))]
        self.long = np.nonzero(self.tw_len >= long)[0]

        # leaves: one point each
        lv = np.unique(tri[role == LEAF])
        ll, inv = np.unique(lab[lv], return_inverse=True)
        n = np.bincount(inv)
        self.leaf_lab = ll
        self.leaf_p = np.stack([np.bincount(inv, co[lv, c]) / n for c in range(3)], axis=1)
        lo = np.full((len(ll), 3), 1e9)
        hi = np.full((len(ll), 3), -1e9)
        np.minimum.at(lo, inv, co[lv])
        np.maximum.at(hi, inv, co[lv])
        self.leaf_size = float(np.median(np.linalg.norm(hi - lo, axis=1)))

        cloud = np.concatenate([self.tw_pts[k] for k in self.long]).astype(np.float32)
        owner = np.concatenate([np.full(len(self.tw_pts[k]), u) for u, k in enumerate(self.long)])

        def nearest(q):
            """(index into ``cloud``, distance) of the nearest long-twig point to each of ``q``."""
            idx, dist = np.zeros(len(q), dtype=np.int64), np.zeros(len(q))
            sq = (cloud ** 2).sum(axis=1)
            for a in range(0, len(q), 2048):
                part = q[a:a + 2048].astype(np.float32)
                d2 = (part ** 2).sum(axis=1)[:, None] - 2.0 * part @ cloud.T + sq[None, :]
                idx[a:a + 2048] = d2.argmin(axis=1)
                dist[a:a + 2048] = np.sqrt(np.maximum(d2.min(axis=1), 0.0))
            return idx, dist

        idx, dist = nearest(self.leaf_p)
        self.leaf_unit = np.where(dist < reach, owner[idx], -1)
        # short twigs ride the unit their thick end is nearest
        self.twig_unit = np.full(len(self.tw_lab), -1)
        self.twig_unit[self.long] = np.arange(len(self.long))
        short = np.nonzero(self.tw_len < long)[0]
        idx, dist = nearest(np.array([self.tw_pts[k][0] for k in short]))
        self.twig_unit[short] = np.where(dist < reach, owner[idx], -1)
        self.count = np.bincount(self.leaf_unit[self.leaf_unit >= 0], minlength=len(self.long))
        self.frames = [self._frame(u) if self.count[u] >= few else None for u in range(len(self.long))]

    def _frame(self, u):
        """Where unit ``u``'s card stands: (base, x, y, z, half width, y0, y1, depth): the card spans
        ``base + x * [-half, half] + y * [y0, y1]`` and is seen from ``+z``."""
        pts = self.tw_pts[self.long[u]]
        leaves = self.leaf_p[self.leaf_unit == u]
        base = pts[0]
        y = pts[-1] - pts[0]
        y /= max(np.linalg.norm(y), 1e-9)
        every = np.concatenate([pts, leaves]) - base
        s = every @ y
        perp = every - np.outer(s, y)
        lp = perp[len(pts):]
        w, v = np.linalg.eigh(lp.T @ lp / max(len(lp), 1))
        x = v[:, 2] - y * float(v[:, 2] @ y)
        x /= max(np.linalg.norm(x), 1e-9)
        z = np.cross(x, y)
        centre = self.centre
        out = base + y * s.mean() - centre
        out[2] = abs(out[2]) * 0.5 + 0.6 * np.linalg.norm(out[:2])      # outwards, and up
        if z @ out < 0:
            x, z = -x, -z
        margin = self.leaf_size * 0.55
        half = float(np.percentile(np.abs(perp @ x), 98)) + margin
        depth = float(np.percentile(np.abs(perp @ z), 90))
        return base, x, y, z, half, float(s.min() - margin), float(s.max() + margin), depth


_units = {}


def units(model, part=0):
    """The :class:`Units` of a scan, worked out once (kept in ``.cache/scans``)."""
    import pickle
    key = (model, part)
    if key not in _units:
        path = os.path.join(CACHE, f"units_{model}_{part}.pickle")
        if os.path.exists(path):
            with open(path, "rb") as f:        # (our own file, written just below)
                u = pickle.load(f)
            u.raw = read(model, part)
        else:
            u = Units(read(model, part))
            raw, u.raw = u.raw, None
            with open(path, "wb") as f:
                pickle.dump(u, f)
            u.raw = raw
        _units[key] = u
    return _units[key]


def stats(model, part=0):
    raw = read(model, part)
    role = raw["role"]
    print(f"{model}[{part}]: {len(raw['co'])} vertices; trunk {int((role == TRUNK).sum())}, leaves {int((role == LEAF).sum())}, "
          f"twigs {int((role == TWIG).sum())} triangles; {len(raw['tw_lab'])} twigs with a centre line")
    u = Units(raw)
    print(f"  twig length percentiles (m) 50/75/90/95/99/100: {np.percentile(u.tw_len, [50, 75, 90, 95, 99, 100]).round(3)}")
    print(f"  twig base radius percentiles (mm): {np.percentile([r[0] for r in u.tw_rad], [50, 90, 99, 100]).round(4) * 1000}")
    print(f"  {len(u.leaf_p)} leaves of {u.leaf_size * 100:.1f} cm; {len(u.long)} long twigs; leaves with a unit: "
          f"{float((u.leaf_unit >= 0).mean()) * 100:.0f} %")
    live = [f for f in u.frames if f is not None]
    print(f"  {len(live)} units with a card; leaves per unit 10/50/90/max: {np.percentile(u.count[u.count >= 6], [10, 50, 90, 100])}")
    length = np.array([f[6] - f[5] for f in live])
    width = np.array([2 * f[4] for f in live])
    depth = np.array([f[7] for f in live])
    print(f"  card length 10/50/90/max {np.percentile(length, [10, 50, 90, 100]).round(2)}, width {np.percentile(width, [10, 50, 90, 100]).round(2)}, "
          f"depth/half-width 50/90 {np.percentile(depth / (width / 2), [50, 90]).round(2)}; area {float((length * width).sum()):.0f} m2")


# ----------------------------------------------------------------------------------- photographing units

#: (model, part, how many of its units to photograph, name stem)
CARDS = (("island_tree_01", 0, 10, "unit_a"), ("island_tree_02", 0, 6, "unit_b"))
#: pixels per metre of the scan a unit is photographed at
PPM = 1500
CARD_INDEX = os.path.join(CACHE, "cards.json")


def choose(u, n):
    """``n`` units to stand for all of a scan's: spread over the units' lengths so that each stands for an equal
    share of the leaf area, and of those near each length the flattest, fullest one (it photographs best)."""
    live = np.array([i for i, f in enumerate(u.frames) if f is not None])
    length = np.array([u.frames[i][6] - u.frames[i][5] for i in live])
    width = np.array([2 * u.frames[i][4] for i in live])
    flat = np.array([u.frames[i][7] / u.frames[i][4] for i in live])
    full = u.count[live] / (length * width)
    order = np.argsort(length)
    share = np.cumsum((length * width)[order])
    share /= share[-1]
    picks = []
    for k in range(n):
        at = int(np.searchsorted(share, (k + 0.5) / n))
        near = order[max(0, at - 20):at + 20]
        near = [i for i in near if live[i] not in picks and width[i] / length[i] > 0.4]
        score = [flat[i] - 0.5 * full[i] / np.median(full) for i in near]
        picks.append(int(live[near[int(np.argmin(score))]]))
    return picks


def _unit_object(u, unit, materials):
    """Unit ``unit`` as a Blender object in its card's frame: X across, Y along from the card's foot, +Z to the
    camera. Returns (object, width m, height m)."""
    import bpy
    raw = u.raw
    base, x, y, z, half, y0, y1, _ = u.frames[unit]
    table = np.full(int(raw["lab"].max()) + 1, -1)
    table[u.leaf_lab] = u.leaf_unit
    table[u.tw_lab] = u.twig_unit
    sel = table[raw["lab"][raw["tri"][:, 0]]] == unit
    tri, uv, role = raw["tri"][sel], raw["uv"][sel], raw["role"][sel]
    used, inv = np.unique(tri, return_inverse=True)
    p = raw["co"][used].astype(np.float64) - base
    co = np.stack([p @ x, p @ y - y0, p @ z], axis=1)
    me = bpy.data.meshes.new("unit")
    me.from_pydata(co.tolist(), [], inv.reshape(-1, 3).tolist())
    layer = me.uv_layers.new(name="UVMap")
    layer.data.foreach_set("uv", uv.reshape(-1).astype(np.float32))
    for r in (TRUNK, LEAF, TWIG):
        me.materials.append(materials[r])
    me.polygons.foreach_set("material_index", role.astype(np.int32))
    me.polygons.foreach_set("use_smooth", [True] * len(me.polygons))
    me.update()
    obj = bpy.data.objects.new("unit", me)
    bpy.context.scene.collection.objects.link(obj)
    return obj, 2 * half, y1 - y0


def _cut_out(mat, alpha_path, hs):
    """Gives a scan's leaf material its cut-out (the glTF names no alpha map; the leaf shapes are a little
    larger than the leaves)."""
    if not os.path.exists(alpha_path):
        return
    g = hs.Graph(mat.node_tree)
    nodes = mat.node_tree.nodes
    out = next(n for n in nodes if n.bl_idname == "ShaderNodeOutputMaterial")
    surface = out.inputs["Surface"].links[0].from_socket
    tex = g.node("ShaderNodeTexImage")
    tex.image = hs.load_image(alpha_path, "Non-Color")
    test = g.node("ShaderNodeMath")
    test.operation = "GREATER_THAN"
    g.link(tex.outputs["Color"], test.inputs[0])
    test.inputs[1].default_value = 0.5
    holes = g.node("ShaderNodeBsdfTransparent")
    cut = g.node("ShaderNodeMixShader")
    g.link(test.outputs["Value"], cut.inputs[0])
    g.link(holes.outputs["BSDF"], cut.inputs[1])
    g.link(surface, cut.inputs[2])
    g.link(cut.outputs["Shader"], out.inputs["Surface"])


def bake(out_dir, only=None):
    """Photographs the units of :data:`CARDS` into ``out_dir`` as ``<name>_{albedo,normal,orm}.png`` and writes
    :data:`CARD_INDEX` (each card's name and its unit's size)."""
    import json
    import bpy
    sys.path.insert(0, os.path.join(HERE, "..", "homestead"))
    sys.path.insert(0, os.path.join(HERE, "..", "jungle"))
    import common as hs
    import bake as jb
    os.makedirs(out_dir, exist_ok=True)
    index = []
    for model, part, n, stem in CARDS:
        u = units(model, part)
        picks = choose(u, n)
        hero = _import(model)[part]
        materials = {_role(s.name): s for s in hero.data.materials}
        for mat in materials.values():
            mat.use_fake_user = True
        materials.setdefault(TRUNK, materials[TWIG])
        _cut_out(materials[LEAF], os.path.join(MODELS, model, "textures", f"{model}_leaves_alpha_2k.png"), hs)
        bpy.data.objects.remove(hero)
        scene = bpy.context.scene
        for k, unit in enumerate(picks):
            name = f"{stem}{k:02d}"
            _, _, _, _, half, y0, y1, depth = u.frames[unit]
            index.append({"name": name, "model": model, "unit": unit, "width": 2 * half, "length": y1 - y0, "leaves": int(u.count[unit]),
                          "depth": depth})
            if only and name not in only:
                continue
            obj, w, h = _unit_object(u, unit, materials)
            px = (int(round(w * PPM / 2) * 2), int(round(h * PPM / 2) * 2))
            for mode, view in (("albedo", "Standard"), ("normal", "Raw"), ("orm", "Raw")):
                for mat in set(materials.values()):
                    jb._pass_material(mat, mode)
                hs.setup_cycles(scene, "draft", samples=32 if mode != "orm" else 48, resolution=px, denoise=False)
                scene.cycles.use_adaptive_sampling = False
                scene.cycles.filter_width = 1.2
                scene.render.film_transparent = True
                hs.setup_color(scene, view=view, look="None")
                if scene.world:
                    scene.world.node_tree.nodes.clear()
                if scene.camera is None:
                    cam = bpy.data.objects.new("bake", bpy.data.cameras.new("bake"))
                    cam.data.type = "ORTHO"
                    scene.collection.objects.link(cam)
                    scene.camera = cam
                scene.camera.data.ortho_scale = max(w, h)
                scene.camera.location = (0.0, h * 0.5, 5.0)
                scene.render.image_settings.file_format = "PNG"
                scene.render.image_settings.color_mode = "RGBA"
                scene.render.filepath = os.path.join(out_dir, f"{name}_{mode}.png")
                with hs.quiet_output():
                    bpy.ops.render.render(write_still=True)
            bpy.data.objects.remove(obj)
            print(f"{name}: unit {unit} of {model}, {u.count[unit]} leaves, {w:.2f} x {h:.2f} m -> {px[0]} x {px[1]} px", flush=True)
    with open(CARD_INDEX, "w") as f:
        json.dump(index, f, indent=1)


def cards():
    """The photographed units (:data:`CARD_INDEX`), or [] before the first ``bake``."""
    import json
    if not os.path.exists(CARD_INDEX):
        return []
    with open(CARD_INDEX) as f:
        return json.load(f)


# --------------------------------------------------------------------------------------------------- wood

#: triangles of the scanned trunk at each level of detail
TRUNK_TRIANGLES = (6000, 1800, 500)


def wood(model, part=0, lod=0):
    """The scanned trunk and limbs decimated to :data:`TRUNK_TRIANGLES` (cached): ``co``, ``normal`` and ``uv`` per
    vertex (vertices are doubled along UV seams, with one normal), ``tri``, and ``piece`` per vertex (0 = the
    largest piece, the trunk itself)."""
    path = os.path.join(CACHE, f"wood_{model}_{part}_{lod}.npz")
    if os.path.exists(path):
        return dict(np.load(path))
    import bpy
    import bmesh
    raw = read(model, part)
    sel = raw["role"] == TRUNK
    tri, uv = raw["tri"][sel], raw["uv"][sel]
    used, inv = np.unique(tri, return_inverse=True)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    me = bpy.data.meshes.new("wood")
    me.from_pydata(raw["co"][used].astype(np.float64).tolist(), [], inv.reshape(-1, 3).tolist())
    me.uv_layers.new(name="UVMap").data.foreach_set("uv", uv.reshape(-1).astype(np.float32))
    bm = bmesh.new()
    bm.from_mesh(me)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-5)
    if lod:      # small loose bits are not worth their triangles far off
        seen, keep = set(), []
        for v in bm.verts:
            if v in seen:
                continue
            island, stack = [], [v]
            seen.add(v)
            while stack:
                a = stack.pop()
                island.append(a)
                for e in a.link_edges:
                    b = e.other_vert(a)
                    if b not in seen:
                        seen.add(b)
                        stack.append(b)
            zs = np.array([a.co[:] for a in island])
            if np.linalg.norm(zs.max(axis=0) - zs.min(axis=0)) < (0.25, 0.6)[lod - 1]:
                bmesh.ops.delete(bm, geom=island, context="VERTS")
    bm.to_mesh(me)
    bm.free()
    obj = bpy.data.objects.new("wood", me)
    bpy.context.scene.collection.objects.link(obj)
    mod = obj.modifiers.new("d", "DECIMATE")
    mod.ratio = min(1.0, TRUNK_TRIANGLES[lod] / max(1, len(me.polygons)))
    mod.delimit = {"UV"} if lod == 0 else set()
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.modifier_apply(modifier="d")
    me = obj.data
    for p in me.polygons:
        p.use_smooth = True
    co, tri2, uv2, _ = _arrays_plain(me)
    vn = np.zeros(len(me.vertices) * 3, dtype=np.float32)
    me.vertices.foreach_get("normal", vn)
    vn = vn.reshape(-1, 3)
    e = np.concatenate([tri2[:, [0, 1]], tri2[:, [1, 2]], tri2[:, [2, 0]]]).astype(np.int64)
    lab = _components(len(co), e)
    labs, counts = np.unique(lab, return_counts=True)
    order = labs[np.argsort(-counts)]
    piece_of = np.searchsorted(np.sort(order), lab)
    rank = np.empty(len(order), dtype=np.int64)
    rank[np.searchsorted(np.sort(order), order)] = np.arange(len(order))
    piece = rank[piece_of]
    # one vertex per (vertex, uv) pair
    corner = np.concatenate([tri2.reshape(-1, 1).astype(np.float64), np.round(uv2.reshape(-1, 2) * 8192)], axis=1)
    _, first, back = np.unique(corner, axis=0, return_index=True, return_inverse=True)
    v_of = tri2.reshape(-1)[first]
    out = dict(co=co[v_of].astype(np.float32), normal=vn[v_of], uv=uv2.reshape(-1, 2)[first].astype(np.float32),
               tri=back.reshape(-1, 3).astype(np.int32), piece=piece[v_of].astype(np.int32))
    np.savez(path, **out)
    return out


def _arrays_plain(me):
    me.calc_loop_triangles()
    nv, nt = len(me.vertices), len(me.loop_triangles)
    co = np.zeros(nv * 3, dtype=np.float32)
    me.vertices.foreach_get("co", co)
    tri = np.zeros(nt * 3, dtype=np.int32)
    me.loop_triangles.foreach_get("vertices", tri)
    loops = np.zeros(nt * 3, dtype=np.int32)
    me.loop_triangles.foreach_get("loops", loops)
    uv = np.zeros(len(me.loops) * 2, dtype=np.float32)
    me.uv_layers[0].data.foreach_get("uv", uv)
    return co.reshape(-1, 3).astype(np.float64), tri.reshape(-1, 3), uv.reshape(-1, 2)[loops].reshape(-1, 3, 2), None


# --------------------------------------------------------------------------------------------------- tree

def _match(cards_, length, width, rnd):
    """The photographed unit nearest a unit of this size, one of the best three at random."""
    score = sorted((abs(math.log(length / c["length"])) + abs(math.log(width / c["width"])), i) for i, c in enumerate(cards_))
    return cards_[score[rnd.randrange(min(3, len(score)))][1]]


def tree(m, rnd, model, part=0, scale=1.0, bark="scan_bark", twig="scan_twig", sink=0.0, twigs=(180, 50, 0), keep=(1.0, 0.45, 0.3),
         grow=(1.0, 1.35, 2.0), tint=(1.0, 1.0, 1.0), spread=0.08, dead=0.0, leaves=True, turn=0.0, squash=1.0, twig_tile=0.5, layers=2,
         full=1.2, coarse=0):
    """Builds a scanned tree into the :class:`plants.Mesh` ``m`` at its level of detail.

    scale: against the scan. sink: metres (after scaling) the scan stands into the ground (its foot is a scanned
    patch of soil). twigs: how many of the longest twigs are rebuilt as tubes, per level. keep, grow: the share of
    the units given a card per level, and how much larger each then is. tint, spread: the cards' colour and how
    far it varies. dead: the share of cards turned yellow-brown. layers: cards a unit, each turned about the
    twig against the last (a second one keeps the crown closed from the side). full: the cards' size against
    their units'. coarse: 1 takes the trunk a level of detail down (a small plant). turn: the whole tree turned about its trunk
    (radians). squash: the crown's height against the scan's (below 1 for a lower, wider tree).
    """
    import plants as pl
    raw = read(model, part)
    u = units(model, part)
    lod = m.lod
    w = wood(model, part, min(2, lod + coarse))
    ca, sa = math.cos(turn), math.sin(turn)
    foot = w["co"][w["piece"] == 0]
    foot = foot[foot[:, 2] < foot[:, 2].min() + 0.3].mean(axis=0)

    def place(p):
        q = (np.asarray(p, dtype=np.float64) - np.array([foot[0], foot[1], 0.0])) * scale
        return np.stack([q[..., 0] * ca - q[..., 1] * sa, q[..., 0] * sa + q[..., 1] * ca, q[..., 2] * squash - sink], axis=-1)

    def turn_dir(d):
        d = np.asarray(d, dtype=np.float64)
        return np.stack([d[..., 0] * ca - d[..., 1] * sa, d[..., 0] * sa + d[..., 1] * ca, d[..., 2]], axis=-1)

    co = place(w["co"])
    top = float(place(raw["co"][::97])[:, 2].max())
    radius = float(np.percentile(np.linalg.norm(place(raw["co"][::97])[:, :2], axis=1), 95))
    fork = 0.3 * top

    def sway(p):
        d = math.hypot(p[0], p[1]) / max(radius, 1e-6)
        h = max(0.0, (p[2] - fork) / max(top - fork, 1e-6))
        return min(1.0, 0.65 * d + 0.35 * h) ** 1.5, 0.37

    m.field = sway
    normal = turn_dir(w["normal"])
    idx = [m.vert(co[i], w["uv"][i], (1.0, 1.0, 1.0)) for i in range(len(co))]
    for i, k in enumerate(idx):
        m.n[k] = tuple(float(c) for c in normal[i])
    for a, b, c in w["tri"]:
        m.face(bark, idx[a], idx[b], idx[c])
    trunk = co[(w["piece"] == 0) & (co[:, 2] > 0.8) & (co[:, 2] < 1.6)] if len(co) else co
    if len(trunk) > 3:
        m.trunk = (float(np.percentile(np.linalg.norm(trunk[:, :2] - trunk[:, :2].mean(axis=0), axis=1), 60)), bark, 1.0)

    # the longest twigs as tubes
    # (thickest first, and only those that join wood already there: a twig whose parent is left out would float)
    weight = u.tw_len * np.array([r[0] for r in u.tw_rad])
    there = w["co"].astype(np.float32)
    chosen = []
    for k in np.argsort(-weight)[:twigs[lod] * 4]:
        if len(chosen) >= twigs[lod]:
            break
        gap = float(np.sqrt(((there - u.tw_pts[k][0].astype(np.float32)) ** 2).sum(axis=1).min()))
        if gap > 0.035 + 2.5 * float(u.tw_rad[k][0]):
            continue
        chosen.append(k)
        there = np.concatenate([there, u.tw_pts[k].astype(np.float32)])
    for k in chosen:
        pts, rad = u.tw_pts[k], u.tw_rad[k]
        pick = sorted(set(np.linspace(0, len(pts) - 1, 5 if lod == 0 else 3).round().astype(int)))
        pl.tube(m, [place(pts[i]) for i in pick], [max(float(rad[i]) * scale, 0.004) for i in pick], twig, sides=3, tile=twig_tile)

    if not leaves:
        m.field = None
        return
    cards_ = cards()
    live = [i for i, f in enumerate(u.frames) if f is not None]
    n = 0
    for i in live:
        base, x, y, z, half, y0, y1, depth = u.frames[i]
        for layer in range(layers):
            n += 1
            c = _match(cards_, y1 - y0, 2 * half, rnd)
            r = pl.leaf_tint(rnd, 1.0, spread=spread)
            col = (r[0] * tint[0], r[1] * tint[1], r[2] * tint[2])
            if rnd.random() < dead:
                col = (col[0] * 1.5, col[1] * 1.05, col[2] * 0.6)
            roll = 0.0 if layer == 0 else rnd.uniform(1.0, 2.1) * rnd.choice((-1, 1))
            wide = rnd.uniform(0.9, 1.1)
            if (lod and (n * 0.6180339887) % 1.0 >= keep[lod]) or (lod == 2 and layer):
                continue
            size = (y1 - y0) * scale * grow[lod] * full
            fit = min(1.3, max(0.77, (2 * half / (y1 - y0)) / (c["width"] / c["length"]))) * wide
            d = turn_dir(y) * np.array([1.0, 1.0, squash])
            d /= max(np.linalg.norm(d), 1e-9)
            up = pl.rot(turn_dir(z), d, roll)
            saved = (m.lod, m.keep, m.grow)
            m.lod = 0        # (the choice of cards and their size is made here, not by the blade)
            pl.blade(m, c["name"], place(base + y * y0) - d * (size - (y1 - y0) * scale) * 0.25, d, up, size, segs=2 if lod == 0 else 1, cols=1,
                     droop=rnd.uniform(0.05, 0.3), fold=0.0, width_scale=fit, col=col)
            m.lod, m.keep, m.grow = saved
    m.field = None


def fetch(models=None):
    """Downloads the scans from Poly Haven into ``MODELS`` (files already there are kept): the 2k glTF with its
    maps, the leaves' cut-out (which the glTF does not name), and the trunk's maps at 4k."""
    import json
    import urllib.request

    def get(url, path):
        if os.path.exists(path):
            return
        os.makedirs(os.path.dirname(path), exist_ok=True)
        request = urllib.request.Request(url, headers={"User-Agent": "vulkan-engine-tools"})
        with urllib.request.urlopen(request, timeout=300) as r, open(path + ".part", "wb") as f:
            f.write(r.read())
        os.replace(path + ".part", path)
        print(f"  {os.path.relpath(path, MODELS)}", flush=True)

    for model in models or sorted({c[0] for c in CARDS}):
        folder = os.path.join(MODELS, model)
        listing = os.path.join(MODELS, "..", "_api", model + ".files.json")
        get("https://api.polyhaven.com/files/" + model, listing)
        with open(listing) as f:
            files = json.load(f)
        gltf = files["gltf"]["2k"]["gltf"]
        get(gltf["url"], os.path.join(folder, os.path.basename(gltf["url"])))
        for rel, part in gltf["include"].items():
            get(part["url"], os.path.join(folder, rel))
        for key, res, kind in (("leaves_alpha", "2k", "png"), ("Diffuse", "4k", "jpg"), ("nor_gl", "4k", "jpg"), ("arm", "4k", "jpg")):
            url = files[key][res][kind]["url"]
            get(url, os.path.join(folder, "textures", os.path.basename(url)))


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "fetch":
        fetch(sys.argv[2:] or None)
    elif len(sys.argv) > 2 and sys.argv[1] == "stats":
        for name in sys.argv[2:]:
            stats(name)
    elif len(sys.argv) > 1 and sys.argv[1] == "bake":
        bake(os.path.join(HERE, ".cache", "bakes"), sys.argv[2:] or None)
    elif len(sys.argv) > 1 and sys.argv[1] == "wood":
        for model, part, _, _ in CARDS:
            for lod in range(3):
                w = wood(model, part, lod)
                print(f"{model}[{part}] level {lod}: {len(w['tri'])} triangles, {int(w['piece'].max()) + 1} pieces", flush=True)
    else:
        print(__doc__)
