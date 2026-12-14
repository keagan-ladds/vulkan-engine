"""
The outpost kit: buildings, fences and props of a dusty roadside settlement
(corrugated iron shacks, a plastered hall, sandbags, oil drums...), modelled in
Blender from this script.

    blender -b --factory-startup --python tools/blender/outpost_kit/make_kit.py
    (or: pip install bpy; python3 tools/blender/outpost_kit/make_kit.py)

Run make_textures.py first. Writes, under sandbox/assets/:

    models/outpost/<piece>.gltf + .bin   one file per piece (glTF, +Y up)
    models/outpost/outpost_kit.blend     every piece laid out in one scene (the source)
    materials/outpost_<name>.material    the kit's shared materials
    prefabs/outpost/<piece>.prefab       a prefab per piece
    models/outpost/kit.json              triangle counts per level (for the docs)

Every piece is four objects in a collection of its name:

    <Piece>_LOD0   full detail, inside and out: folded corrugated sheets, the timber
                   frame and rafters, doors, shutters, furniture
    <Piece>_LOD1   a few hundred triangles: flat walls with their openings, no small parts
    <Piece>_LOD2   a silhouette: closed walls and roof planes, outside faces only
    <Piece>_COL    collision: a few boxes (walls keep their door openings)

which is how the engine reads level-of-detail chains and collision shapes of
placed models (Model::nodeRoles in ve/assets/Model.hpp). Buildings also carry
an `EXCL` empty: no grass or bushes inside (ModelInstance markers), and a
`PROBE` empty: the room, lit as an interior (the engine's AmbientProbe).

All pieces share 15 tiling materials (make_textures.py: photographed sets)
mapped at a fixed size in metres. They are VE Painted materials
(standard_painted.frag, ../ve_painted_node_group.py): the vertex colours are
paint masks, R = dirt (red dust, thick near the ground), G = wear (rust under
paint and zinc, brick under plaster, stains), and A = ambient occlusion baked
per vertex (insides are dark without ray tracing). Variety comes from the
masks and from sheets / drums of another material of the same family.
Layouts are seeded: the same models every run.
"""
import json
import math
import os
import random
import sys

import bpy
from mathutils import Matrix, Vector
from mathutils.bvhtree import BVHTree

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, ".."))
from make_textures import SHARED_MAPS, TILE_METRES  # noqa: E402
import ve_painted_node_group as vp  # noqa: E402

ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
MODELS = os.path.join(ASSETS, "models", "outpost")
TEXTURES = os.path.join(ASSETS, "textures", "outpost")
PREFIX = "outpost_"  # material names: "outpost_tin" -> materials/outpost_tin.material

# The pieces' materials: the texture sets, plus a flat dark one for the
# openings of far levels.
TILE_METRES = dict(TILE_METRES, shadow=(8, 1.0, 1.0))
# Corrugated iron: where the texture's ridges are (make_textures.py measures them), so the sheets fold there.
with open(os.path.join(TEXTURES, "corrugation.json")) as _f:
    WAVES = json.load(_f)


def P(dirt=0.0, wear=0.0, mat=None):
    """Paint of a face: the VE Painted masks its vertices get (0 = clean, 1 =
    full; what lies between is broken up by the material's grunge texture) and
    optionally another material of the same family than the one asked for
    ("tin" -> "tin_rust": a rusted sheet in a wall of galvanised ones)."""
    return (dirt, wear, 0.0, mat)


CLEAN = P()
WOOD = P(0.1, 0.2)
# What a wall / roof / drum picks from for each of its sheets.
TIN_TINTS = [
    P(0.0, 0.0), P(0.0, 0.12), P(0.05, 0.2), P(0.0, 0.3), P(0.1, 0.42),
    P(0.0, 0.2, "tin_rust"), P(0.1, 0.4, "tin_rust"), P(0.0, 0.15, "tin_blue"), P(0.05, 0.36, "tin_blue"),
]
ROOF_TINTS = [P(0.1, 0.1), P(0.15, 0.3), P(0.1, 0.45), P(0.2, 0.2), P(0.15, 0.35), P(0.1, 0.3, "tin"), P(0.15, 0.5, "tin")]
DRUM_TINTS = [P(0.0, 0.18, "painted_metal_red"), P(0.0, 0.12, "painted_metal_blue"), P(0.1, 0.35, "painted_metal_red"), P(0.0, 0.15),
              P(0.1, 0.5)]
WOOD_TINTS = [P(0.0, 0.1), P(0.05, 0.25), P(0.1, 0.38), P(0.0, 0.2)]


def lerp(a, b, t):
    return a + (b - a) * t


def smooth01(x):
    x = max(0.0, min(1.0, x))
    return x * x * (3 - 2 * x)


def grimy(c, k):
    """The paint `c` with a little more dirt on it: k < 1 is how clean it stays
    (inside faces, undersides; what makes them dark is the baked occlusion)."""
    return (min(1.0, c[0] + max(0.0, 1.0 - k) * 0.5), c[1], c[2], c[3])


# =============================================================================
# Mesh builder
# =============================================================================

class Builder:
    """Collects faces (positions, UVs in metres / tile size, paint, material)
    and turns them into a Blender mesh. Faces wind counter-clockwise seen from
    outside. A face's paint (see P()) becomes its vertex colours: R = dirt,
    G = wear, the masks of the VE Painted material. `dirt` adds dirt to what is
    near the ground (dust thrown up by rain), `wear_low` more wear down there
    on what is worn at all (rust creeps up from the wet end of a sheet)."""

    # Faces that rise from the ground get an edge at SPLIT_Z, so the ground's
    # dirt (painted per vertex) ends there instead of fading over their whole
    # height. Off for the far level, which gets fainter dirt instead.
    split_low = True
    SPLIT_Z = 0.35
    TIERS = (1.25, 2.25, 3.25, 4.25)
    # The near level: corrugated sheets are folded (not flat), timber has chamfered edges.
    detail = True

    def __init__(self, dirt=0.35, wear_low=0.22):
        self.verts = []
        self.faces = []  # (vertex indices, uvs, colours, material name, smooth, shading normal or None)
        self.stack = [Matrix.Identity(4)]
        self.dirt = dirt * (2.4 if Builder.split_low else 1.0)
        self.cut = {}  # (vertex, vertex, z) -> the vertex where the plane z cuts that edge
        self.wear_low = wear_low

    # --- transforms -------------------------------------------------------------
    class _Push:
        def __init__(self, b, m):
            self.b, self.m = b, m

        def __enter__(self):
            self.b.stack.append(self.b.stack[-1] @ self.m)

        def __exit__(self, *a):
            self.b.stack.pop()

    def at(self, matrix):
        """`with b.at(m):` builds in m's space."""
        return Builder._Push(self, matrix)

    def move(self, x=0.0, y=0.0, z=0.0, yaw=0.0):
        return self.at(Matrix.Translation((x, y, z)) @ Matrix.Rotation(yaw, 4, "Z"))

    # --- faces ------------------------------------------------------------------
    def _color(self, col, world):
        dirt = col[0] + (1.0 - smooth01(world.z / 0.5)) * self.dirt
        wear = col[1] + ((1.0 - smooth01(world.z / 1.2)) * self.wear_low if col[1] > 0.0 else 0.0)
        return (min(1.0, dirt), min(1.0, wear), col[2])

    def vert(self, p):
        w = self.stack[-1] @ Vector(p)
        self.verts.append(w)
        return len(self.verts) - 1, w

    def _split(self, indices, uvs, cols, z0):
        """The face cut by the plane z = z0: (indices, uvs, paints) of the part below and the part above."""
        below, above = ([], [], []), ([], [], [])
        n = len(indices)
        for k in range(n):
            i, j = indices[k], indices[(k + 1) % n]
            a, c = self.verts[i], self.verts[j]
            side = below if a.z < z0 else above
            side[0].append(i), side[1].append(uvs[k]), side[2].append(cols[k])
            if (a.z < z0) != (c.z < z0):
                t = (z0 - a.z) / (c.z - a.z)
                key = (min(i, j), max(i, j), z0)
                if key not in self.cut:  # shared with the face across the edge: smooth shading stays smooth
                    self.verts.append(a.lerp(c, t))
                    self.cut[key] = len(self.verts) - 1
                uv = (lerp(uvs[k][0], uvs[(k + 1) % n][0], t), lerp(uvs[k][1], uvs[(k + 1) % n][1], t))
                ca, cc = cols[k], cols[(k + 1) % n]
                col = (lerp(ca[0], cc[0], t), lerp(ca[1], cc[1], t), lerp(ca[2], cc[2], t), ca[3])
                for part in (below, above):
                    part[0].append(self.cut[key]), part[1].append(uv), part[2].append(col)
        return [part for part in (below, above) if len(part[0]) >= 3]

    def face(self, indices, uvs, col, mat, smooth=False, cut=False, normal=None):
        """`col`: one paint for the face, or one per vertex. `normal` (world
        space): shade the face as if it faced that way (folded sheets: the
        normal map already has the ridges)."""
        per_vertex = col if isinstance(col, list) else [col] * len(indices)
        mat = per_vertex[0][3] or mat  # (materials of one family share their tile size: the UVs hold)
        if not cut and Builder.split_low:
            zs = [self.verts[i].z for i in indices]
            lo, hi = min(zs), max(zs)
            planes = [Builder.SPLIT_Z] if lo < 0.15 and hi > 0.6 else []
            if Builder.detail:  # the near level: an edge every metre up, for the baked occlusion to follow
                planes += [z for z in Builder.TIERS if lo < z - 0.3 and hi > z + 0.3]
            if planes:
                parts = [(list(indices), list(uvs), per_vertex)]
                for z in planes:
                    parts = [q for part in parts for q in (self._split(*part, z) if min(self.verts[i].z for i in part[0]) < z - 1e-4 < z + 1e-4 < max(self.verts[i].z for i in part[0]) else [part])]
                for part in parts:
                    self.face(*part, mat, smooth, cut=True, normal=normal)
                return
        cols = [self._color(c, self.verts[i]) for c, i in zip(per_vertex, indices)]
        self.faces.append((list(indices), list(uvs), cols, mat, smooth, normal))

    @staticmethod
    def _mat(mat, col):
        """The material a face painted `col` gets (see P())."""
        return (col[0] if isinstance(col, list) else col)[3] or mat

    def poly(self, pts, mat, col=CLEAN, v_axis=None, uv_off=(0.0, 0.0), flip_u=False):
        """A flat polygon. UVs: V along `v_axis` (default: up, or the first edge
        for horizontal faces), U across, both in metres / the material's tile."""
        mat = self._mat(mat, col)
        pts = [Vector(p) for p in pts]
        n = (pts[1] - pts[0]).cross(pts[2] - pts[0])
        if n.length < 1e-9 and len(pts) > 3:
            n = (pts[2] - pts[0]).cross(pts[3] - pts[0])
        n.normalize()
        v = Vector(v_axis) if v_axis is not None else Vector((0, 0, 1))
        v = v - n * v.dot(n)
        if v.length < 1e-4:
            v = pts[1] - pts[0]
            v = v - n * v.dot(n)
        v.normalize()
        u = v.cross(n)
        if flip_u:
            u = -u
        _, tu, tv = TILE_METRES[mat]
        idx, uvs = [], []
        for p in pts:
            i, _ = self.vert(p)
            idx.append(i)
            uvs.append((p.dot(u) / tu + uv_off[0], p.dot(v) / tv + uv_off[1]))
        self.face(idx, uvs, col, mat)

    def sheet(self, pts, mat, col=CLEAN, back_col=None, thickness=0.02, v_axis=None, uv_off=(0.0, 0.0)):
        """A thin two-sided panel: `pts` is the outside face; the inside face
        sits `thickness` behind it (0: none). Corrugated iron is folded along
        its ridges at the near level (and then as thin as a sheet is)."""
        mat = self._mat(mat, col)
        if Builder.detail and mat in WAVES and len(pts) == 4 and self._corrugated(pts, mat, col, back_col, thickness > 0.0, v_axis, uv_off):
            return
        self.poly(pts, mat, col, v_axis, uv_off)
        if thickness > 0.0:
            pts = [Vector(p) for p in pts]
            n = (pts[1] - pts[0]).cross(pts[2] - pts[0]).normalized()
            back = [p - n * thickness for p in reversed(pts)]
            if back_col is None:
                back_col = [grimy(c, 0.8) for c in col] if isinstance(col, list) else grimy(col, 0.8)
            if isinstance(back_col, list):
                back_col = list(reversed(back_col))
            self.poly(back, mat, back_col, v_axis, uv_off, flip_u=True)

    def _corrugated(self, pts, mat, col, back_col, two_sided, v_axis, uv_off):
        """sheet() for corrugated iron: columns between the ridges and valleys
        of the texture (which run along V). False if the quad's sides don't
        follow V (then it stays flat)."""
        wave = WAVES[mat]
        pts = [Vector(p) for p in pts]
        n = (pts[1] - pts[0]).cross(pts[2] - pts[0]).normalized()
        v = Vector(v_axis) if v_axis is not None else Vector((0, 0, 1))
        v = v - n * v.dot(n)
        if v.length < 1e-4:
            return False
        v.normalize()
        u = v.cross(n)
        _, tu, tv = TILE_METRES[mat]
        us = [p.dot(u) / tu + uv_off[0] for p in pts]
        if abs(us[3] - us[0]) > 1e-3 or abs(us[2] - us[1]) > 1e-3 or abs(us[1] - us[0]) < 1e-6:
            return False
        # Ridge k/2 of the texture is at u = (k/2 - phase) / count: a vertex column on each ridge and valley.
        g0, g1 = (us[0] * wave["count"] + wave["phase"]) * 2, (us[1] * wave["count"] + wave["phase"]) * 2
        lo, hi = min(g0, g1), max(g0, g1)
        ts = [0.0] + [(k - g0) / (g1 - g0) for k in range(math.ceil(lo + 1e-4), math.floor(hi - 1e-4) + 1)] + [1.0]
        ts.sort()
        cols = col if isinstance(col, list) else [col] * 4
        if back_col is None:
            back_col = [grimy(c, 0.8) for c in cols]
        backs = back_col if isinstance(back_col, list) else [back_col] * 4
        world_n = (self.stack[-1].to_3x3() @ n).normalized()

        def mix(a, c, t):
            return (lerp(a[0], c[0], t), lerp(a[1], c[1], t), lerp(a[2], c[2], t), a[3])

        columns = []
        for t in ts:
            g = lerp(g0, g1, t)
            h = wave["amplitude"] * math.cos(math.pi * g)
            bottom, top = pts[0].lerp(pts[1], t), pts[3].lerp(pts[2], t)
            uvs = [(q.dot(u) / tu + uv_off[0], q.dot(v) / tv + uv_off[1]) for q in (bottom, top)]
            front = [self.vert(q + n * h)[0] for q in (bottom, top)]
            back = [self.vert(q + n * (h - 0.004))[0] for q in (bottom, top)] if two_sided else None
            columns.append((front, back, uvs, (mix(cols[0], cols[1], t), mix(cols[3], cols[2], t)), (mix(backs[0], backs[1], t), mix(backs[3], backs[2], t))))
        for a, c in zip(columns, columns[1:]):
            self.face([a[0][0], c[0][0], c[0][1], a[0][1]], [a[2][0], c[2][0], c[2][1], a[2][1]], [a[3][0], c[3][0], c[3][1], a[3][1]], mat,
                      normal=world_n)
            if two_sided:
                self.face([c[1][0], a[1][0], a[1][1], c[1][1]], [c[2][0], a[2][0], a[2][1], c[2][1]], [c[4][0], a[4][0], a[4][1], c[4][1]], mat,
                          normal=-world_n)
        return True

    def box(self, mn, mx, mat, col=CLEAN, grain=2, skip="", uv_off=(0.0, 0.0)):
        """An axis-aligned box in the current space. `grain`: the axis (0, 1, 2)
        the texture's V follows. `skip`: faces to leave out, of "+x-x+y-y+z-z"."""
        x0, y0, z0 = mn
        x1, y1, z1 = mx
        g = [(1, 0, 0), (0, 1, 0), (0, 0, 1)][grain]
        faces = {
            "+x": [(x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)],
            "-x": [(x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1)],
            "+y": [(x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1)],
            "-y": [(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)],
            "+z": [(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)],
            "-z": [(x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0)],
        }
        for key, pts in faces.items():
            if key in skip:
                continue
            self.poly(pts, mat, col, g, uv_off)

    def beam(self, p0, p1, w, h, mat, col=CLEAN, skip="", roll=0.0):
        """A box from p0 to p1, `w` x `h` across, the texture running along it."""
        p0, p1 = Vector(p0), Vector(p1)
        d = p1 - p0
        m = Matrix.Translation(p0) @ d.to_track_quat("Z", "Y").to_matrix().to_4x4() @ Matrix.Rotation(roll, 4, "Z")
        with self.at(m):
            c = min(w, h) * 0.12 if Builder.detail else 0.0
            if c < 0.003:
                self.box((-w / 2, -h / 2, 0), (w / 2, h / 2, d.length), mat, col, 2, skip)
                return
            # Sawn timber is never knife-edged: an eight-sided section, the chamfers catching the light.
            x, y, L = w / 2, h / 2, d.length
            ring = [(x, -y + c), (x, y - c), (x - c, y), (-x + c, y), (-x, y - c), (-x, -y + c), (-x + c, -y), (x - c, -y)]
            for i in range(8):
                (ax, ay), (bx, by) = ring[i], ring[(i + 1) % 8]
                self.poly([(ax, ay, 0), (bx, by, 0), (bx, by, L), (ax, ay, L)], mat, col, (0, 0, 1))
            if "-z" not in skip:
                self.poly([(px, py, 0) for (px, py) in reversed(ring)], mat, col)
            if "+z" not in skip:
                self.poly([(px, py, L) for (px, py) in ring], mat, col)

    def cyl(self, p0, p1, r0, segs, mat, col=CLEAN, r1=None, caps="+-", smooth=True, uv_off=(0.0, 0.0), around=None):
        """A cylinder / cone from p0 to p1 (radius r0 at p0, r1 at p1). UVs: U
        around (`around` repeats, default by circumference), V along."""
        mat = self._mat(mat, col)
        p0, p1 = Vector(p0), Vector(p1)
        r1 = r0 if r1 is None else r1
        d = p1 - p0
        m = Matrix.Translation(p0) @ d.to_track_quat("Z", "Y").to_matrix().to_4x4()
        _, tu, tv = TILE_METRES[mat]
        if around is None:
            around = max(1, round(2 * math.pi * max(r0, r1) / tu))
        with self.at(m):
            ring0, ring1 = [], []
            for i in range(segs):
                a = 2 * math.pi * i / segs
                ring0.append(self.vert((math.cos(a) * r0, math.sin(a) * r0, 0))[0])
                ring1.append(self.vert((math.cos(a) * r1, math.sin(a) * r1, d.length))[0])
            for i in range(segs):
                j = (i + 1) % segs
                u0, u1 = around * i / segs + uv_off[0], around * (i + 1) / segs + uv_off[0]
                v0, v1 = uv_off[1], d.length / tv + uv_off[1]
                self.face([ring0[i], ring0[j], ring1[j], ring1[i]], [(u0, v0), (u1, v0), (u1, v1), (u0, v1)], col, mat, smooth)
            for key, r, z in (("-", r0, 0.0), ("+", r1, d.length)):
                if key not in caps or r <= 1e-5:
                    continue
                pts = [(math.cos(2 * math.pi * i / segs) * r, math.sin(2 * math.pi * i / segs) * r, z) for i in range(segs)]
                if key == "-":
                    pts.reverse()
                idx = [self.vert(p)[0] for p in pts]
                self.face(idx, [(p[0] / tu + 0.5, p[1] / tv + 0.5) for p in pts], col, mat)

    def lathe(self, profile, segs, mat, col=CLEAN, smooth=True, around=1, v_scale=None, close=False):
        """Spins `profile` ((radius, z) points, bottom to top) around Z. UVs: U
        around (`around` repeats), V along the profile (metres / tile, or 0..1
        over the whole profile times `v_scale`). `close`: join the last point to the first."""
        mat = self._mat(mat, col)
        _, tu, tv = TILE_METRES[mat]
        pts = list(profile) + ([profile[0]] if close else [])
        dist = [0.0]
        for a, b in zip(pts, pts[1:]):
            dist.append(dist[-1] + math.hypot(b[0] - a[0], b[1] - a[1]))
        rings = []
        for r, z in pts:
            rings.append([self.vert((math.cos(2 * math.pi * i / segs) * r, math.sin(2 * math.pi * i / segs) * r, z))[0] for i in range(segs)])
        for k in range(len(pts) - 1):
            if v_scale is not None:
                v0, v1 = dist[k] / dist[-1] * v_scale, dist[k + 1] / dist[-1] * v_scale
            else:
                v0, v1 = dist[k] / tv, dist[k + 1] / tv
            for i in range(segs):
                j = (i + 1) % segs
                u0, u1 = around * i / segs, around * (i + 1) / segs
                # Outward when the profile goes up: bottom ring first.
                self.face([rings[k][i], rings[k][j], rings[k + 1][j], rings[k + 1][i]], [(u0, v0), (u1, v0), (u1, v1), (u0, v1)], col, mat, smooth)

    def disc(self, r, z, segs, mat, col=CLEAN, up=True):
        mat = self._mat(mat, col)
        _, tu, tv = TILE_METRES[mat]
        pts = [(math.cos(2 * math.pi * i / segs) * r, math.sin(2 * math.pi * i / segs) * r, z) for i in range(segs)]
        if not up:
            pts.reverse()
        idx = [self.vert(p)[0] for p in pts]
        self.face(idx, [(p[0] / tu + 0.5, p[1] / tv + 0.5) for p in pts], col, mat)

    # --- output -----------------------------------------------------------------
    def triangles(self):
        return sum(len(f[0]) - 2 for f in self.faces)

    def occlusion(self, mesh):
        """How open each face corner is to the sky and the surroundings (1 =
        open, towards 0 = shut in): rays over the hemisphere of its face
        against the piece itself. Baked into the vertex colours' alpha, so
        insides and corners are dark without ray tracing. The ground isn't
        counted: the engine takes anything well below 1 for indoors and leaves
        the sunlit ground's bounce out there (ve_lighting.glsl)."""
        bvh = BVHTree.FromPolygons([tuple(v) for v in self.verts], [f[0] for f in self.faces])
        reach = 3.5
        result, cache = [], {}
        for pi, f in enumerate(self.faces):
            n = Vector(f[5]) if f[5] is not None else mesh.polygons[pi].normal.copy()
            t1 = n.orthogonal().normalized()
            t2 = n.cross(t1)
            for vi in f[0]:
                key = (vi, round(n.x, 2), round(n.y, 2), round(n.z, 2))
                if key not in cache:
                    origin = self.verts[vi] + n * 0.03
                    shut = 0.0
                    for (dx, dy, dz) in AO_RAYS:
                        d = t1 * dx + t2 * dy + n * dz
                        hit = bvh.ray_cast(origin, d, reach)[3]
                        if hit is not None and hit < reach:
                            shut += 1.0 - hit / reach
                    # (Not to black: bounced light the engine doesn't compute still reaches indoors.)
                    cache[key] = 1.0 - 0.66 * shut / len(AO_RAYS)
                result.append(cache[key])
        return result

    def to_object(self, name, collection, materials):
        used = []
        for f in self.faces:
            if f[3] not in used:
                used.append(f[3])
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata([tuple(v) for v in self.verts], [], [f[0] for f in self.faces])
        mesh.update()
        uv = mesh.uv_layers.new(name="UVMap")
        colors = mesh.color_attributes.new(name="Color", type="FLOAT_COLOR", domain="CORNER")
        open_ = self.occlusion(mesh) if materials is not None else None
        normals = []
        li = 0
        for pi, f in enumerate(self.faces):
            poly = mesh.polygons[pi]
            poly.material_index = used.index(f[3])
            poly.use_smooth = f[4] or f[5] is not None
            for k in range(len(f[0])):
                uv.data[li].uv = f[1][k]
                colors.data[li].color = (*f[2][k][:3], open_[li] if open_ else 1.0)
                normals.append(tuple(f[5]) if f[5] is not None else (0.0, 0.0, 0.0))
                li += 1
        if materials is not None:
            for m in used:
                mesh.materials.append(materials[m])
        mesh.color_attributes.active_color = colors
        mesh.color_attributes.render_color_index = 0
        mesh.update()
        mesh.validate()
        if any(f[5] is not None for f in self.faces):
            mesh.normals_split_custom_set(normals)  # (zero = leave that corner's normal alone)
        obj = bpy.data.objects.new(name, mesh)
        collection.objects.link(obj)
        return obj


