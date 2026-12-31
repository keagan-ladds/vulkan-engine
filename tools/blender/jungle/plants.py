#!/usr/bin/env python3
"""African rainforest plants as game-ready meshes, built in Blender (bpy) from scanned leaves.

    import plants
    plant = plants.build("arrowroot", seed=1)      # -> Plant: .object (bpy object), .triangles, .height
    plants.SPECIES                                  # name -> Species (what it is, which layer, builder)

Every plant is one mesh of a few hundred to a few thousand triangles: each big leaf is a bent, folded
strip of quads mapped to its sprite in a leaf atlas (``leaves.py``), stalks and trunks are low-sided
tubes. Leaves are alpha-tested and two-sided, coloured by the atlas times a per-leaf vertex colour (tint
variation, darker towards the middle of the plant), which is what the engine's foliage material does too.
The Blender materials made here are for the look-dev renders (``lookdev.py``).

Conventions: metres, Z up, the plant stands on the origin. Randomness is seeded: same seed, same plant.
docs/20-jungle-foliage.md has the species list and why each is in it.
"""
import json
import math
import os
import random
import sys
import zlib
from contextlib import contextmanager
from dataclasses import dataclass, field

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "homestead"))
sys.path.insert(0, os.path.join(HERE, "..", "..", "foliage"))
sys.path.insert(0, HERE)

import cards  # noqa: E402
import leaves as lv  # noqa: E402

UP = np.array([0.0, 0.0, 1.0])
#: the jungle's sprites in its shared atlas, written by ``pack.py`` and committed (the plants need no textures to build)
SHARED_INDEX = os.path.join(HERE, "sprites.json")


# ------------------------------------------------------------------------------------------------- maths


def norm(v):
    """``v`` scaled to length 1 (unchanged when it is zero)."""
    n = float(np.linalg.norm(v))
    return v / n if n > 1e-9 else v


def rot(v, axis, angle):
    """``v`` turned about ``axis`` (unit) by ``angle`` radians, right-handed."""
    c, s = math.cos(angle), math.sin(angle)
    return v * c + np.cross(axis, v) * s + axis * float(np.dot(axis, v)) * (1.0 - c)


def heading(azimuth, elevation=0.0):
    """Unit vector at ``azimuth`` (radians, from +X towards +Y) and ``elevation`` (radians above the ground)."""
    ce = math.cos(elevation)
    return np.array([math.cos(azimuth) * ce, math.sin(azimuth) * ce, math.sin(elevation)])


def side_of(direction, up=UP):
    """A unit vector square to ``direction``, level when it can be (to the right, looking along it from above)."""
    s = np.cross(direction, up)
    if np.linalg.norm(s) < 1e-4:
        s = np.cross(direction, np.array([1.0, 0.0, 0.0]))
    return norm(s)


# -------------------------------------------------------------------------------------------------- mesh


class Mesh:
    """Triangles and quads collected by material group, with a UV, a colour and wind weights per vertex.

    Wind weights say how a vertex moves in the game's wind (``ve::Vertex::wind``), as (branch, flutter, phase):
    branch 0..1 is how far it rides its branch's own sway (0 on the trunk, 1 at a branch, frond or leaf tip),
    flutter 0..1 the quick leaf shake (0 on wood and where a leaf joins its stalk, 1 at leaf tips and edges),
    and phase 0..1 is shared by everything that must move together. The builders fill them in: wood takes
    the branch weight and phase of :attr:`field`, a leaf starts from the field's value at its base and adds
    its own.
    """

    def __init__(self, lod=0, keep=1.0, grow=1.0, level=None):
        self.v, self.uv, self.col, self.wind = [], [], [], []
        #: the branch something is being built on: ``f(point) -> (branch weight, phase)``, or None for the
        #: trunk and anything that only moves with the whole plant (see :meth:`shoot`)
        self.field = None
        #: a leaf this long (metres) swings fully on its own; shorter ones in proportion
        self.wind_ref = 1.0
        self.shoots = 0     # branches and leaves given a phase so far
        self.faces = {}  # group -> [vertex index tuples]
        #: level of detail being built: 0 = full, 1 and 2 = for distance. The builders read it: fewer leaves
        #: (``keep`` of them, each ``grow`` times larger to cover the same), fewer sides and rings, no thin stalks.
        self.lod, self.keep, self.grow = lod, keep, grow
        #: what this level spends its triangles on (:class:`Level`), or None for the general rules of ``lod``
        self.level = level
        self.leaves = 0     # leaves asked for so far (decides which ones a lower level keeps)
        #: the trunk to collide with and to leave as a stump: (radius m, bark group, bark tile m), or None
        self.trunk = None
        #: vertex index -> normal, for vertices whose normal is known (a scanned surface); others are worked out
        self.n = {}
        #: the leaves' normals are in :attr:`n` too: the exporter doesn't turn them outwards from the crown's middle
        self.leaf_normals = False

    def leaf_coming(self):
        """True if the leaf added next will be kept (for its stalk)."""
        return self.lod == 0 or ((self.leaves + 1) * 0.6180339887) % 1.0 < self.keep

    def keeps_leaf(self):
        """Counts a leaf; False if this level of detail leaves it out. The same leaves go at every build."""
        self.leaves += 1
        return self.lod == 0 or (self.leaves * 0.6180339887) % 1.0 < self.keep

    def next_phase(self):
        """A phase for the next branch or leaf: spread evenly, and the same at every level of detail."""
        self.shoots += 1
        return (self.shoots * 0.6180339887) % 1.0

    def branch_at(self, p, own_phase=0.0):
        """(branch weight, phase) of the branch being built at point ``p``; (0, own_phase) on no branch."""
        if self.field is None:
            return 0.0, own_phase
        w, phase = self.field(np.asarray(p, dtype=np.float64))
        return min(1.0, max(0.0, float(w))), float(phase) % 1.0

    @contextmanager
    def shoot(self, origin, reach, power=1.4):
        """Builds what is inside the ``with`` as one branch that swings about ``origin``.

        Its vertices' branch weight grows from 0 at ``origin`` to 1 at ``reach`` metres from it, and they
        share a phase, so a stalk and the leaf on it move as one piece.
        """
        o = np.asarray(origin, dtype=np.float64).copy()
        phase = self.next_phase()
        outer = self.field
        self.field = lambda p: (min(1.0, float(np.linalg.norm(p - o)) / max(reach, 1e-6)) ** power, phase)
        try:
            yield
        finally:
            self.field = outer

    def vert(self, p, uv, col=(1.0, 1.0, 1.0), wind=None):
        """Adds a vertex; returns its index. wind: its (branch, flutter, phase); None = wood on the
        branch being built (no flutter)."""
        self.v.append((float(p[0]), float(p[1]), float(p[2])))
        self.uv.append((float(uv[0]), float(uv[1])))
        self.col.append((float(col[0]), float(col[1]), float(col[2]), 1.0))
        if wind is None:
            w, phase = self.branch_at(p)
            wind = (w, 0.0, phase)
        self.wind.append((float(wind[0]), float(wind[1]), float(wind[2])))
        return len(self.v) - 1

    def face(self, group, *idx):
        """Adds a triangle or a quad to a material group."""
        self.faces.setdefault(group, []).append(tuple(idx))

    @property
    def triangles(self):
        """Triangle count (a quad counts two)."""
        return sum(len(f) - 2 for fs in self.faces.values() for f in fs)

    def triangles_of(self, prefix):
        """Triangle count of the groups whose name starts with ``prefix``."""
        return sum(len(f) - 2 for g, fs in self.faces.items() if g.startswith(prefix) for f in fs)

    def bounds(self):
        """(min, max) corners as arrays."""
        a = np.array(self.v)
        return a.min(axis=0), a.max(axis=0)

    def to_object(self, name, collection=None):
        """A Blender mesh object with a material slot per group (see :func:`material_for`)."""
        import bpy
        groups = sorted(self.faces)
        faces, mats = [], []
        for gi, g in enumerate(groups):
            for f in self.faces[g]:
                faces.append(f)
                mats.append(gi)
        me = bpy.data.meshes.new(name)
        me.from_pydata(self.v, [], faces)
        uv = me.uv_layers.new(name="UVMap")
        col = me.color_attributes.new(name="Col", type="FLOAT_COLOR", domain="POINT")
        for i, c in enumerate(self.col):
            col.data[i].color = c
        for loop in me.loops:
            uv.data[loop.index].uv = self.uv[loop.vertex_index]
        for g in groups:
            me.materials.append(material_for(g))
        me.polygons.foreach_set("material_index", mats)
        me.polygons.foreach_set("use_smooth", [True] * len(me.polygons))
        me.update()
        obj = bpy.data.objects.new(name, me)
        (collection or bpy.context.scene.collection).objects.link(obj)
        return obj


_sprites = None


def sprites():
    """The sprite records of the leaf atlases (name -> atlas, uv rectangle, pivot, aspect, hub).

    The jungle's come from :data:`SHARED_INDEX`; :func:`use_raw_atlases` switches to the atlases of ``leaves.py``,
    which is what every other plant set uses.
    """
    global _sprites
    if _sprites is None:
        if lv.SET == "jungle" and os.path.exists(SHARED_INDEX):
            with open(SHARED_INDEX) as f:
                _sprites = json.load(f)["sprites"]
        else:
            _sprites = lv.load_index()
    return _sprites


def use_raw_atlases():
    """Builds from the atlases of ``leaves.py`` (what ``bake.py`` renders the sprays from), not the shared one."""
    global _sprites
    _sprites = lv.load_index()


