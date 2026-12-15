#!/usr/bin/env python3
"""Homestead blockout: everything in layout.py as untextured grey boxes, plus the hero rig.

The blockout is the first thing rendered from the blueprint and the yardstick for every later
stage: it shows the massing, the camera and the light before any material exists. Later stages
replace one part at a time with the real thing and re-render the same hero frame.

Run it (headless, Cycles CPU)::

    HOMESTEAD_THREADS=4 python3 blockout.py                # all views + blend
    HOMESTEAD_THREADS=4 python3 blockout.py --hero-only    # hero frame + comparison images
    HOMESTEAD_THREADS=4 python3 blockout.py --iter 2       # also keep blockout_hero_iter02.png

Import it from a later stage::

    import blockout
    blockout.build_blockout(parts=("structure", "roof", "props", "environment"))   # grey proxies
    ...build the real walls and openings...
    blockout.render_hero("/path/progress/02_walls.png", samples=256)

PARTS (the six owners of layout.py; ``structure`` is layout's ``timber``)
    walls        plinth block (its top is the floor), the four walls with their openings cut,
                 lintels, the brick infill of W6, the daub band on the east gable
    structure    wall posts, plates, ties, loft poles, ridge board, rafters, barge rafters and
                 boards, purlins, gable frames and boards (attic openings, flap, vent), ledgers,
                 lean-to rafters, hip rafter, lean-to purlins, veranda posts, beams, knee braces,
                 stumps and piers, bearers, joists, deck, railings, newel, stairs, back steps
    roof         the four roof planes as 20 mm slabs, ridge cap, hip cap, gable flashing
    openings     door and window frames, sill boards, leaves (glass included), the open door
                 leaf, the door cloth, the bars and shutter of W5
    props        tank tower, tank, pipes, tap, ladder, dish, solar panel, every record of
                 layout.props(), the posters
    environment  terrain following layout.ground_z(), trees, small acacias, aloes, loose stones,
                 path edging stones, the granite outcrop, the hill ridge

Every part is built from layout.py alone and can be built on its own. All geometry is in world
space (object transforms are identity), metres, Z up.

OUTPUT
    ``$HOMESTEAD_OUT`` (default: the project's scratch directory) receives ``renders/blockout_*.png``
    and ``blockout.blend``. The concept painting is read from ``$HOMESTEAD_REFERENCE`` for the
    comparison images; it is never copied.
"""
from __future__ import annotations

import argparse
import math
import os
import random
import shutil
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import bpy  # noqa: E402  (the pip module: bmesh and mathutils only import after it)
import bmesh  # noqa: E402
from mathutils import Matrix, Vector  # noqa: E402
from mathutils.geometry import tessellate_polygon  # noqa: E402

import common as hs  # noqa: E402
import layout as L  # noqa: E402

# ------------------------------------------------------------------------------------------ constants
PARTS = ("walls", "structure", "roof", "openings", "props", "environment")
PART_ALIASES = {"timber": "structure"}       # layout.py calls the structure owner "timber"
ROOT_COLLECTION = "blockout"
COLLECTION_PREFIX = "blockout_"              # blockout_walls, blockout_structure, ...
CAMERA_COLLECTION = "blockout_cameras"
OBJECT_PREFIX = "bo_"
PART_PROPERTY = "hs_blockout_part"           # custom property on every blockout object
RIG_PROPERTY = "hs_blockout_rig"             # custom property on the camera and sun this module adds

CLAY_NAME, GROUND_NAME = "blockout_clay", "blockout_ground"
CLAY_COLOR = (0.20, 0.20, 0.20)              # linear albedo of the one clay material (mid grey in the frame)
GROUND_COLOR = (0.14, 0.14, 0.14)            # terrain and hills, a little darker
CLAY_ROUGHNESS = 0.85

SHEET_SLAB = L.CORRUGATION_DEPTH + L.SHEET_THICKNESS   # 0.020: roof slab = sheet plane .. crest tops
POLE_SEGMENTS = 16
ROUND_SEGMENTS = 24
SMOOTH_DEG = 35.0                            # round proxies are shaded smooth below this edge angle
SEED = 20240611                              # all pseudo-random placement in this file

# Lighting: the layout's sun on the project's HDRI (see common.setup_world_hdri).
HDRI_ROLE = "late_afternoon_clear"
SUN_AZIMUTH_DEG = math.degrees(math.atan2(L.SUN_VECTOR[1], L.SUN_VECTOR[0]))    # -60: atan2(y, x) of the sun
HERO_SAMPLES = 128
HERO_RESOLUTION = (1920, 1080)
HERO_QUALITY = dict(hs.QUALITY_PRESETS["preview"], threshold=0.02, min_samples=24)
HERO_CAMERA_NAME = "cam_" + L.HERO_CAMERA.name
SUPPORT_CAMERAS = ("S2", "S3", "S4a", "S4b", "S4c", "S5")
SUPPORT_RESOLUTION = (1280, 720)
SUPPORT_SAMPLES = 64

# Orthographic views: camera position, view direction target, width of the view in metres.
ORTHO_VIEWS = {
    "plan": {"location": (1.0, -1.2, 60.0), "target": (1.0, -1.2, 0.0), "scale": 20.0},     # +X right, +Y up
    "front": {"location": (1.0, -45.0, 2.6), "target": (1.0, 0.0, 2.6), "scale": 18.0},     # looking +Y
    "side": {"location": (-45.0, -1.0, 2.6), "target": (0.0, -1.0, 2.6), "scale": 14.0},    # east side, looking +X
}
ORTHO_CLIP_END = 120.0                       # keeps the far hills out of the elevations
ORTHO_HIDDEN = ("bo_env_trees", "bo_env_far")   # hidden in the orthographic views (they cover the building)

OUT_ENV, REFERENCE_ENV = "HOMESTEAD_OUT", "HOMESTEAD_REFERENCE"
DEFAULT_OUT = os.path.join(HERE, ".cache", "out")           # git-ignored; override with $HOMESTEAD_OUT
DEFAULT_REFERENCE = os.path.join(DEFAULT_OUT, "reference.jpg")    # optional concept image; $HOMESTEAD_REFERENCE

# Where the top of each leaning prop rests (layout.props() gives only the foot; the rest point is
# in the record's note). The bicycle's is derived from its 16 degree lean.
LEAN_TOPS = {
    "loose_iron_sheet": (-5.10, 0.60, 1.12),
    "broom": (0.50, -L.FACE_OUT_Y, 2.09),
    "hoe": (L.FACE_OUT_X, 1.60, 1.45),
    "spade": (L.FACE_OUT_X, 1.82, 1.20),
    "loft_ladder": (-0.93, 0.95, 3.75),
}
BICYCLE_LEAN_DEG = 16.0
# Hanging props whose record is a sloping run: (high end, low end).
HANG_RUNS = {
    "tin_gutter": ((-5.40, 0.70, 3.04), (-5.40, -0.50, 2.98)),
    "v_chute": ((1.50, -4.33, 3.05), (1.50, -4.60, 2.75)),
}
WASHING_LINE_FROM = (6.82, -1.18, 1.90)      # on the tower's SW leg; the other end is the washing pole's fork

_Z = Vector((0.0, 0.0, 1.0))


def out_dir() -> str:
    """Directory that receives ``renders/`` and ``blockout.blend`` (``$HOMESTEAD_OUT``)."""
    return os.environ.get(OUT_ENV, DEFAULT_OUT)


def reference_path() -> str:
    """Path of the concept painting (``$HOMESTEAD_REFERENCE``); read only, never copied."""
    return os.environ.get(REFERENCE_ENV, DEFAULT_REFERENCE)


# ------------------------------------------------------------------------------- materials, collections
def clay_material():
    """The one neutral clay material (created on first use)."""
    return bpy.data.materials.get(CLAY_NAME) or hs.simple_material(CLAY_NAME, CLAY_COLOR, CLAY_ROUGHNESS)


def ground_material():
    """The slightly darker clay of the terrain and hills (created on first use)."""
    return bpy.data.materials.get(GROUND_NAME) or hs.simple_material(GROUND_NAME, GROUND_COLOR, CLAY_ROUGHNESS)


def part_collection(part: str, scene=None):
    """The collection ``blockout_<part>`` under ``blockout`` (created on first use)."""
    root = hs.get_collection(ROOT_COLLECTION, scene=scene)
    return hs.get_collection(COLLECTION_PREFIX + part, parent=root, scene=scene)


def normalise_parts(parts=None) -> tuple:
    """Part names in build order; ``None`` means all. Accepts layout's owner name ``timber``."""
    if parts is None:
        return PARTS
    if isinstance(parts, str):
        parts = (parts,)
    wanted = {PART_ALIASES.get(p, p) for p in parts}
    unknown = wanted - set(PARTS)
    if unknown:
        raise ValueError("unknown blockout part(s) %s; choose from %s" % (sorted(unknown), PARTS))
    return tuple(p for p in PARTS if p in wanted)


def remove_part(part: str) -> int:
    """Delete the grey proxies of one part (a later stage calls this before adding the real part).

    Returns the number of objects removed.
    """
    part = PART_ALIASES.get(part, part)
    coll = bpy.data.collections.get(COLLECTION_PREFIX + part)
    if coll is None:
        return 0
    count = 0
    for obj in list(coll.objects):
        mesh = obj.data
        bpy.data.objects.remove(obj, do_unlink=True)
        if mesh is not None and mesh.users == 0:
            bpy.data.meshes.remove(mesh)
        count += 1
    return count


# ------------------------------------------------------------------------------------------ geometry kit
def _signed_area(loop) -> float:
    return 0.5 * sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(loop, loop[1:] + loop[:1]))


def clip_polygon(poly, a: float, b: float, c: float):
    """Keep the part of a 2D polygon where ``a * u + b * v >= c`` (Sutherland-Hodgman)."""
    out = []
    for p, q in zip(poly, poly[1:] + poly[:1]):
        dp, dq = a * p[0] + b * p[1] - c, a * q[0] + b * q[1] - c
        if dp >= 0.0:
            out.append(p)
        if (dp >= 0.0) != (dq >= 0.0):
            t = dp / (dp - dq)
            out.append((p[0] + t * (q[0] - p[0]), p[1] + t * (q[1] - p[1])))
    return out