def _ao_rays(count):
    """Cosine-weighted directions over the +z hemisphere (a fixed set: the bake is the same every run)."""
    rays = []
    for i in range(count):
        r, a = math.sqrt((i + 0.5) / count), i * 2.399963
        rays.append((r * math.cos(a), r * math.sin(a), math.sqrt(max(0.0, 1.0 - r * r))))
    return rays


AO_RAYS = _ao_rays(24)


# =============================================================================
# Shared parts
# =============================================================================

def average_paint(paints):
    """The mean dirt and wear of `paints`, with the material most of them ask for."""
    mats = [p[3] for p in paints]
    return (sum(p[0] for p in paints) / len(paints), sum(p[1] for p in paints) / len(paints), 0.0, max(set(mats), key=mats.count))


def wall(b, lod, rng, p, d, length, top, mat, openings=(), thickness=0.02, sheet_w=0.0, tints=(CLEAN,), base=0.0,
         inside=True, patches=True):
    """A wall from `p` along the unit vector `d` (XY), `length` long, outside on
    the right of `d`. `top(s)` is its height at distance s, piecewise linear
    between `breaks` of the openings / sheets / top.kinks. `openings`: (s0, s1,
    z0, z1). Tin and plank walls are split into sheets `sheet_w` wide at LOD0,
    each with its own tint and stand-off; thick walls (plaster) get reveals
    around their openings. Returns the average tint used."""
    d = Vector((d[0], d[1], 0.0))
    n = Vector((d.y, -d.x, 0.0))
    p = Vector(p)
    cuts = {0.0, length}
    for k in getattr(top, "kinks", ()):
        if 0.0 < k < length:
            cuts.add(k)
    opens = openings if lod < 2 else ()
    for (s0, s1, z0, z1) in opens:
        cuts.add(s0)
        cuts.add(s1)
    # The sheet layout is drawn from rng at every level, so the levels agree on tints.
    sheets = []
    if sheet_w > 0.0:
        s = 0.0
        while s < length - 0.2:
            w = sheet_w * rng.uniform(0.85, 1.1)
            s = min(length, s + w)
            if length - s < 0.3:
                s = length
            sheets.append((s, rng.choice(tints), rng.uniform(0.0, 0.014), rng.random(), rng.random(), rng.random()))
    else:
        sheets.append((length, rng.choice(tints), 0.0, rng.random(), rng.random(), rng.random()))
    average = average_paint([s[1] for s in sheets])
    for s, nxt in zip(sheets, sheets[1:] + [None]):
        # The middle level keeps a seam only where the material changes.
        if lod == 0 or (lod == 1 and nxt is not None and (s[1][3] or mat) != (nxt[1][3] or mat)):
            cuts.add(s[0])
    if lod == 0 and sheet_w <= 0.0:  # a plain wall: columns about a metre wide, for the baked occlusion
        for i in range(1, round(length / 1.1)):
            cuts.add(length * i / round(length / 1.1))
    cuts = sorted(cuts)

    def sheet_at(s):
        for sh in sheets:
            if s < sh[0] - 1e-6:
                return sh
        return sheets[-1]

    def pos(s, z, off=0.0):
        return p + d * s + n * off + Vector((0, 0, z))

    for a, c in zip(cuts, cuts[1:]):
        if c - a < 1e-5:
            continue
        mid = (a + c) / 2
        sh = sheet_at(mid)
        tint = sh[1] if lod == 0 else (average[0], average[1], 0.0, sh[1][3] if lod == 1 else average[3])
        off = sh[2] if lod == 0 else 0.0
        uv_off = (sh[3], sh[4]) if lod == 0 else (0.0, 0.0)
        # Vertical spans of this column: [base, top] minus the openings over it.
        spans = [(base, None)]
        for (s0, s1, z0, z1) in sorted(opens, key=lambda o: o[2]):
            if s0 - 1e-6 <= mid <= s1 + 1e-6:
                lo, _ = spans.pop()
                if z0 > lo + 1e-4:
                    spans.append((lo, z0))
                spans.append((z1, None))
        for lo, hi in spans:
            ta, tc = (top(a), top(c)) if hi is None else (hi, hi)
            if min(ta, tc) <= lo + 1e-4:
                continue
            parts = [(lo, lo, ta, tc)]
            for (la, lc, ha, hc) in parts:
                outer = [pos(a, la, off), pos(c, lc, off), pos(c, hc, off), pos(a, ha, off)]
                if lod < 2 and inside:
                    b.sheet(outer, mat, tint, grimy(tint, 0.75), thickness + off, None, uv_off)
                else:
                    b.poly(outer, mat, tint, None, uv_off)
        # A patch nailed over the lower part of some sheets.
        if lod == 0 and patches and sheet_w > 0.0 and sh[5] < 0.22 and not any(s0 - 1e-6 <= mid <= s1 + 1e-6 for (s0, s1, _, _) in opens):
            h = 0.7 + sh[3] * 0.9
            if h < min(top(a), top(c)) - 0.2:
                t2 = tints[int(sh[4] * len(tints)) % len(tints)]
                o2 = off + 0.014
                b.poly([pos(a + 0.03, base + 0.02, o2), pos(c - 0.02, base + 0.02, o2), pos(c - 0.02, h + sh[4] * 0.1, o2), pos(a + 0.03, h, o2)],
                       mat, t2, None, (sh[4], sh[3]))
    # The far level has no openings: a dark panel where each one is.
    if lod == 2:
        for (s0, s1, z0, z1) in openings:
            b.poly([pos(s0, z0, 0.02), pos(s1, z0, 0.02), pos(s1, z1, 0.02), pos(s0, z1, 0.02)], "shadow", CLEAN)
    # Reveals of thick walls: the sides, top and sill of every opening.
    if thickness > 0.05 and lod < 2:
        for (s0, s1, z0, z1) in opens:
            col = grimy(average, 0.85)
            b.poly([pos(s0, z0), pos(s0, z1), pos(s0, z1, -thickness), pos(s0, z0, -thickness)], mat, col)
            b.poly([pos(s1, z1), pos(s1, z0), pos(s1, z0, -thickness), pos(s1, z1, -thickness)], mat, col)
            b.poly([pos(s0, z1), pos(s1, z1), pos(s1, z1, -thickness), pos(s0, z1, -thickness)], mat, col, v_axis=n)
            if z0 > base + 0.01:
                b.poly([pos(s1, z0), pos(s0, z0), pos(s0, z0, -thickness), pos(s1, z0, -thickness)], mat, col, v_axis=n)
    return average


def wall_collision(b, p, d, length, top, openings=(), thickness=0.14, base=-0.3):
    """Boxes for a wall (see wall()): solid except where an opening reaches the floor (doors)."""
    d = Vector((d[0], d[1], 0.0))
    yaw = math.atan2(d.y, d.x)
    doors = sorted((o for o in openings if o[2] < 0.3), key=lambda o: o[0])
    cuts = [0.0]
    for o in doors:
        cuts += [o[0], o[1]]
    cuts.append(length)
    with b.at(Matrix.Translation(Vector(p)) @ Matrix.Rotation(yaw, 4, "Z")):
        for i in range(0, len(cuts), 2):
            a, c = cuts[i], cuts[i + 1]
            if c - a > 0.02:
                b.box((a, -thickness / 2, base), (c, thickness / 2, max(top(a), top(c))), "concrete")
        for o in doors:  # the wall above a door
            h = max(top(o[0]), top(o[1]))
            if h > o[3] + 0.05:
                b.box((o[0], -thickness / 2, o[3]), (o[1], thickness / 2, h), "concrete")


def roof(b, lod, rng, eave, along, width, slope, length, mat, tints=ROOF_TINTS, sheet_w=0.8, purlins=True, underside=True):
    """A roof plane: from the point `eave`, `width` along the unit vector
    `along`, `length` up the unit vector `slope`. LOD0: overlapping sheets, each
    a little out of line, on purlins. Returns the average tint."""
    eave, along, slope = Vector(eave), Vector(along).normalized(), Vector(slope).normalized()
    n = along.cross(slope)
    if n.z < 0:
        eave = eave + along * width
        along = -along
        n = -n
    sheets = []
    s = 0.0
    while s < width - 0.15:
        w = sheet_w * rng.uniform(0.9, 1.1)
        e = min(width, s + w)
        if width - e < 0.3:
            e = width
        # (start, end, tint, lift, eave overhang, ridge shortfall, uv offsets, split)
        sheets.append((s, e, rng.choice(tints), rng.uniform(0.0, 0.02), rng.uniform(-0.05, 0.09), rng.uniform(0.0, 0.05),
                       rng.random(), rng.random(), rng.random()))
        s = e
    average = average_paint([sh[2] for sh in sheets])

    def pos(a, l, lift=0.0):
        return eave + along * a + slope * l + n * lift

    def low(c):  # rust starts at the eave, where the water runs off
        return (c[0], min(1.0, c[1] + 0.2), c[2], c[3])

    if lod == 0:
        for (s0, s1, tint, lift, over, short, u, v, split) in sheets:
            runs = [(-over, length - short)]
            if length > 2.6 and split < 0.6:  # two shorter sheets, the upper one lapping over the lower
                m = length * (0.4 + split * 0.3)
                runs = [(-over, m + 0.12), (m - 0.02, length - short)]
            for k, (l0, l1) in enumerate(runs):
                lf = lift + 0.012 * k
                a0, a1 = s0 - 0.03, s1 + 0.03
                top = (tint[0], max(0.0, tint[1] - 0.1 * k), tint[2], tint[3])
                b.sheet([pos(a0, l0, lf), pos(a1, l0, lf), pos(a1, l1, lf + 0.004), pos(a0, l1, lf + 0.004)], mat,
                        [low(top), low(top), top, top], grimy(tint, 0.6), 0.012 if underside else 0.0, slope, (u + 0.37 * k, v))
        if purlins:
            for t in (0.12, 0.5, 0.9):
                b.beam(pos(0.05, length * t, -0.05), pos(width - 0.05, length * t, -0.05), 0.07, 0.05, "timber", grimy(CLEAN, 0.8), skip="+z-z")
    else:
        b.sheet([pos(0, -0.02), pos(width, -0.02), pos(width, length), pos(0, length)], mat, [low(average), low(average), average, average],
                grimy(average, 0.6),
                0.012 if (underside and lod == 1) else 0.0, slope)
    return average


def roof_collision(b, eave, along, width, slope, length, thickness=0.1):
    eave, along, slope = Vector(eave), Vector(along).normalized(), Vector(slope).normalized()
    n = along.cross(slope).normalized()
    m = Matrix((
        (along.x, slope.x, n.x, eave.x),
        (along.y, slope.y, n.y, eave.y),
        (along.z, slope.z, n.z, eave.z),
        (0, 0, 0, 1)))
    with b.at(m):
        b.box((0, 0, -thickness / 2), (width, length, thickness / 2), "concrete")


def door_leaf(b, lod, hinge, d, width, height, angle, col=CLEAN, mat="planks"):
    """A plank door hinged at `hinge`, closed along `d`, swung open by `angle` (inwards for positive)."""
    yaw = math.atan2(d[1], d[0]) + angle
    with b.at(Matrix.Translation(Vector(hinge)) @ Matrix.Rotation(yaw, 4, "Z")):
        b.box((0.0, -0.02, 0.03), (width, 0.02, height), mat, col)
        if lod == 0:  # ledges and a brace on the inside
            for z in (0.25, height - 0.25):
                b.box((0.03, 0.02, z - 0.05), (width - 0.03, 0.045, z + 0.05), mat, grimy(col, 0.85), grain=0, skip="-y")
            b.beam((0.06, 0.033, 0.32), (width - 0.06, 0.033, height - 0.32), 0.09, 0.025, mat, grimy(col, 0.85))


def frame(b, p, d, s0, s1, z0, z1, depth=0.07, size=0.06, col=CLEAN, sill=True, inset=0.0, mat="timber"):
    """Timber around an opening of a wall (see wall()): posts, a lintel and optionally a sill."""
    d = Vector((d[0], d[1], 0.0))
    n = Vector((d.y, -d.x, 0.0))
    p = Vector(p) - n * inset

    def at(s, z):
        return p + d * s + Vector((0, 0, z)) - n * (depth / 2 - 0.02)

    b.beam(at(s0 - size / 2, z0), at(s0 - size / 2, z1 + size), size, depth, mat, col, skip="-z", roll=math.atan2(d.y, d.x))
    b.beam(at(s1 + size / 2, z0), at(s1 + size / 2, z1 + size), size, depth, mat, col, skip="-z", roll=math.atan2(d.y, d.x))
    b.beam(at(s0, z1 + size / 2), at(s1, z1 + size / 2), depth, size, mat, col, skip="+z-z")
    if sill:
        b.beam(at(s0, z0 - size / 2), at(s1, z0 - size / 2), depth + 0.04, size, mat, col, skip="+z-z")