def uv_at(rec, a, b):
    """The atlas coordinates (v up) of the point ``a`` across and ``b`` up a sprite, 0..1 each."""
    if "map" in rec:    # in the shared atlas a sprite can be turned
        u, v, au, av, bu, bv = rec["map"]
        return (u + a * au + b * bu, v + a * av + b * bv)
    u0, v0, u1, v1 = rec["uv"]
    return (u0 + (u1 - u0) * a, v0 + (v1 - v0) * b)


# --------------------------------------------------------------------------------------------- materials

#: bark group -> (Poly Haven set, tint). Bark UVs count repeats: the mesh decides how many metres one covers.
BARKS = {
    "bark_flaky": ("bark_platanus", (0.95, 0.95, 0.92)),
    "bark_palm": ("palm_tree_bark", (0.36, 0.31, 0.26)),
    "bark_smooth": ("palm_bark", (1.0, 1.0, 1.0)),
    "bark_furrowed": ("bark_brown_01", (0.8, 0.8, 0.8)),
    "bark_brown": ("bark_brown_02", (0.9, 0.9, 0.9)),
    "bark_camphor": ("japanese_camphor_bark", (0.85, 0.85, 0.85)),
    "bark_grey": ("japanese_camphor_bark", (0.72, 0.76, 0.72)),
}

#: how much light passes through a leaf of each atlas (the engine's translucency factor)
TRANSLUCENCY = {"understory": 0.35, "canopy": 0.45, "palm": 0.35}
#: how much brighter the light through a leaf is than the light off it (times the albedo), per atlas:
#: the big understory leaves are thick and leathery, canopy leaves thin
TRANSMIT_GAIN = {"understory": 1.7, "canopy": 2.0, "palm": 1.7}

#: leaf group -> the atlas it reads, for a group with a material of its own on another's textures (``leaf_<key>``).
LEAF_ATLAS = {}

_materials = {}


def atlas_of(key):
    """The atlas the leaf group ``leaf_<key>`` reads: the one ``pack.py`` made, for a set that has it.

    The jungle's groups stay materials of their own on that one atlas: the game keeps the wind (how far a plant of
    what height sways) in the material, so palms and knee-high herbs can't share one.
    """
    return "leaves" if "map" in next(iter(sprites().values())) else LEAF_ATLAS.get(key, key)


def material_for(group):
    """The look-dev material of a mesh group: ``leaf_<atlas>`` or a key of :data:`BARKS`."""
    if group in _materials:
        try:
            _materials[group].name
            return _materials[group]
        except ReferenceError:  # the scene was reset
            pass
    mat = leaf_material(group[5:]) if group.startswith("leaf_") else bark_material(group)
    _materials[group] = mat
    return mat


def leaf_material(atlas):
    """Alpha-tested, two-sided, translucent leaf material reading ``<set>_<atlas>_*.png``."""
    import bpy
    import common as hs
    mat, g = hs.new_material(f"{lv.SET}_leaf_{atlas}")
    bsdf = g.node("ShaderNodeBsdfPrincipled")
    out = g.node("ShaderNodeOutputMaterial")

    def tex(suffix, colorspace):
        node = g.node("ShaderNodeTexImage")
        node.image = hs.load_image(os.path.join(lv.DEFAULT_OUT, f"{lv.SET}_{atlas_of(atlas)}_{suffix}.png"), colorspace)
        return node

    albedo = tex("albedo", "sRGB")
    normal = tex("normal", "Non-Color")
    orm = tex("orm", "Non-Color")
    vcol = g.node("ShaderNodeVertexColor")
    vcol.layer_name = "Col"
    sep = g.node("ShaderNodeSeparateColor")
    g.link(orm.outputs["Color"], sep.inputs["Color"])
    occl = g.node("ShaderNodeMath")       # occlusion at half strength
    occl.operation = "MULTIPLY_ADD"
    g.link(sep.outputs["Red"], occl.inputs[0])
    occl.inputs[1].default_value = 0.5
    occl.inputs[2].default_value = 0.5
    base = g.mix(1.0, albedo.outputs["Color"], vcol.outputs["Color"], "RGBA", blend="MULTIPLY")
    base = g.mix(1.0, base, occl.outputs["Value"], "RGBA", blend="MULTIPLY")
    g.link(base, bsdf.inputs["Base Color"])
    g.link(sep.outputs["Green"], bsdf.inputs["Roughness"])
    nmap = g.node("ShaderNodeNormalMap")
    g.link(normal.outputs["Color"], nmap.inputs["Color"])
    g.link(nmap.outputs["Normal"], bsdf.inputs["Normal"])
    trans = g.node("ShaderNodeBsdfTranslucent")
    # Light through a leaf is brighter and yellower than light off it: the pigments that make the top dark
    # absorb little green on the way through. Lift and saturate the albedo for the transmitted colour.
    glow = g.node("ShaderNodeHueSaturation")
    glow.inputs["Saturation"].default_value = 1.15
    glow.inputs["Value"].default_value = TRANSMIT_GAIN.get(atlas, 1.7)
    g.link(base, glow.inputs["Color"])
    tint = g.mix(1.0, glow.outputs["Color"], (1.0, 1.0, 0.55, 1.0), "RGBA", blend="MULTIPLY")
    g.link(tint, trans.inputs["Color"])
    g.link(nmap.outputs["Normal"], trans.inputs["Normal"])
    mix = g.node("ShaderNodeMixShader")
    mix.inputs[0].default_value = TRANSLUCENCY.get(atlas, 0.4)
    g.link(bsdf.outputs["BSDF"], mix.inputs[1])
    g.link(trans.outputs["BSDF"], mix.inputs[2])
    test = g.node("ShaderNodeMath")       # alpha test at one half, like the engine
    test.operation = "GREATER_THAN"
    g.link(albedo.outputs["Alpha"], test.inputs[0])
    test.inputs[1].default_value = 0.5
    holes = g.node("ShaderNodeBsdfTransparent")
    cut = g.node("ShaderNodeMixShader")
    g.link(test.outputs["Value"], cut.inputs[0])
    g.link(holes.outputs["BSDF"], cut.inputs[1])
    g.link(mix.outputs["Shader"], cut.inputs[2])
    g.link(cut.outputs["Shader"], out.inputs["Surface"])
    del bpy
    return mat


def bark_material(group):
    """A Poly Haven bark set wrapped by the tube UVs (metres), bump only."""
    import common as hs
    source, tint = BARKS[group]
    return hs.pbr_material(f"{lv.SET}_{group}", source, projection="uv", tile_m=1.0, tint=tint)


# ----------------------------------------------------------------------------------------------- builders


def blade(m, sprite, base, direction, up, length, group=None, segs=4, cols=2, droop=0.5, fold=0.2, twist=0.0,
          wave=0.0, cup=0.0, width_scale=1.0, col=(1.0, 1.0, 1.0), droop_power=1.5):
    """One leaf blade: a strip of quads along the midrib, mapped to a sprite.

    Args:
        m: the :class:`Mesh` to add to.
        sprite: sprite name (``leaves.py``); its bottom is the stalk end.
        base: where the stalk joins the blade (the sprite's pivot).
        direction: the midrib's direction at the base. up: roughly the blade's upper face.
        length: the whole sprite's length in metres (tip to bottom edge); the width follows its aspect.
        segs: quads along the midrib beyond the pivot. cols: quads across (2 = a V fold, 4 = a curved section).
        droop: how far the midrib bends towards the ground from base to tip, radians (negative curls up).
        fold: each half's angle above flat, radians. twist: turn about the midrib from base to tip, radians.
        wave: ripple of the edges, as a fraction of the half width. cup: how far the edges hang below the
            midrib across the blade, as a fraction of the half width (needs cols >= 4 to read as a curve).
        width_scale: narrows or widens the blade against the sprite. col: vertex colour of the whole leaf.
        droop_power: above 1, the bend gathers towards the tip.
    """
    rec = sprites()[sprite]
    group = group or "leaf_" + rec["atlas"]
    # wind: the blade starts from its branch's weight at its base and swings further towards its tip
    w0, wind_phase = m.branch_at(base, m.next_phase())
    own = min(1.0, length / m.wind_ref)
    if not m.keeps_leaf():
        return np.asarray(base, dtype=np.float64)
    if m.lod:
        length *= m.grow
    if m.lod and not m.level:
        segs, cols = max(m.lod == 1 and 2 or 1, round(segs * (0.6 if m.lod == 1 else 0.35))), min(cols, 2)   # (a flat card stays flat)
    pivot = rec["pivot"]
    half = 0.5 * length * rec["aspect"] * width_scale
    t = norm(np.asarray(direction, dtype=np.float64))
    s = side_of(t, np.asarray(up, dtype=np.float64))
    n = np.cross(s, t)
    if np.dot(n, up) < 0:
        s, n = -s, -n
    rows = []  # (v, midrib point, tangent, side, normal)
    if pivot > 0.03:  # the lobes behind the stalk hang back and down
        back = 2 if pivot > 0.2 else 1
        for k in range(back, 0, -1):
            d = pivot * length * k / back
            rows.append((pivot * (1.0 - k / back), base - t * d * math.cos(0.5 * droop * k / back) - n * d * math.sin(0.5 * droop * k / back),
                         t, s, n))
    p = np.asarray(base, dtype=np.float64).copy()
    rows.append((pivot, p.copy(), t, s, n))
    step = (1.0 - pivot) * length / segs
    weights = [((k + 1) / segs) ** droop_power - (k / segs) ** droop_power for k in range(segs)]
    for k in range(segs):
        a = droop * weights[k]
        t, n = rot(t, s, -a), rot(n, s, -a)
        if twist:
            s, n = rot(s, t, twist / segs), rot(n, t, twist / segs)
        p = p + t * step
        rows.append((pivot + (1.0 - pivot) * (k + 1) / segs, p.copy(), t, s, n))
    tip = rows[-1][1]
    left = right = None
    if "profile" in rec:        # the card follows the leaf's outline
        knots = [r[0] for r in rows]
        if m.level:
            cols = min(cols, m.level.cols)
            if m.level.segs < len(rows) - 1:    # fewer rows on the same curve: the leaf stays where it was
                knots = cards.best_knots(sprite, rec, m.level.segs)
                rows = [_along(rows, v) for v in knots]
        left, right = cards.outline(sprite, rec, knots)
    grid = []
    phase = (zlib.crc32(sprite.encode()) % 7) * 0.9    # (not hash(): that differs from run to run)
    for i, (v, p, t, s, n) in enumerate(rows):
        line = []
        for j in range(cols + 1):
            across = j / cols
            if left:
                across = 0.5 + (left[i] - 0.5) * (1.0 - 2.0 * across) if across < 0.5 else 0.5 + (right[i] - 0.5) * (2.0 * across - 1.0)
            x = across * 2.0 - 1.0  # -1 .. 1 across
            a = abs(x)
            lift = a * math.sin(fold) - cup * a * a + wave * a * math.sin(v * 9.0 + phase + (1.5 if x > 0 else 0.0))
            pos = p + s * (x * half * math.cos(fold)) + n * (half * lift)
            # 0 where the stalk joins, 1 at the tip (the lobes behind the stalk count for less)
            out = (v - pivot) / max(1.0 - pivot, 1e-6) if v >= pivot else 0.6 * (pivot - v) / max(pivot, 1e-6)
            wind = (w0 + (1.0 - w0) * own * out ** 1.3, out ** 0.8 * (0.35 + 0.65 * a), wind_phase)
            line.append(m.vert(pos, uv_at(rec, across, v), col, wind))
        grid.append(line)
    for r in range(len(grid) - 1):
        for j in range(cols):
            m.face(group, grid[r][j], grid[r][j + 1], grid[r + 1][j + 1], grid[r + 1][j])
    return tip