class Shape:
    """A mesh under construction: add primitive solids, then ``finish`` it into one object.

    Every primitive is a closed solid in world coordinates (metres). Touching solids are not
    merged; solids that belong to different parts never overlap, they only touch.
    """

    def __init__(self):
        self.bm = bmesh.new()

    # -- low level ------------------------------------------------------------------------------
    def _face(self, verts):
        try:
            return self.bm.faces.new(verts)
        except ValueError:      # degenerate or duplicate face: leave it out
            return None

    def hexa(self, corners):
        """A hexahedron from 8 points: the bottom ring (0..3) and the top ring (4..7) above it."""
        v = [self.bm.verts.new(Vector(c)) for c in corners]
        for idx in ((0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)):
            self._face([v[i] for i in idx])

    # -- boxes ----------------------------------------------------------------------------------
    def box(self, a, b):
        """Axis-aligned box between two opposite corners (any order)."""
        x0, x1 = sorted((a[0], b[0]))
        y0, y1 = sorted((a[1], b[1]))
        z0, z1 = sorted((a[2], b[2]))
        if min(x1 - x0, y1 - y0, z1 - z0) <= 1e-7:
            return
        self.hexa([(x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0),
                   (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)])

    def box_on(self, pos, size, yaw_deg=0.0, e1=(1.0, 0.0, 0.0), e2=(0.0, 1.0, 0.0), up=(0.0, 0.0, 1.0)):
        """Box of ``size`` (d1, d2, height) standing on ``pos`` (the centre of its footprint).

        ``yaw_deg`` turns it about ``up`` (counter-clockwise seen from above); ``e1``, ``e2``,
        ``up`` give the footprint axes and the standing direction (default: world X, Y, Z).
        """
        pos, e1, e2, up = Vector(pos), Vector(e1), Vector(e2), Vector(up)
        c, s = math.cos(math.radians(yaw_deg)), math.sin(math.radians(yaw_deg))
        a1, a2 = (e1 * c + e2 * s) * (size[0] / 2), (e2 * c - e1 * s) * (size[1] / 2)
        ring = [pos - a1 - a2, pos + a1 - a2, pos + a1 + a2, pos - a1 + a2]
        self.hexa(ring + [p + up * size[2] for p in ring])

    def member(self, a, b, width, depth, depth_dir=(0.0, 0.0, 1.0), cut_a="square", cut_b="square"):
        """A straight timber as layout.Member describes it.

        ``a``, ``b`` are the ends of the centroid axis, ``width`` is measured across the member
        perpendicular to ``depth_dir`` (horizontally for every layout member), ``depth`` along
        ``depth_dir``. Each end is cut ``"square"`` (perpendicular to the axis), ``"plumb"``
        (vertical plane across the member, for rafters) or ``"level"`` (horizontal plane).
        """
        a, b = Vector(a), Vector(b)
        if (b - a).length < 1e-7:
            return
        d = (b - a).normalized()
        n = Vector(depth_dir)
        n = n - d * n.dot(d)
        n = n.normalized() if n.length > 1e-6 else d.orthogonal().normalized()
        w = n.cross(d)                           # (w, n, d) is a right-handed frame
        hw, hd = w * (width / 2), n * (depth / 2)

        def cut_normal(cut):
            if cut == "plumb":
                h = Vector((d.x, d.y, 0.0))
                return h.normalized() if h.length > 1e-6 else d
            if cut == "level":
                return _Z if abs(d.z) > 1e-6 else d
            return d

        def end(p, cut):
            c = cut_normal(cut)
            ring = []
            for sw, sn in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                off = hw * sw + hd * sn
                off -= d * (off.dot(c) / d.dot(c))      # slide along the axis into the cut plane
                ring.append(p + off)
            return ring
        self.hexa(end(a, cut_a) + end(b, cut_b))

    # -- round things ---------------------------------------------------------------------------
    def lathe(self, origin, profile, segments=ROUND_SEGMENTS, ex=(1.0, 0.0, 0.0), ey=(0.0, 1.0, 0.0),
              ez=(0.0, 0.0, 1.0), sx=1.0, sy=1.0):
        """Surface of revolution about ``ez`` through ``origin``.

        ``profile`` is a list of (radius, height); a radius of 0 makes a pole point, open ends are
        capped. ``sx``, ``sy`` scale the radius along ``ex`` and ``ey`` (ellipses).
        """
        origin, ex, ey, ez = Vector(origin), Vector(ex), Vector(ey), Vector(ez)
        rings = []
        for r, h in profile:
            if r <= 1e-9:
                rings.append([self.bm.verts.new(origin + ez * h)])
            else:
                rings.append([self.bm.verts.new(origin + ex * (r * sx * math.cos(2 * math.pi * i / segments))
                                                + ey * (r * sy * math.sin(2 * math.pi * i / segments)) + ez * h)
                              for i in range(segments)])
        for lo, hi in zip(rings, rings[1:]):
            if len(lo) == 1 and len(hi) == 1:
                continue
            for i in range(segments):
                j = (i + 1) % segments
                if len(lo) == 1:
                    self._face([lo[0], hi[j], hi[i]])
                elif len(hi) == 1:
                    self._face([lo[i], lo[j], hi[0]])
                else:
                    self._face([lo[i], lo[j], hi[j], hi[i]])
        if len(rings[0]) > 1:
            self._face(rings[0][::-1])
        if len(rings[-1]) > 1:
            self._face(rings[-1])

    def pole(self, a, b, dia, dia_b=None, segments=POLE_SEGMENTS):
        """Cylinder (or cone frustum if ``dia_b`` differs) from ``a`` to ``b``, square ends."""
        a, b = Vector(a), Vector(b)
        length = (b - a).length
        if length < 1e-7:
            return
        ez = (b - a) / length
        ex = ez.orthogonal().normalized()
        ey = ez.cross(ex)
        r_b = dia / 2 if dia_b is None else dia_b / 2
        self.lathe(a, [(dia / 2, 0.0), (r_b, length)], segments, ex, ey, ez)

    def ellipsoid(self, centre, radii, segments=ROUND_SEGMENTS, rings=10, yaw_deg=0.0):
        """Ellipsoid with semi-axes ``radii`` (rx, ry, rz), turned ``yaw_deg`` about Z."""
        c, s = math.cos(math.radians(yaw_deg)), math.sin(math.radians(yaw_deg))
        profile = [(math.sin(math.pi * k / rings), -math.cos(math.pi * k / rings) * radii[2]) for k in range(rings + 1)]
        profile[0], profile[-1] = (0.0, -radii[2]), (0.0, radii[2])
        self.lathe(centre, profile, segments, (c, s, 0.0), (-s, c, 0.0), (0.0, 0.0, 1.0), radii[0], radii[1])

    # -- extrusions -----------------------------------------------------------------------------
    def slab(self, loop, extrude):
        """A flat polygon given by its 3D corners, extruded by the vector ``extrude``."""
        extrude = Vector(extrude)
        front = [self.bm.verts.new(Vector(p)) for p in loop]
        back = [self.bm.verts.new(Vector(p) + extrude) for p in loop]
        self._face(front)
        self._face(back[::-1])
        n = len(loop)
        for i in range(n):
            j = (i + 1) % n
            self._face([front[i], back[i], back[j], front[j]])

    def prism(self, loops, to_world, extrude):
        """A flat polygon with holes, extruded.

        ``loops`` is [outline, hole, ...] in 2D (u, v); ``to_world(u, v)`` places a point,
        ``extrude`` is the extrusion vector. Holes must lie strictly inside the outline.
        """
        extrude = Vector(extrude)
        loops = [list(lp) for lp in loops]
        for k, lp in enumerate(loops):
            if (_signed_area(lp) > 0.0) != (k == 0):     # outline counter-clockwise, holes clockwise
                lp.reverse()
        front, back = [], []
        for lp in loops:
            front.append([self.bm.verts.new(to_world(u, v)) for u, v in lp])
            back.append([self.bm.verts.new(to_world(u, v) + extrude) for u, v in lp])
        flat_front = [v for lp in front for v in lp]
        flat_back = [v for lp in back for v in lp]
        for tri in tessellate_polygon([[Vector((u, v, 0.0)) for u, v in lp] for lp in loops]):
            self._face([flat_front[i] for i in tri])
            self._face([flat_back[i] for i in reversed(tri)])
        for f, b in zip(front, back):
            n = len(f)
            for i in range(n):
                j = (i + 1) % n
                self._face([f[i], b[i], b[j], f[j]])

    def grid_solid(self, us, vs, ws, solid, to_world):
        """A solid made of the cells of a rectilinear grid for which ``solid(u, v, w)`` is true.

        ``us``, ``vs``, ``ws`` are the grid lines (any order, duplicates allowed); ``solid`` is
        asked at each cell centre; ``to_world(u, v, w)`` places a grid point. Only the faces
        between a solid cell and a void are made, so the result is one watertight skin: this is
        how a wall with openings, post recesses and lintel rebates is cut.
        """
        us, vs, ws = (sorted({round(x, 6) for x in axis}) for axis in (us, vs, ws))
        nu, nv, nw = len(us) - 1, len(vs) - 1, len(ws) - 1
        fill = {(i, j, k): bool(solid((us[i] + us[i + 1]) / 2, (vs[j] + vs[j + 1]) / 2, (ws[k] + ws[k + 1]) / 2))
                for i in range(nu) for j in range(nv) for k in range(nw)}
        cache = {}

        def vert(i, j, k):
            key = (i, j, k)
            if key not in cache:
                cache[key] = self.bm.verts.new(to_world(us[i], vs[j], ws[k]))
            return cache[key]
        sides = {(-1, 0, 0): ((0, 0, 0), (0, 0, 1), (0, 1, 1), (0, 1, 0)), (1, 0, 0): ((1, 0, 0), (1, 1, 0), (1, 1, 1), (1, 0, 1)),
                 (0, -1, 0): ((0, 0, 0), (1, 0, 0), (1, 0, 1), (0, 0, 1)), (0, 1, 0): ((0, 1, 0), (0, 1, 1), (1, 1, 1), (1, 1, 0)),
                 (0, 0, -1): ((0, 0, 0), (0, 1, 0), (1, 1, 0), (1, 0, 0)), (0, 0, 1): ((0, 0, 1), (1, 0, 1), (1, 1, 1), (0, 1, 1))}
        for (i, j, k), full in fill.items():
            if not full:
                continue
            for (di, dj, dk), quad in sides.items():
                if not fill.get((i + di, j + dj, k + dk), False):
                    self._face([vert(i + a, j + b, k + c) for a, b, c in quad])

    # -- whole-shape operations -----------------------------------------------------------------
    def mark(self) -> int:
        """Bookmark for :meth:`transform`: the number of vertices added so far."""
        return len(self.bm.verts)

    def transform(self, matrix, since=0):
        """Apply a 4x4 matrix to everything added after the bookmark ``since`` (default: all)."""
        bmesh.ops.transform(self.bm, matrix=matrix, verts=list(self.bm.verts)[since:])

    def finish(self, name, part, material=None, smooth=False, dissolve=False, closed=True):
        """Make the object ``name`` in the collection of ``part``. Returns it (None if empty).

        ``smooth`` shades round proxies smooth (edges sharper than SMOOTH_DEG stay hard);
        ``dissolve`` merges coplanar neighbouring faces (walls cut from a grid); ``closed`` says
        the shape is made of closed solids, whose normals are then turned outward (pass False
        for open sheets such as the terrain, which keep the winding they were made with).
        """
        bm = self.bm
        if not bm.faces:
            bm.free()
            return None
        if dissolve:
            bmesh.ops.dissolve_limit(bm, angle_limit=math.radians(0.5), verts=bm.verts[:], edges=bm.edges[:])
        if closed:
            bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
        obj = hs.object_from_bmesh(name, bm, collection=part_collection(part),
                                   smooth_angle_deg=SMOOTH_DEG if smooth else None)
        obj.data.materials.append(material or clay_material())
        obj[PART_PROPERTY] = part
        return obj


