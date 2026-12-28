"""Building blocks of the village's houses: a mesh that collects painted pieces, and the export to the game.

Everything is in metres, Blender's axes (Z up, a house's front looks along -Y). A piece's colour attribute is the
paint of ``standard_building.frag``: R dirt, G wear (plaster off, brick showing), B wetness, A occlusion (baked by
``export``). Texture coordinates are metres on walls and ``textures.trim_uv`` on everything cut from the trim sheet.
"""
import math

import bmesh
import bpy
import numpy as np
from mathutils import Matrix, Vector, noise

from textures import TRIM, TRIM_EDGE_M, trim_uv

WOOD = ("planks", "painted", "beam")
#: how far (m) walls, posts and rafters wander from straight, and over what distance
WARP_M, WARP_SIZE_M = 0.014, 1.1


def fbm(x, y, seed, size, octaves=4):
    """Smooth noise around 0 (about -0.6 to 0.6), features of ``size`` metres."""
    return noise.fractal(Vector((x / size + seed * 17.3, y / size - seed * 9.1, seed * 3.7)), 1.0, 2.0, octaves)


def smooth(x, low, high):
    t = min(1.0, max(0.0, (x - low) / (high - low)))
    return t * t * (3 - 2 * t)


class Mesh:
    """Faces with their own corners: position, texture coordinate, paint, and one material a face."""

    def __init__(self):
        self.points, self.uvs, self.paint, self.faces, self.materials, self.smooth = [], [], [], [], [], []

    def face(self, material, points, uvs, paint=None, smooth_shaded=False):
        """One face, counter-clockwise seen from outside. paint: an (r, g, b) a corner, or None = clean."""
        first = len(self.points)
        self.points += [tuple(p) for p in points]
        self.uvs += [tuple(t) for t in uvs]
        self.paint += [tuple(c) for c in (paint or [(0, 0, 0)] * len(points))]
        self.faces.append(tuple(range(first, first + len(points))))
        self.materials.append(material)
        self.smooth.append(smooth_shaded)

    # ---- trim sheet pieces ------------------------------------------------------------------
    def beam(self, a, b, width, height, band, rng, up=(0, 0, 1), material="village_trim", dirt=0.12, roll=0.0, ground=None):
        """A box from ``a`` to ``b``, ``width`` across and ``height`` along ``up``, its grain along it.
        ground: the height of the earth, near which it is dusty."""
        a, b = Vector(a), Vector(b)
        if band in WOOD:        # nothing a carpenter nailed up here is quite straight
            a, b = (p + Vector([rng.uniform(-0.004, 0.004) for _ in range(3)]) for p in (a, b))
            roll += rng.uniform(-0.012, 0.012)
        along = b - a
        length = along.length
        x = along.normalized()
        side = Vector(up).cross(x)
        side = side.normalized() if side.length > 1e-4 else Vector((1, 0, 0)).cross(x).normalized()
        if roll:
            side = Matrix.Rotation(roll, 3, x) @ side
        top = x.cross(side)
        start, room = rng.uniform(0, 4), TRIM[band][0]
        cuts = max(1, round(length / 0.7))
        # The section, counter-clockwise seen from b: a rectangle with its edges broken.
        w, h = width / 2, height / 2
        c = min(0.16 * min(width, height), 0.014) if min(width, height) >= 0.04 else 0.0
        section = [(-w + c, h), (-w, h - c), (-w, -h + c), (-w + c, -h), (w - c, -h), (w, -h + c), (w, h - c), (w - c, h)] if c else \
            [(-w, h), (-w, -h), (w, -h), (w, h)]
        offsets = [rng.uniform(0, max(0.0, room - max(width, height) - 2 * TRIM_EDGE_M)) for _ in section]

        def painted(p):
            return min(1, dirt + (0.55 * smooth(ground + 0.6 - p.z, 0, 0.6) if ground is not None else 0)), 0, 0

        for k in range(cuts):
            s0, s1 = length * k / cuts, length * (k + 1) / cuts
            for n, (p, q) in enumerate(zip(section, section[1:] + section[:1])):
                span = min(math.hypot(q[0] - p[0], q[1] - p[1]), room)
                corners = [(s0, p, 0), (s0, q, span), (s1, q, span), (s1, p, 0)]
                points = [a + x * s + side * t[0] + top * t[1] for s, t, _ in corners]
                self.face(material, points, [trim_uv(band, start + s, offsets[n] + TRIM_EDGE_M + v) for s, _, v in corners], [painted(p) for p in points])
        for end, ring in ((a, section[::-1]), (b, section)):
            points = [end + side * t[0] + top * t[1] for t in ring]
            self.face(material, points, [trim_uv(band, start + t[0], TRIM_EDGE_M + (t[1] + h) * min(1, room / height)) for t in ring], [painted(p) for p in points])

    def tube(self, points, radius, band, sides=8, material="village_trim", caps=True, paint=(0.1, 0, 0), start=0.0):
        """A round bar along ``points``. radius: one, or one a point."""
        points = [Vector(p) for p in points]
        radii = [radius] * len(points) if isinstance(radius, (int, float)) else list(radius)
        rings, run, reference = [], start, None
        for k, p in enumerate(points):
            ahead = (points[min(k + 1, len(points) - 1)] - points[max(k - 1, 0)]).normalized()
            if reference is None:
                reference = ahead.cross(Vector((0, 1, 0)) if abs(ahead.y) < 0.9 else Vector((1, 0, 0))).normalized()
            reference = (reference - ahead * reference.dot(ahead)).normalized()
            other = ahead.cross(reference)
            if k:
                run += (p - points[k - 1]).length
            rings.append((run, [p + (reference * math.cos(t) + other * math.sin(t)) * radii[k]
                                for t in (2 * math.pi * s / sides for s in range(sides + 1))]))
        around = min(2 * math.pi * max(radii), TRIM[band][0])
        for (s0, low), (s1, high) in zip(rings, rings[1:]):
            for s in range(sides):
                self.face(material, [low[s], low[s + 1], high[s + 1], high[s]],
                          [trim_uv(band, r, around * t / sides) for r, t in ((s0, s), (s0, s + 1), (s1, s + 1), (s1, s))], [paint] * 4, True)
        if caps:
            for ring, way in ((rings[0][1], -1), (rings[-1][1], 1)):
                centre = sum(ring[:-1], Vector()) / sides
                self.face(material, ring[:-1][::way], [trim_uv(band, (p - centre).dot(reference), radii[0] + (p - centre).dot(other))
                                                       for p in ring[:-1][::way]], [paint] * sides)

    # ---- walls ------------------------------------------------------------------------------------
    def wall(self, start, end, bottom, top, material, wear, dirt, holes=(), dado=None, reveal=0.22, cell=0.16):
        """A plastered wall seen from the right of ``start`` -> ``end`` (its outside), as a painted grid.

        top: height, or [(u, height), ...] steps: the height from u on. holes: (u0, u1, z0, z1) openings, ``reveal``
        deep. dado: (height, material) of a painted band along its foot. wear, dirt: functions of (u, z), 0..1."""
        start, end = Vector((*start, 0)), Vector((*end, 0))
        length = (end - start).length
        x = (end - start).normalized()
        out = Vector((x.y, -x.x, 0))
        steps = [(0.0, top)] if isinstance(top, (int, float)) else list(top)

        def lines(low, high, fixed):
            stops = sorted({low, high, *(f for f in fixed if low < f < high)})
            result = [low]
            for a, b in zip(stops, stops[1:]):
                n = max(1, round((b - a) / cell))
                result += [a + (b - a) * (k + 1) / n for k in range(n)]
            return result

        us = lines(0.0, length, [s[0] for s in steps] + [h[k] for h in holes for k in (0, 1)])
        zs = lines(bottom, max(s[1] for s in steps), [s[1] for s in steps] + [h[k] for h in holes for k in (2, 3)] + ([dado[0]] if dado else []))
        seam = start.x * 0.7 + start.y * 1.3  # (no two walls start the textures at the same place)

        def corner(u, z):
            chipped = smooth(0.14 - min(u, length - u), 0, 0.14) * smooth(fbm(seam, z, 5, 0.6), -0.02, 0.2)     # the wall's upright edges
            return start + x * u + Vector((0, 0, z)), (u + seam, z), (min(1, max(0, dirt(u, z))), min(1, max(chipped, wear(u, z), 0)), 0)

        for u0, u1 in zip(us, us[1:]):
            u = (u0 + u1) / 2
            limit = [h for s, h in steps if s <= u + 1e-6][-1]
            for z0, z1 in zip(zs, zs[1:]):
                z = (z0 + z1) / 2
                if z > limit or any(h[0] < u < h[1] and h[2] < z < h[3] for h in holes):
                    continue
                corners = [corner(*c) for c in ((u0, z0), (u1, z0), (u1, z1), (u0, z1))]
                self.face(dado[1] if dado and z < dado[0] else material, *zip(*corners), True)
        inside = -out * reveal
        for u0, u1, z0, z1 in holes:
            for (ua, za), (ub, zb) in (((u0, z0), (u0, z1)), ((u0, z1), (u1, z1)), ((u1, z1), (u1, z0)), ((u1, z0), (u0, z0))):
                pa, ta, ca = corner(ua, za)
                pb, tb, cb = corner(ub, zb)
                along = (reveal, 0) if ua == ub else (0, reveal)
                self.face(material, [pa, pb, pb + inside, pa + inside], [ta, tb, (tb[0] + along[0], tb[1] + along[1]), (ta[0] + along[0], ta[1] + along[1])],
                          [(ca[0], ca[1] * 0.6, 0), (cb[0], cb[1] * 0.6, 0), (cb[0], 0, 0), (ca[0], 0, 0)])

    # ---- roofs --------------------------------------------------------------------------------------
    def sheet(self, corner, across, down, width, length, rng, metres=4.0, ridges=61, amplitude=0.008, material="village_roof_rust", bend=0.0):
        """A sheet of corrugated iron: ``corner``, unit vectors ``across`` its ridges and ``down`` along them.
        metres, ridges: what one repeat of its texture covers. bend: how far (m) its lower end is peeled up."""
        corner, across, down = Vector(corner), Vector(across), Vector(down)
        up = down.cross(across)
        up = up if up.z > 0 else -up
        pitch = metres / ridges
        columns = max(2, int(width / pitch * 4))
        u0, v0 = rng.randrange(ridges) * pitch, rng.uniform(0, metres)
        rows = [0.0, 0.55, 0.8, 1.0] if bend else [0.0, 1.0]
        lift = [0.0, 0.0, 0.3, 1.0] if bend else [0.0, 0.0]
        dirt = rng.uniform(0.0, 0.3)
        flip = across.cross(down).dot(up) < 0

        def point(c, r):
            s = width * c / columns
            p = corner + across * s + down * (length * rows[r]) + up * (amplitude * math.cos(2 * math.pi * s / pitch) + bend * lift[r] * (s / width))
            return p, ((u0 + s) / metres, (v0 - length * rows[r]) / metres)

        for r in range(len(rows) - 1):
            for c in range(columns):
                corners = [point(c, r), point(c + 1, r), point(c + 1, r + 1), point(c, r + 1)]
                corners = corners[::-1] if flip else corners
                self.face(material, *zip(*corners), [(dirt, 0, 0)] * 4, True)
                self.face(material, *zip(*[(p - up * 0.003, t) for p, t in corners[::-1]]), [(dirt, 0, 0)] * 4, True)     # its underside

    def slab(self, low, high, rng, bay=(2.4, 0.74), dirt=0.4):
        """Concrete cast in bays (no wider than the trim sheet's band) from corner ``low`` to corner ``high``."""
        (x0, y0, z0), (x1, y1, z1) = low, high
        nx, ny = max(1, round((x1 - x0) / bay[0])), max(1, math.ceil((y1 - y0) / bay[1]))
        dx, dy, z = (x1 - x0) / nx, (y1 - y0) / ny, (z0 + z1) / 2
        for i in range(nx):
            for j in range(ny):
                y = y0 + dy * (j + 0.5)
                self.beam((x0 + dx * i, y, z), (x0 + dx * (i + 1), y, z), dy, z1 - z0, "concrete", rng, dirt=dirt + rng.uniform(-0.12, 0.12))

    def picture(self, material, corner, right, up, width, height, area):
        """A flat picture: ``corner`` its lower left, area: (u0, v0, u1, v1) of the texture (Blender's V up)."""
        corner, right, up = Vector(corner), Vector(right) * width, Vector(up) * height
        u0, v0, u1, v1 = area
        nx, ny = max(1, round(width / 0.2)), max(1, round(height / 0.2))    # (as fine as the wall it follows)
        for i in range(nx):
            for j in range(ny):
                at = [((i + a) / nx, (j + b) / ny) for a, b in ((0, 0), (1, 0), (1, 1), (0, 1))]
                self.face(material, [corner + right * a + up * b for a, b in at], [(u0 + (u1 - u0) * a, v0 + (v1 - v0) * b) for a, b in at])