def _along(rows, v):
    """The row (v, midrib point, tangent, side, normal) of a blade at ``v``, between the two rows it falls between."""
    k = min(max(sum(r[0] <= v for r in rows) - 1, 0), len(rows) - 2)
    a, b = rows[k], rows[k + 1]
    f = min(1.0, max(0.0, (v - a[0]) / max(b[0] - a[0], 1e-9)))
    return (v, a[1] + (b[1] - a[1]) * f, *(norm(a[i] + (b[i] - a[i]) * f) for i in (2, 3, 4)))


def palmate(m, sprite, hub, normal, forward, size, group=None, droop=0.25, grid=3, col=(1.0, 1.0, 1.0)):
    """A whole hand-shaped leaf as a shallow umbrella: a small grid over the sprite, centred on its hub.

    hub: where the leaflets meet (the top of the leaf stalk). normal: the leaf's upper side.
    forward: where the sprite's top points. size: the sprite's height in metres. droop: how far the rim
    hangs below the hub, as a fraction of the leaf's radius.
    """
    rec = sprites()[sprite]
    group = group or "leaf_" + rec["atlas"]
    w0, wind_phase = m.branch_at(hub, m.next_phase())
    own = min(1.0, size / m.wind_ref)
    if not m.keeps_leaf():
        return
    if m.lod:
        size *= m.grow
        grid = 2 if m.lod == 1 else 1
    hx, hy = rec.get("hub", (0.5, 0.5))
    n = norm(np.asarray(normal, dtype=np.float64))
    f = norm(forward - n * float(np.dot(forward, n)))
    s = np.cross(f, n)
    w, h = size * rec["aspect"], size
    radius = 0.5 * max(w, h)

    def at(a, b, sink=0.0):
        x, y = (a - hx) * w, (b - hy) * h
        r = math.hypot(x, y) / radius
        out = min(1.0, r)
        return m.vert(hub + s * x + f * y - n * (droop * radius * r * r * (1.0 - sink)), uv_at(rec, a, b), col,
                      (w0 + (1.0 - w0) * own * out ** 1.3, out, wind_phase))

    if m.level and "hull" in rec:       # a fan from the hub to a polygon round the leaf; four corners need no hub
        corners = cards.polygon(sprite, rec, m.level.fan)
        rim = [at(a, b, 0.0 if m.level.fan > 4 else 0.5) for a, b in corners]
        if m.level.fan <= 4:
            m.face(group, *rim)
            return
        middle = at(hx, hy)
        for k in range(len(rim)):
            m.face(group, middle, rim[k], rim[(k + 1) % len(rim)])
        return
    idx = []
    for j in range(grid + 1):
        line = []
        for i in range(grid + 1):
            line.append(at(i / grid, j / grid))
        idx.append(line)
    for j in range(grid):
        for i in range(grid):
            m.face(group, idx[j][i], idx[j][i + 1], idx[j + 1][i + 1], idx[j + 1][i])


def tube(m, points, radii, group, sides=5, sprite=None, tile=1.0, col=(1.0, 1.0, 1.0), cap=False, v_start=0.0, stalk_of_next_leaf=False):
    """A tube along ``points`` (rings square to the path, no twisting).

    radii: one per point. sprite: map it to a stalk sprite of a leaf atlas (the sprite's length along the
    tube); otherwise UVs are in units of ``tile`` metres of bark, repeating round and along. Returns the
    distance along the tube in tile units (to carry on from, as ``v_start``). stalk_of_next_leaf: this is
    the stalk of the leaf added next, so a level of detail that leaves that leaf out leaves this out too.
    """
    pts = [np.asarray(p, dtype=np.float64) for p in points]
    rec = sprites()[sprite] if sprite else None
    if m.level:
        done = v_start + sum(float(np.linalg.norm(pts[i + 1] - pts[i])) for i in range(len(pts) - 1)) / tile
        if max(radii) < (m.level.min_stalk if rec else m.level.min_wood) or (stalk_of_next_leaf and not m.leaf_coming()):
            return done
        most = m.level.stalk_segs if rec else m.level.wood_segs
        if len(pts) - 1 > most:
            keep_i = [round(k * (len(pts) - 1) / most) for k in range(most + 1)]
            pts, radii = [pts[i] for i in keep_i], [radii[i] for i in keep_i]
        if rec and m.level.ribbons:
            _ribbon(m, pts, radii, group, rec, col)
            return done
        sides = max(3, round(sides * m.level.wood_sides))
    elif m.lod:
        if max(radii) < (0.006, 0.02)[m.lod - 1] or (stalk_of_next_leaf and not m.leaf_coming()):
            return v_start + sum(float(np.linalg.norm(pts[i + 1] - pts[i])) for i in range(len(pts) - 1)) / tile
        sides = max(3, round(sides * (0.6, 0.4)[m.lod - 1]))
        if m.lod == 2 and len(pts) > 3:
            keep_i = sorted(set(range(0, len(pts), 2)) | {len(pts) - 1})
            pts, radii = [pts[i] for i in keep_i], [radii[i] for i in keep_i]
    t0 = norm(pts[1] - pts[0])
    a = side_of(t0)
    b = np.cross(t0, a)
    total = sum(float(np.linalg.norm(pts[i + 1] - pts[i])) for i in range(len(pts) - 1))
    rings, dist = [], 0.0
    around = max(1, round(2 * math.pi * max(radii) / tile)) if not rec else 1
    for i, p in enumerate(pts):
        if i > 0:
            dist += float(np.linalg.norm(p - pts[i - 1]))
        t = norm((pts[min(i + 1, len(pts) - 1)] - pts[max(i - 1, 0)]))
        a = norm(a - t * float(np.dot(a, t)))  # carry the frame along
        b = np.cross(t, a)
        ring = []
        for k in range(sides + 1):
            ang = 2 * math.pi * k / sides
            pos = p + (a * math.cos(ang) + b * math.sin(ang)) * radii[i]
            if rec:
                uv = uv_at(rec, abs(2.0 * k / sides - 1.0), min(1.0, dist / max(total, 1e-6)))
            else:
                uv = (around * k / sides, v_start + dist / tile)
            ring.append(m.vert(pos, uv, col))
        rings.append(ring)
    for i in range(len(rings) - 1):
        for k in range(sides):
            m.face(group, rings[i][k], rings[i][k + 1], rings[i + 1][k + 1], rings[i + 1][k])
    if cap:
        centre = m.vert(pts[-1], m.uv[rings[-1][0]], col)
        for k in range(sides):
            m.face(group, rings[-1][k], rings[-1][k + 1], centre)
    return v_start + dist / tile


def _ribbon(m, pts, radii, group, rec, col):
    """A stalk as one two-sided strip along ``pts``: for where it is a pixel wide."""
    total = sum(float(np.linalg.norm(b - a)) for a, b in zip(pts, pts[1:]))
    side, dist, last = side_of(norm(pts[-1] - pts[0])), 0.0, None
    for i, p in enumerate(pts):
        if i > 0:
            dist += float(np.linalg.norm(p - pts[i - 1]))
        v = dist / max(total, 1e-6)
        pair = [m.vert(p + side * radii[i] * e, uv_at(rec, 0.5 + 0.5 * e, v), col) for e in (-1.0, 1.0)]
        if last:
            m.face(group, last[0], last[1], pair[1], pair[0])
        last = pair