def stone(b, lod, rng, x, y, z, size, col=P(0.3)):
    """A rough block (holds a roof sheet down)."""
    if lod == 2:
        return
    with b.move(x, y, z, rng.uniform(0, 3.14)):
        w, d, h = size * rng.uniform(0.8, 1.3), size * rng.uniform(0.6, 1.0), size * rng.uniform(0.3, 0.5)
        if lod == 1:
            b.box((-w / 2, -d / 2, 0), (w / 2, d / 2, h), "concrete", col, skip="-z")
            return
        k = 0.72  # a box with its top pulled in
        pts_b = [(-w / 2, -d / 2, 0), (w / 2, -d / 2, 0), (w / 2, d / 2, 0), (-w / 2, d / 2, 0)]
        pts_t = [(px * k * rng.uniform(0.8, 1.1), py * k, h * rng.uniform(0.85, 1.1)) for (px, py, _) in pts_b]
        for i in range(4):
            j = (i + 1) % 4
            b.poly([pts_b[i], pts_b[j], pts_t[j], pts_t[i]], "concrete", col)
        b.poly(pts_t, "concrete", grimy(col, 1.05))


def studs(b, p, d, length, top, openings, thickness):
    """What a sheet wall is nailed to, seen from inside: a stud every 0.9 m or
    so and beside every opening, a rail at hip height between them."""
    d = Vector((d[0], d[1], 0.0))
    n = Vector((d.y, -d.x, 0.0))
    p = Vector(p) - n * (thickness + 0.04)
    roll = math.atan2(d.y, d.x)

    def clear(s, z=None):
        return not any(s0 - 0.03 < s < s1 + 0.03 and (z is None or z0 - 0.03 < z < z1 + 0.03) for (s0, s1, z0, z1) in openings)

    count = max(1, round(length / 0.9))
    at = [length * (i + 0.5) / count for i in range(count)]
    at = [s for s in at if clear(s)]
    for (s0, s1, z0, z1) in openings:
        at += [s0 - 0.05, s1 + 0.05]
    at = sorted(s for s in at if 0.12 < s < length - 0.12)
    for s in at:
        b.beam(p + d * s + Vector((0, 0, 0.05)), p + d * s + Vector((0, 0, top(s) - 0.1)), 0.05, 0.075, "timber", grimy(CLEAN, 0.85), skip="+z-z", roll=roll)
    posts = [0.1] + at + [length - 0.1]
    for z in (1.0, 2.05):
        for s0, s1 in zip(posts, posts[1:]):
            if s1 - s0 > 0.2 and clear((s0 + s1) / 2, z) and min(top(s0), top(s1)) > z + 0.25:
                b.beam(p + d * (s0 + 0.025) + Vector((0, 0, z)), p + d * (s1 - 0.025) + Vector((0, 0, z)), 0.07, 0.045, "timber", grimy(CLEAN, 0.85),
                       skip="+z-z", roll=roll)


def rafters(b, eave, along, width, slope, length, spacing=0.85):
    """Rafters under a roof plane (see roof()), below its purlins."""
    eave, along, slope = Vector(eave), Vector(along).normalized(), Vector(slope).normalized()
    n = along.cross(slope)
    if n.z < 0:
        n = -n
    count = max(2, round(width / spacing) + 1)
    for i in range(count):
        a = lerp(0.12, width - 0.12, i / (count - 1))
        o = eave + along * a - n * 0.125
        b.beam(o + slope * 0.06, o + slope * (length - 0.04), 0.05, 0.1, "timber", grimy(CLEAN, 0.85), roll=math.atan2(along.y, along.x))


class Top:
    """A wall's top height along it: linear through (s, z) points."""

    def __init__(self, *pts):
        self.pts = pts
        self.kinks = [s for s, _ in pts[1:-1]]

    def __call__(self, s):
        for (s0, z0), (s1, z1) in zip(self.pts, self.pts[1:]):
            if s <= s1 + 1e-9:
                return lerp(z0, z1, (s - s0) / (s1 - s0)) if s1 > s0 else z1
        return self.pts[-1][1]


# =============================================================================
# Buildings
# =============================================================================

def building(lod, seed, W, D, eave, ridge, kind, wall_mat="tin", roof_mat="tin_rust", doors=(), windows=(), tints=TIN_TINTS,
             overhang=0.3, thickness=0.02, sheet_w=0.8, floor=True, open_walls=(), extras=None, door_tint=CLEAN):
    """A rectangular building, W (x) by D (y), centred on the origin, front
    towards -y. Walls are numbered counter-clockwise from the front: 0 front,
    1 right (+x), 2 back, 3 left.

    kind "mono":  one roof plane, `eave` high at the front, `ridge` at the back.
          "gable": ridge along x, `eave` at front and back.
    doors:   (wall, distance along it to the door's centre, width, height, opened by radians)
    windows: (wall, centre, sill height, width, height)
    open_walls: walls left out (a stall's open front).
    extras(b, lod, rng): more parts, called last."""
    col = lod == "col"
    b = Builder()
    rng = random.Random(seed)
    hw, hd = W / 2, D / 2
    corners = [(-hw, -hd), (hw, -hd), (hw, hd), (-hw, hd)]
    dirs = [(1, 0), (0, 1), (-1, 0), (0, -1)]
    lengths = [W, D, W, D]
    if kind == "mono":
        tops = [Top((0, eave), (W, eave)), Top((0, eave), (D, ridge)), Top((0, ridge), (W, ridge)), Top((0, ridge), (D, eave))]
    else:
        tops = [Top((0, eave), (W, eave)), Top((0, eave), (hd, ridge), (D, eave)), Top((0, eave), (W, eave)), Top((0, eave), (hd, ridge), (D, eave))]

    base = -0.4 if lod == 2 else 0.0
    for w in range(4):
        if w in open_walls:
            continue
        opens = [(c - dw / 2, c + dw / 2, 0.0, dh) for (dwall, c, dw, dh, _) in doors if dwall == w]
        opens += [(c - ww / 2, c + ww / 2, z, z + wh) for (wwall, c, z, ww, wh) in windows if wwall == w]
        wrng = random.Random(seed * 31 + w)
        if col:
            wall_collision(b, (*corners[w], 0), dirs[w], lengths[w], tops[w], opens, max(0.14, thickness))
            continue
        wall(b, lod, wrng, (*corners[w], 0), dirs[w], lengths[w], tops[w], wall_mat, opens, thickness, sheet_w if thickness < 0.05 else 0.0,
             tints, base)
        d = dirs[w]
        if lod == 0 and thickness < 0.05:
            studs(b, (*corners[w], 0), d, lengths[w], tops[w], opens, thickness)
        if lod == 0:
            for (s0, s1, z0, z1) in opens:
                frame(b, (*corners[w], 0), d, s0, s1, z0, z1, depth=max(0.08, thickness + 0.04), sill=z0 > 0.1, inset=thickness / 2,
                      col=grimy(CLEAN, 0.85))
        if lod < 2:
            for (dwall, c, dw, dh, angle) in doors:
                if dwall == w and angle is not None:
                    hinge = Vector((*corners[w], 0)) + Vector((d[0], d[1], 0)) * (c - dw / 2) - Vector((d[1], -d[0], 0)) * (thickness * 0.5)
                    door_leaf(b, lod, hinge, d, dw, dh - 0.02, angle, door_tint)
            if thickness < 0.05:  # tin walls: a top-hinged sheet propped open over each window
                for (wwall, c, z, ww, wh) in windows:
                    if wwall != w:
                        continue
                    o = Vector((*corners[w], 0)) + Vector((d[0], d[1], 0)) * c + Vector((0, 0, z + wh))
                    n = Vector((d[1], -d[0], 0))
                    a = Vector((d[0], d[1], 0))
                    swing = wrng.uniform(0.9, 1.25)
                    out = n * math.sin(swing) * wh - Vector((0, 0, math.cos(swing) * wh))
                    tint = wrng.choice(tints)
                    b.sheet([o - a * ww / 2 + out + n * 0.03, o + a * ww / 2 + out + n * 0.03, o + a * ww / 2 + n * 0.03, o - a * ww / 2 + n * 0.03],
                            wall_mat, tint, grimy(tint, 0.7), 0.012)
                    if lod == 0:
                        b.beam(o - a * (ww / 2 - 0.1) + Vector((0, 0, -wh)) + n * 0.02, o - a * (ww / 2 - 0.1) + out * 0.92, 0.03, 0.03, "timber")

    # Roof planes: (eave point, along, width, slope, length).
    planes = []
    ov = overhang
    if kind == "mono":
        run = math.hypot(D, ridge - eave)
        s = Vector((0, D, ridge - eave)).normalized()
        planes.append((Vector((-hw - ov, -hd, eave + 0.03)) - s * ov, (1, 0, 0), W + 2 * ov, s, run + 2 * ov))
    else:
        run = math.hypot(hd, ridge - eave)
        s = Vector((0, hd, ridge - eave)).normalized()
        planes.append((Vector((-hw - ov, -hd, eave + 0.03)) - s * ov, (1, 0, 0), W + 2 * ov, s, run + ov))
        s2 = Vector((0, -hd, ridge - eave)).normalized()
        planes.append((Vector((-hw - ov, hd, eave + 0.03)) - s2 * ov, (1, 0, 0), W + 2 * ov, s2, run + ov))
    rrng = random.Random(seed * 17 + 5)
    for (e, a, w, s, l) in planes:
        if col:
            roof_collision(b, e, a, w, s, l)
        else:
            roof(b, lod, rrng, e, a, w, s, l, roof_mat)
            if lod == 0:
                rafters(b, e, a, w, s, l)
    if not col and lod == 0 and kind == "gable":  # ties across at the eaves, a post up to the ridge
        count = max(1, round(W / 2.4) - 1)
        for i in range(count):
            x = -hw + W * (i + 1) / (count + 1)
            b.beam((x, -hd + 0.02, eave - 0.06), (x, hd - 0.02, eave - 0.06), 0.06, 0.12, "timber", grimy(CLEAN, 0.85), roll=math.pi / 2)
            b.beam((x, 0, eave), (x, 0, ridge - 0.12), 0.06, 0.06, "timber", grimy(CLEAN, 0.85), skip="+z-z")
            for side in (-1, 1):
                b.beam((x, side * 0.06, eave + 0.02), (x, side * hd * 0.55, lerp(eave, ridge, 0.45) - 0.14), 0.05, 0.05, "timber", grimy(CLEAN, 0.85), skip="+z-z")
    if not col and kind == "gable" and lod < 2:  # ridge cap: a folded strip
        for side in (-1, 1):
            s = Vector((0, side * hd, -(ridge - eave))).normalized()
            p0 = Vector((-hw - ov - 0.03, 0, ridge + 0.075))
            p1 = Vector((hw + ov + 0.03, 0, ridge + 0.075))
            pts = [p0, p1, p1 + s * 0.24, p0 + s * 0.24] if side < 0 else [p1, p0, p0 + s * 0.24, p1 + s * 0.24]
            b.poly(pts, roof_mat, P(0.15, 0.55), s)

    if not col and lod == 0:
        # Posts in the corners and plates under the roof.
        fc = grimy(CLEAN, 0.8)
        for i, (x, y) in enumerate(corners):
            if thickness > 0.05:
                break
            sx, sy = (1 if x < 0 else -1), (1 if y < 0 else -1)
            h = tops[i](0.0)
            b.box((x + sx * 0.02 - 0.045 + sx * 0.045, y + sy * 0.02 - 0.045 + sy * 0.045, 0), (x + sx * 0.02 + 0.045 + sx * 0.045, y + sy * 0.02 + 0.045 + sy * 0.045, h),
                  "timber", fc, skip="+z-z")
        for w in range(4):
            if w in open_walls and thickness > 0.05:
                continue
            d = Vector((dirs[w][0], dirs[w][1], 0))
            n = Vector((d.y, -d.x, 0))
            p = Vector((*corners[w], 0)) - n * (0.06 + thickness)
            pts = tops[w].pts
            for (s0, z0), (s1, z1) in zip(pts, pts[1:]):
                b.beam(p + d * s0 + Vector((0, 0, z0 - 0.06)), p + d * s1 + Vector((0, 0, z1 - 0.06)), 0.07, 0.08, "timber", fc, skip="+z-z",
                       roll=math.atan2(d.y, d.x))
        # Stones on the roof against the wind.
        srng = random.Random(seed * 7 + 1)
        for _ in range(3 if W * D < 20 else 5):
            e, a, w, s, l = planes[srng.randrange(len(planes))]
            pt = Vector(e) + Vector(a) * srng.uniform(0.5, w - 0.5) + s * srng.uniform(0.4, l - 0.4)
            stone(b, lod, srng, pt.x, pt.y, pt.z + 0.03, srng.uniform(0.22, 0.34))

    if floor:
        if col:
            b.box((-hw, -hd, -0.4), (hw, hd, 0.05), "concrete")
        elif lod == 0:  # the top in tiles about a metre across (baked occlusion: dark along the walls)
            b.box((-hw - 0.04, -hd - 0.04, -0.4), (hw + 0.04, hd + 0.04, 0.05), "concrete", P(0.4), skip="-z+z")
            nx, ny = max(2, round(W / 1.1)), max(2, round(D / 1.1))
            xs = [lerp(-hw - 0.04, hw + 0.04, i / nx) for i in range(nx + 1)]
            ys = [lerp(-hd - 0.04, hd + 0.04, i / ny) for i in range(ny + 1)]
            for i in range(nx):
                for j in range(ny):
                    b.poly([(xs[i], ys[j], 0.05), (xs[i + 1], ys[j], 0.05), (xs[i + 1], ys[j + 1], 0.05), (xs[i], ys[j + 1], 0.05)], "concrete", P(0.4), (0, 1, 0))
        elif lod < 2:
            b.box((-hw - 0.04, -hd - 0.04, -0.4), (hw + 0.04, hd + 0.04, 0.05), "concrete", P(0.4), skip="-z")
    if extras:
        extras(b, lod, rng)
    return b


# Furniture: what stands inside. Full at LOD0, slabs at LOD1, nothing further
# out (it is only seen through a door); a box each for collision.

def table(b, lod, x, y, yaw=0.0, L=1.6, Wd=0.75, H=0.76):
    if lod == 2:
        return
    with b.move(x, y, 0.05, yaw):
        if lod == "col":
            b.box((-L / 2, -Wd / 2, 0), (L / 2, Wd / 2, H), "concrete")
            return
        b.box((-L / 2, -Wd / 2, H - 0.035), (L / 2, Wd / 2, H), "planks", WOOD, grain=0, skip="" if lod == 0 else "-z")
        if lod == 0:
            for sx in (-1, 1):
                for sy in (-1, 1):
                    b.beam((sx * (L / 2 - 0.08), sy * (Wd / 2 - 0.07), 0), (sx * (L / 2 - 0.08), sy * (Wd / 2 - 0.07), H - 0.035), 0.06, 0.06, "timber", skip="+z-z")
                b.beam((sx * (L / 2 - 0.08), -Wd / 2 + 0.07, H - 0.1), (sx * (L / 2 - 0.08), Wd / 2 - 0.07, H - 0.1), 0.09, 0.03, "timber", skip="+z-z")
            for sy in (-1, 1):
                b.beam((-L / 2 + 0.08, sy * (Wd / 2 - 0.07), H - 0.1), (L / 2 - 0.08, sy * (Wd / 2 - 0.07), H - 0.1), 0.03, 0.09, "timber", skip="+z-z")


def seat(b, lod, x, y, yaw=0.0, L=1.4):
    """A plank bench."""
    if lod == 2:
        return
    with b.move(x, y, 0.05, yaw):
        if lod == "col":
            b.box((-L / 2, -0.14, 0), (L / 2, 0.14, 0.44), "concrete")
            return
        b.box((-L / 2, -0.14, 0.4), (L / 2, 0.14, 0.44), "planks", WOOD, grain=0, skip="" if lod == 0 else "-z")
        if lod == 0:
            for sx in (-1, 1):
                b.box((sx * (L / 2 - 0.15) - 0.02, -0.12, 0), (sx * (L / 2 - 0.15) + 0.02, 0.12, 0.4), "planks", WOOD, skip="+z-z")
            b.beam((-L / 2 + 0.15, 0, 0.2), (L / 2 - 0.15, 0, 0.2), 0.03, 0.07, "timber", skip="+z-z")


def cot(b, lod, rng, x, y, yaw=0.0):
    """A bed: a timber frame, a sack mattress, a folded blanket."""
    if lod == 2:
        return
    L, Wd, H = 1.9, 0.78, 0.36
    with b.move(x, y, 0.05, yaw):
        if lod == "col":
            b.box((-L / 2, -Wd / 2, 0), (L / 2, Wd / 2, H + 0.12), "concrete")
            return
        if lod == 0:
            for sx in (-1, 1):
                for sy in (-1, 1):
                    b.beam((sx * (L / 2 - 0.03), sy * (Wd / 2 - 0.03), 0), (sx * (L / 2 - 0.03), sy * (Wd / 2 - 0.03), H + (0.22 if sx < 0 else 0.04)), 0.055, 0.055, "timber", skip="-z")
                b.beam((sx * (L / 2 - 0.03), -Wd / 2 + 0.03, H - 0.05), (sx * (L / 2 - 0.03), Wd / 2 - 0.03, H - 0.05), 0.1, 0.03, "timber", skip="+z-z")
            for sy in (-1, 1):
                b.beam((-L / 2 + 0.03, sy * (Wd / 2 - 0.03), H - 0.05), (L / 2 - 0.03, sy * (Wd / 2 - 0.03), H - 0.05), 0.03, 0.1, "timber", skip="+z-z")
            b.box((-L / 2 + 0.05, -Wd / 2 + 0.04, H - 0.03), (L / 2 - 0.05, Wd / 2 - 0.04, H), "planks", WOOD, grain=0, skip="+z")
        # The mattress: a slab with its top edge pulled in.
        x0, x1, y0, y1, z0, z1, k = -L / 2 + 0.06, L / 2 - 0.06, -Wd / 2 + 0.05, Wd / 2 - 0.05, H, H + 0.11, 0.04
        cloth = P(0.1, rng.uniform(0.2, 0.45))
        lower = [(x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0)]
        upper = [(x0 + k, y0 + k, z1), (x1 - k, y0 + k, z1), (x1 - k, y1 - k, z1), (x0 + k, y1 - k, z1)]
        for i in range(4):
            j = (i + 1) % 4
            b.poly([lower[i], lower[j], upper[j], upper[i]], "burlap", cloth)
        b.poly(upper, "burlap", cloth, (1, 0, 0))
        if lod == 0:
            b.box((x1 - 0.5, y0 + 0.06, z1), (x1 - 0.1, y1 - 0.06, z1 + 0.05), "canvas", P(0.1, 0.3), skip="-z")