def build(mesh, name):
    """The Blender object of a Mesh, with corners that are the same merged."""
    data = bpy.data.meshes.new(name)
    data.from_pydata(mesh.points, [], mesh.faces)
    names = sorted(set(mesh.materials))
    for n in names:
        material = bpy.data.materials.new(n)
        material.use_backface_culling = True
        data.materials.append(material)
    data.polygons.foreach_set("material_index", [names.index(m) for m in mesh.materials])
    data.polygons.foreach_set("use_smooth", mesh.smooth)
    data.uv_layers.new(name="UVMap").data.foreach_set("uv", np.array(mesh.uvs, np.float32).ravel())
    paint = np.ones((len(mesh.paint), 4), np.float32)
    paint[:, :3] = mesh.paint
    data.color_attributes.new("Paint", "FLOAT_COLOR", "CORNER").data.foreach_set("color", paint.ravel())
    obj = bpy.data.objects.new(name, data)
    bpy.context.scene.collection.objects.link(obj)
    bm = bmesh.new()
    bm.from_mesh(data)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=0.0004)
    bmesh.ops.triangulate(bm, faces=bm.faces)       # (tangents need triangles and quads only)
    for v in bm.verts:      # one slow warp through everything, so what touches still touches
        v.co += noise.noise_vector(v.co / WARP_SIZE_M) * WARP_M
    bm.to_mesh(data)
    bm.free()
    return obj