def arc(start, direction, length, bend, steps, toward=None):
    """Points of a stalk that starts along ``direction`` and bends by ``bend`` radians towards the ground
    (or towards ``toward``) over its length. Returns ``steps + 1`` points and the final direction."""
    p = np.asarray(start, dtype=np.float64).copy()
    t = norm(np.asarray(direction, dtype=np.float64))
    pts = [p.copy()]
    for k in range(steps):
        target = np.asarray(toward, dtype=np.float64) if toward is not None else -UP
        axis = np.cross(t, target)
        if np.linalg.norm(axis) > 1e-6:
            t = rot(t, norm(axis), bend / steps)
        p = p + t * (length / steps)
        pts.append(p.copy())
    return pts, t


def leaf_tint(rnd, depth=1.0, spread=0.08):
    """A per-leaf vertex colour: a little hue and value variation, darker for leaves deep in the plant."""
    v = (0.72 + 0.28 * depth) * rnd.uniform(1.0 - spread, 1.0 + spread)
    return (v * rnd.uniform(0.94, 1.04), v, v * rnd.uniform(0.88, 1.0))


# ------------------------------------------------------------------------------------------------ species


@dataclass
class Level:
    """What one level of detail of a species spends its triangles on.

    The numbers follow from the distance the level is first seen at: a stalk or branch thinner than a pixel of a
    1080p picture there is left out, and a leaf a few pixels wide is one flat card.
    """
    keep: float = 1.0       # share of the leaves (the same ones go at every level, so the next level's are among them)
    grow: float = 1.0       # how much larger each kept leaf is, to cover what the others did
    segs: int = 99          # quads along a blade, at most
    cols: int = 99          # quads across a blade, at most (1 = flat)
    fan: int = 8            # corners of the polygon round a hand-shaped leaf (4 = two triangles)
    stalk_segs: int = 99    # quads along a leaf stalk, at most
    ribbons: bool = False   # stalks are flat strips instead of tubes
    min_stalk: float = 0.0  # stalks thinner than this are left out, metres of radius
    min_wood: float = 0.0   # the same for stems and branches
    wood_sides: float = 1.0  # scales the sides of stems and branches
    wood_segs: int = 99     # quads along a stem or branch, at most
    rings: int = 1          # a ring of vertices at every so-manieth node of a grown tree's branches
    stubs: int = 1          # every so-manieth cut frond base of a palm trunk; 0 = none
    fins: int = 99          # quads along a buttress, at most


@dataclass
class Species:
    """One plant kind: what it is, where it grows, and its builder ``fn(mesh, rnd)``."""
    name: str
    latin: str
    layer: str           # 'emergent', 'canopy', 'understory tree', 'shrub', 'herb', 'palm', 'climber'
    about: str
    fn: object = None
    seeds: tuple = (1, 2, 3)
    levels: tuple = ()   # a Level per level of detail; empty = the general rules of `lod` and of the builders

    def lod(self, level):
        """(share of the leaves kept, how much larger each is) at a level of detail."""
        if self.levels:
            return self.levels[level].keep, self.levels[level].grow
        tree = self.layer in TREE_LAYERS
        keep = ((1.0, 0.42, 0.15) if tree else (1.0, 0.7, 0.45))[level]
        return keep, (keep ** -0.5 * 0.92 if tree else keep ** -0.3) if level else 1.0


@dataclass
class Plant:
    """A built plant: its Blender object and what it costs."""
    species: str
    seed: int
    object: object
    triangles: int
    leaf_triangles: int
    height: float
    spread: float
    mesh: Mesh = field(repr=False, default=None)


SPECIES = {}

#: the layers whose plants are trees: crowns of spray cards, thinned hard with distance
TREE_LAYERS = {"emergent", "canopy", "understory tree"}

#: layer -> the leaf length (metres) that swings fully on its own in the wind (:attr:`Mesh.wind_ref`):
#: a herb's leaf is the whole moving part, a tree's spray card is a small part of a limb
WIND_REF = {"herb": 1.0, "shrub": 1.0, "giant herb": 2.5, "palm": 4.5, "understory tree": 2.0, "canopy": 3.0, "emergent": 3.0}


def species(name, latin, layer, about, seeds=(1, 2, 3), levels=()):
    """Registers a builder ``fn(mesh, rnd)`` under ``name``."""
    def deco(fn):
        SPECIES[name] = Species(name, latin, layer, about, fn, seeds, levels)
        return fn
    return deco


def build_mesh(name, seed=1, lod=0):
    """The plant as a :class:`Mesh` (no Blender needed). lod: 0 = full detail, 1 and 2 = for distance."""
    keep, grow = SPECIES[name].lod(lod)
    m = Mesh(lod, keep, grow, SPECIES[name].levels[lod] if SPECIES[name].levels else None)
    m.wind_ref = WIND_REF.get(SPECIES[name].layer, 1.0)
    SPECIES[name].fn(m, random.Random(seed * 7919 + len(name)))
    return m


def build(name, seed=1, collection=None, location=(0.0, 0.0, 0.0)):
    """Builds a plant in the current Blender scene. Returns a :class:`Plant`."""
    m = build_mesh(name, seed)
    obj = m.to_object(f"{name}_{seed}", collection)
    obj.location = location
    lo, hi = m.bounds()
    return Plant(name, seed, obj, m.triangles, m.triangles_of("leaf_"), float(hi[2]), float(max(hi[0] - lo[0], hi[1] - lo[1])), m)


@species("arrowroot", "Megaphrynium macrostachyum", "herb",
         "Giant arrowroot-family herb: head-high thickets of broad oval leaves on thin canes. It carpets the "
         "floor of open-canopy forest across the Congo Basin and is what a gorilla trail runs through.",
         levels=(Level(), Level(0.75, 1.1, segs=2, cols=1, stalk_segs=2, ribbons=True),
                 Level(0.55, 1.35, segs=1, cols=1, min_stalk=1.0)))
def arrowroot(m, rnd):
    n = rnd.randint(18, 26)
    for i in range(n):
        az = 2 * math.pi * (i * 0.382 + rnd.uniform(-0.06, 0.06))
        r0 = rnd.uniform(0.03, 0.3)
        base = np.array([math.cos(az) * r0, math.sin(az) * r0, 0.0])
        lean = rnd.uniform(0.05, 0.4) * (0.5 + r0 / 0.3)
        h = rnd.uniform(0.7, 2.4) * (1.0 - 0.2 * lean)
        pts, t = arc(base, heading(az, math.pi / 2 - lean), h, rnd.uniform(0.1, 0.35), 3)
        rad = rnd.uniform(0.007, 0.011)
        col = leaf_tint(rnd, min(1.0, 0.35 + h / 2.4))
        with m.shoot(base, h + 0.6):    # the cane and its blade swing as one
            tube(m, pts, [rad * 1.5, rad * 1.2, rad, rad * 0.8], "leaf_understory", sides=4, sprite="stem_green", col=col, stalk_of_next_leaf=True)
            # the blade kinks outwards at the joint on top of the cane and hangs from there
            out = heading(az + rnd.uniform(-0.9, 0.9), rnd.uniform(-0.75, 0.45))
            roll = norm(UP + side_of(out) * rnd.uniform(-0.8, 0.8))
            length = rnd.uniform(0.5, 0.8) * (0.8 + 0.2 * h / 2.4)
            blade(m, rnd.choice(("maranta_a", "maranta_b")), pts[-1], out, roll, length, segs=4, cols=2,
                  droop=rnd.uniform(0.3, 0.9), fold=rnd.uniform(0.08, 0.28), twist=rnd.uniform(-0.4, 0.4), wave=0.06, col=col)


@species("swamp_arum", "Cyrtosperma senegalense / Anchomanes difformis", "herb",
         "Forest aroids: arrow-shaped leaves a forearm long, each on its own fleshy stalk from the ground. "
         "Wet hollows, stream banks and swamp edges.",
         levels=(Level(), Level(0.8, 1.08, segs=2, cols=2, stalk_segs=2, ribbons=True),
                 Level(0.55, 1.2, segs=1, cols=1, stalk_segs=1, ribbons=True)))
def swamp_arum(m, rnd):
    n = rnd.randint(8, 12)
    for i in range(n):
        az = 2 * math.pi * (i * 0.382 + rnd.uniform(-0.07, 0.07))
        r0 = rnd.uniform(0.02, 0.12)
        base = np.array([math.cos(az) * r0, math.sin(az) * r0, 0.0])
        young = i / n  # the last leaves are the youngest: shorter and more upright
        lean = rnd.uniform(0.2, 0.7) * (1.0 - 0.6 * young)
        h = rnd.uniform(0.9, 1.7) * (1.0 - 0.35 * young)
        pts, t = arc(base, heading(az, math.pi / 2 - lean), h, rnd.uniform(0.15, 0.45), 3)
        rad = rnd.uniform(0.012, 0.018)
        col = leaf_tint(rnd, min(1.0, 0.4 + h / 1.5))
        col = (col[0] * 0.82, col[1] * 0.8, col[2] * 0.7)  # the scan is a pale houseplant: forest aroids are darker
        with m.shoot(base, h + 0.6):    # the stalk and its blade swing as one
            tube(m, pts, [rad * 1.7, rad * 1.3, rad, rad * 0.8], "leaf_understory", sides=5, sprite="stem_green", col=col, stalk_of_next_leaf=True)
            out = heading(az + rnd.uniform(-0.5, 0.5), rnd.uniform(-0.9, -0.15))  # the blade hangs, tip down and out
            blade(m, rnd.choice(("arrow_a", "arrow_b", "arrow_c")), pts[-1], out, UP + heading(az) * 0.8,
                  rnd.uniform(0.55, 0.9) * (1.0 - 0.3 * young), segs=3, cols=4, droop=rnd.uniform(0.1, 0.5),
                  fold=rnd.uniform(0.05, 0.22), cup=0.12, wave=0.05, col=col)