def _rotation_about(point, axis, angle_deg) -> Matrix:
    """4x4 rotation by ``angle_deg`` about the line through ``point`` along ``axis``."""
    t = Matrix.Translation(Vector(point))
    return t @ Matrix.Rotation(math.radians(angle_deg), 4, Vector(axis).normalized()) @ t.inverted()


_PLUMB_KINDS = {"rafter", "barge_rafter", "barge_board", "leanto_rafter", "hip_rafter"}


def add_member(shape: Shape, m) -> None:
    """Add a layout.Member with the end cuts its kind implies (poles for round members)."""
    if m.round:
        shape.pole(m.a, m.b, m.width)
    elif m.kind in _PLUMB_KINDS:
        shape.member(m.a, m.b, m.width, m.depth, m.depth_dir, "plumb", "plumb")
    elif m.kind == "knee_brace":         # foot against the post face, head under the beam
        shape.member(m.a, m.b, m.width, m.depth, m.depth_dir, "plumb", "level")
    else:
        shape.member(m.a, m.b, m.width, m.depth, m.depth_dir)


def add_post(shape: Shape, p) -> None:
    """Add a layout.Post from its true foot to its top."""
    if p.round:
        shape.pole((p.x, p.y, p.z_foot), (p.x, p.y, p.z_top), p.sx)
    else:
        shape.box((p.x - p.sx / 2, p.y - p.sy / 2, p.z_foot), (p.x + p.sx / 2, p.y + p.sy / 2, p.z_top))


def wall_frame(run):
    """Mapping (u along the wall, z, w from the outer render face inward) -> world point."""
    inward = 1.0 if run.face_in > run.face_out else -1.0
    if run.axis == "x":
        return lambda u, z, w: Vector((u, run.face_out + inward * w, z))
    return lambda u, z, w: Vector((run.face_out + inward * w, u, z))


# ------------------------------------------------------------------------------------------------ walls
def build_walls() -> list:
    """Plinth, the four walls with every opening, post recess and lintel rebate cut, lintels,
    the W6 infill and the daub band. Owner: walls."""
    objs = []
    pl = L.plinth()
    x0, y0, x1, y1 = pl["outer"]
    s = Shape()
    s.box((x0, y0, pl["z_base"]), (x1, y1, pl["z_top"]))        # stone ring and fill as one block; top = floor
    objs.append(s.finish(OBJECT_PREFIX + "walls_plinth", "walls"))

    posts = L.wall_posts()
    lintels = Shape()
    for run in L.wall_runs().values():
        to_world = wall_frame(run)
        # The long walls run through the corners; the gable walls fit between their inner faces.
        u_lo, u_hi = (-L.FACE_OUT_X, L.FACE_OUT_X) if run.axis == "x" else (-L.FACE_IN_Y, L.FACE_IN_Y)
        us, zs, ws = [u_lo, u_hi], [run.z_base, run.z_top], [0.0, L.WALL_T]
        for p in posts:
            us += list(p.span_x() if run.axis == "x" else p.span_y())
            ws.append(p.sy if run.axis == "x" else p.sx)
        for o in run.openings:
            lt = o.lintel
            us += [o.u0, o.u1, lt["u0"], lt["u1"]]
            zs += [o.sill_z, o.head_z, lt["z1"]]
            ws.append(lt["depth_from_outer_face"])
            if o.bricked_up:
                ws.append(L.RENDER_T)
            lintels.box(to_world(lt["u0"], lt["z0"], 0.0), to_world(lt["u1"], lt["z1"], lt["depth_from_outer_face"]))
        us = [min(max(u, u_lo), u_hi) for u in us]

        def solid(u, z, w, run=run, to_world=to_world):
            p = to_world(u, z, w)
            for post in posts:           # the exposed wall posts stand in recesses in the outer face
                if abs(p.x - post.x) < post.sx / 2 and abs(p.y - post.y) < post.sy / 2 and post.z_foot < z < post.z_top:
                    return False
            for o in run.openings:
                # a bricked-up opening keeps only a 20 mm recess (no render on the newer brick)
                if o.u0 < u < o.u1 and o.sill_z < z < o.head_z and (not o.bricked_up or w < L.RENDER_T):
                    return False
                lt = o.lintel
                if lt["u0"] < u < lt["u1"] and lt["z0"] < z < lt["z1"] and w < lt["depth_from_outer_face"]:
                    return False
            return True
        s = Shape()
        s.grid_solid(us, zs, ws, solid, to_world)
        objs.append(s.finish(OBJECT_PREFIX + "walls_" + run.name, "walls", dissolve=True))
    objs.append(lintels.finish(OBJECT_PREFIX + "walls_lintels", "walls"))

    g = L.gables()
    band = g["east"]["daub_band"]
    s = Shape()
    s.box((band["outer_face_x"], g["board_y"][0], band["z"][0]), (-g["board_outer_face_x"], g["board_y"][1], band["z"][1]))
    objs.append(s.finish(OBJECT_PREFIX + "walls_daub_band", "walls"))
    return [o for o in objs if o is not None]


# -------------------------------------------------------------------------------------------- structure
def _gable(boards: Shape, frame: Shape, side: int) -> None:
    """One gable: boards with their openings, king post, studs; ``side`` -1 = east, +1 = west."""
    g = L.gables()
    y0, y1 = g["board_y"]
    z0 = g["board_z0"]

    def top(y):
        return L.main_roof_z(y) - g["board_top_below_sheet_plane"]

    def soffit(y):
        return L.main_roof_z(y) - L.MAIN_RAFTER_DROP
    outline = [(y0, z0), (y1, z0), (y1, top(y1)), (0.0, top(0.0)), (y0, top(y0))]
    spec = g["east" if side < 0 else "west"]
    holes = []
    if side < 0:
        for key in ("north", "south"):
            holes.append([(p[1], p[2]) for p in spec["attic_openings"][key]])
    else:
        (va, vb), (vz0, vz1) = spec["vent"]["y"], spec["vent"]["z"]
        holes.append([(va, vz0), (vb, vz0), (vb, vz1), (va, vz1)])
    x_face = side * g["board_outer_face_x"]
    board_t = L.SEC_GABLE_BOARD[1]
    boards.prism([outline] + holes, lambda u, v: Vector((x_face, u, v)), (-side * board_t, 0.0, 0.0))
    # frame, 50 thick, behind the boards
    xa = side * (g["frame_plane_x"] - g["frame_thickness"] / 2)
    xb = side * (g["frame_plane_x"] + g["frame_thickness"] / 2)
    kp = g["king_post"]
    frame.box((xa, kp["y"][0], kp["z0"]), (xb, kp["y"][1], kp["z1"]))
    half = L.SEC_GABLE_STUD[1] / 2
    for y in spec["studs_y"]:
        frame.box((xa, y - half, z0), (xb, y + half, soffit(abs(y) + half)))
    if side < 0:
        rail = spec["sill_rail"]
        frame.box((xa, rail["y"][0], rail["top_z"] - rail["section"][1]), (xb, rail["y"][1], rail["top_z"]))
        # the north attic opening keeps its top-hung flap, propped open 35 degrees
        quad = [Vector(p) for p in spec["attic_openings"]["north"]]
        hinge_a, hinge_b = quad[2], quad[3]
        for sign in (1.0, -1.0):
            m = _rotation_about(hinge_a, hinge_b - hinge_a, sign * 35.0)
            if (m @ quad[0]).x < quad[0].x:        # the sill edge must swing outward (-X)
                break
        swung = [m @ p for p in quad]
        normal = (swung[1] - swung[0]).cross(swung[3] - swung[0]).normalized()
        frame.slab(swung, normal * (-board_t if normal.x < 0 else board_t))
    else:
        (va, vb), (vz0, vz1) = spec["vent"]["y"], spec["vent"]["z"]
        frame.box((xa, va, vz0), (side * (g["frame_plane_x"]), vb, vz1))     # back of the slatted vent