def shelves(b, lod, rng, x, y, yaw=0.0, L=1.4, H=1.7, levels=3, depth=0.32):
    """Boards on two uprights, against a wall (the wall is on +y of the unit), a few boxes on them."""
    if lod == 2:
        return
    with b.move(x, y, 0.05, yaw):
        if lod == "col":
            b.box((-L / 2, -depth, 0), (L / 2, 0, H), "concrete")
            return
        for sx in (-1, 1):
            b.box((sx * L / 2 - 0.015, -depth, 0), (sx * L / 2 + 0.015, 0, H), "planks", WOOD, skip="-z")
        for i in range(levels):
            z = H * (i + 1) / levels - 0.04
            b.box((-L / 2 + 0.015, -depth, z - 0.025), (L / 2 - 0.015, 0, z), "planks", WOOD, grain=0, skip="+x-x")
            if lod == 0 and i < levels - 1 or (lod == 0 and levels == 1):
                at = -L / 2 + 0.12
                while at < L / 2 - 0.3:
                    w, h = rng.uniform(0.16, 0.34), rng.uniform(0.12, 0.26)
                    if rng.random() < 0.7:
                        mat = rng.choice(["planks", "planks", "painted_metal", "painted_metal_red", "burlap"])
                        b.box((at, -depth + 0.04, z), (at + w, -0.05, z + h), mat, P(0.1, rng.uniform(0.1, 0.5)), skip="-z")
                    at += w + rng.uniform(0.04, 0.3)


def shack_small(lod):
    """A one-room tin shack: a bed, a shelf, a box to sit on."""
    def extras(b, lod, rng):
        cot(b, lod, rng, 0.45, 1.28)
        shelves(b, lod, rng, -1.5, 0.3, math.pi / 2, L=1.1, H=1.5)
        if lod != 2:
            crate(b, lod, rng, 0.9, -1.1, 0.05, 0.45, 0.3)

    return building(lod, 11, 3.2, 3.6, 2.45, 2.05, "mono", doors=[(0, 1.0, 0.85, 1.95, -1.9)], windows=[(1, 1.9, 1.0, 0.8, 0.7)], extras=extras)


def shack_long(lod):
    """A family's house: a table and benches, two beds at the far end, shelves."""
    def extras(b, lod, rng):
        table(b, lod, 0.9, 0.2, 0.06)
        seat(b, lod, 0.9, -0.45, 0.03)
        seat(b, lod, 0.95, 0.85, 0.1)
        cot(b, lod, rng, -2.35, 1.5)
        cot(b, lod, rng, -3.0, -0.6, math.pi / 2)
        shelves(b, lod, rng, 3.38, 0.9, -math.pi / 2, L=1.5)
        if lod != 2:
            drum(b, lod, rng, 3.0, -1.5, 0.05, tint=DRUM_TINTS[1])

    return building(lod, 23, 7.0, 4.0, 2.2, 3.05, "gable", extras=extras,
                    doors=[(0, 2.2, 0.9, 2.0, -1.1)], windows=[(0, 5.0, 1.0, 1.0, 0.75), (2, 1.8, 1.0, 0.9, 0.7), (2, 5.2, 1.0, 0.9, 0.7), (1, 2.0, 1.05, 0.8, 0.7)],
                    tints=TIN_TINTS + [P(0.0, 0.35, "tin_blue")] * 3)


def shack_plank(lod):
    """A workshop of boards: a wide doorway without a door, a lean-to roof."""
    def extras(b, lod, rng):
        table(b, lod, 0.6, 1.72, 0.0, L=2.4, Wd=0.7, H=0.9)   # the workbench, along the back wall
        shelves(b, lod, rng, 2.38, 0.2, -math.pi / 2, L=1.8, H=1.9, levels=4)
        if lod != 2:
            drum(b, lod, rng, -2.0, 1.6, 0.05, tint=DRUM_TINTS[4])
            drum(b, lod, rng, -2.05, 0.95, 0.05, tint=DRUM_TINTS[3])
            tyre(b, lod, rng, -1.9, -1.2, 0.05, yaw=0.4)
            crate(b, lod, rng, 1.7, -1.4, 0.05, 0.6, 0.2)

    return building(lod, 37, 5.0, 4.4, 2.9, 2.3, "mono", wall_mat="planks", doors=[(0, 2.1, 2.4, 2.3, None)], extras=extras,
                    windows=[(3, 2.2, 1.1, 1.0, 0.8)], tints=WOOD_TINTS, sheet_w=1.0, thickness=0.03)


def stall(lod):
    """A roadside shop: open front with a counter, an awning on poles."""
    W, D = 4.4, 2.8

    def extras(b, lod, rng):
        col = lod == "col"
        hw, hd = W / 2, D / 2
        shelves(b, lod, rng, -0.9, hd - 0.08, 0.0, L=2.2, H=1.9, levels=4)
        shelves(b, lod, rng, 1.35, hd - 0.08, 0.0, L=1.4, H=1.9, levels=4)
        if col:
            b.box((-hw, -hd - 0.05, 0), (hw - 1.0, -hd + 0.4, 0.95), "concrete")
            for x in (-hw + 0.1, hw - 0.1):
                b.box((x - 0.06, -hd - 1.56, 0), (x + 0.06, -hd - 1.44, 2.0), "concrete")
            return
        # Counter: a plank front and top across most of the opening.
        tint = WOOD
        if lod < 2:
            b.box((-hw, -hd - 0.02, 0), (hw - 1.0, -hd + 0.02, 0.92), "planks", tint)
            b.box((-hw, -hd - 0.12, 0.92), (hw - 1.0, -hd + 0.38, 0.97), "planks", grimy(tint, 1.05), grain=0)
        else:
            b.box((-hw, -hd - 0.02, -0.4), (hw - 1.0, -hd + 0.02, 0.95), "planks", tint, skip="+y-z")
        # Awning: faded cloth from the eave out to two poles.
        e = Vector((-hw - 0.1, -hd - 1.6, 1.95))
        cloth = P(0.08, 0.3, "canvas_tan")
        pts = [e, e + Vector((W + 0.2, 0, 0)), Vector((hw + 0.1, -hd - 0.05, 2.45)), Vector((-hw - 0.1, -hd - 0.05, 2.45))]
        if lod == 0:  # sagging between the poles: three strips
            for i in range(3):
                t0, t1 = i / 3, (i + 1) / 3
                sag0, sag1 = -0.12 * math.sin(math.pi * t0), -0.12 * math.sin(math.pi * t1)
                q = [lerp(pts[0], pts[1], t0) + Vector((0, 0, sag0)), lerp(pts[0], pts[1], t1) + Vector((0, 0, sag1)),
                     lerp(pts[3], pts[2], t1) + Vector((0, 0, sag1 * 0.4)), lerp(pts[3], pts[2], t0) + Vector((0, 0, sag0 * 0.4))]
                b.sheet(q, "canvas", cloth, grimy(cloth, 0.8), 0.008, (0, 1, 0.3))
        else:
            b.sheet(pts, "canvas", cloth, grimy(cloth, 0.8), 0.008 if lod == 1 else 0.0, (0, 1, 0.3))
        if lod < 2:
            for x in (-hw + 0.1, hw - 0.1):
                b.cyl((x, -hd - 1.5, 0), (x, -hd - 1.5, 2.0), 0.04, 6 if lod == 0 else 4, "timber", caps="")

    return building(lod, 41, W, D, 2.5, 2.1, "mono", windows=[(1, 1.4, 1.0, 0.8, 0.7)], open_walls=(0,), extras=extras)


def hall(lod):
    """The big house of the place: plastered mud brick, tall shuttered windows, a rusted gable roof."""
    W, D = 10.0, 6.0

    def extras(b, lod, rng):
        for x in (-1.4, 2.4):
            table(b, lod, x, -1.2, 0.02, L=2.6, Wd=0.85)
            seat(b, lod, x, -1.95, 0.0, L=2.4)
            seat(b, lod, x, -0.45, 0.03, L=2.4)
        table(b, lod, 3.9, 1.9, math.pi / 2, L=1.5)
        shelves(b, lod, rng, 1.0, D / 2 - 0.26, 0.0, L=2.0, H=2.0, levels=4)
        cot(b, lod, rng, -3.2, 2.2)
        if lod == "col":
            b.box((-W / 2 - 1.3, -0.9, -0.4), (-W / 2, 0.9, 0.05), "concrete")
            return
        if lod < 2:
            # A step at the door (left gable end).
            b.box((-W / 2 - 1.3, -0.9, -0.4), (-W / 2 - 0.04, 0.9, 0.05), "concrete", P(0.4), skip="-z+x")
        if lod == 0:
            # Shutters, folded back against the wall beside each window.
            for (wwall, c, z, ww, wh) in windows:
                y = -D / 2 if wwall == 0 else D / 2
                sgn = -1 if wwall == 0 else 1
                for side in (-1, 1):
                    x = (c - W / 2 if wwall == 0 else W / 2 - c) + side * (ww / 2 + ww / 4 + 0.02)
                    b.box((x - ww / 4, y + sgn * 0.0 - 0.0 if sgn > 0 else y - 0.035, z), (x + ww / 4, y + 0.035 if sgn > 0 else y, z + wh), "planks",
                          P(0.0, 0.35))

    windows = [(0, 2.0, 0.9, 0.8, 1.5), (0, 5.0, 0.9, 0.8, 1.5), (0, 8.0, 0.9, 0.8, 1.5), (2, 2.0, 0.9, 0.8, 1.5), (2, 5.0, 0.9, 0.8, 1.5), (2, 8.0, 0.9, 0.8, 1.5),
               (1, 3.0, 1.2, 0.9, 1.2)]
    return building(lod, 53, W, D, 3.3, 4.9, "gable", wall_mat="plaster", doors=[(3, 3.0, 1.3, 2.3, -2.2)], windows=windows,
                    tints=[P(0.0, 0.22)], thickness=0.24, overhang=0.45, extras=extras, door_tint=P(0.0, 0.35))


def shelter(lod):
    """Four poles and a tin roof, a reed screen along the back."""
    W, D = 4.0, 3.0
    col = lod == "col"
    b = Builder()
    rng = random.Random(61)
    hw, hd = W / 2, D / 2
    hf, hb = 2.5, 2.05
    for (x, y, h) in ((-hw + 0.1, -hd + 0.1, hf), (hw - 0.1, -hd + 0.1, hf), (hw - 0.1, hd - 0.1, hb), (-hw + 0.1, hd - 0.1, hb)):
        if col:
            b.box((x - 0.07, y - 0.07, -0.3), (x + 0.07, y + 0.07, h), "concrete")
        else:
            lean = (rng.uniform(-0.04, 0.04), rng.uniform(-0.04, 0.04))
            b.cyl((x + lean[0], y + lean[1], -0.4), (x, y, h), 0.06, [8, 5, 3][lod], "timber", r1=0.05, caps="")
    s = Vector((0, D, hb - hf)).normalized()
    e = Vector((-hw - 0.35, -hd, hf + 0.05)) - s * 0.35
    run = math.hypot(D, hb - hf) + 0.7
    if col:
        roof_collision(b, e, (1, 0, 0), W + 0.7, s, run)
        b.box((-hw, hd - 0.12, -0.3), (hw, hd - 0.02, 1.7), "concrete")
        return b
    roof(b, lod, rng, e, (1, 0, 0), W + 0.7, s, run, "tin_rust")
    if lod == 0:
        for y, h in ((-hd + 0.1, hf), (hd - 0.1, hb)):
            b.beam((-hw - 0.1, y, h), (hw + 0.1, y, h), 0.08, 0.08, "timber", skip="")
    reed_panel(b, lod, rng, (-hw + 0.1, hd - 0.07, 0), (1, 0), W - 0.2, 1.7)
    return b


def watchtower(lod):
    """A lookout: a plank deck on four leaning poles, sandbags at the rail, a small roof."""
    col = lod == "col"
    b = Builder()
    rng = random.Random(71)
    deck, half, foot = 3.6, 1.25, 1.6
    segs = [8, 5, 3][lod] if not col else 4
    for sx in (-1, 1):
        for sy in (-1, 1):
            p0, p1 = (sx * foot, sy * foot, -0.4), (sx * (half - 0.1), sy * (half - 0.1), deck + 2.15)
            if col:
                b.cyl(p0, p1, 0.1, 4, "concrete", caps="")
            else:
                b.cyl(p0, p1, 0.085, segs, "timber", r1=0.06, caps="")
    if col:
        b.box((-half, -half, deck - 0.1), (half, half, deck), "concrete")
        for (x0, y0, x1, y1) in ((-half, -half, half, -half + 0.1), (-half, half - 0.1, half, half), (-half, -half, -half + 0.1, half), (half - 0.1, -half + 0.9, half, half)):
            b.box((x0, y0, deck), (x1, y1, deck + 1.0), "concrete")
        roof_collision(b, (-half - 0.4, -half - 0.4, deck + 2.25), (1, 0, 0), 2 * half + 0.8, Vector((0, 1, -0.12)).normalized(), 2 * half + 0.85)
        b.box((half - 0.05, -half, 0), (half + 0.35, -half + 0.6, deck), "concrete")  # the ladder: climbable
        return b
    # Deck and its bearers.
    b.box((-half, -half, deck - 0.05), (half, half, deck), "planks", WOOD, grain=1, skip="" if lod < 2 else "-z")
    if lod == 0:
        for y in (-half + 0.1, half - 0.1):
            b.beam((-half - 0.15, y, deck - 0.11), (half + 0.15, y, deck - 0.11), 0.09, 0.12, "timber")
        # Cross braces between the legs on each side.
        for i in range(4):
            a = math.pi / 2 * i
            m = Matrix.Rotation(a, 4, "Z")
            with b.at(m):
                b.beam((-foot + 0.15, -foot + 0.1, 0.35), (half - 0.25, -half - 0.05, deck - 0.3), 0.07, 0.03, "timber", grimy(CLEAN, 0.85))
                b.beam((foot - 0.15, -foot + 0.1, 0.35), (-half + 0.25, -half - 0.05, deck - 0.3), 0.07, 0.03, "timber", grimy(CLEAN, 0.85))
    # Rail: tin sheets on three sides and half the fourth (the ladder side stays open).
    sides = [((-half, -half), (1, 0), 2 * half), ((half, half), (-1, 0), 2 * half), ((-half, half), (0, -1), 2 * half), ((half, -half + 0.9), (0, 1), 2 * half - 0.9)]
    for i, (p, d, length) in enumerate(sides):
        wall(b, lod, random.Random(710 + i), (p[0], p[1], deck), d, length, Top((0, 0.95), (length, 0.95)), "tin", (), 0.02, 0.8, TIN_TINTS,
             base=0.0, patches=False)
    # Sandbags on the front rail.
    if lod < 2:
        for i in range(3):
            sandbag(b, lod, rng, -half + 0.45 + i * 0.8, -half + 0.02, deck + 0.95 + 0.09, 0.0)
    # Roof.
    s = Vector((0, 1, -0.12)).normalized()
    roof(b, lod, rng, (-half - 0.4, -half - 0.4, deck + 2.25), (1, 0, 0), 2 * half + 0.8, s, 2 * half + 0.85, "tin_rust", purlins=False)
    # Ladder.
    if lod < 2:
        for y in (-half + 0.1, -half + 0.55):
            b.beam((half + 0.3, y, -0.2), (half + 0.04, y, deck + 0.9), 0.05, 0.05, "timber", skip="-z")
        if lod == 0:
            for k in range(11):
                t = (k + 1) / 12
                x, z = lerp(half + 0.3, half + 0.04, t), lerp(-0.2, deck + 0.9, t)
                b.beam((x, -half + 0.08, z), (x, -half + 0.57, z), 0.04, 0.03, "timber", skip="+z-z")
    return b


# =============================================================================
# Fences
# =============================================================================

def reed_panel(b, lod, rng, p, d, length, height):
    """A screen of reeds from p along d: at LOD0 its top edge is ragged (strips of different heights)."""
    d = Vector((d[0], d[1], 0))
    p = Vector(p)
    strips = max(1, int(length / 0.25)) if lod == 0 else (max(1, int(length / 1.5)) if lod == 1 else 1)
    hs = [height + rng.uniform(-0.12, 0.08) for _ in range(strips + 1)]
    u0 = rng.random()
    for i in range(strips):
        a, c = length * i / strips, length * (i + 1) / strips
        h0, h1 = (hs[i], hs[i + 1]) if lod < 2 else (height, height)
        if lod == 0:  # each strip steps: no shared top corner
            h0 = h1 = hs[i]
        pts = [p + d * a + Vector((0, 0, -0.1)), p + d * c + Vector((0, 0, -0.1)), p + d * c + Vector((0, 0, h1)), p + d * a + Vector((0, 0, h0))]
        b.sheet(pts, "reeds", CLEAN, grimy(CLEAN, 0.8), 0.03 if lod < 2 else 0.0, None, (u0, 0.0))
        if lod == 2:
            b.poly(list(reversed(pts)), "reeds", grimy(CLEAN, 0.8), None, (u0, 0.0), flip_u=True)


def fence_reed(lod):
    """3 m of reed screen between posts. Posts at both ends: panels placed end to end share them visually."""
    b = Builder()
    rng = random.Random(81)
    L, H = 3.0, 1.75
    if lod == "col":
        b.box((-L / 2, -0.06, -0.3), (L / 2, 0.06, H), "concrete")
        return b
    reed_panel(b, lod, rng, (-L / 2, 0.0, 0), (1, 0), L, H)
    if lod < 2:
        for x in (-L / 2 + 0.05, 0.0, L / 2 - 0.05):
            b.cyl((x, 0.07, -0.4), (x + rng.uniform(-0.03, 0.03), 0.07, H + rng.uniform(0.05, 0.25)), 0.045, 6 if lod == 0 else 4, "timber", r1=0.035,
                  caps="+" if lod == 0 else "")
    if lod == 0:
        for z in (0.45, 1.3):
            b.beam((-L / 2, 0.045, z), (L / 2, 0.045, z + rng.uniform(-0.04, 0.04)), 0.04, 0.03, "timber", skip="+z-z")
    return b