@species("sword_fern", "Nephrolepis biserrata", "herb",
         "Giant sword fern: a fountain of arching fronds up to head height. On the ground in gaps, on logs, "
         "and in the crowns and old leaf bases of oil palms.",
         levels=(Level(), Level(0.75, 1.1, segs=3, cols=1), Level(0.5, 1.25, segs=2, cols=1)))
def sword_fern(m, rnd):
    n = rnd.randint(24, 34)
    for i in range(n):
        az = 2 * math.pi * (i * 0.382 + rnd.uniform(-0.05, 0.05))
        outer = i / n  # the first fronds stand in the middle, the later ones lean out
        elev = math.radians(82 - 42 * outer + rnd.uniform(-7, 7))
        length = rnd.uniform(1.0, 1.7) * (0.7 + 0.3 * outer)
        base = np.array([math.cos(az) * 0.05, math.sin(az) * 0.05, 0.02])
        col = leaf_tint(rnd, 0.55 + 0.45 * outer)
        blade(m, rnd.choice(("fern_a", "fern_b", "fern_a", "fern_c")), base, heading(az, elev), UP, length, segs=6, cols=2,
              droop=rnd.uniform(1.1, 1.9), fold=rnd.uniform(0.05, 0.25), twist=rnd.uniform(-0.5, 0.5),
              width_scale=1.3, col=col, droop_power=1.6)


@species("wild_ginger", "Aframomum spp.", "herb",
         "Wild ginger: leaning canes two to three metres long with two ranks of lance-shaped leaves. Forms "
         "thickets with the arrowroots in gaps, old clearings and along tracks.",
         levels=(Level(), Level(0.95, 1.2, segs=1, cols=1, stalk_segs=3, ribbons=True),
                 Level(0.45, 1.6, segs=1, cols=1, min_stalk=1.0)))
def wild_ginger(m, rnd):
    n = rnd.randint(7, 10)
    for i in range(n):
        az = 2 * math.pi * (i + rnd.uniform(-0.3, 0.3)) / n
        r0 = rnd.uniform(0.03, 0.22)
        base = np.array([math.cos(az) * r0, math.sin(az) * r0, 0.0])
        length = rnd.uniform(1.8, 3.2)
        pts, t = arc(base, heading(az, math.radians(rnd.uniform(72, 87))), length, rnd.uniform(0.4, 1.0), 6)
        rad = rnd.uniform(0.009, 0.013)
        shade = leaf_tint(rnd, 0.8)
        with m.shoot(base, length):     # a cane sways from its foot, its leaves with it
            tube(m, pts, [rad * (1.5 - 0.9 * k / 6) for k in range(7)], "leaf_understory", sides=4, sprite="stem_green", col=shade)
            leaves_n = int(length * rnd.uniform(8.0, 10.0))
            for k in range(leaves_n):
                f = 0.22 + 0.78 * (k + 0.5) / leaves_n
                seg = min(5, int(f * 6))
                a, b = pts[seg], pts[seg + 1]
                p = a + (b - a) * (f * 6 - seg)
                axis = norm(b - a)
                sd = side_of(axis)
                rank = 1.0 if k % 2 == 0 else -1.0
                out = norm(sd * rank * 0.85 + axis * 0.6 + UP * rnd.uniform(0.0, 0.35))
                col = leaf_tint(rnd, 0.65 + 0.35 * f)
                taper = 1.0 - 0.45 * max(0.0, f - 0.75) / 0.25  # the last leaves are small
                blade(m, rnd.choice(("ginger_a", "ginger_b", "ginger_c")), p, out, UP, rnd.uniform(0.34, 0.5) * taper,
                      segs=2, cols=2, droop=rnd.uniform(0.4, 1.0), fold=rnd.uniform(0.1, 0.3), twist=rnd.uniform(-0.25, 0.25),
                      width_scale=0.7, col=col)


@species("understory_shrub", "Rinorea, Psychotria, young forest trees", "shrub",
         "The shade shrubs and saplings of the forest floor: thin dark stems to a few metres with big, "
         "dark, drip-tipped leaves held flat to catch what light gets down.",
         levels=(Level(), Level(0.7, 1.15, segs=1, cols=1, min_wood=0.012, wood_sides=0.6, wood_segs=3),
                 Level(0.4, 1.5, segs=1, cols=1, min_wood=1.0)))
def understory_shrub(m, rnd):
    stems = rnd.randint(2, 4)
    for sidx in range(stems):
        az0 = rnd.uniform(0, 2 * math.pi)
        base = np.array([math.cos(az0) * 0.07 * sidx, math.sin(az0) * 0.07 * sidx, 0.0])
        h = rnd.uniform(1.5, 3.2) * (1.0 - 0.15 * sidx)
        pts, t = arc(base, heading(az0, math.radians(rnd.uniform(66, 86))), h, rnd.uniform(0.05, 0.35), 5)
        r = rnd.uniform(0.014, 0.024)
        tube(m, pts, [r * (1.0 - 0.75 * k / 5) for k in range(6)], "bark_camphor", sides=5, tile=0.25)
        twigs = rnd.randint(8, 12)
        for k in range(twigs + 1):
            top = k == twigs  # the leader carries leaves too
            f = 1.0 if top else 0.3 + 0.7 * (k + rnd.uniform(0.0, 0.6)) / twigs
            seg = min(4, int(f * 5))
            p = pts[seg] + (pts[seg + 1] - pts[seg]) * (f * 5 - seg)
            az = az0 + k * 2.4 + rnd.uniform(-0.4, 0.4)
            tl = rnd.uniform(0.5, 1.1) * (1.3 - 0.75 * f)
            start = t if top else heading(az, math.radians(rnd.uniform(10, 40)))
            tp, td = arc(p, start, tl if not top else 0.3, rnd.uniform(0.2, 0.6), 3)
            with m.shoot(p, (tl if not top else 0.3) + 0.3):    # a twig and its leaves
                tube(m, tp, [r * 0.45, r * 0.35, r * 0.25, r * 0.12], "bark_camphor", sides=3, tile=0.25)
                ln = rnd.randint(5, 8)
                for j in range(ln):
                    g = (j + 1) / ln
                    sg = min(2, int(g * 3))
                    lp = tp[sg] + (tp[sg + 1] - tp[sg]) * (g * 3 - sg)
                    axis = norm(tp[sg + 1] - tp[sg])
                    sd = side_of(axis)
                    out = axis if j == ln - 1 else norm(sd * (1.0 if j % 2 else -1.0) + axis * 0.55)
                    col = leaf_tint(rnd, 0.55 + 0.45 * f, spread=0.1)
                    sp = rnd.choice(("broad_a", "broad_b", "broad_c", "broad_b", "broad_c")) if rnd.random() > 0.04 else "broad_dead"
                    blade(m, sp, lp, norm(out + UP * rnd.uniform(-0.3, 0.1)), UP, rnd.uniform(0.26, 0.42), segs=2, cols=2,
                          droop=rnd.uniform(0.3, 0.9), fold=rnd.uniform(0.08, 0.25), twist=rnd.uniform(-0.3, 0.3), col=col)


# ------------------------------------------------------------------------------------------ trees: wood


def _tg():
    import treegen
    return treegen


def from_yup(p):
    """A point of the tree generator (Y up) in this module's axes (Z up)."""
    return np.array([p[0], -p[2], p[1]])


def to_yup(p):
    """The inverse of :func:`from_yup`."""
    return np.array([p[0], p[2], -p[1]])


def wood(m, sk, group, tile, min_radius=0.0, side_scale=1.0, flare=None):
    """The bark of a tree-generator skeleton (``tools/foliage/treegen.py``) as tubes in group ``group``.

    tile: metres of bark per texture repeat. min_radius: branches thinner than this are left out.
    side_scale: scales the number of sides. flare: ``f(height, angle) -> radius factor`` for the trunk.
    """
    tg = _tg()
    buf = tg.MeshBuf()
    least, sides = (m.level.min_wood, m.level.wood_sides) if m.level else ((0.0, 0.03, 0.08)[m.lod], (1.0, 0.6, 0.4)[m.lod])
    tg.build_bark(sk, buf, max(min_radius, least), side_scale * sides, tile, flare=flare, every=m.level.rings if m.level else 1)
    base = len(m.v)
    for p, uv, c in zip(buf.p, buf.uv, buf.c):
        m.vert(from_yup(p), (uv[0], -uv[1]), c[:3])
    for k in range(0, len(buf.i), 3):
        m.face(group, base + buf.i[k], base + buf.i[k + 1], base + buf.i[k + 2])