def bake_occlusion(obj, samples=48, distance=1.6, floor=0.25, grime=0.5):
    """How open every corner is to its surroundings (the ground included), into the paint's alpha. Dirt gathers where it
    is closed: up to ``grime`` more of it."""
    scene = bpy.context.scene
    bpy.ops.mesh.primitive_plane_add(size=200, location=(0, 0, 0))
    ground = bpy.context.object
    scene.render.engine = "CYCLES"
    scene.cycles.samples = samples
    if scene.world is None:
        scene.world = bpy.data.worlds.new("World")
    scene.world.light_settings.distance = distance
    data = obj.data
    data.color_attributes.new("AO", "FLOAT_COLOR", "CORNER")
    data.color_attributes.active_color = data.color_attributes["AO"]
    for o in scene.objects:
        o.select_set(o == obj)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.bake(type="AO", target="VERTEX_COLORS")
    n = len(data.loops) * 4
    ao, paint = np.empty(n, np.float32), np.empty(n, np.float32)
    data.color_attributes["AO"].data.foreach_get("color", ao)
    data.color_attributes["Paint"].data.foreach_get("color", paint)
    paint[3::4] = np.clip(ao[0::4], floor, 1.0)
    paint[0::4] = np.clip(paint[0::4] + grime * (1 - ao[0::4]) ** 1.5, 0, 1)
    data.color_attributes["Paint"].data.foreach_set("color", paint)
    data.color_attributes.remove(data.color_attributes["AO"])
    bpy.data.objects.remove(ground)
    return float(paint[3::4].mean())


def export(obj, path, folders):
    """Write ``obj`` as glTF. folders: material name -> the material file it uses in the game."""
    data = obj.data
    data.color_attributes.active_color_index = data.color_attributes.render_color_index = 0
    for material in data.materials:
        material["material"] = folders[material.name]
    for o in bpy.context.scene.objects:
        o.select_set(o == obj)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.export_scene.gltf(filepath=path, export_format="GLTF_SEPARATE", use_selection=True, export_yup=True, export_tangents=True,
                              export_normals=True, export_vertex_color="ACTIVE", export_all_vertex_colors=False, export_materials="EXPORT",
                              export_extras=True, export_animations=False)