def _stairs(shape: Shape) -> None:
    """Front stairs (treads, cut stringers, foot stones) and the back steps."""
    st = L.stairs()
    x0, x1 = st["x"]
    t = st["tread_thickness"]
    for z_top, nose, back in st["treads"]:
        shape.box((x0, nose, z_top - t), (x1, back, z_top))
    first = st["treads"][0]
    slope = st["rise"] / st["going"]
    for m in st["stringers"]:
        x, y_top, y_foot = m.a[0], m.a[1], m.b[1]
        drop = m.depth / math.cos(math.radians(st["pitch_deg"]))      # vertical size of the board

        def pitch_z(y):
            return first[0] + (y - first[1]) * slope
        ya, yb = y_foot - 1.0, y_top + 1.0
        poly = [(ya, pitch_z(ya) - drop), (yb, pitch_z(yb) - drop), (yb, pitch_z(yb)), (ya, pitch_z(ya))]
        poly = clip_polygon(poly, -1.0, 0.0, -y_top)                  # plumb against the rim joist
        poly = clip_polygon(poly, 1.0, 0.0, y_foot)                   # plumb at the foot
        poly = clip_polygon(poly, 0.0, 1.0, L.ground_z(x, y_foot))    # foot cut level on its stone
        shape.prism([poly], lambda u, v, x=x, w=m.width: Vector((x - w / 2, u, v)), (m.width, 0.0, 0.0))
    for stone in st["foot_stones"]:
        cx, cy, cz = stone["centre"]
        sx, sy, sz = stone["size"]
        shape.box((cx - sx / 2, cy - sy / 2, cz - sz), (cx + sx / 2, cy + sy / 2, cz + 0.01))   # top flush with the ground
    log, stone = st["back_steps"]
    gx, gy = log["centre"]
    shape.pole((gx, gy, L.ground_z(gx, gy) - 0.05), (gx, gy, log["top_z"]), log["dia"])
    gx, gy = stone["centre"]
    sx, sy = stone["size"]
    shape.box((gx - sx / 2, gy - sy / 2, L.ground_z(gx, gy) - 0.05), (gx + sx / 2, gy + sy / 2, stone["top_z"]))


def _railing(shape: Shape) -> None:
    """Top rail, bottom rail and balusters of every bay of layout.rail_bays()."""
    tw, tt = L.SEC_TOP_RAIL
    bw, bd = L.SEC_BOTTOM_RAIL
    h = L.SEC_BALUSTER[0] / 2
    for bay in L.rail_bays():
        a, b = Vector((bay.a[0], bay.a[1], 0.0)), Vector((bay.b[0], bay.b[1], 0.0))
        d = (b - a).normalized()
        zt = bay.top_z - tt / 2
        zb = bay.bottom_rail_soffit_z + bd / 2
        shape.member(a + _Z * zt, b + _Z * zt, tw, tt)
        shape.member(a + _Z * zb, b + _Z * zb, bw, bd)
        z0, z1 = bay.bottom_rail_soffit_z + bd, bay.top_z - tt
        for i in range(1, bay.balusters + 1):
            if i in bay.missing:
                continue
            p = a + d * (bay.pitch * i)
            shape.box((p.x - h, p.y - h, z0), (p.x + h, p.y + h, z1))


def build_structure() -> list:
    """Every timber of the house, roof frame, veranda, deck, railing and stairs. Owner: timber."""
    objs = []

    def group(name, fill, smooth=False):
        s = Shape()
        fill(s)
        objs.append(s.finish(OBJECT_PREFIX + "structure_" + name, "structure", smooth=smooth))

    group("wall_posts", lambda s: [add_post(s, p) for p in L.wall_posts()])
    group("plates_ties", lambda s: [add_member(s, m) for m in L.plates_and_ties()], smooth=True)
    group("main_roof_frame", lambda s: [add_member(s, m) for m in L.rafters_main() + L.purlins_main()])

    boards, frame = Shape(), Shape()
    for side in (-1, 1):
        _gable(boards, frame, side)
    objs.append(boards.finish(OBJECT_PREFIX + "structure_gable_boards", "structure", dissolve=True))
    objs.append(frame.finish(OBJECT_PREFIX + "structure_gable_frames", "structure"))

    group("leanto_frame", lambda s: [add_member(s, m) for m in L.leanto_timber()])
    group("veranda_posts", lambda s: [add_post(s, p) for p in L.veranda_posts()], smooth=True)
    group("veranda_beams", lambda s: [add_member(s, m) for m in L.veranda_beams()])

    def stumps(s):
        for st in L.stumps():
            if st.kind == "log":
                s.pole((st.x, st.y, st.z_base), (st.x, st.y, st.z_top), st.size)
            else:
                h = st.size / 2
                s.box((st.x - h, st.y - h, st.z_base), (st.x + h, st.y + h, st.z_top))
    group("stumps", stumps, smooth=True)
    group("deck_frame", lambda s: [add_member(s, m) for m in L.deck_frame()])

    def deck(s):
        for zone in L.deck_zones():
            s.slab([(x, y, L.Z_DECK) for x, y in zone.polygon], (0.0, 0.0, -L.SEC_DECK_BOARD[1]))
    group("deck", deck)
    group("railing", _railing)
    group("stairs", _stairs, smooth=True)
    return [o for o in objs if o is not None]


# ------------------------------------------------------------------------------------------------- roof
def build_roof() -> list:
    """The four roof planes as slabs from the sheet plane to the crest tops, ridge cap, hip cap
    and the flashing against the east gable. Owner: roof."""
    objs = []
    s = Shape()
    for plane in L.roof_planes().values():
        s.slab(plane.corners, Vector(plane.normal) * SHEET_SLAB)
    objs.append(s.finish(OBJECT_PREFIX + "roof_planes", "roof"))

    rh = L.ridge_and_hip()
    s = Shape()
    # ridge cap: a low roll-top over the ridge, half its girth down each slope
    half = rh["ridge_cap_girth"] / 2 * math.cos(math.radians(L.MAIN_PITCH))
    z_edge = L.main_roof_z(half) + SHEET_SLAB * 0.5
    (xa, _, _), (xb, _, _) = rh["ridge_line"]
    s.slab([(xa, -half, z_edge), (xa, half, z_edge), (xa, 0.0, rh["ridge_cap_top_z"])], (xb - xa, 0.0, 0.0))
    # hip cap: a flat strip creased over the hip line
    top, foot = Vector(rh["hip_line"][0]), Vector(rh["hip_line"][1])
    lift = _Z * (SHEET_SLAB + 0.012)
    hip_n = Vector(next(m for m in L.leanto_timber() if m.kind == "hip_rafter").depth_dir)
    s.member(top + lift, foot + lift, rh["hip_cap_girth"] * 0.7, 0.012, hip_n, "plumb", "plumb")
    # flashing: upstand on the daub band, apron on the sheets
    (fx, fy0, fz), (_, fy1, _) = rh["flashing_line"]
    band_face = L.gables()["east"]["daub_band"]["outer_face_x"]
    s.box((band_face - 0.004, fy0, fz), (band_face, L.FACE_OUT_Y, rh["flashing_upstand_top_z"]))
    apron = rh["flashing_apron"]
    a = Vector((fx - apron / 2, fy0, L.east_leanto_z(fx - apron / 2)))
    b = Vector((fx - apron / 2, fy1, L.east_leanto_z(fx - apron / 2)))
    east_n = Vector(L.roof_planes()["east_leanto"].normal)
    s.member(a + east_n * (SHEET_SLAB + 0.002), b + east_n * (SHEET_SLAB + 0.002), apron, 0.004, east_n)
    objs.append(s.finish(OBJECT_PREFIX + "roof_caps_flashing", "roof"))
    return [o for o in objs if o is not None]


# --------------------------------------------------------------------------------------------- openings
def _leaf(shape: Shape, to_world, hinge_u, free_u, z0, z1, w_hinge, open_deg, swing, thickness):
    """A hinged slab (door leaf, casement, shutter).

    Closed, it lies in the plane ``w = w_hinge`` from ``hinge_u`` to ``free_u`` with its thickness
    toward the room; ``open_deg`` swings the free edge ``"out"`` (toward -w) or ``"in"`` (+w).
    """
    length = abs(free_u - hinge_u)
    du = 1.0 if free_u > hinge_u else -1.0
    sw = 1.0 if swing == "in" else -1.0
    a = math.radians(open_deg)
    run = (du * math.cos(a), sw * math.sin(a))                 # along the leaf, in (u, w)
    nrm = (-du * sw * math.sin(a), math.cos(a))                # across it
    p0 = (hinge_u, w_hinge)
    p1 = (p0[0] + run[0] * length, p0[1] + run[1] * length)
    ring = [p0, p1, (p1[0] + nrm[0] * thickness, p1[1] + nrm[1] * thickness),
            (p0[0] + nrm[0] * thickness, p0[1] + nrm[1] * thickness)]
    shape.hexa([to_world(u, z0, w) for u, w in ring] + [to_world(u, z1, w) for u, w in ring])