def buttress(m, group, azimuth, reach, height, trunk_radius, thick=0.22, tile=2.0, steps=6, wander=0.0, phase=0.0):
    """A plank buttress: a thin triangular fin from the trunk out along the ground.

    reach: how far from the trunk's axis it runs. height: how far up the trunk it starts.
    thick: its width at the ground by the trunk, metres (the ridge is a quarter of that).
    wander: sideways snaking, metres.
    """
    d = heading(azimuth)
    sd = np.array([-d[1], d[0], 0.0])
    steps = min(steps, m.level.fins) if m.level else (steps, 4, 2)[m.lod]
    r0 = trunk_radius * 0.55
    cols = []
    for k in range(steps + 1):
        f = k / steps
        r = r0 + (reach - r0) * f
        z = height * (1.0 - f) ** 1.9 + 0.02
        off = wander * math.sin(f * 3.4 + phase) * f
        th = thick * (1.0 - 0.6 * f)
        centre = d * r + sd * off
        bl = m.vert(centre + sd * th * 0.5 - UP * 0.3, (r / tile, -0.3 / tile))
        tl = m.vert(centre + sd * th * 0.14 + UP * z, (r / tile, z / tile))
        tr = m.vert(centre - sd * th * 0.14 + UP * z, (r / tile + 0.03, z / tile))
        br = m.vert(centre - sd * th * 0.5 - UP * 0.3, (r / tile + 0.03, -0.3 / tile))
        cols.append((bl, tl, tr, br))
    for a, b in zip(cols, cols[1:]):
        m.face(group, a[0], b[0], b[1], a[1])
        m.face(group, a[1], b[1], b[2], a[2])
        m.face(group, a[2], b[2], b[3], a[3])
    e = cols[-1]
    m.face(group, e[0], e[3], e[2], e[1])


def crown_cards(m, sk, rnd, sprites_, reach, size, per_node, centre, radii, group=None, hang=0.5, skip=0.0):
    """Leaf-spray cards on the outer twigs of a skeleton: the crown.

    reach: cards sit on nodes within this many metres of a twig tip. size: card length range, metres.
    per_node: cards per node (a range). centre, radii: the crown's ellipsoid (Z up), used to point cards
    outwards and to darken the ones deep inside. hang: how far the sprays droop, radians.
    Returns the number of cards.
    """
    tg = _tg()
    tipd = tg.tip_distance(sk)
    count = 0
    for i in range(len(sk.pos)):
        if tipd[i] > reach or sk.parent[i] < 0 or sk.tag[i] == "trunk" or rnd.random() < skip:
            continue
        p = from_yup(sk.pos[i])
        along = norm(p - from_yup(sk.pos[sk.parent[i]]))
        rel = (p - centre) / radii
        depth = min(1.0, float(np.linalg.norm(rel)))
        outward = norm(rel * np.array([1.0, 1.0, 0.6]) + 1e-6)
        for _ in range(rnd.randint(*per_node)):
            d = norm(along * 0.6 + outward * rnd.uniform(0.3, 1.0) + np.array([rnd.uniform(-0.6, 0.6), rnd.uniform(-0.6, 0.6), rnd.uniform(-0.35, 0.25)]))
            col = leaf_tint(rnd, 0.45 + 0.55 * depth ** 1.5, spread=0.1)
            blade(m, rnd.choice(sprites_), p, d, UP + outward * 0.6, rnd.uniform(*size), group=group, segs=2, cols=2,
                  droop=hang * rnd.uniform(0.5, 1.4), fold=rnd.uniform(0.05, 0.3), twist=rnd.uniform(-0.5, 0.5), col=col)
            count += 1
    return count


# ------------------------------------------------------------------------------------------ trees: kinds


def frond_stubs(m, rnd, pts, r, count, shed=0.65, length=(0.22, 0.4)):
    """Cut frond bases left on a palm trunk: a spiral of stubs, thick under the crown and shed lower down.

    pts: the trunk's centre line, bottom to top. r: its radius. count: stubs if none were shed.
    shed: 0..1, how many have dropped off at the foot of the trunk. length: stub length range, metres.
    """
    for k in range(count):
        t = 1.0 - (k / count) ** 1.3 * 0.9          # 1 = at the crown
        if rnd.random() > (1.0 - shed) + shed * t ** 2:
            continue
        f = t * (len(pts) - 1)
        i = min(int(f), len(pts) - 2)
        at = pts[i] + (pts[i + 1] - pts[i]) * (f - i)
        out = heading(k * 2.39996)
        start = at + out * r * 0.8
        tip = start + (out * 0.55 + UP * 0.85) * rnd.uniform(*length) * (0.7 + 0.5 * t)
        shade = rnd.uniform(0.45, 0.8)
        if (not m.level.stubs or k % m.level.stubs) if m.level else (m.lod == 2 or (m.lod == 1 and k % 2)):
            continue
        if m.lod and m.level:   # three plain faces: the tip is inside the next frond's shade
            tube(m, [start - UP * 0.1, tip], [r * 0.3, r * 0.12], "bark_palm", sides=3, tile=0.6, col=(shade, shade * 0.95, shade * 0.9))
            continue
        tube(m, [start - UP * 0.1, start + out * 0.07, tip], [r * 0.3, r * 0.3, r * 0.12], "bark_palm", sides=3, tile=0.6,
             col=(shade, shade * 0.95, shade * 0.9), cap=True)


@species("oil_palm", "Elaeis guineensis", "palm",
         "African oil palm: native to these forests' edges and river banks and planted round every village. "
         "A rough ringed trunk under a round head of feather fronds, the old ones hanging.", seeds=(1, 2, 3),
         levels=(Level(), Level(0.85, 1.05, segs=3, cols=2, wood_sides=0.6, wood_segs=4, stubs=2),
                 Level(0.55, 1.2, segs=2, cols=2, wood_sides=0.4, wood_segs=2, stubs=0)))
def oil_palm(m, rnd):
    h = rnd.uniform(5.5, 10.0)
    r = rnd.uniform(0.27, 0.34)
    lean = rnd.uniform(0.0, 0.12)
    az = rnd.uniform(0, 2 * math.pi)
    pts, top = arc((0, 0, -0.2), heading(az, math.pi / 2 - lean), h + 0.2, -lean * rnd.uniform(0.4, 1.2), 8)
    radii = [r * (1.35 if k == 0 else 1.08 if k == 1 else 1.0) for k in range(8)] + [r * 0.85]
    tube(m, pts, radii, "bark_palm", sides=10, tile=1.1)
    m.trunk = (r * 1.2, "bark_palm", 1.1)
    crown = pts[-1]
    tube(m, [crown, crown + top * 0.5], [r * 0.95, r * 0.25], "bark_palm", sides=8, tile=1.1, cap=True)  # the leaf-base knob
    frond_stubs(m, rnd, pts, r, int(h * 9), shed=0.65)
    n = rnd.randint(44, 52)
    for i in range(n):
        a = i * 2.39996 + rnd.uniform(-0.08, 0.08)
        age = i / (n - 1)  # 0 = the newest spear in the middle, 1 = the oldest, hanging
        elev = math.radians(82 - 118 * age ** 1.25 + rnd.uniform(-6, 6))
        dead = age > 0.9 and rnd.random() < 0.6
        length = rnd.uniform(4.2, 5.2) * (0.72 if age < 0.12 else 1.0)
        base = crown + top * (0.42 - 0.5 * age) + heading(a) * r * (0.35 + 0.5 * age)
        col = leaf_tint(rnd, 0.55 + 0.45 * (1 - abs(age - 0.45)), spread=0.07)
        if dead:
            col = (0.95, 0.62, 0.34)
        blade(m, rnd.choice(("frond_oil_a", "frond_oil_b")), base, heading(a, elev), UP, length, segs=6, cols=2,
              droop=rnd.uniform(0.55, 0.95) + 0.5 * age, fold=rnd.uniform(0.25, 0.5) * (1.4 if age < 0.15 else 1.0),
              twist=rnd.uniform(-0.6, 0.6) * age, col=col, droop_power=1.7)


@species("umbrella_tree", "Musanga cecropioides", "understory tree",
         "The umbrella tree, the first tree back wherever the forest is opened: a pale trunk on stilt roots, "
         "a few thick candelabra branches, and round hand-shaped leaves half a metre across at their ends.",
         levels=(Level(stalk_segs=1), Level(0.6, 1.23, fan=5, min_stalk=0.03, wood_sides=0.6, wood_segs=3),
                 Level(0.42, 1.6, fan=4, min_stalk=1.0, min_wood=0.045, wood_sides=0.4, wood_segs=2)))