def fence_tin(lod):
    """3 m of corrugated sheets nailed to a rail: a yard wall."""
    b = Builder()
    rng = random.Random(83)
    L = 3.0
    if lod == "col":
        b.box((-L / 2, -0.06, -0.3), (L / 2, 0.06, 1.9), "concrete")
        return b
    # Sheets of different heights: each its own "wall".
    x = -L / 2
    i = 0
    while x < L / 2 - 0.05:
        w = min(rng.uniform(0.7, 0.95), L / 2 - x)
        if L / 2 - (x + w) < 0.3:
            w = L / 2 - x
        h = rng.uniform(1.75, 2.1)
        tilt = rng.uniform(-0.03, 0.03)
        tint = rng.choice(TIN_TINTS)
        off = rng.uniform(0.0, 0.015)
        uv = (rng.random(), rng.random())
        if lod == 0:
            pts = [(x, -off, -0.1), (x + w + 0.03, -off, -0.1), (x + w + 0.03, -off, h + tilt), (x, -off, h - tilt)]
            b.sheet(pts, "tin", tint, grimy(tint, 0.8), 0.012, None, uv)
        elif lod == 1:
            b.sheet([(x, 0, -0.1), (x + w, 0, -0.1), (x + w, 0, h), (x, 0, h)], "tin", tint, grimy(tint, 0.8), 0.012)
        x += w
        i += 1
    if lod == 2:
        pts = [(-L / 2, 0, -0.3), (L / 2, 0, -0.3), (L / 2, 0, 1.9), (-L / 2, 0, 1.9)]
        b.poly(pts, "tin", P(0.0, 0.35))
        b.poly(list(reversed(pts)), "tin", P(0.2, 0.35), flip_u=True)
        return b
    for px in (-L / 2 + 0.08, L / 2 - 0.08):
        b.box((px - 0.04, 0.012, -0.4), (px + 0.04, 0.09, 1.85), "timber", grimy(CLEAN, 0.85), skip="-z")
    if lod == 0:
        for z in (0.5, 1.5):
            b.beam((-L / 2, 0.035, z), (L / 2, 0.035, z), 0.045, 0.07, "timber", grimy(CLEAN, 0.85), skip="+z-z")
    return b


# =============================================================================
# Props
# =============================================================================

def sandbag(b, lod, rng, x, y, z, yaw, length=0.72, width=0.36, height=0.2, tint=None):
    """One filled bag, lying along its local x, centred at (x, y, z)."""
    tint = tint or P((1.0 - rng.uniform(0.75, 1.0)) * 1.4, rng.uniform(0.0, 0.5))
    n, m = (8, 4) if lod == 0 else (6, 3)
    e = 0.55  # < 1: boxier than an ellipsoid
    _, tu, tv = TILE_METRES["burlap"]
    uo = (rng.random(), rng.random())
    sag = rng.uniform(0.9, 1.08)

    def sp(c):
        return math.copysign(abs(c) ** e, c)

    with b.at(Matrix.Translation((x, y, z)) @ Matrix.Rotation(yaw + rng.uniform(-0.08, 0.08), 4, "Z")):
        rings = []
        for j in range(1, m):
            lat = -math.pi / 2 + math.pi * j / m
            ring = []
            for i in range(n):
                lon = 2 * math.pi * i / n
                px = length / 2 * sp(math.cos(lat)) * sp(math.cos(lon))
                py = width / 2 * sp(math.cos(lat)) * sp(math.sin(lon))
                pz = height / 2 * sp(math.sin(lat)) * sag
                ring.append((b.vert((px, py, pz))[0], (px / tu + uo[0], (py + pz) / tv + uo[1])))
            rings.append(ring)
        bottom = (b.vert((0, 0, -height / 2 * sag))[0], uo)
        top = (b.vert((0, 0, height / 2 * sag))[0], uo)
        for i in range(n):
            j = (i + 1) % n
            b.face([bottom[0], rings[0][j][0], rings[0][i][0]], [bottom[1], rings[0][j][1], rings[0][i][1]], grimy(tint, 0.7), "burlap", True)
            b.face([top[0], rings[-1][i][0], rings[-1][j][0]], [top[1], rings[-1][i][1], rings[-1][j][1]], tint, "burlap", True)
            for k in range(len(rings) - 1):
                r0, r1 = rings[k], rings[k + 1]
                b.face([r0[i][0], r0[j][0], r1[j][0], r1[i][0]], [r0[i][1], r0[j][1], r1[j][1], r1[i][1]], grimy(tint, 0.85 + 0.15 * k / max(1, len(rings) - 2)),
                       "burlap", True)


def sandbag_rows(lod, seed, rows, length, corner=False):
    """Bags laid in courses like bricks. `rows`: bags per course, bottom first. LOD2: one block."""
    b = Builder(dirt=0.25)
    rng = random.Random(seed)
    bag_l, bag_w, bag_h = 0.72, 0.36, 0.19
    legs = [((0, 0), 0.0, length)] if not corner else [((0, 0), 0.0, length), ((-bag_w / 2, -bag_w / 2), math.pi / 2, length)]
    for (origin, yaw, leg_len) in legs:
        with b.move(origin[0], origin[1], 0, yaw):
            if lod == "col" or lod == 2:
                top = len(rows) * bag_h * 0.92
                widest = max(rows) * bag_l * 0.94
                x0 = (leg_len - widest) / 2 if not corner else 0.0
                if lod == "col":
                    b.box((x0, -bag_w / 2, -0.2), (x0 + widest, bag_w / 2, top), "concrete")
                else:
                    narrow = min(rows) * bag_l * 0.94
                    xn = x0 + (widest - narrow) / 2 if not corner else 0.0
                    pts_b = [(x0, -bag_w / 2, -0.15), (x0 + widest, -bag_w / 2, -0.15), (x0 + widest, bag_w / 2, -0.15), (x0, bag_w / 2, -0.15)]
                    pts_t = [(xn, -bag_w / 2.3, top), (xn + narrow, -bag_w / 2.3, top), (xn + narrow, bag_w / 2.3, top), (xn, bag_w / 2.3, top)]
                    for i in range(4):
                        j = (i + 1) % 4
                        b.poly([pts_b[i], pts_b[j], pts_t[j], pts_t[i]], "burlap", P(0.3, 0.25))
                    b.poly(pts_t, "burlap", P(0.15, 0.25))
                continue
            for r, count in enumerate(rows):
                step = bag_l * 0.94
                x0 = (leg_len - count * step) / 2 + step / 2 if not corner else step / 2 + (step / 2 if r % 2 else 0.0)
                for i in range(count):
                    sandbag(b, lod, rng, x0 + i * step + rng.uniform(-0.03, 0.03), rng.uniform(-0.03, 0.03), bag_h / 2 + r * bag_h * 0.92, 0.0, bag_l, bag_w, bag_h)
    return b


def sandbag_wall(lod):
    return sandbag_rows(lod, 91, [4, 3, 4, 3], 2.75)


def sandbag_low(lod):
    return sandbag_rows(lod, 92, [3, 2], 2.1)


def sandbag_corner(lod):
    return sandbag_rows(lod, 93, [3, 3, 3], 2.1, corner=True)


def barrier(lod):
    """A concrete road barrier, 2 m."""
    b = Builder(dirt=0.3)
    L = 2.0
    if lod == "col":
        b.box((-L / 2, -0.3, -0.2), (L / 2, 0.3, 0.3), "concrete")
        b.box((-L / 2, -0.12, 0.3), (L / 2, 0.12, 0.82), "concrete")
        return b
    profiles = {
        0: [(0.31, -0.15), (0.31, 0.08), (0.17, 0.30), (0.10, 0.78), (0.085, 0.82)],
        1: [(0.31, -0.15), (0.31, 0.08), (0.17, 0.30), (0.09, 0.82)],
        2: [(0.31, -0.15), (0.20, 0.25), (0.09, 0.82)],
    }[lod]
    tint = P(0.1, 0.3)
    right = [(y, z) for (y, z) in profiles]
    left = [(-y, z) for (y, z) in reversed(profiles)]
    outline = right + left  # counter-clockwise seen from +x
    for i in range(len(outline) - 1):
        (y0, z0), (y1, z1) = outline[i], outline[i + 1]
        b.poly([(L / 2, y0, z0), (-L / 2, y0, z0), (-L / 2, y1, z1), (L / 2, y1, z1)], "concrete", tint, (1, 0, 0) if abs(z1 - z0) < 0.02 else None)
    b.poly([(L / 2, y, z) for (y, z) in outline], "concrete", grimy(tint, 0.92))
    b.poly([(-L / 2, y, z) for (y, z) in reversed(outline)], "concrete", grimy(tint, 0.92))
    return b


def drum(b, lod, rng, x, y, z=0.0, tint=None, lying=False, yaw=0.0):
    """A 200 l oil drum: 0.58 m across, 0.88 m tall."""
    tint = tint or rng.choice(DRUM_TINTS)
    r, h = 0.29, 0.88
    m = Matrix.Translation((x, y, z)) @ Matrix.Rotation(yaw, 4, "Z")
    if lying:
        m = m @ Matrix.Translation((0, 0, r)) @ Matrix.Rotation(math.pi / 2, 4, "Y") @ Matrix.Translation((0, 0, -h / 2))
    with b.at(m):
        if lod == "col":
            b.cyl((0, 0, 0), (0, 0, h), r, 8, "concrete")
            return
        segs = [20, 10, 6][lod]
        spin = rng.randrange(segs)
        with b.at(Matrix.Rotation(2 * math.pi * spin / segs, 4, "Z")):
            if lod == 0:
                # Rolled rims top and bottom, the lid sunk between them.
                hoops = []
                for z in (h * 0.34, h * 0.66):  # the two rolling hoops pressed into the side
                    hoops += [(r, z - 0.022), (r + 0.009, z - 0.008), (r + 0.009, z + 0.008), (r, z + 0.022)]
                b.lathe([(r - 0.012, 0.0), (r + 0.006, 0.012), (r, 0.03), *hoops, (r, h - 0.03), (r + 0.006, h - 0.012), (r - 0.012, h), (r - 0.02, h - 0.018)], segs,
                        "painted_metal", tint, around=1, v_scale=1.0)
                b.disc(r - 0.02, h - 0.018, segs, "painted_metal", grimy(tint, 0.9))
                b.disc(r - 0.012, 0.0, segs, "painted_metal", grimy(tint, 0.6), up=False)
                b.cyl((r * 0.6, 0, h - 0.018), (r * 0.6, 0, h - 0.004), 0.035, 6, "painted_metal", grimy(tint, 0.7), caps="+", around=1)
            else:
                b.lathe([(r, 0.0), (r, h)], segs, "painted_metal", tint, around=1, v_scale=1.0)
                b.disc(r, h, segs, "painted_metal", grimy(tint, 0.9))
                if lying:
                    b.disc(r, 0.0, segs, "painted_metal", grimy(tint, 0.6), up=False)


def oil_drum(lod):
    b = Builder(dirt=0.4)
    drum(b, lod, random.Random(101), 0, 0, tint=DRUM_TINTS[0])
    return b


def oil_drums(lod):
    """Three standing drums and one on its side."""
    b = Builder(dirt=0.4)
    rng = random.Random(103)
    drum(b, lod, rng, -0.32, 0.0, tint=DRUM_TINTS[1])
    drum(b, lod, rng, 0.32, 0.06, tint=DRUM_TINTS[0])
    drum(b, lod, rng, 0.02, 0.58, tint=DRUM_TINTS[4])
    drum(b, lod, rng, 1.25, 0.15, tint=DRUM_TINTS[2], lying=True, yaw=0.5)
    return b


def tyre(b, lod, rng, x, y, z, tilt=0.0, yaw=0.0, r=0.34, width=0.21):
    """A car tyre lying flat (axis up), bottom at z."""
    ri = r * 0.58
    with b.at(Matrix.Translation((x, y, z)) @ Matrix.Rotation(yaw, 4, "Z") @ Matrix.Rotation(tilt, 4, "X")):
        if lod == "col":
            b.cyl((0, 0, 0), (0, 0, width), r, 8, "concrete")
            return
        w = width
        if lod == 0:
            prof = [(ri, w * 0.2), (ri + 0.03, 0.0), (r - 0.05, 0.0), (r, w * 0.22), (r, w * 0.78), (r - 0.05, w), (ri + 0.03, w), (ri, w * 0.8)]
            b.lathe(prof, 14, "rubber", CLEAN, around=4, v_scale=1.0, close=True)
        elif lod == 1:
            prof = [(ri, 0.0), (r - 0.03, 0.0), (r, w * 0.5), (r - 0.03, w), (ri, w)]
            b.lathe(prof, 9, "rubber", CLEAN, around=4, v_scale=1.0, close=True)
        else:
            b.lathe([(r, 0.0), (r, w)], 6, "rubber", grimy(CLEAN, 0.9), around=4, v_scale=0.5)
            b.lathe([(r, w), (ri, w)], 6, "rubber", grimy(CLEAN, 0.9), around=4, v_scale=0.3)


def tyre_single(lod):
    b = Builder(dirt=0.5)
    tyre(b, lod, random.Random(111), 0, 0, 0)
    return b


def tyre_stack(lod):
    """Four tyres stacked, one leaning against them."""
    b = Builder(dirt=0.4)
    rng = random.Random(113)
    for i in range(4):
        tyre(b, lod, rng, rng.uniform(-0.03, 0.03), rng.uniform(-0.03, 0.03), i * 0.21, yaw=rng.uniform(0, 6.28))
    if lod == "col":
        return b
    with b.at(Matrix.Translation((0.52, 0.0, 0.33)) @ Matrix.Rotation(math.radians(72), 4, "Y")):
        tyre(b, lod, rng, 0, 0, -0.105)
    return b


def crate(b, lod, rng, x, y, z, size=0.8, yaw=0.0, tint=None):
    tint = tint or rng.choice(WOOD_TINTS)
    s = size
    with b.at(Matrix.Translation((x, y, z)) @ Matrix.Rotation(yaw, 4, "Z")):
        if lod == "col":
            b.box((-s / 2, -s / 2, 0), (s / 2, s / 2, s), "concrete")
            return
        uo = (rng.random(), rng.random())
        b.box((-s / 2, -s / 2, 0), (s / 2, s / 2, s), "planks", tint, skip="-z" if lod else "", uv_off=uo)
        if lod == 0:  # battens around every face's edge
            t, w = 0.025, 0.08
            dark = grimy(tint, 0.82)
            for sx in (-1, 1):
                for sy in (-1, 1):
                    b.box((sx * s / 2 - (t if sx < 0 else -0.0) - (0 if sx < 0 else 0), sy * s / 2 - w / 2 - sy * w / 2, 0), (sx * s / 2 + (t if sx > 0 else 0), sy * s / 2 + w / 2 - sy * w / 2, s), "planks", dark)
                    b.box((sx * s / 2 - w / 2 - sx * w / 2, sy * s / 2 - (t if sy < 0 else 0), 0), (sx * s / 2 + w / 2 - sx * w / 2, sy * s / 2 + (t if sy > 0 else 0), s), "planks", dark)
            for zc in (w / 2, s - w / 2):
                for sx in (-1, 1):
                    b.box((sx * s / 2 - (t if sx < 0 else 0), -s / 2 + w, zc - w / 2), (sx * s / 2 + (t if sx > 0 else 0), s / 2 - w, zc + w / 2), "planks", dark, grain=1, skip="+y-y")
                for sy in (-1, 1):
                    b.box((-s / 2 + w, sy * s / 2 - (t if sy < 0 else 0), zc - w / 2), (s / 2 - w, sy * s / 2 + (t if sy > 0 else 0), zc + w / 2), "planks", dark, grain=0, skip="+x-x")


def crate_single(lod):
    b = Builder(dirt=0.35)
    crate(b, lod, random.Random(121), 0, 0, 0)
    return b


def crate_stack(lod):
    b = Builder(dirt=0.35)
    rng = random.Random(123)
    crate(b, lod, rng, -0.45, 0.0, 0, 0.8, 0.05)
    crate(b, lod, rng, 0.42, 0.06, 0, 0.8, -0.12)
    crate(b, lod, rng, -0.05, 0.02, 0.8, 0.7, 0.3)
    crate(b, lod, rng, 1.2, -0.2, 0, 0.55, 0.7)
    return b


def signpost(lod):
    """A post with hand-painted boards pointing down the roads."""
    b = Builder(dirt=0.3)
    rng = random.Random(131)
    if lod == "col":
        b.box((-0.07, -0.07, -0.3), (0.07, 0.07, 2.6), "concrete")
        return b
    b.cyl((0, 0, -0.5), (0.03, 0.02, 2.65), 0.06, [8, 5, 3][lod], "timber", r1=0.045, caps="+" if lod == 0 else "")
    boards = [(2.35, 0.3, 1.0, P(0.0, 0.2)), (2.08, -1.9, 0.85, P(0.1, 0.45)), (1.82, 1.2, 0.9, P(0.0, 0.3)), (1.56, 2.6, 0.7, P(0.2, 0.15))]
    for (z, yaw, length, tint) in boards:
        with b.at(Matrix.Translation((0.015, 0.01, z)) @ Matrix.Rotation(yaw, 4, "Z") @ Matrix.Rotation(rng.uniform(-0.06, 0.06), 4, "Y")):
            if lod == 0:  # pointed end
                for (y, flip) in ((0.065, False), (0.065 + 0.022, True)):
                    pts = [(-0.15, y, -0.09), (length - 0.12, y, -0.09), (length, y, 0.0), (length - 0.12, y, 0.09), (-0.15, y, 0.09)]
                    b.poly(pts if flip else list(reversed(pts)), "planks", tint if not flip else grimy(tint, 0.8), (1, 0, 0))
                b.poly([(-0.15, 0.065, 0.09), (length - 0.12, 0.065, 0.09), (length - 0.12, 0.087, 0.09), (-0.15, 0.087, 0.09)], "planks", grimy(tint, 0.8), (1, 0, 0))
            elif lod == 1:
                b.box((-0.15, 0.065, -0.09), (length, 0.087, 0.09), "planks", tint, grain=0, skip="+z-z+x-x")
            else:
                pts = [(-0.15, 0.07, -0.09), (length, 0.07, -0.09), (length, 0.07, 0.09), (-0.15, 0.07, 0.09)]
                b.poly(pts, "planks", tint, (1, 0, 0))
                b.poly(list(reversed(pts)), "planks", tint, (1, 0, 0))
    return b