def build_openings() -> list:
    """Frames, sill boards, leaves (glass included), the open door, the door cloth, the bars and
    shutter of W5. Owner: openings. The bricked-up W6 has none (its infill belongs to walls)."""
    frames, leaves, extras = Shape(), Shape(), Shape()
    ff = L.FRAME_FACE
    w0, w1 = L.FRAME_SETBACK, L.FRAME_SETBACK + L.FRAME_DEPTH
    for run in L.wall_runs().values():
        f = wall_frame(run)
        for o in run.openings:
            if o.bricked_up:
                continue
            frames.box(f(o.u0, o.sill_z, w0), f(o.u0 + ff, o.head_z, w1))                  # jambs
            frames.box(f(o.u1 - ff, o.sill_z, w0), f(o.u1, o.head_z, w1))
            frames.box(f(o.u0 + ff, o.head_z - ff, w0), f(o.u1 - ff, o.head_z, w1))        # head
            if o.kind == "window":
                frames.box(f(o.u0 + ff, o.sill_z, w0), f(o.u1 - ff, o.sill_z + ff, w1))    # bottom rail
                frames.box(f(o.u0, o.sill_z, -L.SILL_BOARD_PROJECTION), f(o.u1, o.sill_z + L.SILL_BOARD_T, w0))
            cz0, cz1 = o.sill_z + (ff if o.kind == "window" else 0.0), o.head_z - ff
            if o.kind == "door":
                dd = L.door_details()
                leaf = dd["leaf"]
                hinge = dd["hinge_axis_xy"][0]
                _leaf(leaves, f, hinge, hinge - leaf["width"], cz0, cz0 + leaf["height"], w1, leaf["open_deg"], o.swing,
                      leaf["boards"][2])
                (sa, sb), cloth = dd["cloth"]["string"], dd["cloth"]
                mid = (dd["clear_u"][0] + dd["clear_u"][1]) / 2                             # it veils the west half
                w_cloth = abs(sa[1] - run.face_out)
                extras.box(f(mid, cloth["bottom_z"], w_cloth - 0.005), f(sb[0], sa[2], w_cloth + 0.005))
            elif o.leaves:
                mid = (o.u0 + o.u1) / 2
                for hinge, deg in zip(o.hinge_u, o.open_deg):
                    if o.leaves == 1:
                        free = o.u1 - ff if hinge < mid else o.u0 + ff
                    else:
                        free = mid
                    _leaf(leaves, f, hinge, free, cz0, cz1, w0 + 0.01, deg, o.swing, 0.035)
            if o.bars:
                for i in range(o.bars):
                    u = o.u0 + (i + 1) * (o.u1 - o.u0) / (o.bars + 1)
                    extras.pole(f(u, o.sill_z, w0 + 0.05), f(u, o.head_z, w0 + 0.05), 0.012, segments=8)
            if o.shutter:        # plank shutter on the inside face, hung on the east jamb, open 60 degrees
                _leaf(leaves, f, o.u0, o.u1, o.sill_z, o.head_z, L.WALL_T, 60.0, "in", 0.025)
    objs = [frames.finish(OBJECT_PREFIX + "openings_frames", "openings"),
            leaves.finish(OBJECT_PREFIX + "openings_leaves", "openings"),
            extras.finish(OBJECT_PREFIX + "openings_extras", "openings")]
    return [o for o in objs if o is not None]


# ------------------------------------------------------------------------------------------------ props
def _tower(shape: Shape, loose: Shape) -> None:
    """Tank tower with tank, supply pipe and ladder, leaning as layout says; ``loose`` receives
    what stays on the ground (outlet pipe run and tap)."""
    tw = L.tank_tower()
    for grp in ("legs", "bearers", "joists", "girts", "braces"):
        for m in tw[grp]:
            add_member(shape, m)
    r, zt, t = tw["platform"]["rect"], tw["platform"]["top_z"], tw["platform"]["board_thickness"]
    shape.box((r[0], r[1], zt - t), (r[2], r[3], zt))
    tank = tw["tank"]
    cx, cy = tank["centre"]
    rad = tank["dia"] / 2
    for dy in (-0.40, 0.40):                                  # the two 50 mm timbers the tank sits on
        shape.box((cx - rad, cy + dy - 0.05, zt), (cx + rad, cy + dy + 0.05, tank["base_z"]))
    profile = [(rad, tank["base_z"])]
    for rz in tank["rib_z"]:                                  # swaged ribs
        profile += [(rad, rz - 0.025), (rad + 0.012, rz), (rad, rz + 0.025)]
    profile += [(rad, tank["rim_z"]), (0.0, tank["lid_apex_z"])]
    shape.lathe((cx, cy, 0.0), profile, 32)
    # supply pipe up the SW leg and over the rim
    sp = tw["supply_pipe"]
    sw_leg = next(m for m in tw["legs"] if m.name == "leg_SW")
    off = Vector((0.11, 0.11, 0.0))
    over = Vector(sp["over_rim_at"])
    path = [Vector((sp["from_ground_at"][0], sp["from_ground_at"][1], L.ground_z(*sp["from_ground_at"]))) + off,
            Vector(sw_leg.b) + off, Vector((sw_leg.b[0] + off.x, sw_leg.b[1] + off.y, over.z + 0.10)),
            over + _Z * 0.10, over - _Z * 0.05]
    for a, b in zip(path, path[1:]):
        shape.pole(a, b, sp["dia"], segments=8)
    lad = tw["ladder"]
    foot, top = Vector(lad["foot"]), Vector(lad["top"])
    for dy in (-lad["width"] / 2, lad["width"] / 2):
        shape.pole(foot + Vector((0.0, dy, 0.0)), top + Vector((0.0, dy, 0.0)), 0.06, segments=8)
    for i in range(1, lad["rungs"] + 1):
        p = foot.lerp(top, i / (lad["rungs"] + 1))
        shape.pole(p - Vector((0.0, lad["width"] / 2, 0.0)), p + Vector((0.0, lad["width"] / 2, 0.0)), 0.035, segments=8)
    centre = (cx, cy, L.ground_z(cx, cy))
    shape.transform(_rotation_about(centre, (0.0, 1.0, 0.0), tw["lean_deg_to_west"]))    # top moves toward +X
    # outlet pipe: down the NE leg, along the ground to the tap, up the tap post
    op, tap = tw["outlet_pipe"], tw["tap"]
    ne_leg = next(m for m in tw["legs"] if m.name == "leg_NE")
    gx, gy = op["to_ground_at"]
    tx, ty = op["to_tap"]
    path = [Vector((cx - 0.5, cy - 0.5, tank["base_z"])), Vector(ne_leg.b) - off,
            Vector((gx - off.x, gy - off.y, L.ground_z(gx, gy) + 0.02)),
            Vector((tx + 0.06, ty, L.ground_z(tx, ty) + 0.02)), Vector((tx + 0.06, ty, L.ground_z(tx, ty) + tap["tap_height"]))]
    for a, b in zip(path, path[1:]):
        loose.pole(a, b, op["dia"], segments=8)


def _dish_and_panel(shape: Shape) -> None:
    """Satellite dish (foot, mast, bowl, feed and struts) and the solar panel."""
    dp = L.dish_and_panel()
    d = dp["dish"]
    foot, centre = Vector(d["foot"]), Vector(d["centre"])
    n = Vector(d["normal"]).normalized()
    x0, x1 = d["foot_angle_iron_x"]
    shape.box((x0, foot.y - 0.03, foot.z - 0.02), (x1, foot.y + 0.03, foot.z + 0.04))
    shape.pole(foot, centre, d["mast_dia"], segments=8)
    # The mast top carries the back of the bowl: vertex 50 mm in front of it, rim a depth further.
    vertex = centre + n * 0.05
    shape.pole(centre - n * 0.03, vertex, 0.07, segments=8)
    ex = n.orthogonal().normalized()
    ey = n.cross(ex)
    rad, depth, wall = d["dia"] / 2, d["depth"], 0.012
    steps = 6
    profile = [(0.0, -wall)] + [(rad * k / steps, depth * (k / steps) ** 2 - wall) for k in range(1, steps + 1)]
    profile += [(rad * k / steps, depth * (k / steps) ** 2) for k in range(steps, 0, -1)] + [(0.0, 0.0)]
    shape.lathe(vertex, profile, 32, ex, ey, n)
    focus = vertex + n * (rad * rad / (4.0 * depth))
    shape.pole(focus - n * 0.06, focus + n * 0.06, 0.08, segments=8)
    for i in range(d["feed_struts"]):
        a = 2 * math.pi * (i + 0.25) / d["feed_struts"]
        shape.pole(vertex + n * depth + (ex * math.cos(a) + ey * math.sin(a)) * rad, focus, 0.015, segments=6)
    panel = dp["panel"]
    plane = L.roof_planes()[panel["on"]]
    pn = Vector(plane.normal)
    c = Vector(panel["centre"])
    lx, ly, lt = panel["size"]
    shape.member(c - Vector((lx / 2, 0.0, 0.0)) + pn * (lt / 2), c + Vector((lx / 2, 0.0, 0.0)) + pn * (lt / 2), ly, lt, pn)


def _table(shape: Shape, p, top_t=0.04, leg=0.06, inset=0.04) -> None:
    """Table or bench proxy: a top on four legs, so what stands under it stays visible."""
    dx, dy, dz = p.size
    c, s = math.cos(math.radians(p.yaw_deg)), math.sin(math.radians(p.yaw_deg))
    pos = Vector(p.pos)
    shape.box_on(pos + _Z * (dz - top_t), (dx, dy, top_t), p.yaw_deg)
    for sx in (-1, 1):
        for sy in (-1, 1):
            ox, oy = sx * (dx / 2 - inset - leg / 2), sy * (dy / 2 - inset - leg / 2)
            shape.box_on(pos + Vector((ox * c - oy * s, ox * s + oy * c, 0.0)), (leg, leg, dz - top_t), p.yaw_deg)


def _chair(shape: Shape, p, seat_z=0.45) -> None:
    """Chair proxy: seat block and a back slab on its +Y side (toward the wall behind it)."""
    dx, dy, dz = p.size
    pos = Vector(p.pos)
    shape.box_on(pos + _Z * (seat_z - 0.05), (dx, dy, 0.05), p.yaw_deg)
    c, s = math.cos(math.radians(p.yaw_deg)), math.sin(math.radians(p.yaw_deg))
    for sx in (-1, 1):
        for sy in (-1, 1):
            ox, oy = sx * (dx / 2 - 0.03), sy * (dy / 2 - 0.03)
            height = dz if sy > 0 else seat_z - 0.05
            shape.box_on(pos + Vector((ox * c - oy * s, ox * s + oy * c, 0.0)), (0.04, 0.04, height), p.yaw_deg)
    oy = dy / 2 - 0.03
    shape.box_on(pos + Vector((-oy * s, oy * c, seat_z + 0.15)), (dx, 0.03, dz - seat_z - 0.15), p.yaw_deg)