def umbrella_tree(m, rnd):
    h = rnd.uniform(11.0, 16.0)
    r = rnd.uniform(0.16, 0.24)
    az0 = rnd.uniform(0, 2 * math.pi)
    pts, top = arc((0, 0, 0.6), heading(az0, math.radians(rnd.uniform(84, 89))), h - 0.6, 0.05, 9)
    tube(m, pts, [r * (1.0 - 0.5 * k / 9) for k in range(10)], "bark_grey", sides=9, tile=1.2)
    m.trunk = (r, "bark_grey", 1.2)
    for k in range(rnd.randint(5, 8)):  # stilt roots
        a = az0 + 2 * math.pi * (k + rnd.uniform(-0.3, 0.3)) / 6
        z0 = rnd.uniform(0.7, 1.9)
        out = rnd.uniform(0.7, 1.5)
        start = np.array([0.0, 0.0, z0]) + heading(a) * r * 0.5
        root_pts, _ = arc(start, heading(a, math.radians(rnd.uniform(-5, 25))), math.hypot(out, z0) * 1.15, rnd.uniform(1.0, 1.4), 4)
        root_pts[-1][2] = -0.25
        rr = r * rnd.uniform(0.2, 0.34)
        tube(m, root_pts, [rr * 1.2, rr, rr, rr * 0.95, rr * 0.9], "bark_grey", sides=6, tile=1.2)
    tips = []
    whorls = rnd.randint(3, 4)
    for w in range(whorls):
        f = 0.55 + 0.45 * w / whorls
        seg = min(8, int(f * 9))
        origin = pts[seg] + (pts[seg + 1] - pts[seg]) * (f * 9 - seg)
        for b in range(rnd.randint(3, 4)):
            a = az0 + w * 1.1 + 2 * math.pi * (b + rnd.uniform(-0.2, 0.2)) / 3.5
            length = rnd.uniform(3.0, 5.0) * (1.15 - 0.5 * (f - 0.55))
            bp, bd = arc(origin, heading(a, math.radians(rnd.uniform(12, 38))), length, -rnd.uniform(0.25, 0.6), 5)
            br = r * rnd.uniform(0.28, 0.4)
            with m.shoot(origin, length):
                tube(m, bp, [br * (1.0 - 0.6 * k / 5) for k in range(6)], "bark_grey", sides=6, tile=1.2)
                tips.append((bp[-1], bd, br * 0.4, m.field))
                for fork in range(rnd.randint(1, 2)):  # one or two side forks, also ending in a rosette
                    at = bp[rnd.randint(2, 4)]
                    fa = a + rnd.choice((-1, 1)) * rnd.uniform(0.6, 1.1)
                    fp, fd = arc(at, heading(fa, math.radians(rnd.uniform(20, 45))), length * rnd.uniform(0.35, 0.55), -rnd.uniform(0.2, 0.5), 3)
                    tube(m, fp, [br * 0.5, br * 0.42, br * 0.34, br * 0.28], "bark_grey", sides=5, tile=1.2)
                    tips.append((fp[-1], fd, br * 0.28, m.field))
    tips.append((pts[-1], top, r * 0.5, None))
    for tip, td, tr, on_branch in tips:
        m.field = on_branch     # the rosette's stalks and leaves ride the branch they end
        n = rnd.randint(10, 14)
        for k in range(n):
            a = k * 2.39996 + rnd.uniform(-0.2, 0.2)
            frac = k / n
            sd = side_of(td)
            around = norm(sd * math.cos(a) + np.cross(td, sd) * math.sin(a))
            d = norm(td * (1.0 - 1.1 * frac) + around * (0.5 + 0.7 * frac) + UP * 0.25)
            stalk_len = rnd.uniform(0.6, 1.1)
            sp, sdir = arc(tip - td * 0.25 * frac, d, stalk_len, 0.25, 2)
            col = leaf_tint(rnd, 0.6 + 0.4 * (1 - frac), spread=0.09)
            tube(m, sp, [0.013, 0.011, 0.009], "leaf_canopy", sides=3, sprite="stem_green", col=(col[0] * 0.27, col[1] * 0.53, col[2] * 0.1),
                 stalk_of_next_leaf=True)
            palmate(m, rnd.choice(("palmate_a", "palmate_b", "palmate_c", "palmate_d")), sp[-1], norm(UP * 1.4 + sdir * 0.5 + d * 0.3),
                    d, rnd.uniform(0.95, 1.35), droop=rnd.uniform(0.25, 0.5), grid=2, col=col)
    m.field = None


def crown_field(height, trunk_r, crown_r):
    """The wind field of a tree crown (:attr:`Mesh.field`): limbs and sprays sway more the further they are
    from the trunk, each side of the crown in its turn. Nothing below the crown moves (bole, buttresses)."""
    def at(p):
        d = math.hypot(p[0], p[1])
        up = min(1.0, max(0.0, (p[2] - 0.4 * height) / (0.25 * height)))
        out = min(1.0, max(0.0, (d - 1.5 * trunk_r) / max(crown_r - 1.5 * trunk_r, 1e-6)))
        return out ** 1.2 * up * up * (3.0 - 2.0 * up), (math.atan2(p[1], p[0]) / (2 * math.pi)) % 1.0
    return at