def utility_pole(lod):
    """A leaning timber pole with a cross-arm: 7.5 m."""
    b = Builder(dirt=0.3)
    if lod == "col":
        b.box((-0.1, -0.1, -0.3), (0.1, 0.1, 7.5), "concrete")
        return b
    top = Vector((0.12, 0.05, 7.5))
    b.cyl((0, 0, -0.6), top, 0.11, [8, 6, 4][lod], "timber", r1=0.075, caps="+" if lod == 0 else "")
    arm = Vector((0.11, 0.045, 6.9))
    if lod < 2:
        b.beam(arm + Vector((-0.9, 0.1, 0)), arm + Vector((0.9, 0.1, 0)), 0.09, 0.09, "timber", grimy(CLEAN, 0.85))
    else:
        b.beam(arm + Vector((-0.9, 0.1, 0)), arm + Vector((0.9, 0.1, 0)), 0.09, 0.09, "timber", grimy(CLEAN, 0.85), skip="+z-z")
    if lod == 0:
        for x in (-0.8, -0.3, 0.3, 0.8):
            b.cyl(arm + Vector((x, 0.1, 0.045)), arm + Vector((x, 0.1, 0.17)), 0.028, 6, "concrete", CLEAN, r1=0.02, caps="+")
        b.beam(arm + Vector((-0.55, 0.06, 0.0)), Vector((0.07, 0.07, 6.3)), 0.04, 0.025, "timber", grimy(CLEAN, 0.8))
        b.beam(arm + Vector((0.55, 0.06, 0.0)), Vector((0.07, 0.07, 6.3)), 0.04, 0.025, "timber", grimy(CLEAN, 0.8))
    return b


def water_tank(lod):
    """A corrugated tank on a timber stand, with a pipe down."""
    b = Builder(dirt=0.3)
    rng = random.Random(141)
    stand, r, h = 2.0, 0.95, 1.6
    if lod == "col":
        for sx in (-1, 1):
            for sy in (-1, 1):
                b.box((sx * 0.85 - 0.08, sy * 0.85 - 0.08, -0.3), (sx * 0.85 + 0.08, sy * 0.85 + 0.08, stand), "concrete")
        b.box((-1.0, -1.0, stand - 0.12), (1.0, 1.0, stand), "concrete")
        b.cyl((0, 0, stand), (0, 0, stand + h), r, 8, "concrete")
        return b
    segs = [16, 10, 6][lod]
    for sx in (-1, 1):
        for sy in (-1, 1):
            b.cyl((sx * 0.95, sy * 0.95, -0.4), (sx * 0.85, sy * 0.85, stand - 0.1), 0.075, [8, 5, 3][lod], "timber", r1=0.065, caps="")
    b.box((-1.05, -1.05, stand - 0.05), (1.05, 1.05, stand), "planks", WOOD, grain=0, skip="" if lod == 0 else "-z")
    if lod == 0:
        for y in (-0.85, 0.85):
            b.beam((-1.1, y, stand - 0.11), (1.1, y, stand - 0.11), 0.09, 0.12, "timber")
        for i in range(4):
            with b.at(Matrix.Rotation(math.pi / 2 * i, 4, "Z")):
                b.beam((-0.93, -0.96, 0.25), (0.87, -0.9, stand - 0.3), 0.07, 0.03, "timber", grimy(CLEAN, 0.85))
    # The tank: ridges run around it, so the tin's U goes up the side.
    _, tu, tv = TILE_METRES["tin"]
    tint = P(0.0, 0.4)
    ring0 = [(math.cos(2 * math.pi * i / segs) * r, math.sin(2 * math.pi * i / segs) * r) for i in range(segs)]
    circ = 2 * math.pi * r
    for i in range(segs):
        j = (i + 1) % segs
        v0, v1 = circ * i / segs / tv, circ * (i + 1) / segs / tv
        i0, _ = b.vert((*ring0[i], stand))
        i1, _ = b.vert((*ring0[j], stand))
        i2, _ = b.vert((*ring0[j], stand + h))
        i3, _ = b.vert((*ring0[i], stand + h))
        b.face([i0, i1, i2, i3], [(0, v0), (0, v1), (h / tu, v1), (h / tu, v0)], tint, "tin", True)
    b.cyl((0, 0, stand + h), (0, 0, stand + h + 0.28), r + 0.04, segs, "tin_rust", P(0.2, 0.4), r1=0.02, caps="", around=2)
    if lod < 2:
        b.cyl((r + 0.03, 0, stand + 0.15), (r + 0.03, 0, 0.3), 0.03, 6 if lod == 0 else 4, "painted_metal", P(0.0, 0.7), caps="", around=1)
    return b


def market_table(lod):
    """A trestle table under a cloth shade."""
    b = Builder(dirt=0.3)
    rng = random.Random(151)
    L, Wd, H = 2.0, 0.8, 0.8
    if lod == "col":
        b.box((-L / 2, -Wd / 2, 0), (L / 2, Wd / 2, H), "concrete")
        for sx in (-1, 1):
            for sy in (-1, 1):
                b.box((sx * 1.15 - 0.04, sy * 0.75 - 0.04, 0), (sx * 1.15 + 0.04, sy * 0.75 + 0.04, 2.0), "concrete")
        return b
    b.box((-L / 2, -Wd / 2, H - 0.04), (L / 2, Wd / 2, H), "planks", WOOD, grain=0, skip="" if lod == 0 else "-z")
    if lod < 2:
        for sx in (-1, 1):
            for sy in (-1, 1):
                b.beam((sx * (L / 2 - 0.12), sy * (Wd / 2 + 0.05), 0), (sx * (L / 2 - 0.2), sy * (Wd / 2 - 0.2), H - 0.04), 0.06, 0.05, "timber", skip="+z-z")
    else:
        b.box((-L / 2 + 0.1, -Wd / 2 + 0.1, 0), (L / 2 - 0.1, Wd / 2 - 0.1, H - 0.04), "planks", P(0.5), skip="+z-z")
    # Shade: cloth on four thin poles, lower at the back.
    cloth = P(0.08, 0.25)
    corners = [(-1.15, -0.75, 2.05), (1.15, -0.75, 2.05), (1.15, 0.75, 1.8), (-1.15, 0.75, 1.8)]
    if lod == 0:
        mid = Vector((0, 0, 1.85))
        for i in range(4):
            j = (i + 1) % 4
            b.sheet([corners[i], corners[j], mid], "canvas", cloth, grimy(cloth, 0.8), 0.006, (0, 1, 0))
    else:
        b.sheet(corners, "canvas", cloth, grimy(cloth, 0.8), 0.006 if lod == 1 else 0.0, (0, 1, 0))
    if lod < 2:
        for (x, y, z) in corners:
            b.cyl((x, y, 0), (x, y, z), 0.025, 5 if lod == 0 else 3, "timber", caps="")
    return b


def bench(lod):
    """A plank on two blocks."""
    b = Builder(dirt=0.35)
    if lod == "col":
        b.box((-0.9, -0.16, 0), (0.9, 0.16, 0.45), "concrete")
        return b
    b.box((-0.9, -0.15, 0.4), (0.9, 0.15, 0.45), "planks", WOOD, grain=0, skip="" if lod == 0 else "-z")
    for x in (-0.65, 0.65):
        if lod < 2:
            b.box((x - 0.12, -0.14, -0.1), (x + 0.12, 0.14, 0.4), "concrete", P(0.2, 0.2), skip="+z-z")
    return b


# Enterable buildings: the room, for the PROBE marker (the engine's
# AmbientProbe: interior ambient light instead of the open sky's).
#   name: (W, D, eave (front), ridge, roof kind as building() takes them, relative brightness)
# =============================================================================
# Hero buildings: modelled part by part rather than through building(). Masonry
# walls painted in bands, joinery in flaking paint, a veranda, a roller door.
# =============================================================================

GREEN, BLUE = "planks_green", "planks_blue"
STEEL = P(0.0, 0.45)


def masonry(b, lod, seed, p, d, length, top, openings, thickness, bands):
    """A thick wall (see wall()) painted in horizontal bands, bottom to top:
    (height the band ends at or None for the wall's top, material, paint)."""
    if lod == "col":
        wall_collision(b, p, d, length, top, openings, max(0.14, thickness))
        return
    base = 0.0
    for i, (z, mat, paint) in enumerate(bands):
        hi = 1e9 if z is None else z
        opens = [(s0, s1, max(z0, base), min(z1, hi)) for (s0, s1, z0, z1) in openings if min(z1, hi) > max(z0, base) + 1e-4]
        band_top = top if z is None else (lambda s, z=z: z)
        wall(b, lod, random.Random(seed * 13 + i), p, d, length, band_top, mat, opens, thickness, 0.0, [paint], base)
        base = hi


def slab(b, lod, x0, y0, x1, y1, z0, z1, top_mat="floor", side_mat="concrete", paint=P(0.12)):
    """A floor slab: sides, and a top in tiles about a metre across at the near
    level (for the baked occlusion: dark along the walls standing on it)."""
    if lod == "col":
        b.box((x0, y0, z0), (x1, y1, z1), "concrete")
        return
    b.box((x0, y0, z0), (x1, y1, z1), side_mat, paint, skip="-z+z")
    nx, ny = (max(2, round((x1 - x0) / 1.1)), max(2, round((y1 - y0) / 1.1))) if lod == 0 else (1, 1)
    xs = [lerp(x0, x1, i / nx) for i in range(nx + 1)]
    ys = [lerp(y0, y1, i / ny) for i in range(ny + 1)]
    for i in range(nx):
        for j in range(ny):
            b.poly([(xs[i], ys[j], z1), (xs[i + 1], ys[j], z1), (xs[i + 1], ys[j + 1], z1), (xs[i], ys[j + 1], z1)], top_mat, paint, (0, 1, 0))


def ramp(b, lod, x0, x1, y_top, y_foot, z_top, z_foot, mat="concrete", paint=P(0.35)):
    """A wedge from the edge (y_top, z_top) down to (y_foot, z_foot): an apron, or the collision of a flight of steps."""
    sgn = 1 if y_top > y_foot else -1
    top = [(x0, y_foot, z_foot), (x1, y_foot, z_foot), (x1, y_top, z_top), (x0, y_top, z_top)]
    b.poly(top if sgn > 0 else list(reversed(top)), mat, paint, (0, 1, 0))
    for x, flip in ((x0, sgn < 0), (x1, sgn > 0)):
        side = [(x, y_foot, z_foot), (x, y_top, z_top), (x, y_top, z_foot - 0.3), (x, y_foot, z_foot - 0.3)]
        b.poly(side if flip else list(reversed(side)), mat, paint)


def bars(b, p, d, s0, s1, z0, z1, inset, spacing=0.13):
    """Round steel bars in a window opening of a wall (see wall()), `inset` behind its face, a flat across their middle."""
    d = Vector((d[0], d[1], 0.0))
    o = Vector(p) - Vector((d.y, -d.x, 0.0)) * inset
    count = max(1, round((s1 - s0) / spacing) - 1)
    for i in range(count):
        s = lerp(s0, s1, (i + 1) / (count + 1))
        b.cyl(o + d * s + Vector((0, 0, z0)), o + d * s + Vector((0, 0, z1)), 0.008, 4, "painted_metal", STEEL, caps="", smooth=False)
    z = (z0 + z1) / 2
    b.beam(o + d * s0 + Vector((0, 0, z)), o + d * s1 + Vector((0, 0, z)), 0.03, 0.006, "painted_metal", STEEL, skip="+z-z")


def shutter_pair(b, lod, p, d, s0, s1, z0, z1, mat, rng, paint=P(0.0, 0.3)):
    """Two plank shutters folded back against the wall either side of a window (see wall())."""
    d = Vector((d[0], d[1], 0.0))
    n = Vector((d.y, -d.x, 0.0))
    w = (s1 - s0) / 2 - 0.01
    door_leaf(b, lod, Vector(p) + d * (s0 - 0.03) + n * 0.035 + Vector((0, 0, z0 - 0.03)), d, w, z1 - z0, -(math.pi - rng.uniform(0.06, 0.3)), paint, mat)
    door_leaf(b, lod, Vector(p) + d * (s1 + 0.03) + n * 0.035 + Vector((0, 0, z0 - 0.03)), -d, w, z1 - z0, math.pi - rng.uniform(0.06, 0.3), paint, mat)


def gable_roof(b, lod, seed, W, D, eave, ridge, ov, roof_mat="tin_rust", fascia=GREEN):
    """A gable roof over a W x D block (ridge along x), with its timbers at the
    near level and barge boards along the gable ends."""
    hw, hd = W / 2, D / 2
    run = math.hypot(hd, ridge - eave)
    rrng = random.Random(seed)
    for side in (-1, 1):
        s = Vector((0, -side * hd, ridge - eave)).normalized()
        e = Vector((-hw - ov, side * hd, eave + 0.03)) - s * ov
        if lod == "col":
            roof_collision(b, e, (1, 0, 0), W + 2 * ov, s, run + ov)
            continue
        roof(b, lod, rrng, e, (1, 0, 0), W + 2 * ov, s, run + ov, roof_mat)
        if lod == 0:
            rafters(b, e, (1, 0, 0), W + 2 * ov, s, run + ov)
        if lod < 2:  # barge boards, and the ridge cap: a folded strip
            for x in (-hw - ov - 0.02, hw + ov + 0.02):
                b.beam(e + Vector((x - e.x, 0, -0.07)), e + Vector((x - e.x, 0, -0.07)) + s * (run + ov), 0.025, 0.17, fascia, P(0.05, 0.35), roll=0.0)
            sd = Vector((0, side * hd, -(ridge - eave))).normalized()
            p0, p1 = Vector((-hw - ov - 0.03, 0, ridge + 0.075)), Vector((hw + ov + 0.03, 0, ridge + 0.075))
            pts = [p0, p1, p1 + sd * 0.24, p0 + sd * 0.24] if side < 0 else [p1, p0, p0 + sd * 0.24, p1 + sd * 0.24]
            b.poly(pts, roof_mat, P(0.15, 0.55), sd)
    if lod == 0:  # ties across at the eaves, a post up to the ridge, struts
        fc = grimy(CLEAN, 0.85)
        count = max(1, round(W / 2.4) - 1)
        for i in range(count):
            x = -hw + W * (i + 1) / (count + 1)
            b.beam((x, -hd + 0.02, eave - 0.06), (x, hd - 0.02, eave - 0.06), 0.06, 0.12, "timber", fc, roll=math.pi / 2)
            b.beam((x, 0, eave), (x, 0, ridge - 0.12), 0.06, 0.06, "timber", fc, skip="+z-z")
            for side in (-1, 1):
                b.beam((x, side * 0.06, eave + 0.02), (x, side * hd * 0.55, lerp(eave, ridge, 0.45) - 0.14), 0.05, 0.05, "timber", fc, skip="+z-z")


def railing(b, lod, p0, p1, height=0.95):
    """A timber balustrade between two points on a floor: two rails, slats between them at the near level."""
    p0, p1 = Vector(p0), Vector(p1)
    d = p1 - p0
    yaw = math.atan2(d.y, d.x)
    if lod == "col":
        with b.at(Matrix.Translation(p0) @ Matrix.Rotation(yaw, 4, "Z")):
            b.box((0, -0.04, 0), (d.length, 0.04, height), "concrete")
        return
    if lod == 2:
        return
    up = Vector((0, 0, 1))
    b.beam(p0 + up * height, p1 + up * height, 0.05, 0.08, "timber", WOOD, skip="+z-z", roll=yaw + math.pi / 2)
    b.beam(p0 + up * 0.14, p1 + up * 0.14, 0.05, 0.05, "timber", WOOD, skip="+z-z", roll=yaw)
    if lod == 0:
        count = max(1, round(d.length / 0.17) - 1)
        for i in range(count):
            q = p0.lerp(p1, (i + 1) / (count + 1))
            b.beam(q + up * 0.16, q + up * (height - 0.025), 0.07, 0.02, GREEN, P(0.05, 0.3), skip="+z-z", roll=yaw)


STORE_LIFT = 0.45  # the trading store's floor stands this far above the ground, on a plinth