def _leaning(shape: Shape, p, top) -> None:
    """A thing that leans: a slab or stick from its foot (p.pos) to ``top``.

    p.size is (thickness, width, height); the width is horizontal, across the lean.
    """
    foot, top = Vector(p.pos), Vector(top)
    d = (top - foot).normalized()
    flat = Vector((d.x, d.y, 0.0))
    across = _Z.cross(flat).normalized() if flat.length > 1e-6 else Vector((0.0, 1.0, 0.0))
    face_n = d.cross(across)
    thick, width = p.size[0], p.size[1]
    if p.key in ("broom", "hoe", "spade"):            # a stick with a head at the foot
        shape.member(foot, top, 0.035, 0.035, face_n)
        shape.member(foot, foot + d * 0.22, width, min(thick, 0.06), face_n)
    else:
        shape.member(foot, top, width, thick, face_n)


def _bicycle(shape: Shape, p) -> None:
    """Bicycle proxy: two wheels, frame bars, saddle and handlebar, leaning east on the deck edge."""
    pos = Vector(p.pos)
    length, height = p.size[1], p.size[2]
    wheel = 0.68
    axle = length / 2 - wheel / 2
    since = shape.mark()
    for sy in (-1, 1):
        shape.pole((-0.02, sy * axle, wheel / 2), (0.02, sy * axle, wheel / 2), wheel, segments=20)
    shape.member((0.0, -axle, wheel / 2), (0.0, -0.20, 0.86), 0.03, 0.03)           # seat stays
    shape.member((0.0, -0.20, 0.86), (0.0, axle - 0.12, 0.90), 0.03, 0.03)          # top tube
    shape.member((0.0, -0.20, 0.30), (0.0, axle - 0.12, 0.90), 0.03, 0.03)          # down tube
    shape.member((0.0, -0.20, 0.30), (0.0, -0.20, 0.95), 0.03, 0.03)                # seat tube
    shape.member((0.0, axle, wheel / 2), (0.0, axle - 0.14, height), 0.03, 0.03)    # fork and stem
    shape.box((-0.07, -0.34, 0.93), (0.07, -0.10, 0.98))                            # saddle
    shape.box((-0.25, axle - 0.16, height - 0.03), (0.25, axle - 0.12, height))     # handlebar
    # built upright at the origin, then leaned east (top toward -X) and moved to its wheel line
    shape.transform(Matrix.Translation(pos) @ Matrix.Rotation(math.radians(-BICYCLE_LEAN_DEG), 4, "Y"), since)


def _prop(shape: Shape, p) -> None:
    """One record of layout.props() as a box, cylinder or a slightly better proxy."""
    key, pos = p.key, Vector(p.pos)
    dx, dy, dz = p.size
    if key in LEAN_TOPS:
        _leaning(shape, p, LEAN_TOPS[key])
    elif key == "bicycle":
        _bicycle(shape, p)
    elif key in HANG_RUNS:
        a, b = HANG_RUNS[key]
        shape.member(a, b, dx, 0.05)
    elif key == "washing_line":
        pole = next(q for q in L.props() if q.key == "washing_pole")
        a = Vector(WASHING_LINE_FROM)
        b = Vector((pole.pos[0], pole.pos[1], pole.pos[2] + pole.size[2] - 0.08))
        shape.pole(a, b, 0.012, segments=6)
        along = Vector((b.x - a.x, b.y - a.y, 0.0)).normalized()
        for t, width, drop in ((0.22, 0.50, 0.60), (0.42, 0.60, 0.75), (0.60, 0.45, 0.50), (0.80, 0.70, dz)):
            c = a.lerp(b, t) - _Z * (drop / 2)
            shape.member(c - along * (width / 2), c + along * (width / 2), 0.015, drop)
    elif p.rests_on == "hang":                       # maize bundles: pos is the point they hang from
        shape.pole(pos - _Z * dz, pos, dx, dia_b=dx * 0.5, segments=12)
    elif p.rests_on.startswith("roof:"):             # stones and the tyre lie on the slope
        n = Vector(L.roof_planes()[p.rests_on[5:]].normal)
        e1 = _Z.cross(n).normalized()
        e2 = n.cross(e1)
        if p.round:
            shape.lathe(pos, [(dx / 2, 0.0), (dx / 2, dz)], 20, e1, e2, n)
        else:
            shape.box_on(pos, p.size, p.yaw_deg, e1, e2, n)
    elif key == "goat_pen":                          # a ring of thorn branches
        ring = [(math.cos(2 * math.pi * i / 24), math.sin(2 * math.pi * i / 24)) for i in range(24)]
        shape.prism([[(pos.x + dx / 2 * c, pos.y + dx / 2 * s) for c, s in ring],
                     [(pos.x + (dx / 2 - 0.6) * c, pos.y + (dx / 2 - 0.6) * s) for c, s in ring]],
                    lambda u, v: Vector((u, v, pos.z)), (0.0, 0.0, dz))
    elif key == "grain_store":                       # drum on stilts under a thatch cone
        for sx in (-1, 1):
            for sy in (-1, 1):
                shape.pole(pos + Vector((sx * 0.7, sy * 0.7, -0.3)), pos + Vector((sx * 0.7, sy * 0.7, 0.9)), 0.12, segments=8)
        shape.lathe(pos, [(dx / 2, 0.8), (dx / 2, dz - 0.9), (dx / 2 + 0.3, dz - 0.9), (0.0, dz)], 20)
    elif key in ("table", "bench", "low_bench", "room_table", "bed"):
        _table(shape, p)
    elif key.startswith("chair"):
        _chair(shape, p)
    elif p.round:
        shape.pole(pos, pos + _Z * dz, dx, segments=20)
    else:                                            # wall-mounted records: pos.z is their underside
        shape.box_on(pos, p.size, p.yaw_deg)


def build_props() -> list:
    """Tank tower, dish, solar panel, every record of layout.props() and the posters. Owner: props."""
    objs = []
    tower, loose = Shape(), Shape()
    _tower(tower, loose)
    objs.append(tower.finish(OBJECT_PREFIX + "props_tank_tower", "props", smooth=True))
    s = Shape()
    _dish_and_panel(s)
    objs.append(s.finish(OBJECT_PREFIX + "props_dish_panel", "props", smooth=True))
    for p in L.props():
        _prop(loose, p)
    for q in L.posters():
        loose.box((-L.FACE_OUT_X - 0.005, q["y"][0], q["z"][0]), (-L.FACE_OUT_X, q["y"][1], q["z"][1]))
    objs.append(loose.finish(OBJECT_PREFIX + "props_loose", "props", smooth=True))
    return [o for o in objs if o is not None]


# ------------------------------------------------------------------------------------------ environment
def _terrain_lines(fine_half=26.0, step=0.5, far=3000.0, growth=1.5) -> list:
    """Grid lines of the terrain: every ``step`` out to ``fine_half``, then growing to ``far``."""
    n = int(round(fine_half / step))
    pts = [i * step for i in range(-n, n + 1)]
    x, d = fine_half, step
    while x < far:
        d *= growth
        x += d
        pts = [-x] + pts + [x]
    return pts


def _terrain(shape: Shape) -> None:
    """The ground as one sheet following layout.ground_z(), out past the far radius."""
    lines = _terrain_lines(far=max(3000.0, 2 * L.GROUND_FAR_RADIUS))
    grid = [[shape.bm.verts.new((x, y, L.ground_z(x, y))) for x in lines] for y in lines]
    for j in range(len(lines) - 1):
        for i in range(len(lines) - 1):
            shape._face([grid[j][i], grid[j][i + 1], grid[j + 1][i + 1], grid[j + 1][i]])


def _crown(shape: Shape, centre, dia, depth, rng) -> None:
    """Umbrella crown proxy: a flat-topped cluster of foliage masses, ``dia`` across and ``depth`` high.

    One wide central mass with a ring of smaller ones around and slightly below it, so the proxy
    reads as a layered thorn-tree canopy from the hero camera and not as a disc.
    """
    r = dia / 2
    shape.ellipsoid(centre + _Z * (0.10 * depth), (0.60 * r, 0.60 * r, 0.42 * depth), 20, 8)
    lobes = 7
    start = rng.uniform(0.0, 2 * math.pi)
    for i in range(lobes):
        a = start + 2 * math.pi * i / lobes + rng.uniform(-0.2, 0.2)
        size = rng.uniform(0.34, 0.46) * r
        reach = r - size
        c = centre + Vector((reach * math.cos(a), reach * math.sin(a), rng.uniform(-0.16, 0.02) * depth))
        shape.ellipsoid(c, (size, size, rng.uniform(0.28, 0.38) * depth), 16, 8)


def _tree(shape: Shape, t, rng) -> None:
    """Umbrella thorn (trunk, four limbs, domed flat crown) or pawpaw (pole and a small head)."""
    z0 = L.ground_z(t.x, t.y)
    base = Vector((t.x, t.y, z0 - 0.2))
    fork = Vector((t.x, t.y, z0 + t.fork_height))
    crown_c = Vector((t.x, t.y, z0 + t.height - t.crown_depth / 2))
    shape.pole(base, fork, t.trunk_dia * 1.15, dia_b=t.trunk_dia * 0.85, segments=12)
    if t.kind == "pawpaw":
        shape.ellipsoid(crown_c, (t.crown_dia / 2, t.crown_dia / 2, t.crown_depth / 2), 16, 8)
        return
    start = rng.uniform(0.0, 2 * math.pi)
    for i in range(4):
        a = start + 2 * math.pi * i / 4 + rng.uniform(-0.3, 0.3)
        reach = t.crown_dia * rng.uniform(0.22, 0.32)
        tip = Vector((t.x + reach * math.cos(a), t.y + reach * math.sin(a), crown_c.z - t.crown_depth * 0.25))
        shape.pole(fork - _Z * 0.15, tip, t.trunk_dia * 0.6, dia_b=t.trunk_dia * 0.25, segments=10)
    _crown(shape, crown_c, t.crown_dia, t.crown_depth, rng)


HILL_STEP_DEG = 0.25                         # azimuth step of the hill-ridge strip