def _crowned_tree(m, rnd, height, trunk_r, crown_r, crown_top, crown_bottom, limbs, attractors, bark, tile, sprays, card, per_node,
                  reach, buttresses=0, buttress_reach=0.0, buttress_height=0.0, limb_len=(4.0, 7.0), limb_rise=1.0, limb_from=(0.7, 0.92),
                  flare_height=2.0, flare_amount=0.5, hang=0.5, step=0.7, min_radius=0.035, max_limb_r=0.45, lobes=0, skip=0.0):
    """A forest tree: straight bole, big limbs, a crown grown by space colonisation, spray cards, buttresses."""
    tg = _tg()
    sk = tg.Skeleton()
    root = sk.add((0, 0, 0), -1, "trunk", radius=trunk_r, fixed=True)
    lean = (rnd.uniform(-0.03, 0.03), 1, rnd.uniform(-0.03, 0.03))
    trunk = sk.chain((0, 0, 0), lean, height, 1.2, root, rnd, wobble=0.02, tag="trunk", radius=lambda t: trunk_r * (1.0 - 0.4 * t))

    def flare(y, a):
        return 1.0 + flare_amount * max(0.0, 1.0 - y / flare_height) ** 2 if y < flare_height else 1.0

    centre_y = np.array([0.0, height + (crown_top - crown_bottom) * 0.35, 0.0])
    sources = trunk[-2:]
    for k in range(limbs):
        az = 2 * math.pi * (k + rnd.uniform(-0.3, 0.3)) / limbs
        start = trunk[int(len(trunk) * rnd.uniform(*limb_from))]
        limb = sk.chain(sk.pos[start], (math.cos(az), limb_rise * rnd.uniform(0.7, 1.3), math.sin(az)), rnd.uniform(*limb_len), 0.9, start, rnd,
                        wobble=0.1, tag="limb")
        sources += limb[len(limb) // 3:]
    if lobes:   # a crown of separate masses with sky between them, not one dome
        att = []
        phase0 = rnd.uniform(0, 2 * math.pi)
        for k in range(lobes):
            az = phase0 + 2 * math.pi * (k + rnd.uniform(-0.3, 0.3)) / lobes
            off = crown_r * rnd.uniform(0.45, 0.68) * (0.0 if k == 0 and lobes > 3 else 1.0)
            c = centre_y + np.array([math.cos(az) * off, rnd.uniform(-0.5, 0.6) * crown_top, math.sin(az) * off])
            scale = rnd.uniform(0.38, 0.55)
            att += list(tg.sample_lens(rnd, attractors // lobes, c, crown_r * scale, top=crown_top * rnd.uniform(0.5, 0.9),
                                       bottom=crown_bottom * rnd.uniform(0.4, 0.8), power=0.55))
    else:
        att = tg.sample_lens(rnd, attractors, centre_y, crown_r, top=crown_top, bottom=crown_bottom, power=0.55)
    tg.space_colonize(sk, sources, att, step=step, influence=step * 6, kill=step * 1.5, tropism=(0, 0.1, 0), rnd=rnd, jitter=0.12)
    tg.pipe_radii(sk, 0.02, 2.4, root_radius=None)
    for i in range(len(sk.pos)):
        if sk.tag[i] != "trunk":
            sk.radius[i] = min(sk.radius[i], max_limb_r)
    tg.smooth(sk, 2, 0.5)
    m.field = crown_field(height, trunk_r, crown_r)
    wood(m, sk, bark, tile, min_radius=min_radius, flare=flare)
    m.trunk = (trunk_r * (1.0 + 0.6 * flare_amount), bark, tile)
    phase = rnd.uniform(0, 2 * math.pi)
    for k in range(buttresses):
        az = phase + 2 * math.pi * (k + rnd.uniform(-0.25, 0.25)) / buttresses
        buttress(m, bark, az, buttress_reach * rnd.uniform(0.7, 1.15), buttress_height * rnd.uniform(0.7, 1.15), trunk_r * (1 + flare_amount),
                 thick=trunk_r * 0.3, tile=tile, wander=rnd.uniform(0.0, 0.5), phase=rnd.uniform(0, 6))
    centre = from_yup(centre_y)
    radii = np.array([crown_r, crown_r, max(crown_top, crown_bottom) * 1.2])
    count = crown_cards(m, sk, rnd, sprays, reach, card, per_node, centre, radii, hang=hang, skip=skip)
    m.field = None
    return count


@species("kapok", "Ceiba pentandra", "emergent",
         "The kapok or fromager: the giant that stands clear of the canopy. A smooth grey column on plank "
         "buttresses taller than a man, and a wide flat crown of horizontal limbs.", seeds=(1, 2),
         levels=(Level(), Level(0.5, 1.33, segs=2, cols=1, min_wood=0.07, wood_sides=0.6, rings=2, fins=4),
                 Level(0.28, 1.74, segs=1, cols=1, min_wood=0.17, wood_sides=0.35, rings=4, fins=2)))
def kapok(m, rnd):
    _crowned_tree(m, rnd, height=rnd.uniform(26.0, 31.0), trunk_r=rnd.uniform(0.85, 1.05), crown_r=rnd.uniform(12.5, 15.5), crown_top=5.5,
                  crown_bottom=3.0, limbs=rnd.randint(6, 8), attractors=1100, bark="bark_grey", tile=2.6,
                  sprays=("spray_kapok_a", "spray_kapok_b"), card=(2.3, 3.3), per_node=(2, 3), reach=2.4,
                  buttresses=rnd.randint(5, 7), buttress_reach=4.2, buttress_height=4.5, limb_len=(6.0, 10.0), limb_rise=0.35,
                  limb_from=(0.7, 0.97), flare_height=3.0, flare_amount=0.25, hang=0.35, step=1.0, min_radius=0.06, max_limb_r=0.55, lobes=6)


@species("limbali", "Gilbertiodendron dewevrei", "canopy",
         "Limbali, the tree that makes whole forests on its own across the Congo Basin: a straight dark "
         "bole and a deep, dense, dark dome of big hanging leaves that shades out nearly everything below.",
         levels=(Level(), Level(0.5, 1.33, segs=2, cols=1, min_wood=0.055, wood_sides=0.6, rings=2, fins=4),
                 Level(0.28, 1.74, segs=1, cols=1, min_wood=0.14, wood_sides=0.35, rings=4, fins=2)))
def limbali(m, rnd):
    _crowned_tree(m, rnd, height=rnd.uniform(17.0, 21.0), trunk_r=rnd.uniform(0.45, 0.6), crown_r=rnd.uniform(7.5, 9.5), crown_top=6.5,
                  crown_bottom=5.5, limbs=rnd.randint(5, 7), attractors=1300, bark="bark_brown", tile=2.0,
                  sprays=("spray_broad_a", "spray_broad_b", "spray_broad_c"), card=(1.7, 2.5), per_node=(2, 3), reach=2.2,
                  buttresses=rnd.randint(3, 5), buttress_reach=1.3, buttress_height=1.2, limb_len=(3.5, 6.0), limb_rise=0.9,
                  limb_from=(0.5, 0.95), flare_height=1.5, flare_amount=0.35, hang=0.9, step=0.8, min_radius=0.05, lobes=5)


@species("raffia_palm", "Raphia hookeri / R. vinifera", "palm",
         "Raffia palm of swamp forest and stream banks: a short trunk clothed in old leaf bases and the longest "
         "leaves of any plant, held nearly upright and arching over at the tips.",
         levels=(Level(), Level(0.9, 1.04, segs=4, cols=2, wood_sides=0.6, wood_segs=3, stubs=3),
                 Level(0.45, 1.2, segs=3, cols=2, wood_sides=0.4, wood_segs=1, stubs=0)))
def raffia_palm(m, rnd):
    h = rnd.uniform(1.6, 4.5)
    r = rnd.uniform(0.3, 0.4)
    az = rnd.uniform(0, 2 * math.pi)
    lean = rnd.uniform(0.0, 0.1)
    pts, top = arc((0, 0, -0.2), heading(az, math.pi / 2 - lean), h + 0.2, 0.0, 5)
    tube(m, pts, [r * 1.25, r * 1.05, r, r, r, r * 0.9], "bark_palm", sides=9, tile=1.1)
    m.trunk = (r * 1.15, "bark_palm", 1.1)
    crown = pts[-1]
    tube(m, [crown, crown + top * 0.6], [r * 0.95, r * 0.3], "bark_palm", sides=8, tile=1.1, cap=True)
    frond_stubs(m, rnd, pts, r, int(h * 14) + 8, shed=0.15, length=(0.35, 0.7))
    n = rnd.randint(16, 22)
    for i in range(n):
        a = i * 2.39996 + rnd.uniform(-0.1, 0.1)
        age = i / (n - 1)       # 0 = the newest, in the middle
        dead = age > 0.88 and rnd.random() < 0.7
        elev = math.radians(84 - 40 * age ** 1.4 + rnd.uniform(-5, 5) - (60 if dead else 0))
        length = rnd.uniform(8.0, 11.0) * (0.7 if age < 0.1 else 1.0)
        base = crown + top * (0.5 - 0.5 * age) + heading(a) * r * (0.3 + 0.5 * age)
        col = (0.9, 0.6, 0.32) if dead else leaf_tint(rnd, 0.6 + 0.4 * (1 - abs(age - 0.4)), spread=0.07)
        blade(m, "frond_raffia", base, heading(a, elev), UP, length, segs=7, cols=2,
              droop=rnd.uniform(0.7, 1.15) + 0.5 * age + (0.6 if dead else 0.0), fold=rnd.uniform(0.25, 0.45),
              twist=rnd.uniform(-0.5, 0.5) * age, col=col, droop_power=2.4)


@species("wild_banana", "Ensete gilletii / Musa", "giant herb",
         "Wild banana of clearings and stream sides, and the plantain of every village edge: a fat green stem of "
         "wrapped leaf sheaths and a fountain of paddle leaves three metres long, torn into ribbons by the wind.",
         levels=(Level(), Level(0.9, 1.04, segs=3, cols=2, stalk_segs=2, ribbons=True),
                 Level(0.7, 1.12, segs=2, cols=2, stalk_segs=1, ribbons=True)))
def wild_banana(m, rnd):
    h = rnd.uniform(1.6, 3.2)
    r = rnd.uniform(0.15, 0.22)
    az0 = rnd.uniform(0, 2 * math.pi)
    pts, top = arc((0, 0, -0.1), heading(az0, math.radians(rnd.uniform(84, 90))), h + 0.1, 0.03, 4)
    stem_col = (0.8, 0.86, 0.62)
    tube(m, pts, [r * 1.5, r * 1.2, r, r * 0.85, r * 0.7], "leaf_palm", sides=8, sprite="stalk", col=stem_col)
    n = rnd.randint(9, 12)
    for i in range(n):
        a = az0 + i * 2.39996 + rnd.uniform(-0.2, 0.2)
        age = i / (n - 1)       # 0 = the newest, rolled upright in the middle
        elev = math.radians(80 - 62 * age ** 1.1 + rnd.uniform(-6, 6))
        stalk_len = rnd.uniform(0.35, 0.7)
        start = pts[-1] - top * 0.5 * age + heading(a) * r * 0.4
        spts, sdir = arc(start, heading(a, elev), stalk_len, 0.15 * age, 2)
        rad = r * 0.22
        col = leaf_tint(rnd, 0.7 + 0.3 * (1 - age), spread=0.06)
        if age > 0.85 and rnd.random() < 0.5:
            col = (0.85, 0.7, 0.4)      # the oldest leaf yellows and hangs
        with m.shoot(start, stalk_len + 2.6):   # the stalk and its paddle
            tube(m, spts, [rad * 1.3, rad, rad * 0.8], "leaf_palm", sides=4, sprite="stalk", col=stem_col, stalk_of_next_leaf=True)
            length = rnd.uniform(2.1, 3.1) * (0.75 if age < 0.12 else 1.0)
            blade(m, rnd.choice(("banana_a", "banana_b")), spts[-1], sdir, UP, length, segs=6, cols=4,
                  droop=rnd.uniform(0.35, 0.8) + 0.9 * age ** 1.5, fold=rnd.uniform(0.1, 0.3) + (0.5 if age < 0.12 else 0.0),
                  twist=rnd.uniform(-0.5, 0.5), wave=0.08, cup=0.15, col=col, droop_power=1.8)


@species("dragon_tree", "Dracaena arborea / D. mannii", "understory tree",
         "Dragon tree: a bare grey trunk forking a few times, each branch ending in a mop of sword leaves. "
         "Planted as living fence posts and boundary marks, and left standing in old village sites.",
         levels=(Level(), Level(0.6, 1.22, segs=1, cols=1, wood_sides=0.6, wood_segs=2),
                 Level(0.32, 1.6, segs=1, cols=1, min_wood=0.05, wood_sides=0.45, wood_segs=1)))
def dragon_tree(m, rnd):
    h = rnd.uniform(4.0, 7.5)
    r = rnd.uniform(0.12, 0.18)
    tips = []

    def branch(start, direction, length, radius, depth):
        if depth == 1:      # a first fork, with all it carries, sways about where it leaves the trunk
            with m.shoot(start, length * 1.8):
                limb(start, direction, length, radius, depth)
        else:
            limb(start, direction, length, radius, depth)

    def limb(start, direction, length, radius, depth):
        pts, end = arc(start, direction, length, rnd.uniform(-0.25, 0.25), 4, toward=UP)
        tube(m, pts, [radius * (1.0 - 0.3 * k / 4) for k in range(5)], "bark_grey", sides=7 if depth == 0 else 5, tile=1.0)
        if depth >= 3 or (depth >= 1 and rnd.random() < 0.3):
            tips.append((pts[-1], end, radius * 0.7, m.field))
            return
        forks = rnd.randint(2, 3)
        phase = rnd.uniform(0, 2 * math.pi)
        for k in range(forks):
            a = phase + 2 * math.pi * k / forks + rnd.uniform(-0.4, 0.4)
            d = norm(end * 0.9 + heading(a) * rnd.uniform(0.5, 0.9))
            branch(pts[-1], d, length * rnd.uniform(0.35, 0.55), radius * 0.68, depth + 1)

    branch(np.array([0.0, 0.0, -0.1]), heading(rnd.uniform(0, 6.28), math.radians(rnd.uniform(84, 90))), h * 0.6, r, 0)
    m.trunk = (r, "bark_grey", 1.0)
    for at, axis, radius, on_branch in tips:
        m.field = on_branch     # the mop of leaves rides the fork it ends
        tube(m, [at, at + axis * 0.25], [radius, radius * 0.4], "bark_grey", sides=5, tile=1.0, cap=True)
        side = side_of(axis)
        n = rnd.randint(22, 30)
        for i in range(n):
            f = i / (n - 1)     # 0 = the newest, upright; 1 = the oldest, hanging
            a = i * 2.39996
            around = rot(side, axis, a)
            d = norm(axis * math.cos(f * 2.2) + around * math.sin(f * 2.2 + 0.15))
            base = at + axis * (0.22 - 0.25 * f) + around * radius * 0.5
            col = leaf_tint(rnd, 0.55 + 0.45 * (1 - f), spread=0.07)
            if f > 0.9 and rnd.random() < 0.5:
                col = (0.8, 0.62, 0.36)
            blade(m, "leaflet", base, d, axis, rnd.uniform(0.6, 0.95), segs=2, cols=2, droop=rnd.uniform(0.3, 0.8) + 0.4 * f,
                  fold=rnd.uniform(0.25, 0.45), twist=rnd.uniform(-0.3, 0.3), width_scale=1.5, col=col)
    m.field = None