def trading_store(lod):
    """The trading store: plastered masonry, lime-white over an oxide-red dado,
    green joinery. A shop with a counter and a store room behind a partition,
    under a rusted gable roof; a deep veranda on posts across the front, up
    three steps, with a serving hatch, a bench and a rain drum under the gutter."""
    col = lod == "col"
    b = Builder()
    b.stack = [Matrix.Translation((0, 0, STORE_LIFT))]
    rng = random.Random(71)
    W, D, T = 9.0, 5.6, 0.24
    hw, hd = W / 2, D / 2
    eave, ridge = 2.95, 4.15
    VD = 2.5                      # veranda depth
    vy = -hd - VD                 # its front edge
    ground = -STORE_LIFT
    bands = [(1.05, "plaster_red", P(0.05, 0.3)), (None, "plaster", P(0.0, 0.22))]
    flat = Top((0, eave), (W, eave))
    gable = Top((0, eave), (hd, ridge), (D, eave))
    door = (2.65, 3.95, 0.0, 2.15)                 # the double door
    hatch = (4.9, 6.5, 1.05, 2.1)                  # the serving hatch
    vent = (hd - 0.3, hd + 0.3, 3.3, 3.68)         # in each gable
    opens = [
        [(0.8, 1.7, 1.05, 2.15), door, hatch],
        [(1.2, 2.1, 1.05, 2.0), vent],
        [(0.6, 1.5, 0.0, 2.05), (7.0, 7.9, 1.3, 2.05)],
        [(2.3, 3.3, 1.05, 2.15), vent],
    ]
    corners = [(-hw, -hd), (hw, -hd), (hw, hd), (-hw, hd)]
    dirs = [(1, 0), (0, 1), (-1, 0), (0, -1)]
    lengths = [W, D, W, D]
    tops = [flat, gable, flat, gable]
    joinery = P(0.05, 0.3)
    for w in range(4):
        p, d = (*corners[w], 0), dirs[w]
        dv, nv = Vector((d[0], d[1], 0)), Vector((d[1], -d[0], 0))
        masonry(b, lod, 71 + w, p, d, lengths[w], tops[w], opens[w], T, bands)
        if col or lod == 2:
            continue
        wrng = random.Random(710 + w)
        for o in opens[w]:
            (s0, s1, z0, z1) = o
            if o is vent:
                if lod == 0:  # louvres
                    for k in range(4):
                        z = lerp(z0, z1, (k + 0.5) / 4)
                        q = Vector(p) - nv * (T / 2)
                        b.beam(q + dv * s0 + Vector((0, 0, z)), q + dv * s1 + Vector((0, 0, z)), 0.012, 0.11, GREEN, joinery, skip="+z-z",
                               roll=math.atan2(d[1], d[0]) + 0.7)
                continue
            if lod == 0:
                frame(b, p, d, s0, s1, z0, z1, depth=T + 0.04, sill=z0 > 0.1, inset=T / 2, col=joinery, mat=GREEN)
            if z0 > 0.1 and o is not hatch:
                if lod == 0:
                    bars(b, p, d, s0, s1, z0, z1, T * 0.6)
                shutter_pair(b, lod, p, d, s0, s1, z0, z1, GREEN, wrng, joinery)
        if w == 0:  # the double door, both leaves opened onto the veranda
            hinge = Vector(p) - nv * (T * 0.5)
            half = (door[1] - door[0]) / 2
            door_leaf(b, lod, hinge + dv * door[0], d, half, door[3] - 0.02, -1.75, joinery, GREEN)
            door_leaf(b, lod, hinge + dv * door[1], (-d[0], -d[1]), half, door[3] - 0.02, 1.2, joinery, GREEN)
        if w == 2:
            door_leaf(b, lod, Vector(p) - nv * (T * 0.5) + dv * 0.6, d, 0.9, 2.03, -0.35, joinery, GREEN)

    gable_roof(b, lod, 77, W, D, eave, ridge, 0.38)

    # --- floors: the plinth course, the shop floor, the veranda ----------------
    if col:
        b.box((-hw - 0.25, vy, ground - 0.3), (hw + 0.25, hd, 0.05), "concrete")
    else:
        b.box((-hw - 0.06, -hd - 0.06, ground - 0.3), (hw + 0.06, hd + 0.06, 0.0), "concrete", P(0.12), skip="-z" if lod < 2 else "-z-y")
        if lod < 2:
            slab(b, lod, -hw + T, -hd + T, hw - T, hd - T, -0.1, 0.05)
        slab(b, lod, -hw - 0.25, vy, hw + 0.25, -hd - 0.06, ground - 0.3, 0.05)
    # Steps up to the door.
    sx0, sx1 = -2.25, -0.15
    if col:
        ramp(b, lod, sx0, sx1, vy, vy - 1.0, 0.05, ground + 0.02)
    else:
        for i in range(2 if lod < 2 else 1):
            top = 0.05 - 0.15 * (i + 1) if lod < 2 else -0.15
            depth = 0.32 * (i + 1) if lod < 2 else 0.6
            b.box((sx0, vy - depth, ground - 0.3), (sx1, vy - depth + (0.32 if lod < 2 else 0.6), top), "concrete", P(0.15), skip="-z+y")

    # --- the veranda: posts, plate, lean-to roof, balustrade -------------------
    posts = [-hw - 0.12, sx0 - 0.1, sx1 + 0.1, 2.2, hw + 0.12]
    py = vy + 0.1
    low, high = 2.3, 2.82
    s = Vector((0, VD + 0.25, high - low)).normalized()
    e = Vector((-hw - 0.4, vy - 0.25, low + 0.03))
    run = math.hypot(VD + 0.25, high - low)
    if col:
        roof_collision(b, e, (1, 0, 0), W + 0.8, s, run)
        for x in posts:
            b.box((x - 0.07, py - 0.07, 0), (x + 0.07, py + 0.07, low), "concrete")
    else:
        roof(b, lod, random.Random(79), e, (1, 0, 0), W + 0.8, s, run, "tin_rust", purlins=lod == 0)
        if lod == 0:
            rafters(b, e, (1, 0, 0), W + 0.8, s, run, spacing=0.9)
            b.beam((-hw - 0.3, -hd - 0.04, high - 0.2), (hw + 0.3, -hd - 0.04, high - 0.2), 0.06, 0.12, "timber", WOOD, roll=math.pi / 2)
        plate = low - 0.09
        if lod < 2:
            b.beam((-hw - 0.35, py, plate), (hw + 0.35, py, plate), 0.09, 0.14, "timber", WOOD, roll=math.pi / 2)
            # The gutter and its downpipe into a drum.
            b.beam((-hw - 0.4, vy - 0.33, low - 0.06), (hw + 0.4, vy - 0.33, low - 0.06), 0.1, 0.07, "painted_metal", STEEL)
            b.cyl((hw + 0.3, vy - 0.33, low - 0.08), (hw + 0.3, vy - 0.33, ground + 1.0), 0.035, 6 if lod == 0 else 4, "painted_metal", STEEL, caps="")
        for x in posts:
            if lod == 2:
                b.box((x - 0.05, py - 0.05, 0.05), (x + 0.05, py + 0.05, plate), "timber", WOOD, skip="+z-z")
                continue
            b.beam((x, py, 0.05), (x, py, plate - 0.07), 0.11, 0.11, "timber", WOOD, skip="+z-z")
            b.box((x - 0.09, py - 0.09, 0.05), (x + 0.09, py + 0.09, 0.2), "concrete", P(0.3), skip="-z")   # a cast footing
            if lod == 0:
                for side in (-1, 1):  # knee braces up to the plate
                    if -hw - 0.4 < x + side * 0.4 < hw + 0.4:
                        b.beam((x + side * 0.05, py, plate - 0.5), (x + side * 0.42, py, plate - 0.08), 0.05, 0.05, "timber", WOOD)
        # The sign over the eave: a painted sheet in a timber frame, strutted back to the roof.
        if lod < 2:
            sx, sw, sz = -1.2, 3.4, low + 0.12
            b.sheet([(sx - sw / 2, vy - 0.2, sz), (sx + sw / 2, vy - 0.2, sz), (sx + sw / 2, vy - 0.2, sz + 0.75), (sx - sw / 2, vy - 0.2, sz + 0.75)],
                    "painted_metal_red", P(0.0, 0.35), None, 0.012)
            if lod == 0:
                for z in (sz, sz + 0.75):
                    b.beam((sx - sw / 2 - 0.03, vy - 0.19, z), (sx + sw / 2 + 0.03, vy - 0.19, z), 0.05, 0.05, "timber", WOOD)
                for x in (sx - sw / 2, sx + sw / 2):
                    b.beam((x, vy - 0.19, sz), (x, vy - 0.19, sz + 0.75), 0.05, 0.05, "timber", WOOD, skip="+z-z")
                    b.beam((x, vy - 0.16, sz + 0.7), (x, vy + 0.75, low + 0.24), 0.04, 0.04, "timber", WOOD)
        else:
            b.poly([(-2.9, vy - 0.2, low + 0.12), (0.5, vy - 0.2, low + 0.12), (0.5, vy - 0.2, low + 0.87), (-2.9, vy - 0.2, low + 0.87)], "painted_metal_red", P(0.0, 0.35))
    for x0, x1 in zip(posts, posts[1:]):
        if abs(x0 - (sx0 - 0.1)) > 0.01:  # not across the steps
            railing(b, lod, (x0, py, 0.05), (x1, py, 0.05))
    for x in (posts[0], posts[-1]):
        railing(b, lod, (x, py, 0.05), (x, -hd - 0.02, 0.05))

    # --- on the veranda ---------------------------------------------------------
    seat(b, lod, -3.25, -hd - 0.24, 0.0, L=1.5)
    if lod != 2:
        crate(b, lod, rng, 3.75, -hd - 0.5, 0.05, 0.62, 0.15)
        crate(b, lod, rng, 3.7, -hd - 0.48, 0.67, 0.45, 0.6)
        crate(b, lod, rng, 3.0, -hd - 0.42, 0.05, 0.5, -0.1)
        drum(b, lod, rng, hw + 0.3, vy - 0.33, ground, tint=DRUM_TINTS[1])
    # The hatch: a shelf on brackets outside, a flap propped open above it.
    hx0, hx1 = -hw + hatch[0], -hw + hatch[1]
    if col:
        b.box((hx0, -hd - 0.3, hatch[2] - 0.05), (hx1, -hd, hatch[2]), "concrete")
    elif lod < 2:
        b.box((hx0 - 0.05, -hd - 0.3, hatch[2] - 0.04), (hx1 + 0.05, -hd + T, hatch[2]), "planks", WOOD, grain=0)
        hinge = Vector((0, -hd - 0.03, hatch[3]))
        out = Vector((0, -math.sin(1.15), -math.cos(1.15))) * (hatch[3] - hatch[2])
        b.sheet([Vector((hx0, 0, 0)) + hinge + out, Vector((hx1, 0, 0)) + hinge + out, Vector((hx1, 0, 0)) + hinge, Vector((hx0, 0, 0)) + hinge],
                GREEN, joinery, grimy(joinery, 0.8), 0.03)
        if lod == 0:
            for x in (hx0 + 0.1, hx1 - 0.1):
                b.beam((x, -hd - 0.26, hatch[2]), Vector((x, 0, 0)) + hinge + out * 0.9, 0.03, 0.03, "timber", WOOD)
                b.beam((x, -hd - 0.02, hatch[2] - 0.34), (x, -hd - 0.27, hatch[2] - 0.05), 0.04, 0.04, "timber", WOOD)

    # --- inside: the partition, the counter and shelves, the store room --------
    px = 2.4
    part = [(3.1, 4.0, 0.0, 2.05)]
    if col:
        wall_collision(b, (px, -hd + T, 0), (0, 1), D - 2 * T, lambda s: eave, part, 0.14)
        b.box((-2.3, 1.2, 0.05), (px - 0.14, 1.66, 1.03), "concrete")
    elif lod < 2:
        wall(b, lod, random.Random(73), (px, -hd + T, 0), (0, 1), D - 2 * T, lambda s: eave, "plaster", part, 0.14, 0.0, [P(0.0, 0.25)])
        if lod == 0:
            frame(b, (px, -hd + T, 0), (0, 1), 3.1, 4.0, 0.0, 2.05, depth=0.18, sill=False, inset=0.07, col=joinery, mat=GREEN)
        # The counter: a boarded front, a thick top.
        b.box((-2.3, 1.2, 0.05), (px - 0.14, 1.235, 1.0), GREEN, joinery, skip="-z+z")
        b.box((-2.3, 1.235, 0.05), (-2.265, 1.62, 1.0), GREEN, joinery, skip="-z+z-y")
        b.box((-2.36, 1.12, 1.0), (px - 0.14, 1.68, 1.045), "planks", WOOD, grain=0)
        if lod == 0:
            b.box((-2.26, 1.24, 0.5), (px - 0.15, 1.6, 0.53), "planks", WOOD, grain=0, skip="-x+x")  # a shelf under it
    shelves(b, lod, rng, -1.05, hd - T - 0.02, 0.0, L=2.2, H=2.0, levels=4)
    shelves(b, lod, rng, 1.2, hd - T - 0.02, 0.0, L=2.1, H=2.0, levels=4)
    table(b, lod, -3.45, -0.7, math.pi / 2, L=1.3, Wd=0.7)
    seat(b, lod, -2.85, -0.7, math.pi / 2, L=1.2)
    shelves(b, lod, rng, hw - T - 0.02, 1.2, -math.pi / 2, L=1.8, H=1.9, levels=4)
    if lod != 2:
        crate(b, lod, rng, 3.0, -1.9, 0.05, 0.7, 0.2)
        crate(b, lod, rng, 3.75, -2.0, 0.05, 0.55, -0.3)
        crate(b, lod, rng, 3.05, -1.85, 0.75, 0.5, 0.5)
        drum(b, lod, rng, 2.95, 0.2, 0.05, tint=DRUM_TINTS[3])
    return b


def garage(lod):
    """The garage: ochre-painted brick under a mono-pitch roof that carries
    forward as a canopy. A vehicle bay behind a half-raised roller door, a
    side door, steel windows; a hoist beam, a bench and shelves inside; a tin
    lean-to on poles along the right-hand side."""
    col = lod == "col"
    b = Builder()
    rng = random.Random(83)
    W, D, T = 8.4, 6.4, 0.22
    hw, hd = W / 2, D / 2
    front, back = 4.0, 3.25
    bands = [(0.9, "brick_ochre", P(0.2, 0.55)), (None, "brick_ochre", P(0.0, 0.2))]
    bay = (0.7, 4.3, 0.0, 3.1)
    side_door = (5.6, 6.5, 0.0, 2.1)
    lean_door = (3.6, 4.6, 0.0, 2.15)
    opens = [
        [bay, side_door, (5.5, 6.6, 2.5, 3.05)],
        [lean_door],
        [(3.2, 5.0, 1.9, 2.6)],
        [(1.2, 2.6, 1.5, 2.6), (3.8, 5.2, 1.5, 2.6)],
    ]
    corners = [(-hw, -hd), (hw, -hd), (hw, hd), (-hw, hd)]
    dirs = [(1, 0), (0, 1), (-1, 0), (0, -1)]
    lengths = [W, D, W, D]
    tops = [Top((0, front), (W, front)), Top((0, front), (D, back)), Top((0, back), (W, back)), Top((0, back), (D, front))]
    joinery = P(0.05, 0.35)
    for w in range(4):
        p, d = (*corners[w], 0), dirs[w]
        dv, nv = Vector((d[0], d[1], 0)), Vector((d[1], -d[0], 0))
        masonry(b, lod, 83 + w, p, d, lengths[w], tops[w], opens[w], T, bands)
        if col or lod == 2:
            continue
        for o in opens[w]:
            (s0, s1, z0, z1) = o
            if o is bay or o is lean_door:
                continue
            if lod == 0:
                frame(b, p, d, s0, s1, z0, z1, depth=T + 0.04, sill=z0 > 0.1, inset=T / 2, col=joinery, mat=BLUE)
                if z0 > 0.1:
                    bars(b, p, d, s0, s1, z0, z1, T * 0.5, spacing=0.16)
        if w == 0:
            door_leaf(b, lod, Vector(p) - nv * (T * 0.5) + dv * side_door[0], d, 0.9, side_door[3] - 0.02, -1.3, joinery, BLUE)

    # The bay: a steel lintel, the roller door half up in its guides, the roll in a housing inside.
    x0, x1 = -hw + bay[0], -hw + bay[1]
    if not col:
        b.box((x0 - 0.25, -hd - 0.025, bay[3] - 0.04), (x1 + 0.25, -hd + T + 0.025, bay[3] + 0.2), "painted_metal", STEEL, grain=0, skip="" if lod < 2 else "-z+y")
        if lod < 2:
            ys = -hd + 0.05
            b.sheet([(x0, ys, 2.15), (x1, ys, 2.15), (x1, ys, bay[3] - 0.03), (x0, ys, bay[3] - 0.03)], "shutter", P(0.05, 0.3), None, 0.02)
            b.box((x0, ys - 0.03, 2.09), (x1, ys + 0.01, 2.15), "painted_metal", STEEL, grain=0)
            for x in (x0, x1 - 0.05):
                b.box((x, ys - 0.045, 0.05), (x + 0.05, ys + 0.025, bay[3] - 0.04), "painted_metal", STEEL, skip="-z+z")
            b.box((x0 - 0.1, -hd + T, bay[3] - 0.1), (x1 + 0.1, -hd + T + 0.36, bay[3] + 0.3), "painted_metal", STEEL, grain=0, skip="-y")
            # A sign panel over the bay.
            b.box((x0 + 0.4, -hd - 0.03, bay[3] + 0.3), (x1 - 0.4, -hd, bay[3] + 0.78), "painted_metal_blue", P(0.0, 0.3), grain=0, skip="+y")

    # --- the roof: low at the back, carried 0.7 m past the front wall -----------
    s = Vector((0, -D, front - back)).normalized()
    run = math.hypot(D, front - back)
    e = Vector((-hw - 0.3, hd, back + 0.03)) - s * 0.3
    if col:
        roof_collision(b, e, (1, 0, 0), W + 0.6, s, run + 1.0)
    else:
        roof(b, lod, random.Random(89), e, (1, 0, 0), W + 0.6, s, run + 1.0, "tin_rust")
        if lod == 0:
            rafters(b, e, (1, 0, 0), W + 0.6, s, run + 1.0, spacing=0.8)
        if lod < 2:
            tip = e + s * (run + 1.0) + Vector((0, 0, -0.08))
            b.beam(tip, tip + Vector((W + 0.6, 0, 0)), 0.025, 0.18, BLUE, joinery, roll=0.0)
            if lod == 0:  # brackets under the canopy
                for x in (-hw + 0.3, -hw + bay[1] + 0.6, hw - 0.3):
                    b.beam((x, -hd - 0.02, front - 0.75), (x, -hd - 0.62, front + 0.02), 0.06, 0.06, "timber", WOOD)

    # --- floor, apron ------------------------------------------------------------
    if col:
        b.box((-hw, -hd, -0.4), (hw, hd, 0.05), "concrete")
    else:
        b.box((-hw - 0.05, -hd - 0.05, -0.4), (hw + 0.05, hd + 0.05, 0.0), "concrete", P(0.4), skip="-z")
        if lod < 2:
            slab(b, lod, -hw + T, -hd, hw - T, hd - T, -0.1, 0.05, paint=P(0.35, 0.0))
    ramp(b, lod, x0 - 0.15, x1 + 0.15, -hd - 0.05, -hd - 1.7, 0.05, -0.08, "concrete" if col else "floor", P(0.5))

    # --- inside ------------------------------------------------------------------
    table(b, lod, -1.6, hd - T - 0.4, 0.0, L=2.6, Wd=0.7, H=0.9)   # the bench, along the back wall
    shelves(b, lod, rng, 2.7, hd - T - 0.02, 0.0, L=2.0, H=2.0, levels=4)
    if lod != 2:
        drum(b, lod, rng, hw - T - 0.4, hd - T - 0.4, 0.05, tint=DRUM_TINTS[0])
        drum(b, lod, rng, hw - T - 1.05, hd - T - 0.38, 0.05, tint=DRUM_TINTS[4])
        drum(b, lod, rng, hw - T - 0.42, hd - T - 1.05, 0.05, tint=DRUM_TINTS[1])
        for i in range(3):
            tyre(b, lod, rng, 3.3 + rng.uniform(-0.03, 0.03), -2.4, 0.05 + i * 0.21, yaw=rng.uniform(0, 6.28))
    if not col and lod < 2:
        # The hoist: a steel beam from wall to wall over the bay, a chain block hanging from it.
        hz = 3.05
        b.box((-hw + T - 0.02, 0.3, hz), (hw - T + 0.02, 0.42, hz + 0.2), "painted_metal", STEEL, grain=0, skip="-x+x")
        if lod == 0:
            hx = (x0 + x1) / 2
            b.box((hx - 0.09, 0.28, hz - 0.2), (hx + 0.09, 0.44, hz), "painted_metal_red", P(0.0, 0.3))
            b.cyl((hx, 0.36, hz - 0.2), (hx, 0.36, 1.95), 0.012, 4, "painted_metal", STEEL, caps="", smooth=False)
            b.cyl((hx + 0.05, 0.36, hz - 0.2), (hx + 0.05, 0.36, 2.35), 0.012, 4, "painted_metal", STEEL, caps="", smooth=False)
            b.box((hx - 0.03, 0.33, 1.85), (hx + 0.03, 0.39, 1.95), "painted_metal", STEEL)

    # --- the lean-to along the right-hand wall -------------------------------------
    lx0, lx1, ly0, ly1 = hw, hw + 3.2, -1.7, hd
    high, low = 3.0, 2.42
    ls = Vector((-(lx1 - lx0) - 0.25, 0, high - low)).normalized()
    le = Vector((lx1 + 0.25, ly0 - 0.2, low + 0.03))
    lrun = math.hypot(lx1 - lx0 + 0.25, high - low)
    back_top = Top((0, low), (lx1 - lx0, high))
    poles = [ly0 + 0.1, (ly0 + ly1) / 2, ly1 - 0.1]
    if col:
        roof_collision(b, le, (0, 1, 0), ly1 - ly0 + 0.4, ls, lrun)
        wall_collision(b, (lx1, ly1, 0), (-1, 0), lx1 - lx0, back_top, (), 0.14)
        for y in poles:
            b.box((lx1 - 0.17, y - 0.07, -0.3), (lx1 - 0.03, y + 0.07, low), "concrete")
        b.box((lx0, ly0, -0.3), (lx1, ly1, 0.03), "concrete")
    else:
        roof(b, lod, random.Random(97), le, (0, 1, 0), ly1 - ly0 + 0.4, ls, lrun, "tin_rust", purlins=lod == 0)
        wall(b, lod, random.Random(101), (lx1, ly1, 0), (-1, 0), lx1 - lx0, back_top, "tin", (), 0.02, 0.8, TIN_TINTS, -0.3 if lod == 2 else 0.0)
        if lod == 0:
            rafters(b, le, (0, 1, 0), ly1 - ly0 + 0.4, ls, lrun, spacing=0.95)
            studs(b, (lx1, ly1, 0), (-1, 0), lx1 - lx0, back_top, (), 0.02)
            b.beam((lx0 + 0.04, ly0, high - 0.18), (lx0 + 0.04, ly1, high - 0.18), 0.06, 0.12, "timber", WOOD)
        for y in poles:
            if lod == 2:
                b.box((lx1 - 0.15, y - 0.05, -0.3), (lx1 - 0.05, y + 0.05, low), "timber", WOOD, skip="+z-z")
            else:
                lean = rng.uniform(-0.04, 0.04)
                b.cyl((lx1 - 0.1 + lean, y, -0.4), (lx1 - 0.1, y, low - 0.06), 0.065, 8 if lod == 0 else 5, "timber", r1=0.055, caps="")
        if lod < 2:
            b.beam((lx1 - 0.1, ly0 - 0.1, low - 0.02), (lx1 - 0.1, ly1 + 0.1, low - 0.02), 0.09, 0.09, "timber", WOOD)
            b.box((lx0, ly0, -0.3), (lx1 + 0.1, ly1, 0.03), "concrete", P(0.5), skip="-z-x")
    with b.move(0, 0, -0.02):
        table(b, lod, lx0 + 1.5, ly1 - 0.5, 0.0, L=2.2, Wd=0.7, H=0.88)
        if lod != 2:
            drum(b, lod, rng, lx1 - 0.55, 1.6, 0.05, tint=DRUM_TINTS[2])
            drum(b, lod, rng, lx1 - 0.6, 0.9, 0.05, tint=DRUM_TINTS[3])
            drum(b, lod, rng, lx1 - 0.9, -0.2, 0.34, tint=DRUM_TINTS[4], lying=True, yaw=0.3)
            for i in range(4):
                tyre(b, lod, rng, lx0 + 0.55 + rng.uniform(-0.03, 0.03), -1.0 + rng.uniform(-0.03, 0.03), 0.05 + i * 0.21, yaw=rng.uniform(0, 6.28))
            crate(b, lod, rng, lx0 + 0.6, 0.3, 0.05, 0.7, 0.1)
    return b