def _hill_ridge(shape: Shape) -> None:
    """The hill ridge as a strip of slopes under the crest line of layout.HILL_RIDGE.

    The crest is interpolated between the layout's points every HILL_STEP_DEG of azimuth and
    roughened by +-10 % with three slow sine waves (periods 11, 4.6 and 1.9 degrees), so the
    skyline reads as rock and not as a ruled line; the layout's crest heights stay the envelope.
    """
    pts = sorted(L.HILL_RIDGE)
    pts = [(pts[0][0] - 14.0, pts[0][1], 0.0)] + pts + [(pts[-1][0] + 9.0, pts[-1][1], 0.0)]     # run out to nothing
    base = L.Z_YARD_FAR - 2.0
    rows = []
    steps = int(round((pts[-1][0] - pts[0][0]) / HILL_STEP_DEG))
    for n in range(steps + 1):
        az = min(pts[0][0] + n * HILL_STEP_DEG, pts[-1][0])
        k = max(i for i in range(len(pts) - 1) if pts[i][0] <= az + 1e-9)
        (a0, d0, h0), (a1, d1, h1) = pts[k], pts[k + 1]
        f = (az - a0) / (a1 - a0)
        f = f * f * (3.0 - 2.0 * f)                      # ease between the layout's points: rounded summits
        dist, h = d0 + f * (d1 - d0), h0 + f * (h1 - h0)
        rough = 0.05 * math.sin(math.radians(az * 360.0 / 11.0)) + 0.035 * math.sin(math.radians(az * 360.0 / 4.6) + 1.0) \
            + 0.015 * math.sin(math.radians(az * 360.0 / 1.9) + 2.2)
        h *= 1.0 + rough
        c, s = math.cos(math.radians(az)), math.sin(math.radians(az))
        profile = [(dist - 2.4 * h - 80.0, base), (dist - 1.1 * h, 0.60 * h), (dist - 0.35 * h, 0.92 * h), (dist, h),
                   (dist + 0.5 * h, 0.85 * h), (dist + 3.0 * h + 80.0, base)]
        rows.append([shape.bm.verts.new((r * c, r * s, z)) for r, z in profile])
    for lo, hi in zip(rows, rows[1:]):
        for i in range(len(lo) - 1):
            shape._face([lo[i], lo[i + 1], hi[i + 1], hi[i]])


def build_environment() -> list:
    """Terrain, trees, small acacias, aloes, loose stones, path edging, outcrop, hill ridge.
    Owner: environment. Ground marks (paths, apron, trenches) have no relief and are not built."""
    rng = random.Random(SEED)
    objs = []
    s = Shape()
    _terrain(s)
    objs.append(s.finish(OBJECT_PREFIX + "env_terrain", "environment", ground_material(), closed=False))

    s = Shape()
    for t in L.TREES:
        _tree(s, t, rng)
    for x, y, h in L.SMALL_ACACIAS:
        z0 = L.ground_z(x, y)
        s.pole((x, y, z0 - 0.2), (x, y, z0 + 0.6 * h), 0.07 * h, dia_b=0.04 * h, segments=8)
        s.ellipsoid((x, y, z0 + 0.8 * h), (0.65 * h, 0.65 * h, 0.2 * h), 16, 8)
    objs.append(s.finish(OBJECT_PREFIX + "env_trees", "environment", smooth=True))

    s = Shape()
    for x, y, dia in L.ALOES:
        s.lathe((x, y, L.ground_z(x, y)), [(0.5 * dia, 0.0), (0.0, 0.8 * dia)], 10)      # rosette: a cone
    for i, (x, y, size) in enumerate(L.LOOSE_STONES):
        s.ellipsoid((x, y, L.ground_z(x, y) + 0.10 * size), (0.5 * size, 0.38 * size, 0.30 * size), 10, 6, yaw_deg=37.0 * i)
    yd = L.yard()
    edging = yd["path_edging"]
    path = [Vector((x, y, 0.0)) for x, y in yd["paths"][edging["path"]]]
    lo, hi = edging["stone_size"]
    for a, b in zip(path, path[1:]):
        d = (b - a).normalized()
        side = Vector((-d.y, d.x, 0.0))
        for k in range(int((b - a).length / edging["spacing"])):
            for sgn in (-1, 1):
                p = a + d * (k * edging["spacing"] + rng.uniform(-0.05, 0.05)) + side * (sgn * edging["offset"])
                size = rng.uniform(lo, hi)
                s.ellipsoid((p.x, p.y, L.ground_z(p.x, p.y) + 0.12 * size), (0.5 * size, 0.4 * size, 0.32 * size), 8, 5,
                            yaw_deg=rng.uniform(0.0, 180.0))
    objs.append(s.finish(OBJECT_PREFIX + "env_stones_plants", "environment", smooth=True))

    s = Shape()
    ox, oy = L.OUTCROP["centre"]
    h_lo, h_hi = L.OUTCROP["height"]
    for i in range(6):                               # a pile of boulders
        a, r = rng.uniform(0.0, 2 * math.pi), L.OUTCROP["radius"] * rng.uniform(0.0, 0.6)
        h = rng.uniform(h_lo, h_hi)
        x, y = ox + r * math.cos(a), oy + r * math.sin(a)
        s.ellipsoid((x, y, L.ground_z(x, y) + 0.25 * h), (rng.uniform(2.5, 4.5), rng.uniform(2.0, 3.5), 0.75 * h), 12, 7,
                    yaw_deg=rng.uniform(0.0, 180.0))
    objs.append(s.finish(OBJECT_PREFIX + "env_outcrop", "environment", smooth=True))

    s = Shape()
    _hill_ridge(s)
    objs.append(s.finish(OBJECT_PREFIX + "env_far", "environment", ground_material(), smooth=True, closed=False))
    return [o for o in objs if o is not None]


_BUILDERS = {"walls": build_walls, "structure": build_structure, "roof": build_roof, "openings": build_openings,
             "props": build_props, "environment": build_environment}


def build_blockout(parts=None, scene=None) -> dict:
    """Build the grey-box proxies of the named parts in the current scene.

    Args:
        parts: any of ``"walls"``, ``"structure"`` (alias ``"timber"``), ``"roof"``,
            ``"openings"``, ``"props"``, ``"environment"``; ``None`` builds all six. Each part
            is built from layout.py alone, so any subset works; a part that already exists is
            rebuilt.
        scene: unused except to create the collections in; default the current scene.

    Returns ``{part: [objects]}``. The objects live in the collections ``blockout_<part>``;
    :func:`remove_part` deletes a part again.
    """
    built = {}
    for part in normalise_parts(parts):
        remove_part(part)
        part_collection(part, scene)
        built[part] = _BUILDERS[part]()
    return built


# --------------------------------------------------------------------------------- cameras and lighting
def _remove_rig(scene) -> None:
    """Delete the hero camera and sun a previous setup_hero() added."""
    for obj in list(scene.objects):
        if obj.get(RIG_PROPERTY):
            data = obj.data
            bpy.data.objects.remove(obj, do_unlink=True)
            if data is not None and data.users == 0:
                (bpy.data.cameras if isinstance(data, bpy.types.Camera) else bpy.data.lights).remove(data)
    for world in list(bpy.data.worlds):
        if world.get(RIG_PROPERTY):
            if scene.world == world:
                scene.world = None
            bpy.data.worlds.remove(world)


def add_layout_camera(name: str, scene=None, make_active=True):
    """Add the layout camera ``name`` (``"S1"`` ... ``"S5"``) exactly as layout.CAMERAS gives it."""
    scene = scene or bpy.context.scene
    cam = L.CAMERAS[name]
    coll = hs.get_collection(CAMERA_COLLECTION, parent=hs.get_collection(ROOT_COLLECTION, scene=scene))
    obj = hs.add_camera(scene, location=cam.pos, target=cam.aim, focal_mm=cam.focal_mm, sensor_mm=cam.sensor_mm,
                        fstop=cam.fstop, focus_distance=cam.focus_m, name="cam_" + name, make_active=make_active,
                        collection=coll)
    obj[RIG_PROPERTY] = True
    return obj


def setup_lighting(scene=None) -> dict:
    """The project light: the HDRI turned so its sun stands on the layout's azimuth, a sun lamp
    on the layout's sun vector, and the project's exposure, look and white balance.

    Returns the dict of :func:`common.setup_world_hdri` plus ``exposure`` (stops set on the scene).
    """
    scene = scene or bpy.context.scene
    light = hs.setup_world_hdri(scene, HDRI_ROLE, sun_lamp=True, sun_azimuth_deg=SUN_AZIMUTH_DEG,
                                sun_elevation_deg=L.SUN_ELEVATION, sun_angle_deg=L.SUN_ANGULAR_DIAMETER)
    light["world"][RIG_PROPERTY] = True
    if light["sun"] is not None:
        light["sun"][RIG_PROPERTY] = True
    light["exposure"] = light["exposure_ev"] + hs.EXPOSURE_BIAS_EV
    hs.setup_color(scene, exposure=light["exposure"], white_balance_k=hs.WHITE_BALANCE_K)
    return light


def setup_hero(scene=None, samples=HERO_SAMPLES, resolution=HERO_RESOLUTION) -> dict:
    """Set the scene up for the hero frame: Cycles, the project light, colour management and
    the hero camera (layout.HERO_CAMERA). Safe to call again; it replaces its own rig.

    Returns ``{"camera": object, "light": dict, "settings": dict}``.
    """
    scene = scene or bpy.context.scene
    _remove_rig(scene)
    settings = hs.setup_cycles(scene, HERO_QUALITY, samples=samples, resolution=resolution)
    hs.clear_post(scene)
    light = setup_lighting(scene)
    camera = add_layout_camera(L.HERO_CAMERA.name, scene)
    return {"camera": camera, "light": light, "settings": settings}


def render_hero(path, samples=HERO_SAMPLES, resolution=HERO_RESOLUTION, scene=None) -> dict:
    """Render the hero frame of whatever is in the scene to ``path`` (PNG).

    Sets up exactly the hero camera (layout.HERO_CAMERA: position, aim, focal length, f-stop,
    focus), the project light (HDRI + sun lamp on layout.SUN_VECTOR) and the project colour
    management, so every progress frame is framed and lit identically. Only ``samples`` and
    ``resolution`` may differ between stages.

    Returns the dict of :func:`common.render` (``seconds`` is the render time) with the keys
    ``light`` and ``camera`` added.
    """
    scene = scene or bpy.context.scene
    rig = setup_hero(scene, samples, resolution)
    stats = hs.render(scene, path, camera=rig["camera"])
    stats["light"], stats["camera"] = rig["light"], rig["camera"]
    return stats