ROOMS = {
    "shack_small": (3.2, 3.6, 2.45, 2.05, "mono", 0.4),
    "shack_long": (7.0, 4.0, 2.2, 3.05, "gable", 0.4),
    "shack_plank": (5.0, 4.4, 2.9, 2.3, "mono", 0.55),   # a wide open doorway
    "stall": (4.4, 2.8, 2.5, 2.1, "mono", 0.7),          # open front
    "hall": (10.0, 6.0, 3.3, 4.9, "gable", 0.4),
    "trading_store": (9.0, 5.6, 2.95, 4.15, "gable", 0.45, STORE_LIFT),   # (its floor is raised)
    "garage": (8.4, 6.4, 4.0, 3.25, "mono", 0.6),                         # the bay stands half open
}

# name -> (builder, title, kind, footprint for the EXCL marker (x, y[, centre x, centre y]) or None)
PIECES = [
    ("trading_store", trading_store, "Trading store", "building", (10.2, 9.6, 0.0, -1.5)),
    ("garage", garage, "Garage", "building", (12.4, 8.6, 1.7, -0.7)),
    ("shack_small", shack_small, "Tin shack (small)", "building", (3.6, 4.0)),
    ("shack_long", shack_long, "Tin house (gable)", "building", (7.4, 4.4)),
    ("shack_plank", shack_plank, "Plank workshop", "building", (5.4, 4.8)),
    ("stall", stall, "Roadside stall", "building", (4.8, 3.2)),
    ("hall", hall, "Plastered hall", "building", (10.6, 6.6)),
    ("shelter", shelter, "Open shelter", "building", None),
    ("watchtower", watchtower, "Watchtower", "building", None),
    ("fence_reed", fence_reed, "Reed fence", "fence", None),
    ("fence_tin", fence_tin, "Tin fence", "fence", None),
    ("sandbag_wall", sandbag_wall, "Sandbag wall", "prop", None),
    ("sandbag_low", sandbag_low, "Sandbag wall (low)", "prop", None),
    ("sandbag_corner", sandbag_corner, "Sandbag corner", "prop", None),
    ("barrier", barrier, "Concrete barrier", "prop", None),
    ("oil_drum", oil_drum, "Oil drum", "prop", None),
    ("oil_drums", oil_drums, "Oil drums", "prop", None),
    ("tyre", tyre_single, "Tyre", "prop", None),
    ("tyre_stack", tyre_stack, "Tyre stack", "prop", None),
    ("crate", crate_single, "Crate", "prop", None),
    ("crate_stack", crate_stack, "Crate stack", "prop", None),
    ("signpost", signpost, "Signpost", "prop", None),
    ("utility_pole", utility_pole, "Utility pole", "prop", None),
    ("water_tank", water_tank, "Water tank", "prop", None),
    ("market_table", market_table, "Market table", "prop", None),
    ("bench", bench, "Bench", "prop", None),
]

# Small props are worth their full detail only close up: they switch at a
# smaller size on screen than the engine's defaults (0.2, 0.06).
PROP_LOD_SCREEN_SIZE = (0.11, 0.035)


# =============================================================================
# Blender scene, export
# =============================================================================

# Per material, what its VE Painted layers are: the wear layer (an overlay
# texture or a plain colour, and its roughness) and the strengths of the
# vertex-painted dirt and wear. Dirt is the same red dust on everything.
#   name: (wear texture or None, wear colour (linear), wear roughness, dirt strength, wear strength, metallic factor)
RUST = ("rust", (0.5, 0.4, 0.36), 0.9)
STAIN = (None, (0.05, 0.04, 0.03), 0.95)
PAINTED = {
    "tin": (*RUST, 1.0, 1.0, 0.55),
    "tin_rust": ("rust", (0.3, 0.24, 0.22), 0.95, 1.0, 0.9, 0.55),
    "tin_blue": (*RUST, 1.0, 1.0, 0.2),
    "planks": (*STAIN, 1.0, 0.8, 0.0),
    "timber": (*STAIN, 1.0, 0.8, 0.0),
    "plaster": ("brick", (1.0, 1.0, 1.0), 0.9, 1.0, 1.0, 0.0),
    "burlap": (None, (0.16, 0.13, 0.09), 0.95, 1.0, 0.8, 0.0),
    "concrete": (None, (0.12, 0.11, 0.1), 0.95, 1.0, 0.8, 0.0),
    "painted_metal": (*RUST, 1.0, 1.0, 0.3),
    "painted_metal_blue": (*RUST, 1.0, 1.0, 0.3),
    "painted_metal_red": (*RUST, 1.0, 1.0, 0.3),
    "reeds": (*STAIN, 1.0, 0.7, 0.0),
    "canvas": (None, (0.2, 0.16, 0.11), 0.95, 1.0, 0.8, 0.0),
    "canvas_tan": (None, (0.2, 0.16, 0.11), 0.95, 1.0, 0.8, 0.0),
    "rubber": (None, (0.2, 0.19, 0.17), 0.95, 1.0, 0.7, 0.0),
    "plaster_red": ("brick", (1.0, 1.0, 1.0), 0.9, 1.0, 1.0, 0.0),
    "brick_ochre": ("brick", (0.8, 0.74, 0.7), 0.9, 1.0, 0.8, 0.0),
    "planks_green": (*STAIN, 1.0, 0.7, 0.0),
    "planks_blue": (*STAIN, 1.0, 0.7, 0.0),
    "shutter": (*RUST, 1.0, 1.0, 0.35),
    "floor": (None, (0.06, 0.05, 0.045), 0.6, 1.0, 0.8, 0.0),
}
DIRT_COLOR = (0.62, 0.58, 0.55)   # tints the dirt overlay (linear)
GRUNGE = os.path.join(ASSETS, "textures", "grime", "grime_patches_mask.png")
OVERLAY_SCALE = 0.55             # repeats per metre of the dirt / wear / grunge overlays (world space)


def texture_file(name, kind):
    """The file of one map of a texture set (photographed sets are JPEGs, generated ones PNGs)."""
    name = SHARED_MAPS.get(name, name) if kind != "albedo" else name
    for ext in (".jpg", ".png"):
        path = os.path.join(TEXTURES, f"{name}_{kind}{ext}")
        if os.path.isfile(path):
            return path
    raise FileNotFoundError(f"{name}_{kind}: run make_textures.py first")


def make_materials():
    """A VE Painted material per texture set (the engine's standard_painted.frag
    as a Blender node group: tools/blender/ve_painted_node_group.py), and its
    materials/outpost_<name>.material written by that add-on's exporter, so the
    .blend shows what the engine draws. The meshes' vertex colours are the
    paint: R = dirt, G = wear."""
    group = vp.build_group()
    vp.build_triplanar_groups()
    template = vp.build_example(group)
    materials = {}
    for name, (wear_tex, wear_col, wear_rough, dirt, wear, metallic) in PAINTED.items():
        mat = template.copy()
        mat.name = PREFIX + name
        mat.use_fake_user = False
        mat.use_backface_culling = True  # (glTF: not doubleSided; thin parts have their own inside faces)
        tree = mat.node_tree
        images = {"Base Color": texture_file(name, "albedo"), "ORM": texture_file(name, "orm"), "Normal Map": texture_file(name, "normal"),
                  "Dirt Texture": texture_file("dirt", "albedo"), "Grunge": GRUNGE}
        if wear_tex:
            images["Wear Texture"] = texture_file(wear_tex, "albedo")
        for node in tree.nodes:
            target = node.get("ve_connect_to")
            if node.type == "VALUE" and node.label.startswith("Overlay Scale"):
                node.outputs[0].default_value = OVERLAY_SCALE
            if not target or target not in images:
                continue
            if vp._is_group(node, vp.TRIPLANAR_BLEND):  # the overlay's image is picked in the first of its three image nodes
                node, _ = vp._upstream(vp.socket(node.inputs, "X Face"))
            node.image = bpy.data.images.load(images[target], check_existing=True)
        vp.connect_example_images(mat)
        g = vp.ve_node(mat)
        values = {"Roughness": 1.0, "Metallic": metallic, "Normal Strength": 1.0, "Dirt Strength": dirt, "Wear Strength": wear, "Wet Strength": 1.0,
                  "Grunge Breakup": 0.75, "Edge Sharpness": 2.0, "Dirt Color": (*DIRT_COLOR, 1.0), "Dirt Roughness": 0.95,
                  "Wear Color": (*wear_col, 1.0), "Wear Roughness": wear_rough}
        for key, value in values.items():
            vp.socket(g.inputs, key).default_value = value
        path = os.path.join(ASSETS, "materials", f"{PREFIX}{name}.material")
        if os.path.isfile(path):
            os.remove(path)
        _, warnings = vp.export_material(mat, ASSETS)
        for w in warnings:
            print(f"  {mat.name}: {w}")
        with open(path) as f:
            data = json.load(f)
        data["receiveDecals"] = True
        with open(path, "w") as f:
            json.dump(data, f, indent=2)
            f.write("\n")
        materials[name] = mat
    bpy.data.materials.remove(template)

    # The dark of a doorway seen from far away (LOD2 has no openings).
    shadow = bpy.data.materials.new(PREFIX + "shadow")
    if bpy.app.version < (5, 0, 0):
        shadow.use_nodes = True
    bsdf = next((n for n in shadow.node_tree.nodes if n.type == "BSDF_PRINCIPLED"), None) or shadow.node_tree.nodes.new("ShaderNodeBsdfPrincipled")
    out = next((n for n in shadow.node_tree.nodes if n.type == "OUTPUT_MATERIAL"), None) or shadow.node_tree.nodes.new("ShaderNodeOutputMaterial")
    shadow.node_tree.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    bsdf.inputs["Base Color"].default_value = (0.012, 0.011, 0.01, 1.0)
    bsdf.inputs["Roughness"].default_value = 1.0
    with open(os.path.join(ASSETS, "materials", f"{PREFIX}shadow.material"), "w") as f:
        json.dump({"version": 1, "albedo": "", "baseColor": [0.012, 0.011, 0.01, 1.0], "roughness": 1.0, "metallic": 0.0, "vertexColorWeight": 0.0}, f, indent=2)
        f.write("\n")
    materials["shadow"] = shadow
    return materials


def write_prefab(name, title, kind):
    folder = os.path.join(ASSETS, "prefabs", "outpost")
    os.makedirs(folder, exist_ok=True)
    data = {
        "version": 1,
        "object": {
            "type": "GameObject", "name": title, "active": True,
            "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1],
            "components": [{"type": "ModelInstance", "enabled": True, "fields": {"path": f"models/outpost/{name}.gltf", "staticColliders": True}}],
        },
        "icon": {"size": 192, "yaw": 35.0, "pitch": 20.0},
    }
    with open(os.path.join(folder, f"{name}.prefab"), "w") as f:
        json.dump(data, f, indent=2)
        f.write("\n")


def main():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.unit_settings.system = "METRIC"
    os.makedirs(MODELS, exist_ok=True)
    materials = make_materials()
    report = {}
    cursor_x = 0.0
    for (name, fn, title, kind, footprint) in PIECES:
        coll = bpy.data.collections.new(name)
        scene.collection.children.link(coll)
        objects = []
        counts = []
        for lod in (0, 1, 2):
            Builder.split_low = lod < 2
            Builder.detail = lod == 0
            b = fn(lod)
            obj = b.to_object(f"{name}_LOD{lod}", coll, materials)
            if kind == "prop" and lod < 2:
                obj["lodScreenSize"] = PROP_LOD_SCREEN_SIZE[lod]
            objects.append(obj)
            counts.append(b.triangles())
        Builder.split_low = Builder.detail = False
        col_obj = fn("col").to_object(f"{name}_COL", coll, None)
        col_obj.display_type = "WIRE"
        objects.append(col_obj)
        if footprint:
            excl = bpy.data.objects.new("EXCL", None)
            excl.empty_display_type = "CUBE"
            excl.scale = (footprint[0] / 2, footprint[1] / 2, 1.0)
            if len(footprint) > 2:
                excl.location = (footprint[2], footprint[3], 0.0)
            excl["falloff"] = 0.6
            coll.objects.link(excl)
            objects.append(excl)
        if name in ROOMS:
            # The room under the roof. Blender's +y is the engine's -z: the
            # front wall (-y, `eave` high) is the box's +Z face.
            W, D, eave, ridge, roof, brightness = ROOMS[name][:6]
            lift = ROOMS[name][6] if len(ROOMS[name]) > 6 else 0.0
            top, floor = max(eave, ridge) + lift, -0.3 + lift
            probe = bpy.data.objects.new("PROBE", None)
            probe.empty_display_type = "CUBE"
            probe.scale = (W / 2, D / 2, (top - floor) / 2)
            probe.location = (0.0, 0.0, (top + floor) / 2)
            probe["intensity"] = brightness
            if roof == "gable":
                probe["roofDrop"] = [ridge - eave, ridge - eave]
            else:
                probe["roofDrop"] = [max(eave - ridge, 0.0), max(ridge - eave, 0.0)]
                probe["roofRidge"] = 1.0 if eave > ridge else -1.0
            coll.objects.link(probe)
            objects.append(probe)
        report[name] = {"title": title, "kind": kind, "triangles": counts, "collisionTriangles": len(col_obj.data.polygons) * 2,
                        "materials": len(objects[0].data.materials)}

        bpy.ops.object.select_all(action="DESELECT")
        for o in objects:
            o.select_set(True)
        bpy.context.view_layer.objects.active = objects[0]
        bpy.ops.export_scene.gltf(
            filepath=os.path.join(MODELS, f"{name}.gltf"), export_format="GLTF_SEPARATE", use_selection=True, export_yup=True,
            export_apply=True, export_extras=True, export_vertex_color="ACTIVE", export_all_vertex_colors=False,
            export_active_vertex_color_when_no_material=False, export_keep_originals=True, export_animations=False,
            export_tangents=False, export_cameras=False, export_lights=False)

        # In the .blend: pieces in a row, their levels behind one another.
        size_x = max(o.dimensions.x for o in objects[:3])
        size_y = max(o.dimensions.y for o in objects[:3])
        cursor_x += size_x / 2
        for i, o in enumerate(objects):
            row = i if i < 3 else (0 if o.type == "EMPTY" else 3)
            o.location = (cursor_x, row * (size_y + 1.5), o.location.z)
        cursor_x += size_x / 2 + 1.5
        write_prefab(name, title, kind)
        print(f"{name:16s} LOD0 {counts[0]:5d}  LOD1 {counts[1]:5d}  LOD2 {counts[2]:4d}  COL {report[name]['collisionTriangles']:4d} tris")

    with open(os.path.join(MODELS, "kit.json"), "w") as f:
        json.dump(report, f, indent=2)
        f.write("\n")
    bpy.ops.file.make_paths_relative() if bpy.data.filepath else None
    bpy.context.preferences.filepaths.save_version = 0  # (no .blend1 next to the assets)
    blend = os.path.join(MODELS, "outpost_kit.blend")
    bpy.ops.wm.save_as_mainfile(filepath=blend, relative_remap=True, compress=True)
    print("Saved", blend)


if __name__ == "__main__":
    main()