def render_support(out_directory, names=SUPPORT_CAMERAS, samples=SUPPORT_SAMPLES, resolution=SUPPORT_RESOLUTION,
                   scene=None) -> dict:
    """Render the supporting layout cameras to ``blockout_<name>.png``. Call after setup_hero().

    Returns ``{name: seconds}``.
    """
    scene = scene or bpy.context.scene
    hs.setup_cycles(scene, "preview", samples=samples, resolution=resolution)
    times = {}
    for name in names:
        cam = add_layout_camera(name, scene, make_active=False)
        stats = hs.render(scene, os.path.join(out_directory, "blockout_%s.png" % name), camera=cam)
        times[name] = stats["seconds"]
    return times


def render_ortho(out_directory, views=None, samples=SUPPORT_SAMPLES, resolution=HERO_RESOLUTION, scene=None) -> dict:
    """Render the orthographic plan, front and side views to ``blockout_<view>.png``.

    Trees and the far hills are hidden for these (they would cover the building). Call after
    setup_hero(). Returns ``{view: seconds}``.
    """
    scene = scene or bpy.context.scene
    hs.setup_cycles(scene, "preview", samples=samples, resolution=resolution)
    hidden = [o for o in (bpy.data.objects.get(n) for n in ORTHO_HIDDEN) if o is not None and not o.hide_render]
    for obj in hidden:
        obj.hide_render = True
    coll = hs.get_collection(CAMERA_COLLECTION, parent=hs.get_collection(ROOT_COLLECTION, scene=scene))
    times = {}
    try:
        for view, spec in ORTHO_VIEWS.items():
            if views and view not in views:
                continue
            cam = hs.add_camera(scene, location=spec["location"], target=spec["target"], name="cam_ortho_" + view,
                                make_active=False, clip=(0.1, ORTHO_CLIP_END), collection=coll)
            cam.data.type = "ORTHO"
            cam.data.ortho_scale = spec["scale"]
            cam[RIG_PROPERTY] = True
            stats = hs.render(scene, os.path.join(out_directory, "blockout_%s.png" % view), camera=cam)
            times[view] = stats["seconds"]
    finally:
        for obj in hidden:
            obj.hide_render = False
    return times


# ------------------------------------------------------------------------------------------- comparison
def reference_in_hero_frame(resolution=HERO_RESOLUTION, path=None):
    """The concept painting scaled and cropped to the hero frame (a PIL image).

    Same mapping as layout.hero_fit_rms(): the painting's width is the frame's width and it is
    centred vertically (the painting is a little taller than 16:9, so a strip is cut off the
    top and the bottom).
    """
    from PIL import Image

    ref = Image.open(path or reference_path()).convert("RGB")
    w, h = resolution
    scale = w / ref.width
    ref = ref.resize((w, int(round(ref.height * scale))), Image.LANCZOS)
    top = (ref.height - h) // 2
    if top >= 0:
        return ref.crop((0, top, w, top + h))
    canvas = Image.new("RGB", (w, h))
    canvas.paste(ref, (0, -top))
    return canvas


def compare_to_reference(hero_path, side_by_side_path, overlay_path, ref_path=None, edge_threshold=22) -> None:
    """Write the two likeness images for a hero frame.

    side_by_side_path: the concept (left) and the render (right) at the same height and scale.
    overlay_path: the concept, dimmed, with the edges of the render drawn over it in cyan.
    """
    from PIL import Image, ImageFilter

    hero = Image.open(hero_path).convert("RGB")
    ref = reference_in_hero_frame(hero.size, ref_path)
    both = Image.new("RGB", (hero.width * 2 + 8, hero.height), (0, 0, 0))
    both.paste(ref, (0, 0))
    both.paste(hero, (hero.width + 8, 0))
    os.makedirs(os.path.dirname(os.path.abspath(side_by_side_path)), exist_ok=True)
    both.save(side_by_side_path, quality=90)
    grey = hero.convert("L").filter(ImageFilter.GaussianBlur(0.8))
    edges = grey.filter(ImageFilter.FIND_EDGES).point(lambda v: 255 if v > edge_threshold else 0)
    if hero.width >= 1600:                       # thicken the lines only where a pixel is small
        edges = edges.filter(ImageFilter.MaxFilter(3))
    frame = Image.new("L", hero.size, 0)
    frame.paste(edges.crop((2, 2, hero.width - 2, hero.height - 2)), (2, 2))      # drop the image border
    dim = ref.point(lambda v: int(v * 0.6))
    dim.paste(Image.new("RGB", hero.size, (0, 255, 255)), (0, 0), frame)
    dim.save(overlay_path, quality=90)


# ------------------------------------------------------------------------------------------------- main
def key_numbers(light=None) -> list:
    """The numbers a reviewer needs beside the renders, as printable lines."""
    cam = L.HERO_CAMERA
    lines = [
        "house: wall centrelines %.1f x %.1f m, outer faces %.2f x %.2f m, storey %.2f m (floor %+.2f .. plate soffit %+.2f)"
        % (2 * L.HOUSE_HALF_X, 2 * L.HOUSE_HALF_Y, 2 * L.FACE_OUT_X, 2 * L.FACE_OUT_Y, L.BRICK_HEIGHT, L.Z_FLOOR, L.Z_BRICK_TOP),
        "deck %+.2f, beam soffit %+.2f, plate top %+.2f, ridge cap top %+.3f, tank rim %+.2f"
        % (L.Z_DECK, L.Z_BEAM_SOFFIT, L.Z_PLATE_TOP, L.Z_RIDGE_CAP_TOP, L.TANK_RIM_Z),
        "roof: main %.0f deg, lean-tos %.0f deg; veranda posts at X %+.0f / Y %+.0f; tower centre %s"
        % (L.MAIN_PITCH, L.LEANTO_PITCH, L.VERANDA_POST_LINE_X, L.VERANDA_POST_LINE_Y, L.TOWER_CENTRE),
        "hero camera %s: pos %s -> aim %s, %.0f mm on %.0f mm, f/%g, focus %.1f m, euler %s"
        % (cam.name, cam.pos, cam.aim, cam.focal_mm, cam.sensor_mm, cam.fstop, cam.focus_m, cam.rotation_euler_deg),
        "sun: vector %s, elevation %.0f deg, azimuth %.1f deg (atan2 y, x), angular diameter %.1f deg"
        % (L.SUN_VECTOR, L.SUN_ELEVATION, SUN_AZIMUTH_DEG, L.SUN_ANGULAR_DIAMETER),
    ]
    if light:
        lines.append("HDRI %s, mapping rotation %.2f deg, metered exposure %.2f EV + bias %.1f EV, white balance %.0f K"
                     % (os.path.basename(light["hdri_path"]), light["rotation_deg"], light["exposure_ev"],
                        hs.EXPOSURE_BIAS_EV, hs.WHITE_BALANCE_K))
    return lines


def main(argv=None) -> int:
    """Build the whole blockout, render it and save the .blend (see the module docstring)."""
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--hero-only", action="store_true", help="render only the hero frame and the comparison images")
    ap.add_argument("--iter", type=int, default=0, help="also keep the hero frame as blockout_hero_iterNN.png")
    ap.add_argument("--samples", type=int, default=HERO_SAMPLES, help="hero samples (default %d)" % HERO_SAMPLES)
    ap.add_argument("--draft", action="store_true", help="half-size hero frame, 32 samples")
    ap.add_argument("--parts", default="", help="comma-separated parts to build (default: all)")
    args = ap.parse_args(argv)

    fails = L.self_check(verbose=False)
    if fails:
        print("layout self-check FAILED (%d):" % len(fails))
        for f in fails:
            print("  ", f)
        return 1
    renders = os.path.join(out_dir(), "renders")
    os.makedirs(renders, exist_ok=True)

    t0 = time.time()
    scene = hs.reset_scene()
    built = build_blockout([p for p in args.parts.split(",") if p] or None, scene)
    polys = sum(len(o.data.polygons) for objs in built.values() for o in objs)
    print("built %s: %d objects, %d faces in %.1f s"
          % (", ".join(built), sum(len(v) for v in built.values()), polys, time.time() - t0))

    hero_path = os.path.join(renders, "blockout_hero.png")
    resolution = (HERO_RESOLUTION[0] // 2, HERO_RESOLUTION[1] // 2) if args.draft else HERO_RESOLUTION
    stats = render_hero(hero_path, samples=32 if args.draft else args.samples, resolution=resolution, scene=scene)
    print("hero %dx%d, %d samples, %d threads: %.1f s, peak %.0f MiB -> %s"
          % (stats["resolution"] + (stats["samples"], stats["threads"], stats["seconds"], stats["peak_memory_mb"], hero_path)))
    for line in key_numbers(stats["light"]):
        print("  " + line)
    if args.iter:
        shutil.copyfile(hero_path, os.path.join(renders, "blockout_hero_iter%02d.png" % args.iter))
    if os.path.exists(reference_path()):
        compare_to_reference(hero_path, os.path.join(renders, "blockout_vs_ref.jpg"),
                             os.path.join(renders, "blockout_overlay.jpg"))
    if not args.hero_only:
        for name, seconds in render_support(renders, scene=scene).items():
            print("  %s: %.1f s" % (name, seconds))
        for name, seconds in render_ortho(renders, scene=scene).items():
            print("  %s: %.1f s" % (name, seconds))
        setup_hero(scene, args.samples, HERO_RESOLUTION)          # leave the file ready to render the hero frame
        for name in SUPPORT_CAMERAS:
            add_layout_camera(name, scene, make_active=False)
        print("saved", hs.save_blend(os.path.join(out_dir(), "blockout.blend")))
    print("total %.1f s" % (time.time() - t0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
