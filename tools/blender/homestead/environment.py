#!/usr/bin/env python3
"""Homestead detail module "environment": the ground and everything that grows or lies on it, the
trees, the far savanna and hills, plus the scene's sky, fill light and final grade.

Replaces the grey proxies of blockout.build_environment() with (owner "environment" in layout.py):

    * terrain: one mesh following layout.ground_z() out to the horizon, 0.125 m cells round the house,
      true displacement at render time (adaptive dicing). Its material layers compacted red soil,
      loose dust (swept apron, under the deck, broom arcs), paler compacted paths, pebble-floored
      drip trenches, the damp patch at the tap with dried mud plates at its rim, the ash circle,
      and dry veld litter beyond the yard. Two painted ground maps (numpy, ~10 mm per pixel over
      32 x 37 m) carry the paths, dust, wetness, trenches, the bicycle track, footprints, dust-bath
      hollows and the soil fillets against every stump, stringer foot, drum, leg and stone.
    * scattered instances (Geometry Nodes, Poly Haven models): dry bunch grass in strips against the
      deck edge, the stair stringers, drums, legs and stones, then 25 % / 60 % cover beyond 8 / 15 m;
      dry weeds; green grass at the tap; low scrub, twiggy shrubs and grey-green bushes out to
      400 m; pebbles (10 / m2, 50 / m2 in the trenches), half-buried stones, twigs and bark.
    * placed stones: the ten loose stones of layout.LOOSE_STONES and the edging stones of the main
      path, sunk 20..50 mm, each with a soil fillet.
    * hand-built plants: three aloe rosettes (with dead lower leaves) and the pawpaw.
    * umbrella thorns T1 and T2 (with T1's weaver nests), the twelve small acacias of the layout and
      ~70 further acacias on the plain: a procedural trunk and limb skeleton (pipe-model radii,
      zig-zag limbs, a vase of limbs under a flat crown) carrying layered pads of fine bipinnate
      foliage - real leaf geometry instanced on invisible pad shells, no alpha cards.
    * the granite outcrop (scanned Namaqualand cliff and boulders) and the hill range: a polar
      height field whose skyline seen from the yard equals layout.HILL_RIDGE, carved by ridged
      noise into spurs and gullies, with rock on the steep faces, dry grass and scrub speckle on
      the slopes and distance haze (aerial perspective) in the material.

Hooks used by scene.py when "environment" is detailed:
    setup_lighting(scene)  the project light of blockout.setup_lighting (same sun, HDRI, exposure),
                           plus a camera-only sky with photographed clouds and a horizon haze band,
                           and a weak warm fill inside the room so the doorway reads as a dim
                           interior (ART_DIRECTION 5.2: #1c120c), not a black hole.
    setup_post(scene)      common.setup_post's lens effects plus the grade of ART_DIRECTION 5.2.

Usage::

    import environment
    objs = environment.build()            # -> list of objects, all in the collection "hs_environment"

Deterministic (seeded). Units: metres, Z up, front faces -Y.
"""
from __future__ import annotations

import math
import os
import random
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import bpy  # noqa: E402
import bmesh  # noqa: E402
from mathutils import Matrix, Vector  # noqa: E402
from mathutils import noise as mnoise  # noqa: E402

import common as hs  # noqa: E402
import layout as L  # noqa: E402
import blockout as bo  # noqa: E402

PART = "environment"
COLLECTION = "hs_environment"
PREFIX = "hs_env_"
SEED = 7319

# ------------------------------------------------------------------------------------------ constants
# Terrain mesh: fine cells over the yard, growing geometrically out to the horizon.
TERRAIN_FINE = (-20.0, 16.0, -22.0, 14.0)      # x0, x1, y0, y1 of the 0.125 m cells
TERRAIN_CELL = 0.125
TERRAIN_FAR = 4000.0                           # m, half size of the whole sheet
TERRAIN_GROWTH = 1.35
FAR_RELIEF_M = 0.5                             # layout.ground_z: +-0.5 m allowed beyond 30 m
FAR_RELIEF_FROM, FAR_RELIEF_TO = 30.0, 80.0    # ramp-in of that relief
TERRAIN_DICING_PX = 4.0                        # adaptive dicing of the displaced ground

# Ground maps (painted with numpy, sampled in the ground shader in world XY).
MAP_X0, MAP_X1, MAP_Y0, MAP_Y1 = -18.0, 14.0, -21.0, 16.0
MAP_RES = 0.0125                               # 12.5 mm per pixel
MAP_HEIGHT_RANGE = 0.12                        # 8-bit height: value 0.5 = 0, full range +-0.06 m
TRENCH_DEPTH = 0.030                           # ART_DIRECTION 3.16 / layout.yard
FILLET_HEIGHT = 0.03                           # soil and dust heaped against things (3.16: 30..60)
FILLET_REACH = 0.07                            # e-folding distance of a fillet, m
TYRE_GROOVE_DEPTH = 0.004

# Building + deck footprint in plan (no grass, no stones inside), from layout.
FOOTPRINT = ((L.DECK_EDGE_EAST_X, L.DECK_EDGE_FRONT_Y), (L.DECK_EDGE_WEST_X, L.DECK_EDGE_FRONT_Y),
             (L.DECK_EDGE_WEST_X, -L.FACE_OUT_Y), (L.FACE_OUT_X, -L.FACE_OUT_Y), (L.FACE_OUT_X, L.FACE_OUT_Y),
             (-L.FACE_OUT_X, L.FACE_OUT_Y), (-L.FACE_OUT_X, L.DECK_EDGE_SOUTH_Y),
             (L.DECK_EDGE_EAST_X, L.DECK_EDGE_SOUTH_Y))
HOUSE_BOX = (-L.FACE_OUT_X, -L.FACE_OUT_Y, L.FACE_OUT_X, L.FACE_OUT_Y)
STAIR_BOX = (L.STAIR_X0, L.STAIR_FOOT_Y, L.STAIR_X1, L.DECK_EDGE_FRONT_Y)

# Albedo multipliers per scan. The plain red_dirt_mud_01 already renders the sunlit-ground patch of
# ART_DIRECTION 5.2 (#b77c4c) at the project exposure; the others keep the bible's ratios to it
# (dust paler and less saturated, paths paler, veld straw-brown).
BASE_TINT = (1.05, 1.00, 0.95)        # red_dirt_mud_01 (126, 84, 53) -> compacted #a0683f
DUST_TINT = (0.95, 0.84, 0.70)        # sandy_gravel_02 (154, 115, 82) -> loose dust #b88357
PATH_TINT = (1.36, 1.28, 1.20)        # red_dirt_mud_01 -> paler compacted path
TRENCH_TINT = (1.25, 1.28, 1.09)         # red_laterite_soil_stones -> washed, pebbly drip line
VELD_TINT = (0.55, 0.40, 0.24)        # withered_grass (172, 147, 121) -> straw-brown veld litter
ROCKY_TINT = (0.81, 0.65, 0.61)       # dry_ground_rocks -> reddish tan gravelly soil
CRACK_TINT = (0.35, 0.24, 0.20)       # mud_cracked_dry_03 -> red mud plates at the tap rim
WET_MULTIPLY = (0.42, 0.38, 0.36)     # compacted soil -> damp #6b4129
ASH_RGB = (0.30, 0.29, 0.28)
BARK_TINT = (1.25, 1.10, 1.30)        # bark_brown_02 (95, 86, 64) -> fissured thorn bark #6b5a48
NEST_TINT = (1.25, 1.08, 0.72)          # riet_01 -> fresh straw of a weaver nest
ROCK_TINT = (0.56, 0.47, 0.49)        # rock_face_03 -> pink-brown granite of the hills
HILL_GRASS_TINT = (0.40, 0.31, 0.21)  # withered_grass -> dry grass slopes of the hills

# Foliage (ART_DIRECTION 3.17: #55622f, roughness 0.5, translucency).
LEAF_RGB_A = (0.048, 0.066, 0.017)    # dark olive
LEAF_RGB_B = (0.092, 0.106, 0.032)    # yellow-olive, sun-bleached
LEAF_TRANSLUCENCY = 0.35
FOLIAGE_DENSITY = 130.0                # leaf sprays per m2 of pad shell (top)
SPRAY_SCALE_SMALL = 1.8               # the layout's small acacias (30..200 m): larger, fewer sprays
SPRAY_SCALE_FAR = 2.8                 # acacias of the plain (45..650 m)
PAWPAW_LEAF_RGB = (0.060, 0.120, 0.022)
PAWPAW_STEM_FOOT_RGB = (0.095, 0.078, 0.056)   # old bark at the foot: dusty grey-brown
PAWPAW_STEM_TOP_RGB = (0.105, 0.125, 0.060)    # young stem under the crown: olive
PAWPAW_SCAR_RGB = (0.045, 0.036, 0.026)        # outlines of the leaf scars
SCAN_GRADE = {                        # imported stone scans: (base-colour multiplier, dust on upward faces 0..1)
    "pebbles": ((0.70, 0.62, 0.54), 0.45),     # the scans are clean pale quartzite; these lie in red dust
    "rocks": ((0.82, 0.76, 0.70), 0.30),
}
SCAN_DUST_RGB = (0.27, 0.15, 0.08)    # the yard's dust settled on them

# Aerial perspective (ART_DIRECTION 5.1): nothing nearer than 60 m, 10 % at 200 m, ~50 % at 1 km.
HAZE_START_M = 60.0
HAZE_SCALE_M = 1400.0
HAZE_AWAY_RGB = (0.35, 0.325, 0.32)    # linear radiance, warm grey dust haze away from the sun
HAZE_SUN_RGB = (0.56, 0.42, 0.31)     # warmer and brighter towards the sun (right of the hero frame)
SUN_XY = Vector((L.SUN_VECTOR[0], L.SUN_VECTOR[1], 0.0)).normalized()

# Camera-only sky (ART_DIRECTION 5.1): photographed cumulus, graded to #6c8fb5 above and a warm
# grey-white haze band (#b0b3b6) at the horizon. Linear radiances found by inverting the project's
# AgX look at the hero exposure.
CLOUD_HDRI = "kloofendal_48d_partly_cloudy_puresky"
CLOUD_TURN_DEG = 0.0                  # extra turn of the cloud sky about Z (composition)
SKY_GAIN = (1.0, 1.0, 1.0)            # multiplier on the cloud HDRI as the camera sees it
SKY_CLAMP = 20.0                      # radiance cap: the photographed sun never shows
HORIZON_RGB = (0.57, 0.54, 0.50)
HORIZON_SUN_RGB = (0.68, 0.60, 0.50)    # the haze band is warmer towards the sun
HORIZON_FALLOFF_DEG = 4.0
HORIZON_MAX = 0.85

# Interior fill: a dim warm area light under the loft so the doorway holds #1c120c.
FILL_POWER_W = 30.0
FILL_RGB = (1.0, 0.72, 0.50)

# Grade (ART_DIRECTION 5.2), applied in scene-linear before AgX.
GRADE_SATURATION = 1.10
GRADE_SHADOW_LIFT = (0.0040, 0.0024, 0.0010)
GRADE_SHADOW_KNEE = 0.06
GRADE_GAIN = (1.03, 1.0, 0.955)     # a little toward the golden light of the reference
LUMA = (0.2126, 0.7152, 0.0722)

# Scatter densities: instances per m2 where the density attribute is 1.
GRASS_STRIP_DENSITY = 40.0
GRASS_FIELD_DENSITY = 13.0
GRASS_FAR_DENSITY = 1.8
GRASS_FIELD_RADIUS = 70.0
GRASS_FAR_RADIUS = 170.0
PEBBLE_DENSITY = 10.0                 # ART_DIRECTION 3.16: 10 / m2, 50 / m2 along the drip lines
STONE_DENSITY = 0.25                  # 80..250 mm stones, one per 4 m2

N_FAR_ACACIAS = 70
TEXTURE_MAX_PX = 1024                 # this part's textures beyond the yard (veld, trench, bark, hills)
HERO_TEXTURES = ("red_dirt_mud_01", "sandy_gravel_02")
FAR_ACACIA_RING = (45.0, 650.0)


# ------------------------------------------------------------------------------------------ helpers
def _scene(scene=None):
    return scene or bpy.context.scene


def _coll(scene=None):
    return hs.get_collection(COLLECTION, scene=scene)


def _src(name, scene=None):
    """A hidden source collection under hs_environment (instance sources, templates)."""
    return hs.get_collection(PREFIX + "src_" + name, parent=_coll(scene))


def _ss(e0, e1, x):
    """numpy smoothstep from e0 to e1 (e0 > e1 allowed: falling)."""
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def _hash2(ix, iy, seed):
    h = np.sin(ix * 127.1 + iy * 311.7 + seed * 74.7) * 43758.5453
    return h - np.floor(h)


def _vnoise(x, y, scale, seed=0.0):
    """Smooth value noise 0..1 at feature size ``scale`` metres (numpy, deterministic)."""
    u = np.asarray(x, np.float64) / scale
    v = np.asarray(y, np.float64) / scale
    i, j = np.floor(u), np.floor(v)
    fu, fv = u - i, v - j
    fu = fu * fu * (3.0 - 2.0 * fu)
    fv = fv * fv * (3.0 - 2.0 * fv)
    a, b = _hash2(i, j, seed), _hash2(i + 1, j, seed)
    c, d = _hash2(i, j + 1, seed), _hash2(i + 1, j + 1, seed)
    return a + (b - a) * fu + (c - a) * fv + (a - b - c + d) * fu * fv


def _fbm(x, y, scale, seed=0.0, octaves=4):
    total, amp, norm = 0.0, 1.0, 0.0
    for k in range(octaves):
        total = total + amp * _vnoise(x, y, scale / (2.0 ** k), seed + 13.0 * k)
        norm += amp
        amp *= 0.5
    return total / norm


def _seg_dist(x, y, a, b):
    """Distance from points (x, y) to segment a-b (numpy)."""
    ax, ay = a
    bx, by = b
    dx, dy = bx - ax, by - ay
    t = np.clip(((x - ax) * dx + (y - ay) * dy) / max(dx * dx + dy * dy, 1e-12), 0.0, 1.0)
    return np.hypot(x - (ax + t * dx), y - (ay + t * dy))


def _poly_dist(x, y, pts):
    """Distance to a polyline."""
    d = None
    for a, b in zip(pts, pts[1:]):
        s = _seg_dist(x, y, a, b)
        d = s if d is None else np.minimum(d, s)
    return d


def _inside(x, y, poly):
    """Even-odd point-in-polygon test (numpy)."""
    inside = np.zeros(np.shape(x), bool)
    n = len(poly)
    for k in range(n):
        (x1, y1), (x2, y2) = poly[k], poly[(k + 1) % n]
        cond = (y1 > y) != (y2 > y)
        xint = x1 + (y - y1) * (x2 - x1) / ((y2 - y1) if y2 != y1 else 1e-12)
        inside ^= cond & (x < xint)
    return inside


def _box_dist(x, y, box):
    x0, y0, x1, y1 = box
    dx = np.maximum(np.maximum(x0 - x, 0.0), x - x1)
    dy = np.maximum(np.maximum(y0 - y, 0.0), y - y1)
    return np.hypot(dx, dy)


def _footprint_dist(x, y):
    """Distance outside the building + deck footprint (0 inside) and the inside mask."""
    d = _poly_dist(x, y, list(FOOTPRINT) + [FOOTPRINT[0]])
    ins = _inside(x, y, FOOTPRINT)
    return np.where(ins, 0.0, d), ins


def _set_visible(obj, visible):
    for attr in ("visible_camera", "visible_diffuse", "visible_glossy", "visible_transmission",
                 "visible_volume_scatter", "visible_shadow"):
        setattr(obj, attr, visible)


def _mesh_object(name, verts, faces, collection=None, smooth=True):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata([tuple(v) for v in verts], [], [tuple(f) for f in faces])
    mesh.validate()
    if smooth:
        mesh.shade_smooth()
    obj = bpy.data.objects.new(name, mesh)
    hs.link_object(obj, collection or _coll())
    return obj


def _grid_object(name, co, nr, nc, collection=None, keep=None):
    """A structured quad grid (nr rows x nc columns of vertices, row-major ``co``) as a mesh object.
    ``keep`` (bool array of shape (nr - 1, nc - 1)) leaves out the quads where it is False."""
    mesh = bpy.data.meshes.new(name)
    mesh.vertices.add(nr * nc)
    mesh.vertices.foreach_set("co", np.asarray(co, np.float32).ravel())
    j, i = np.mgrid[0:nr - 1, 0:nc - 1]
    a = (j * nc + i)[keep] if keep is not None else (j * nc + i).ravel()
    quads = np.stack([a, a + 1, a + nc + 1, a + nc], axis=1).astype(np.int32)
    nf = len(quads)
    mesh.loops.add(4 * nf)
    mesh.loops.foreach_set("vertex_index", quads.ravel())
    mesh.polygons.add(nf)
    mesh.polygons.foreach_set("loop_start", np.arange(0, 4 * nf, 4, dtype=np.int32))
    mesh.update(calc_edges=True)
    mesh.validate()
    mesh.shade_smooth()
    obj = bpy.data.objects.new(name, mesh)
    hs.link_object(obj, collection or _coll())
    return obj


def _float_attribute(obj, name, values):
    attr = obj.data.attributes.get(name) or obj.data.attributes.new(name, "FLOAT", "POINT")
    attr.data.foreach_set("value", np.asarray(values, np.float32).ravel())


def _output(mat):
    return next(n for n in mat.node_tree.nodes if n.bl_idname == "ShaderNodeOutputMaterial" and n.is_active_output)


def add_haze(mat, start_m=HAZE_START_M, scale_m=HAZE_SCALE_M):
    """Aerial perspective in a material: camera rays fade towards the dust-haze colour with distance.

    ``1 - exp(-(d - start_m) / scale_m)`` of the haze emission replaces the surface for camera rays
    only (lighting and bounce are untouched): 0 within ``start_m`` (60 m), 10 % at 200 m, 50 % at 1 km.
    The haze is warmer and brighter on the sun's side. Not for alpha cut-out materials.
    """
    tree = mat.node_tree
    out = _output(mat)
    if not out.inputs["Surface"].is_linked or any(n.label == "hs haze" for n in tree.nodes):
        return mat
    src = out.inputs["Surface"].links[0].from_socket
    g = hs.Graph(tree)
    cam = g.node("ShaderNodeCameraData", label="hs haze")
    far = g.math("MAXIMUM", g.math("SUBTRACT", cam.outputs["View Distance"], float(start_m)), 0.0)
    fac = g.math("SUBTRACT", 1.0, g.math("EXPONENT", g.math("DIVIDE", far, -float(scale_m))))
    path = g.node("ShaderNodeLightPath")
    fac = g.math("MULTIPLY", fac, path.outputs["Is Camera Ray"])
    geo = g.node("ShaderNodeNewGeometry")
    view = g.vmath("MULTIPLY", geo.outputs["Incoming"], (-1.0, -1.0, 0.0))       # horizontal view direction
    toward = g.vmath("DOT_PRODUCT", g.vmath("NORMALIZE", view), tuple(SUN_XY))
    side = g.math("MULTIPLY_ADD", toward, 0.5, 0.5, clamp=True)
    color = g.mix(side, HAZE_AWAY_RGB, HAZE_SUN_RGB, "RGBA")
    em = g.node("ShaderNodeEmission")
    g.set(em.inputs["Color"], color)
    em.inputs["Strength"].default_value = 1.0
    mix = g.node("ShaderNodeMixShader")
    g.link(fac, mix.inputs[0])
    g.link(src, mix.inputs[1])
    g.link(em.outputs[0], mix.inputs[2])
    g.link(mix.outputs[0], out.inputs["Surface"])
    return mat


_MATS = {}


def _material(key, factory):
    """Build a material once per build (cached by key)."""
    mat = _MATS.get(key)
    if mat is None or mat.name not in bpy.data.materials:
        mat = factory()
        _MATS[key] = mat
    return mat


# ------------------------------------------------------------------------------------------ the plan
def _plan() -> dict:
    """Deterministic placements every other builder shares: edging stones, loose stones, objects
    that get a soil fillet (x, y, radius), the aloes and the two big trees."""
    rng = random.Random(SEED)
    yd = L.yard()
    plan = {"yard": yd}
    # Edging stones of the main path: every 0.4 m both sides, some missing, a few kicked aside.
    edging = yd["path_edging"]
    path = [Vector((x, y, 0.0)) for x, y in yd["paths"][edging["path"]]]
    lo, hi = edging["stone_size"]
    stones = []
    for a, b in zip(path, path[1:]):
        d = (b - a).normalized()
        side = Vector((-d.y, d.x, 0.0))
        n = int((b - a).length / edging["spacing"])
        for k in range(n):
            for sgn in (-1, 1):
                if rng.random() < 0.12:
                    continue
                along = k * edging["spacing"] + rng.uniform(-0.06, 0.06)
                lateral = edging["offset"] + rng.uniform(-0.04, 0.04)
                if rng.random() < 0.07:
                    lateral += rng.uniform(0.1, 0.35)
                p = a + d * along + side * (sgn * lateral)
                stones.append((p.x, p.y, rng.uniform(lo, hi), rng.uniform(0, 360), rng.randrange(1 << 30)))
    plan["edging"] = stones
    plan["loose"] = [(x, y, s, rng.uniform(0, 360), rng.randrange(1 << 30)) for x, y, s in L.LOOSE_STONES]
    # Fillets: (x, y, radius) of everything that stands on the ground.
    fil = []
    for s in L.stumps():
        fil.append((s.x, s.y, s.size / 2))
    st = L.stairs()
    for m in st["stringers"]:
        fil.append((m.b[0], m.b[1] + 0.02, 0.06))
    for f in st["foot_stones"]:
        fil.append((f["centre"][0], f["centre"][1], 0.5 * max(f["size"][:2])))
    for b in st["back_steps"]:
        fil.append((b["centre"][0], b["centre"][1], b.get("dia", 0.45) / 2))
    for p in L.props():
        if p.rests_on != "ground" or p.leaning:
            continue
        r = p.radius if p.round else 0.8 * p.radius
        if r < 1.0 and MAP_X0 < p.pos[0] < MAP_X1 and MAP_Y0 < p.pos[1] < MAP_Y1:
            fil.append((p.pos[0], p.pos[1], r))
    cx, cy = L.TOWER_CENTRE
    hb = L.tower_half(0.0)
    for sx in (-1, 1):
        for sy in (-1, 1):
            fil.append((cx + sx * hb, cy + sy * hb, L.TOWER_LEG_DIA / 2))
    for x, y, s, *_ in stones + plan["loose"]:
        fil.append((x, y, 0.4 * s))
    for x, y, dia in L.ALOES:
        fil.append((x, y, 0.12 * dia / 0.6))
    for t in L.TREES:
        fil.append((t.x, t.y, t.trunk_dia / 2 * (1.3 if t.kind != "pawpaw" else 1.0)))
    plan["fillets"] = fil
    return plan


# ------------------------------------------------------------------------------------------ ground maps
def _ground_maps(plan):
    """Paint the two ground maps and return them as packed images.

    Map A (masks, 0..1): R compacted path, G loose dust, B wetness, A drip-trench floor.
    Map B: R height offset ((v - 0.5) * MAP_HEIGHT_RANGE metres: trenches, bicycle groove, footprints,
    dust-bath hollows, fillets), G green patch, B ash, A fillet mask (dusty soil heaped on contact).
    """
    yd = plan["yard"]
    w = int(round((MAP_X1 - MAP_X0) / MAP_RES))
    h = int(round((MAP_Y1 - MAP_Y0) / MAP_RES))
    A = np.zeros((h, w, 4), np.float32)
    B = np.zeros((h, w, 4), np.float32)
    rng = random.Random(SEED + 1)
    paths = list(yd["paths"].values())
    trenches = list(yd["drip_trenches"].values())
    wmin, wmax = yd["drip_trench_size"]["width"]
    damp = yd["tap_damp_patch"]
    ash = yd["ash_circle"]
    back = yd["back_yard_swept"]
    tyre = yd["tyre_track"]
    deck_box = (L.DECK_EDGE_EAST_X, L.DECK_EDGE_FRONT_Y, L.DECK_EDGE_WEST_X, L.DECK_EDGE_SOUTH_Y)
    fil = plan["fillets"]
    xs = MAP_X0 + (np.arange(w) + 0.5) * MAP_RES
    block = 192
    for r0 in range(0, h, block):
        r1 = min(h, r0 + block)
        ys = MAP_Y0 + (np.arange(r0, r1) + 0.5) * MAP_RES
        X, Y = np.meshgrid(xs, ys)
        n1 = _fbm(X, Y, 0.6, 1.0, 3)
        n2 = _fbm(X, Y, 2.5, 2.0, 3)
        ragged = (n1 - 0.5) * 0.12
        # paths: 0.5 m wide, ragged edges, a worn centre
        dp = np.min(np.stack([_poly_dist(X, Y, p) for p in paths]), axis=0)
        path = 1.0 - _ss(0.17, 0.33, dp + ragged)
        stair_foot = 1.0 - _ss(0.35, 0.75, np.hypot(X + 2.3, Y + 5.45) + ragged)
        path = np.maximum(path, stair_foot)
        # dust: swept apron (broom zone), under the deck, the swept back yard, kicked off the path edges
        fp_d, fp_in = _footprint_dist(X, Y)
        in_house = _box_dist(X, Y, HOUSE_BOX) <= 0.0
        apron = _inside(X, Y, yd["swept_apron"]).astype(np.float32)
        apron_soft = np.clip(apron * (1.3 * n2 - 0.3), 0.0, 0.8)
        under = fp_in & ~in_house
        backyard = 1.0 - _ss(back["radius"] * 0.8, back["radius"] * 1.15, np.hypot(X - back["centre"][0], Y - back["centre"][1]) + ragged)
        lanes = np.exp(-((dp - 0.42) / 0.12) ** 2) * 0.55
        dust = np.maximum.reduce([apron_soft * 0.85, under.astype(np.float32), backyard * 0.7, lanes])
        # trenches
        dt = np.full(X.shape, 99.0)
        for a, b in trenches:
            dt = np.minimum(dt, _seg_dist(X, Y, a, b))
        half = 0.5 * (wmin + (wmax - wmin) * _vnoise(X, Y, 0.9, 5.0))
        trench = 1.0 - _ss(half - 0.008, half + 0.012, dt)
        splash = np.exp(-((dt - half) / 0.25) ** 2) * (dt > half)
        # wetness: damp patch at the tap, the rain drum's overflow
        ddamp = np.hypot(X - damp["centre"][0], Y - damp["centre"][1])
        wet = 1.0 - _ss(0.25 * damp["dia"], 0.55 * damp["dia"], ddamp + 2.0 * ragged)
        greens = np.zeros_like(X)
        for gp in yd["green_patches"]:
            rr = math.sqrt(gp["area"] / math.pi)
            dg = np.hypot(X - gp["centre"][0], Y - gp["centre"][1])
            greens = np.maximum(greens, 1.0 - _ss(0.6 * rr, 1.2 * rr, dg + 2.0 * ragged))
        wet = np.maximum(wet, greens * 0.55)
        wet = np.maximum(wet, trench * 0.25 * n1)
        # height
        hgt = -TRENCH_DEPTH * (1.0 - _ss(0.2 * half, half + 0.006, dt)) * (0.85 + 0.3 * n1)
        hgt -= 0.004 * path * (0.6 + 0.4 * n2)                       # worn, compacted path
        dty = _poly_dist(X, Y, tyre)
        hgt += -TYRE_GROOVE_DEPTH * np.exp(-(dty / 0.013) ** 2) + 0.0012 * np.exp(-((dty - 0.03) / 0.012) ** 2)
        for cxy in yd["dust_baths"]:
            db = np.hypot(X - cxy[0], Y - cxy[1])
            hgt += -0.035 * np.clip(1.0 - (db / 0.16) ** 2, 0.0, 1.0) + 0.008 * np.exp(-((db - 0.2) / 0.05) ** 2)
            dust = np.maximum(dust, 1.0 - _ss(0.2, 0.32, db))
        # deck edge: dust and leaf litter heaped along the foot of the deck (fillets added below)
        ddeck = _box_dist(X, Y, deck_box)
        fmask = 0.45 * np.exp(-ddeck / 0.12) * (ddeck > 0) * (0.5 + n2)
        ashm = 1.0 - _ss(0.4 * ash["dia"], 0.6 * ash["dia"], np.hypot(X - ash["centre"][0], Y - ash["centre"][1]) + ragged)
        A[r0:r1, :, 0] = path
        A[r0:r1, :, 1] = np.clip(dust + 0.35 * splash * (1 - path), 0.0, 1.0)
        A[r0:r1, :, 2] = np.clip(wet, 0.0, 1.0)
        A[r0:r1, :, 3] = trench
        B[r0:r1, :, 0] = hgt
        B[r0:r1, :, 1] = greens
        B[r0:r1, :, 2] = ashm
        B[r0:r1, :, 3] = np.clip(fmask, 0.0, 1.0)
    # fillets against everything standing on the ground, painted in small windows
    for fx, fy, fr in fil:
        reach = fr + 0.45
        i0, i1 = int((fx - reach - MAP_X0) / MAP_RES), int((fx + reach - MAP_X0) / MAP_RES) + 1
        j0, j1 = int((fy - reach - MAP_Y0) / MAP_RES), int((fy + reach - MAP_Y0) / MAP_RES) + 1
        i0, j0, i1, j1 = max(i0, 0), max(j0, 0), min(i1, w), min(j1, h)
        if i1 <= i0 or j1 <= j0:
            continue
        X, Y = np.meshgrid(MAP_X0 + (np.arange(i0, i1) + 0.5) * MAP_RES, MAP_Y0 + (np.arange(j0, j1) + 0.5) * MAP_RES)
        dd = np.hypot(X - fx, Y - fy) - fr
        f = np.exp(-np.maximum(dd, 0.0) / FILLET_REACH) * (dd < 0.45) * (0.75 + 0.5 * _vnoise(X, Y, 0.06, 4.0))
        B[j0:j1, i0:i1, 3] = np.maximum(B[j0:j1, i0:i1, 3], f)
    B[..., 3] = np.clip(B[..., 3], 0.0, 1.0)
    B[..., 0] += FILLET_HEIGHT * B[..., 3]
    # footprints: pairs along the paths (stamped after the field so they cut into it)
    for p in (yd["paths"]["main"], yd["paths"]["to_tap"]):
        pts = [Vector((x, y, 0.0)) for x, y in p]
        for a, b in zip(pts, pts[1:]):
            d = (b - a).normalized()
            side = Vector((-d.y, d.x, 0.0))
            n = int((b - a).length / 0.33)
            for k in range(n):
                if rng.random() < 0.35:
                    continue
                c = a + d * (k * 0.33 + rng.uniform(-0.04, 0.04)) + side * ((0.09 if k % 2 else -0.09) + rng.uniform(-0.04, 0.04))
                if rng.random() < 0.5:
                    d2 = -d
                else:
                    d2 = d
                _stamp_footprint(B, c, d2, rng.uniform(0.0015, 0.0035))
    B[..., 0] = np.clip(0.5 + B[..., 0] / MAP_HEIGHT_RANGE, 0.0, 1.0)
    return _packed_image(PREFIX + "groundmap_a", A), _packed_image(PREFIX + "groundmap_b", B)


def _stamp_footprint(B, c, d, depth):
    """A bare/sandal footprint 0.26 x 0.10 m pressed ``depth`` metres into the height channel."""
    i0 = int((c.x - 0.2 - MAP_X0) / MAP_RES)
    j0 = int((c.y - 0.2 - MAP_Y0) / MAP_RES)
    n = int(0.4 / MAP_RES)
    h, w = B.shape[:2]
    if i0 < 0 or j0 < 0 or i0 + n >= w or j0 + n >= h:
        return
    xs = MAP_X0 + (np.arange(i0, i0 + n) + 0.5) * MAP_RES - c.x
    ys = MAP_Y0 + (np.arange(j0, j0 + n) + 0.5) * MAP_RES - c.y
    X, Y = np.meshgrid(xs, ys)
    u = X * d.x + Y * d.y            # along the foot
    v = -X * d.y + Y * d.x
    width = 0.045 + 0.012 * np.clip(u / 0.13, -1, 1)          # wider at the ball than the heel
    e = (u / 0.13) ** 2 + (v / width) ** 2
    B[j0:j0 + n, i0:i0 + n, 0] += -depth * np.clip(1.0 - e, 0.0, 1.0) ** 0.5


def _packed_image(name, arr):
    old = bpy.data.images.get(name)
    if old is not None:
        bpy.data.images.remove(old)
    h, w = arr.shape[:2]
    img = bpy.data.images.new(name, w, h, alpha=True, float_buffer=False)
    img.alpha_mode = "CHANNEL_PACKED"
    img.colorspace_settings.name = "Non-Color"
    img.pixels.foreach_set(np.ascontiguousarray(arr, np.float32).ravel())
    img.pack()
    return img


# ------------------------------------------------------------------------------------------ terrain
def _lines(lo, hi, step, far, growth):
    n = int(round((hi - lo) / step))
    pts = [lo + k * step for k in range(n + 1)]
    d, a, b = step, lo, hi
    while a > -far or b < far:
        d *= growth
        a, b = a - d, b + d
        pts = [a] + pts + [b]
    return pts


def _terrain_heights(X, Y):
    """layout.ground_z plus the far relief (+-0.5 m, ramped in from 30 m)."""
    gz = np.vectorize(L.ground_z)(X, Y)
    r = np.hypot(X, Y)
    relief = FAR_RELIEF_M * (2.0 * _fbm(X, Y, 55.0, 9.0, 3) - 1.0) * _ss(FAR_RELIEF_FROM, FAR_RELIEF_TO, r)
    return gz + relief


def _ground_material(map_a, map_b):
    """Layered, truly displaced yard soil driven by the painted maps; veld litter beyond the yard."""
    mat, g = hs.new_material(PREFIX + "ground")
    pos = g.node("ShaderNodeNewGeometry").outputs["Position"]
    sx, sy = 1.0 / (MAP_X1 - MAP_X0), 1.0 / (MAP_Y1 - MAP_Y0)
    uv = g.vmath("MULTIPLY_ADD", pos, (sx, sy, 0.0), c=(-MAP_X0 * sx, -MAP_Y0 * sy, 0.0))

    def channels(img):
        t = g.node("ShaderNodeTexImage", interpolation="Linear", extension="EXTEND")
        t.image = img
        g.link(uv, t.inputs["Vector"])
        sep = g.node("ShaderNodeSeparateColor", mode="RGB")
        g.link(t.outputs["Color"], sep.inputs["Color"])
        return sep.outputs[0], sep.outputs[1], sep.outputs[2], t.outputs["Alpha"]

    path_m, dust_m, wet_m, trench_m = channels(map_a)
    height_m, green_m, ash_m, fillet_m = channels(map_b)
    # distance from the building+deck box (for the veld), a few large noises
    cbx, cby = -0.965, -0.965
    rel = g.vmath("SUBTRACT", g.vmath("ABSOLUTE", g.vmath("SUBTRACT", pos, (cbx, cby, 0.0))), (4.14, 3.14, 1e4))
    bd = g.vmath("LENGTH", g.vmath("MAXIMUM", rel, (0.0, 0.0, 0.0)))
    patch = hs.mask_noise(g, scale_m=6.0, threshold=0.5, softness=0.35, seed=3.0)
    veld = g.math("MULTIPLY", g.map_range(bd, 10.0, 26.0, 0.0, 1.0, interpolation="SMOOTHSTEP"),
                  g.math("MULTIPLY_ADD", patch, 0.5, 0.55), clamp=True)
    veld = g.math("MAXIMUM", veld, g.map_range(bd, 25.0, 60.0, 0.0, 0.9))
    rocky_m = g.math("MULTIPLY", hs.mask_noise(g, scale_m=3.5, threshold=0.58, softness=0.12, seed=8.0),
                     g.map_range(bd, 3.0, 9.0, 0.2, 0.8))

    base = hs.detiled_layer(g, "ground.dirt_red", displaced=True, res="2k", roughness_offset=0.15, tint=BASE_TINT,
                            macro_value=0.10, second_rotation_deg=73.0)
    rocky = hs.pbr_layer(g, "ground.dirt_gravelly", displaced=True, res="2k", tint=ROCKY_TINT, rotation_deg=31.0)
    veld_l = hs.detiled_layer(g, "ground.grass_dry", displaced=True, res="2k", tint=VELD_TINT,
                              second_rotation_deg=73.0, macro_value=0.18, macro_scale_m=9.0)
    path_l = hs.pbr_layer(g, "ground.dirt_red", displaced=True, res="2k", tint=PATH_TINT, roughness_offset=0.05,
                          displacement_scale=0.3, rotation_deg=37.0, tile_scale=0.8)
    dust_l = hs.pbr_layer(g, "sandy_gravel_02", displaced=True, res="2k", tint=DUST_TINT, roughness_offset=0.12,
                          displacement_scale=0.5, rotation_deg=11.0)
    trench_l = hs.pbr_layer(g, "red_laterite_soil_stones", displaced=True, res="2k", tint=TRENCH_TINT)
    crack_l = hs.pbr_layer(g, "ground.mud_cracked_dry", displaced=True, res="2k", tint=CRACK_TINT, tile_scale=0.6)

    s = hs.mix_layers(g, base, rocky, rocky_m, height_blend=0.4)
    s = hs.mix_layers(g, s, veld_l, veld, height_blend=0.5)
    s = hs.mix_layers(g, s, path_l, path_m, height_blend=0.2)
    s = hs.mix_layers(g, s, dust_l, dust_m, height_blend=0.6, height_range_m=0.006)
    s = hs.mix_layers(g, s, dust_l, g.math("MULTIPLY", fillet_m, 0.7), blend_height=False)
    s = hs.mix_layers(g, s, trench_l, trench_m, height_blend=0.3)
    rim = g.math("MULTIPLY", g.math("MULTIPLY", wet_m, g.math("SUBTRACT", 1.0, wet_m)), 3.2, clamp=True)
    s = hs.mix_layers(g, s, crack_l, g.math("MULTIPLY", rim, g.math("SUBTRACT", 1.0, green_m)), height_blend=0.4)
    wet_l = hs.Layer(color=g.mix(1.0, s.color, WET_MULTIPLY, "RGBA", blend="MULTIPLY"), roughness=0.62,
                     metallic=0.0, height=s.height, ao=s.ao, normal=s.normal, normal_original=s.normal_original)
    s = hs.mix_layers(g, s, wet_l, g.math("POWER", wet_m, 0.8), blend_height=False)
    ash_l = hs.Layer(color=ASH_RGB + (1.0,), roughness=0.95, metallic=0.0, height=s.height)
    s = hs.mix_layers(g, s, ash_l, ash_m, blend_height=False)
    # macro value drift (5..20 m) so the yard never reads as a tiled sheet
    macro = g.node("ShaderNodeTexNoise", noise_dimensions="2D")
    g.link(pos, macro.inputs["Vector"])
    macro.inputs["Scale"].default_value = 1.0 / 14.0
    macro.inputs["Detail"].default_value = 3.0
    s.color = g.mix(1.0, s.color, g.math("MULTIPLY_ADD", macro.outputs["Fac"], 0.3, 0.85), "RGBA", blend="MULTIPLY")
    # broom arcs: concentric striations round random centres in the swept apron (Voronoi rings)
    vor = g.node("ShaderNodeTexVoronoi", voronoi_dimensions="2D", feature="F1")
    g.link(pos, vor.inputs["Vector"])
    vor.inputs["Scale"].default_value = 1.0 / 1.1
    rings = g.math("SINE", g.math("MULTIPLY", vor.outputs["Distance"], 2.0 * math.pi * 1.1 / 0.014))
    arc = g.math("MULTIPLY", g.map_range(vor.outputs["Distance"], 0.3, 0.45, 0.0, 1.0),
                 g.map_range(vor.outputs["Distance"], 0.75, 0.9, 1.0, 0.0))
    broom = g.math("MULTIPLY", g.math("MULTIPLY", rings, arc), g.math("MULTIPLY", dust_m, g.math("SUBTRACT", 1.0, path_m)))
    extra = g.math("ADD", g.math("MULTIPLY_ADD", height_m, MAP_HEIGHT_RANGE, -0.5 * MAP_HEIGHT_RANGE),
                   g.math("MULTIPLY", broom, 0.0008))
    x0, x1, y0, y1 = TERRAIN_FINE
    inner = g.vmath("SUBTRACT", g.vmath("ABSOLUTE", g.vmath("SUBTRACT", pos, (0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.0))),
                    (0.5 * (x1 - x0), 0.5 * (y1 - y0), -1e4))
    edge = g.math("MULTIPLY", -1.0, g.math("MAXIMUM", g.separate_xyz(inner)[0], g.separate_xyz(inner)[1]))
    fade = g.map_range(edge, 0.2, 1.5, 0.0, 1.0, interpolation="SMOOTHSTEP")      # 0 at the yard mesh's rim
    s.height = g.math("MULTIPLY", g.math("ADD", s.height, extra), fade)
    hs.finish_material(mat, g, s, displacement="both")
    add_haze(mat)
    return mat


def build_terrain(plan, map_a, map_b):
    """The ground: the yard (fine cells, adaptive dicing, true displacement), the plain round it
    (same vertices along the seam, displacement faded to zero there, no dicing: long quads would
    explode under pixel dicing) and an invisible copy of the whole sheet that carries the scatter
    density attributes. Returns ``(yard, plain, scatter_surface)``."""
    x0, x1, y0, y1 = TERRAIN_FINE
    xs = np.array(_lines(x0, x1, TERRAIN_CELL, TERRAIN_FAR, TERRAIN_GROWTH))
    ys = np.array(_lines(y0, y1, TERRAIN_CELL, TERRAIN_FAR, TERRAIN_GROWTH))
    X, Y = np.meshgrid(xs, ys)
    Z = _terrain_heights(X, Y)
    co = np.stack([X, Y, Z], axis=-1).reshape(-1, 3)
    cx = 0.5 * (xs[:-1] + xs[1:])
    cy = 0.5 * (ys[:-1] + ys[1:])
    CX, CY = np.meshgrid(cx, cy)
    fine = (CX > x0) & (CX < x1) & (CY > y0) & (CY < y1)
    mat = _material("ground", lambda: _ground_material(map_a, map_b))
    ix = np.where((xs >= x0 - 1e-6) & (xs <= x1 + 1e-6))[0]
    iy = np.where((ys >= y0 - 1e-6) & (ys <= y1 + 1e-6))[0]
    sub = co.reshape(len(ys), len(xs), 3)[iy[0]:iy[-1] + 1, ix[0]:ix[-1] + 1].reshape(-1, 3)
    yard = _grid_object(PREFIX + "terrain", sub, len(iy), len(ix))
    yard.data.materials.append(mat)
    hs.add_adaptive_subdivision(yard, pixel_size=TERRAIN_DICING_PX)
    plain = _grid_object(PREFIX + "savanna_floor", co, len(ys), len(xs), keep=~fine)
    plain.data.materials.append(mat)
    surf = _grid_object(PREFIX + "scatter_surface", co, len(ys), len(xs))
    _set_visible(surf, False)
    _density_attributes(surf, plan, X.ravel(), Y.ravel())
    return yard, plain, surf


def _density_attributes(obj, plan, X, Y):
    """Float attributes on the terrain that drive every scatter (0..1 per vertex)."""
    yd = plan["yard"]
    fp_d, fp_in = _footprint_dist(X, Y)
    in_house = _box_dist(X, Y, HOUSE_BOX) <= 0.0
    dp = np.min(np.stack([_poly_dist(X, Y, p) for p in yd["paths"].values()]), axis=0)
    on_path = 1.0 - _ss(0.3, 0.45, dp)
    apron = _inside(X, Y, yd["swept_apron"])
    back = yd["back_yard_swept"]
    swept = apron | (np.hypot(X - back["centre"][0], Y - back["centre"][1]) < back["radius"])
    dty = _poly_dist(X, Y, yd["tyre_track"])
    clump = np.clip(_fbm(X, Y, 1.6, 21.0, 3) * 1.9 - 0.35, 0.0, 1.6)
    clump_big = _fbm(X, Y, 9.0, 22.0, 3)
    r0 = np.hypot(X, Y)
    # strips: against the deck edge and walls, the stair stringers, round things standing on the ground
    strip = np.exp(-((fp_d - 0.14) / 0.16) ** 2) * (fp_d > 0.02)
    dstair = _box_dist(X, Y, STAIR_BOX)
    strip = np.maximum(strip, np.exp(-((dstair - 0.08) / 0.12) ** 2) * (dstair > 0.0) * (Y > L.STAIR_FOOT_Y + 0.15))
    under_edge = fp_in & ~in_house & (fp_d == 0) & (_box_dist(X, Y, (L.DECK_EDGE_EAST_X + 0.35, L.DECK_EDGE_FRONT_Y + 0.35,
                                                                     L.DECK_EDGE_WEST_X - 0.35, L.DECK_EDGE_SOUTH_Y - 0.35)) > 0)
    strip = np.maximum(strip, 0.35 * under_edge)
    for fx, fy, fr in plan["fillets"]:
        dd = np.hypot(X - fx, Y - fy) - fr
        strip = np.maximum(strip, np.exp(-((dd - 0.1) / 0.14) ** 2) * (dd > 0.0) * (0.9 if fr > 0.12 else 0.5))
    for a, b in yd["drip_trenches"].values():
        dt = _seg_dist(X, Y, a, b)
        strip = np.maximum(strip, 0.6 * np.exp(-((dt - 0.22) / 0.12) ** 2))
    strip *= (1.0 - on_path) * (dty > 0.06) * ~in_house
    strip *= np.clip(0.25 + clump, 0.0, 1.3)
    # field cover: none within 6 m, 25 % by 8..15 m, 60 % beyond 15 m (layout.yard grass_rule)
    cover = np.interp(fp_d, [0.0, 6.0, 8.5, 13.0, 17.0, GRASS_FIELD_RADIUS - 15, GRASS_FIELD_RADIUS],
                      [0.0, 0.0, 0.25, 0.3, 0.6, 0.6, 0.0])
    field = cover * np.clip(clump * (0.5 + clump_big), 0.0, 1.6) * (1.0 - on_path) * ~swept * (dty > 0.08)
    far = np.interp(r0, [GRASS_FIELD_RADIUS - 20, GRASS_FIELD_RADIUS, GRASS_FAR_RADIUS - 40, GRASS_FAR_RADIUS],
                    [0.0, 0.35, 0.35, 0.0]) * np.clip(clump_big * 1.6 - 0.2, 0.0, 1.0)
    weeds = np.clip(0.45 * strip + 0.12 * field, 0.0, 1.0)
    green = np.zeros_like(X)
    for gp in yd["green_patches"]:
        rr = math.sqrt(gp["area"] / math.pi)
        green = np.maximum(green, 1.0 - _ss(0.5 * rr, 1.3 * rr, np.hypot(X - gp["centre"][0], Y - gp["centre"][1])))
    shrub_small = np.interp(fp_d, [0, 9, 14, 120, 160], [0, 0, 1, 1, 0]) * np.clip(clump_big * 2.0 - 0.7, 0, 1) * (1 - on_path)
    shrub_big = np.interp(r0, [0, 22, 30, 380, 420], [0, 0, 1, 1, 0]) * np.clip(_fbm(X, Y, 30.0, 23.0, 2) * 2.2 - 0.8, 0, 1)
    # pebbles and stones: in the yard; 5x along the drip trenches; few on paths and in the swept apron
    yard = np.interp(fp_d, [0, 14, 22], [1, 1, 0]) * ~in_house
    trench = np.zeros_like(X)
    wmax = yd["drip_trench_size"]["width"][1]
    for a, b in yd["drip_trenches"].values():
        trench = np.maximum(trench, (_seg_dist(X, Y, a, b) < 0.5 * wmax).astype(np.float64))
    pebbles = yard * (1.0 - 0.6 * on_path) * (1.0 - 0.4 * apron) * (1.0 - trench) * (0.6 + 0.8 * _fbm(X, Y, 1.2, 24.0, 2))
    stones = yard * (1.0 - 0.8 * on_path) * (1.0 - 0.5 * apron) * (fp_d > 0.2)
    t1 = L.TREES[0]
    litter = np.clip(0.15 * yard + np.exp(-(np.hypot(X - t1.x, Y - t1.y) / 4.5) ** 2), 0, 1) * (1 - 0.7 * on_path) * ~in_house
    for name, arr in (("grass_strip", strip), ("grass_field", field), ("grass_far", far), ("weeds", weeds),
                      ("green", green), ("shrub_small", shrub_small), ("shrub_big", shrub_big),
                      ("pebbles", pebbles), ("pebbles_trench", trench), ("stones", stones), ("litter", litter)):
        _float_attribute(obj, name, np.clip(arr, 0.0, 2.0))


# ------------------------------------------------------------------------------------------ imported sources
def _downscale_textures(objs, max_px):
    """Shrink the image textures of imported models to ``max_px`` on their long side (in memory only).
    Grass, scrub and pebbles are never seen closer than a few metres; their 2k maps would cost
    Blender and Cycles a copy each."""
    seen = set()
    for o in objs:
        for slot in getattr(o, "material_slots", ()):
            mat = slot.material
            if mat is None or mat.node_tree is None:
                continue
            for n in mat.node_tree.nodes:
                img = getattr(n, "image", None)
                if img is None or img.name in seen:
                    continue
                seen.add(img.name)
                w, h = img.size
                if max(w, h) > max_px:
                    k = max_px / max(w, h)
                    img.scale(max(1, int(w * k)), max(1, int(h * k)))


def _grade_scans(objs, mult, dust):
    """Seat imported stone scans in the yard: multiply their base colour by ``mult`` and settle
    ``dust`` (0..1) of the red soil on their upward faces. Each material is graded once."""
    for o in objs:
        if o.type != "MESH":
            continue
        for mat in o.data.materials:
            if mat is None or mat.get(PREFIX + "graded"):
                continue
            mat[PREFIX + "graded"] = True
            bsdf = next((n for n in mat.node_tree.nodes if n.bl_idname == "ShaderNodeBsdfPrincipled"), None)
            if bsdf is None:
                continue
            g = hs.Graph(mat.node_tree)
            inp = bsdf.inputs["Base Color"]
            src = inp.links[0].from_socket if inp.links else tuple(inp.default_value)
            col = g.mix(1.0, src, tuple(mult) + (1.0,), "RGBA", blend="MULTIPLY")
            if dust > 0.0:
                nz = g.separate_xyz(g.node("ShaderNodeNewGeometry").outputs["Normal"])[2]
                col = g.mix(g.map_range(nz, 0.5, 0.95, 0.0, dust), col, SCAN_DUST_RGB + (1.0,), "RGBA")
            g.link(col, inp)


def _import_sources(key, model_id, variant=None, translucency=0.0, filter_fn=None, max_px=1024):
    """Import a Poly Haven set once into a hidden source collection; returns the collection."""
    coll = bpy.data.collections.get(PREFIX + "src_" + key)
    if coll is not None and len(coll.objects):
        return coll
    coll = _src(key)
    objs = hs.import_model(model_id, collection=coll, variant=variant, translucency=translucency)
    _downscale_textures(objs, max_px)
    if key in SCAN_GRADE:
        _grade_scans(objs, *SCAN_GRADE[key])
    for o in list(objs):
        keep = o.type == "MESH" and (filter_fn is None or filter_fn(o))
        if not keep:
            bpy.data.objects.remove(o, do_unlink=True)
            continue
        o.location = (0.0, 0.0, 0.0)
    return coll


def _lod0(o):
    return "LOD" not in o.name or "LOD0" in o.name


def _scatter(name, terrain, coll, attr, density, scale, sink=0.0, tilt=6.0, align=0.0, seed=0, min_distance=0.0):
    host = hs.scatter_on_surface(terrain, coll, density=density, density_attribute=attr, seed=seed, scale=scale,
                                 yaw_deg=360.0, tilt_deg=tilt, align_to_normal=align, min_distance=min_distance,
                                 sink_m=sink, name=PREFIX + name, collection=_coll())
    return host


def build_ground_cover(terrain):
    """Grass, weeds, scrub, pebbles, stones and litter scattered on the terrain (all instances)."""
    grass_tall = _import_sources("grass_tall", "grass_medium_02", variant="dry", translucency=0.45, filter_fn=_lod0)
    grass_low = _import_sources("grass_low", "grass_medium_01", variant="dry", translucency=0.45, filter_fn=_lod0)
    grass_green = _import_sources("grass_green", "grass_medium_01", translucency=0.4, filter_fn=_lod0)
    weeds = _import_sources("weeds", "nettle_plant", variant="dry", translucency=0.35, filter_fn=_lod0)
    weeds_green = _import_sources("weeds_green", "weed_plant_02", translucency=0.4, filter_fn=_lod0, max_px=512)
    shrub_small = _import_sources("shrub_small", "wild_rooibos_bush", translucency=0.3, max_px=512)
    shrub_twig = _import_sources("shrub_twig", "shrub_02", translucency=0.3, max_px=512)
    shrub_big = _import_sources("shrub_big", "searsia_lucida", translucency=0.3,
                                filter_fn=lambda o: _lod0(o) and o.name[len("searsia_lucida_")] in "defg", max_px=512)
    pebbles = _import_sources("pebbles", "namaqualand_stones_01", max_px=512)
    rocks = _import_sources("rocks", "namaqualand_rocks_01", max_px=1024)
    twigs = _import_sources("twigs", "dry_branches_medium_01", max_px=512)
    tufts = hs.get_collection(PREFIX + "src_tufts", parent=_coll())     # tall and low tufts mixed
    if not len(tufts.objects):
        for o in list(grass_tall.objects) + list(grass_low.objects)[:3]:
            tufts.objects.link(o)
    litter = hs.get_collection(PREFIX + "src_litter", parent=_coll())
    if not len(litter.objects):
        for o in list(twigs.objects):
            litter.objects.link(o)
    out = [
        _scatter("grass_strip", terrain, tufts, "grass_strip", GRASS_STRIP_DENSITY, (1.4, 2.5), sink=0.015, tilt=8, seed=1),
        _scatter("grass_field", terrain, tufts, "grass_field", GRASS_FIELD_DENSITY, (1.9, 3.3), sink=0.015, tilt=7, seed=2),
        _scatter("grass_far", terrain, grass_tall, "grass_far", GRASS_FAR_DENSITY, (2.6, 3.6), sink=0.02, tilt=6, seed=3),
        _scatter("grass_green", terrain, grass_green, "green", 40.0, (0.9, 1.6), sink=0.01, tilt=8, seed=4),
        _scatter("weeds", terrain, weeds, "weeds", 6.0, (1.6, 3.0), sink=0.01, tilt=10, seed=5),
        _scatter("weeds_green", terrain, weeds_green, "green", 6.0, (0.7, 1.2), sink=0.01, tilt=10, seed=6),
        _scatter("shrub_small", terrain, shrub_small, "shrub_small", 0.05, (0.8, 1.6), sink=0.03, tilt=5, seed=7),
        _scatter("shrub_twig", terrain, shrub_twig, "shrub_small", 0.012, (0.5, 1.0), sink=0.03, tilt=4, seed=8),
        _scatter("shrub_big", terrain, shrub_big, "shrub_big", 0.006, (0.7, 1.3), sink=0.05, tilt=3, seed=9),
        _scatter("pebbles", terrain, pebbles, "pebbles", PEBBLE_DENSITY, (0.2, 0.7), sink=0.008, tilt=25, align=1.0, seed=10),
        _scatter("pebbles_trench", terrain, pebbles, "pebbles_trench", 5 * PEBBLE_DENSITY, (0.2, 0.55),
                 sink=TRENCH_DEPTH * 0.85, tilt=25, align=1.0, seed=11),
        _scatter("stones", terrain, rocks, "stones", STONE_DENSITY, (0.4, 1.15), sink=0.035, tilt=20, align=1.0,
                 seed=12, min_distance=0.6),
        _scatter("litter", terrain, litter, "litter", 0.6, (0.12, 0.3), sink=0.004, tilt=5, align=1.0, seed=13),
    ]
    return out


def build_stones(plan):
    """The ten loose stones of the layout and the main path's edging stones, sunk 20..50 mm."""
    rocks = _import_sources("rocks", "namaqualand_rocks_01")
    small = _import_sources("pebbles", "namaqualand_stones_01")
    pool = list(rocks.objects) + [o for o in small.objects if max(o.dimensions) > 0.1]
    out = []
    for k, (x, y, size, yaw, seed) in enumerate(plan["loose"] + plan["edging"]):
        rng = random.Random(seed)
        src = pool[seed % len(pool)]
        s = size / max(src.dimensions)
        sink = min(0.05, max(0.02, 0.3 * size))
        z = L.ground_z(x, y) - sink
        name = PREFIX + ("stone_loose_%02d" % k if k < len(plan["loose"]) else "stone_edge_%03d" % (k - len(plan["loose"])))
        o = hs.instance_object(src, name=name, location=(x, y, z),
                               rotation_deg=(rng.uniform(-8, 8), rng.uniform(-8, 8), yaw), scale=s, collection=_coll())
        out.append(o)
    return out


# ------------------------------------------------------------------------------------------ tubes and trees
def _tube(bm, pts, radii, segs, rng=None, flare=None, cap=True):
    """A tube along ``pts`` with ``radii`` (parallel-transport frames), added to ``bm``.

    ``flare`` (z0, height, amount, lobes) swells the base into root buttresses.
    """
    n = len(pts)
    t_prev = (pts[1] - pts[0]).normalized()
    ref = Vector((0.0, 0.0, 1.0)) if abs(t_prev.z) < 0.9 else Vector((1.0, 0.0, 0.0))
    nrm = t_prev.cross(ref).normalized()
    phase = rng.uniform(0.0, 6.28) if rng else 0.0
    rings = []
    for i, p in enumerate(pts):
        t = (pts[min(i + 1, n - 1)] - pts[max(i - 1, 0)]).normalized()
        nrm = t_prev.rotation_difference(t) @ nrm
        nrm = (nrm - t * nrm.dot(t)).normalized()
        t_prev = t
        b = t.cross(nrm)
        ring = []
        for k in range(segs):
            a = 2.0 * math.pi * k / segs
            r = radii[i]
            if rng is not None:
                r *= 1.0 + 0.07 * math.sin(3.0 * a + phase + 0.7 * i) + 0.04 * math.sin(7.0 * a - phase)
            if flare is not None:
                z0, hgt, amount, lobes = flare
                f = math.exp(-max(p.z - z0, 0.0) / hgt)
                r *= 1.0 + amount * f * (0.55 + 0.45 * math.cos(lobes * a + phase) ** 2)
            ring.append(bm.verts.new(p + (nrm * math.cos(a) + b * math.sin(a)) * r))
        rings.append(ring)
    for r0, r1 in zip(rings, rings[1:]):
        for k in range(segs):
            bm.faces.new((r0[k], r0[(k + 1) % segs], r1[(k + 1) % segs], r1[k]))
    if cap:
        bm.faces.new(rings[-1])


def _curve(a, b, rng, rise=0.7, bend=0.15, kink=0.06, n=None, step=0.22):
    """Points from a to b: a quadratic Bezier that climbs first (``rise``), with zig-zag kinks."""
    span = b - a
    length = span.length
    n = n or max(4, int(length / step) + 1)
    horiz = Vector((span.x, span.y, 0.0))
    c = a + horiz * bend + Vector((0.0, 0.0, span.z * rise))
    side = horiz.normalized().cross(Vector((0, 0, 1))) if horiz.length > 1e-6 else Vector((1, 0, 0))
    kinks = [rng.uniform(-1, 1) * kink * length for _ in range(3)]
    pts = []
    for i in range(n):
        t = i / (n - 1)
        p = a * (1 - t) ** 2 + c * 2 * t * (1 - t) + b * t * t
        k = (kinks[0] * math.sin(math.pi * t) + kinks[1] * math.sin(2 * math.pi * t)
             + kinks[2] * math.sin(3 * math.pi * t)) * (1 - t)
        pts.append(p + side * k + Vector((0, 0, 0.3 * k)))
    return pts


class Pad:
    """A foliage pad of a thorn-tree crown: centre, radius and thickness (m)."""

    def __init__(self, c, r, t, tier=0):
        self.c, self.r, self.t, self.tier = c, r, t, tier

    @property
    def base(self):
        return self.c - Vector((0.0, 0.0, 0.35 * self.t))


def _crown_pads(rng, cx, cy, z_top, R, depth):
    """Dart-thrown pads under a flat top, drooping towards the rim, plus a lower tier."""
    scale = R / 4.5
    pads = []
    for _ in range(900):
        r = rng.uniform(0.8, 1.35) * max(scale, 0.45)
        rho = R * math.sqrt(rng.random())
        if rho + 0.55 * r > R:
            continue
        a = rng.uniform(0.0, 2 * math.pi)
        c = Vector((cx + rho * math.cos(a), cy + rho * math.sin(a), 0.0))
        if any((Vector((c.x, c.y)) - Vector((p.c.x, p.c.y))).length < 0.72 * (r + p.r) for p in pads):
            continue
        t = depth * rng.uniform(0.30, 0.45)
        droop = depth * 0.45 * (rho / R) ** 2
        c.z = z_top - 0.5 * t - droop + rng.uniform(-0.07, 0.07) * depth
        pads.append(Pad(c, r, t))
    lower = []
    for p in pads:
        out = Vector((p.c.x - cx, p.c.y - cy, 0.0))
        if out.length > 0.3 * R and rng.random() < 0.45:
            c = p.c + out.normalized() * 0.3 * p.r - Vector((0, 0, depth * rng.uniform(0.45, 0.7)))
            lower.append(Pad(c, 0.65 * p.r, 0.8 * p.t, tier=1))
    return pads + lower


def _pad_shell(bm, pad, rng):
    """A lumpy flattened ellipsoid round a pad: the surface the leaf sprays are scattered on."""
    m = Matrix.Translation(pad.c)
    res = bmesh.ops.create_icosphere(bm, subdivisions=2, radius=1.0, matrix=Matrix.Identity(4))
    off = Vector((rng.uniform(0, 100), rng.uniform(0, 100), rng.uniform(0, 100)))
    for v in res["verts"]:
        p = v.co.copy()
        lump = 1.0 + 0.22 * (mnoise.noise(p * 1.6 + off) ) + 0.1 * mnoise.noise(p * 3.7 + off)
        z = p.z * (0.42 if p.z > 0 else 0.62)
        v.co = m @ Vector((p.x * pad.r * lump, p.y * pad.r * lump, z * pad.t * lump * 1.15))


def _tree_skeleton(rng, x, y, z0, height, R, depth, trunk_r, fork_h, pads, n_limbs):
    """Branch tubes ``(points, radii, segments)`` from the ground to every pad: trunk, limbs,
    sub-branches, twigs, and a fan of fine twigs inside each pad."""
    out = []
    lean = Vector((rng.uniform(-1, 1), rng.uniform(-1, 1), 0.0)) * 0.06 * fork_h
    base = Vector((x, y, z0 - 0.3))
    fork = Vector((x, y, z0 + fork_h)) + lean
    trunk = _curve(base, fork, rng, rise=0.5, bend=0.5, kink=0.04, step=0.15)
    out.append((trunk, [trunk_r * (1.0 - 0.18 * i / (len(trunk) - 1)) for i in range(len(trunk))], 18, "trunk"))
    top = [p for p in pads if p.tier == 0]
    angle = lambda p: math.atan2(p.c.y - fork.y, p.c.x - fork.x)
    start = rng.uniform(-math.pi, math.pi)
    order = sorted(top, key=lambda p: (angle(p) - start) % (2 * math.pi))
    groups = [order[i * len(order) // n_limbs:(i + 1) * len(order) // n_limbs] for i in range(n_limbs)]
    total = sum(p.r ** 2 for p in pads)
    r_fork = trunk_r * 0.82
    children = {id(p): [] for p in top}
    for q in pads:
        if q.tier == 1:
            children[id(min(top, key=lambda tp: (tp.c - q.c).length))].append(q)
    for grp in groups:
        if not grp:
            continue
        kids = grp + [q for p in grp for q in children[id(p)]]
        w = sum(p.r ** 2 for p in kids) / total
        cxy = sum((Vector((p.c.x, p.c.y, 0.0)) * p.r ** 2 for p in grp), Vector()) / sum(p.r ** 2 for p in grp)
        zmin = min(p.base.z for p in kids)
        end = Vector((fork.x + (cxy.x - fork.x) * 0.5, fork.y + (cxy.y - fork.y) * 0.5,
                      max(fork.z + 0.5 * (zmin - fork.z), zmin - 0.45 * depth)))
        r_l = r_fork * math.sqrt(w) * 1.05
        pts = _curve(fork - Vector((0, 0, 0.25)), end, rng, rise=0.8, bend=0.12, kink=0.07)
        out.append((pts, [r_l * (1.0 - 0.25 * i / (len(pts) - 1)) for i in range(len(pts))], 12, "limb"))
        # sub-branches: pairs of pads round the limb end
        rest = sorted(grp, key=lambda p: math.atan2(p.c.y - end.y, p.c.x - end.x))
        subs = [rest[i:i + 2] for i in range(0, len(rest), 2)]
        for sg in subs:
            ws = sum(p.r ** 2 + sum(q.r ** 2 for q in children[id(p)]) for p in sg) / total
            r_s = r_fork * math.sqrt(ws) * 0.95
            sc = sum((p.base for p in sg), Vector()) / len(sg)
            mid = end + (Vector((sc.x, sc.y, 0.0)) - Vector((end.x, end.y, 0.0))) * 0.55
            mid.z = min(p.base.z for p in sg) - 0.12 * depth
            p1 = _curve(end - (end - pts[-3]).normalized() * 0.1, mid, rng, rise=0.5, bend=0.3, kink=0.08)
            out.append((p1, [r_s * (1.0 - 0.3 * i / (len(p1) - 1)) for i in range(len(p1))], 9, "branch"))
            for p in sg:
                r_t = max(0.012, r_fork * math.sqrt(p.r ** 2 / total) * 0.75)
                p2 = _curve(mid, p.base, rng, rise=0.4, bend=0.35, kink=0.1)
                out.append((p2, [r_t * (1.0 - 0.45 * i / (len(p2) - 1)) for i in range(len(p2))], 7, "branch"))
                _pad_twigs(out, rng, p, r_t * 0.6)
                for q in children[id(p)]:          # lower-tier pads hang off the nearest top pad's branch
                    if True:
                        p3 = _curve(p2[len(p2) // 2], q.base, rng, rise=-0.2, bend=0.4, kink=0.1)
                        out.append((p3, [r_t * 0.7 * (1.0 - 0.4 * i / (len(p3) - 1)) for i in range(len(p3))], 6, "branch"))
                        _pad_twigs(out, rng, q, r_t * 0.45)
    return out


def _pad_twigs(out, rng, pad, r0):
    """Five to seven fine twigs fanning from the pad's foot out under its foliage."""
    for k in range(rng.randint(5, 7)):
        a = 2 * math.pi * k / 6 + rng.uniform(-0.4, 0.4)
        tip = pad.c + Vector((math.cos(a), math.sin(a), 0.0)) * pad.r * rng.uniform(0.6, 0.95) \
            - Vector((0, 0, pad.t * rng.uniform(0.0, 0.3)))
        pts = _curve(pad.base, tip, rng, rise=0.6, bend=0.3, kink=0.12, step=0.25)
        out.append((pts, [max(0.004, r0 * (1.0 - 0.75 * i / (len(pts) - 1))) for i in range(len(pts))], 5, "twig"))


def _bark_material():
    return hs.pbr_material(PREFIX + "bark", "bark_brown_02", projection="box", space="object", blend=0.25,
                           tile_scale=1.0, rotation_deg=0.0, random_offset=1.0, random_tint=(0.01, 0.08, 0.12),
                           tint=BARK_TINT, roughness_offset=0.05)


def _leaf_material():
    mat, g = hs.new_material(PREFIX + "acacia_leaf")
    rnd = g.node("ShaderNodeObjectInfo").outputs["Random"]
    face = g.node("ShaderNodeTexWhiteNoise", noise_dimensions="3D")
    g.link(g.node("ShaderNodeTexCoord").outputs["Object"], face.inputs["Vector"])
    t = g.math("MULTIPLY_ADD", face.outputs["Value"], 0.35, g.math("MULTIPLY", rnd, 0.65))
    col = g.mix(t, LEAF_RGB_A, LEAF_RGB_B, "RGBA")
    col = g.vmath("SCALE", col, scale=g.math("MULTIPLY_ADD", g.math("FRACT", g.math("MULTIPLY", rnd, 7.31)), 0.45, 0.78))
    bsdf = g.node("ShaderNodeBsdfPrincipled")
    g.set(bsdf.inputs["Base Color"], col)
    bsdf.inputs["Roughness"].default_value = 0.5
    bsdf.inputs["Specular IOR Level"].default_value = 0.45
    tr = g.node("ShaderNodeBsdfTranslucent")
    g.set(tr.inputs["Color"], g.vmath("MULTIPLY", col, (1.1, 1.15, 0.6)))
    mix = g.node("ShaderNodeMixShader")
    mix.inputs[0].default_value = LEAF_TRANSLUCENCY
    g.link(bsdf.outputs[0], mix.inputs[1])
    g.link(tr.outputs[0], mix.inputs[2])
    out = g.node("ShaderNodeOutputMaterial")
    g.link(mix.outputs[0], out.inputs["Surface"])
    add_haze(mat)
    return mat


def _twig_material():
    mat = hs.simple_material(PREFIX + "twig", color=(0.09, 0.07, 0.05), roughness=0.75)
    add_haze(mat)
    return mat


def _leaf_spray(name, seed):
    """One sprig of umbrella-thorn foliage (~0.3 m): a twig carrying 12..18 bipinnate leaves, each
    pinna a slender 25 x 6 mm blade. Real geometry, about 150 quads; origin at the twig's base."""
    rng = random.Random(seed)
    bm = bmesh.new()
    length = rng.uniform(0.24, 0.34)
    twig = [Vector((length * t, 0.012 * math.sin(6 * t + seed), -0.035 * t * t)) for t in np.linspace(0, 1, 7)]
    for a, b in zip(twig, twig[1:]):
        w = Vector((0, 0.0025, 0))
        f = bm.faces.new((bm.verts.new(a - w), bm.verts.new(b - w), bm.verts.new(b + w), bm.verts.new(a + w)))
        f.material_index = 1
    n_leaves = rng.randint(12, 18)
    for k in range(n_leaves):
        t = min(1.0, 0.1 + 0.9 * k / (n_leaves - 1) + rng.uniform(-0.03, 0.03))
        i = min(int(t * 6), 5)
        p = twig[i].lerp(twig[i + 1], t * 6 - i)
        sgn = 1 if k % 2 else -1
        yaw = math.radians(sgn * rng.uniform(30, 80) if k < n_leaves - 2 else rng.uniform(-20, 20))
        pitch = math.radians(rng.uniform(-14, 16))
        d = Vector((math.cos(yaw) * math.cos(pitch), math.sin(yaw) * math.cos(pitch), math.sin(pitch)))
        lat = Vector((0, 0, 1)).cross(d).normalized()
        roll = math.radians(rng.uniform(-25, 25))
        lat = Matrix.Rotation(roll, 3, d) @ lat
        leaf_len = rng.uniform(0.06, 0.10)
        n_p = rng.randint(4, 6)
        for j in range(n_p):
            s = (j + 0.7) / (n_p + 0.2) * leaf_len
            q = p + d * s
            for side in (-1, 1):
                plen = rng.uniform(0.020, 0.030) * (1.0 - 0.3 * s / leaf_len)
                dirp = (lat * side + d * 0.35).normalized()
                w = d * 0.0033
                tip = q + dirp * plen + Vector((0, 0, rng.uniform(-0.004, 0.004)))
                bm.faces.new((bm.verts.new(q - w), bm.verts.new(q + w), bm.verts.new(tip + w * 0.4),
                              bm.verts.new(tip - w * 0.4)))
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    mesh.materials.append(_material("leaf", _leaf_material))
    mesh.materials.append(_material("twig", _twig_material))
    return obj


def _leaf_sources():
    coll = bpy.data.collections.get(PREFIX + "src_leaves")
    if coll is not None and len(coll.objects):
        return coll
    coll = _src("leaves")
    for k in range(4):
        hs.link_object(_leaf_spray(PREFIX + "leaf_spray_%d" % k, SEED + 31 * k), coll)
    return coll


def build_thorn_tree(name, x, y, height, crown_dia, crown_depth, trunk_dia, fork_h, seed, n_limbs=4,
                     density=FOLIAGE_DENSITY, collection=None, z0=None, spray_scale=1.0):
    """An umbrella thorn (Vachellia tortilis) standing on the ground at (x, y).

    Args:
        height: top of the crown above the ground, m.
        crown_dia, crown_depth: the flat crown's spread and depth, m.
        trunk_dia: trunk diameter above the root flare, m.
        fork_h: height of the first fork, m.
        n_limbs: main limbs from the fork (3..5).
        density: leaf sprays per m2 of pad shell.
        spray_scale: > 1 for distant trees: sprays that much larger and that much squared fewer, so the
            leaf cover stays the same with a fraction of the instances.

    Returns ``(objects, pads)``: bark mesh, the invisible pad shells and the foliage scatter host.
    """
    rng = random.Random(seed)
    coll = collection or _coll()
    z0 = L.ground_z(x, y) if z0 is None else z0
    R = crown_dia / 2
    pads = _crown_pads(rng, x, y, z0 + height, R, crown_depth)
    bm = bmesh.new()
    for pts, radii, segs, kind in _tree_skeleton(rng, x, y, z0, height, R, crown_depth, trunk_dia / 2, fork_h, pads, n_limbs):
        flare = (z0, 0.35, 0.65, 3) if kind == "trunk" else None
        _tube(bm, pts, radii, segs, rng=rng if kind in ("trunk", "limb") else None, flare=flare)
    mesh = bpy.data.meshes.new(name + "_wood")
    bm.to_mesh(mesh)
    bm.free()
    mesh.shade_smooth()
    wood = bpy.data.objects.new(name + "_wood", mesh)
    hs.link_object(wood, coll)
    mesh.materials.append(_material("bark", _bark_material))
    bm = bmesh.new()
    for p in pads:
        _pad_shell(bm, p, rng)
    mesh = bpy.data.meshes.new(name + "_padshell")
    bm.to_mesh(mesh)
    bm.free()
    shell = bpy.data.objects.new(name + "_padshell", mesh)
    hs.link_object(shell, coll)
    _set_visible(shell, False)
    hs.set_vertex_weights(shell, "leaf", lambda p, n: 0.22 + 0.78 * max(0.0, 0.5 + 0.5 * n.z) ** 2)
    leaves = hs.scatter_on_surface(shell, _leaf_sources(), density=density / spray_scale ** 2, density_attribute="leaf",
                                   seed=seed % 997, scale=(0.8 * spray_scale, 1.35 * spray_scale), yaw_deg=360.0, tilt_deg=30.0, align_to_normal=0.15, sink_m=0.03,
                                   name=name + "_foliage", collection=coll)
    return [wood, shell, leaves], pads


def _nest_material():
    mat = hs.pbr_material(PREFIX + "weaver_nest", "riet_01", projection="box", space="object", blend=0.3,
                          tile_scale=0.25, random_offset=1.0, tint=NEST_TINT, random_tint=(0.02, 0.1, 0.15))
    return mat


def build_weaver_nests(pads, tree, count):
    """Woven grass nests hanging from the outer north-west twigs of ``tree`` (layout.yard weaver_nests)."""
    rng = random.Random(SEED + 77)
    nw = Vector((1.0, -1.0, 0.0)).normalized()          # north = -Y, west = +X
    cand = [p for p in pads if Vector((p.c.x - tree.x, p.c.y - tree.y, 0)).normalized().dot(nw) > 0.15
            and math.hypot(p.c.x - tree.x, p.c.y - tree.y) > 0.4 * tree.crown_dia / 2]
    cand.sort(key=lambda p: -Vector((p.c.x - tree.x, p.c.y - tree.y, 0)).dot(nw))
    bm = bmesh.new()
    for k in range(count):
        p = cand[k % len(cand)]
        a = rng.uniform(-1.0, 1.0) + math.atan2(nw.y, nw.x)
        hang = p.c + Vector((math.cos(a), math.sin(a), 0)) * p.r * rng.uniform(0.55, 0.95) - Vector((0, 0, 0.42 * p.t))
        drop = rng.uniform(0.12, 0.35)
        body = hang - Vector((0, 0, drop))
        _tube(bm, [hang + Vector((0, 0, 0.2)), hang, body + Vector((0, 0, 0.1))], [0.006, 0.005, 0.004], 4)
        res = bmesh.ops.create_icosphere(bm, subdivisions=2, radius=1.0, matrix=Matrix.Identity(4))
        off = Vector((rng.uniform(0, 50), rng.uniform(0, 50), k * 3.1))
        sx, sz = rng.uniform(0.09, 0.12), rng.uniform(0.12, 0.16)
        for v in res["verts"]:
            q = v.co.copy()
            ragged = 1.0 + 0.16 * mnoise.noise(q * 4.0 + off)
            v.co = body + Vector((q.x * sx * ragged, q.y * sx * ragged * 0.9, q.z * sz * ragged))
        spout = [body + Vector((0.03, 0, -0.08)), body + Vector((0.05, 0, -0.17)), body + Vector((0.055, 0, -0.24))]
        _tube(bm, spout, [0.045, 0.04, 0.035], 7, rng=rng, cap=False)
    mesh = bpy.data.meshes.new(PREFIX + "weaver_nests")
    bm.to_mesh(mesh)
    bm.free()
    mesh.shade_smooth()
    obj = bpy.data.objects.new(PREFIX + "weaver_nests", mesh)
    hs.link_object(obj, _coll())
    mesh.materials.append(_material("nest", _nest_material))
    return obj


def build_trees():
    """T1 and T2 with T1's weaver nests, the twelve small acacias of the layout and the acacias of
    the wider plain (collection instances of four templates)."""
    objs = []
    for k, t in enumerate(L.TREES):
        if t.kind != "umbrella thorn":
            continue
        parts, pads = build_thorn_tree(PREFIX + t.key.lower(), t.x, t.y, t.height, t.crown_dia, t.crown_depth,
                                       t.trunk_dia, t.fork_height, SEED + 101 * (k + 1), n_limbs=4 if k == 0 else 5)
        objs += parts
        if t.key == L.yard()["weaver_nests"]["tree"]:
            lo, hi = L.yard()["weaver_nests"]["count"]
            objs.append(build_weaver_nests(pads, t, random.Random(SEED).randint(lo, hi)))
    for k, (x, y, h) in enumerate(L.SMALL_ACACIAS):
        rng = random.Random(SEED + 500 + k)
        parts, _ = build_thorn_tree(PREFIX + "acacia_%02d" % (k + 1), x, y, h, h * rng.uniform(1.15, 1.5), h * 0.33,
                                    0.055 * h, h * rng.uniform(0.25, 0.4), SEED + 500 + k, n_limbs=rng.choice((2, 3, 3)),
                                    density=FOLIAGE_DENSITY * 0.9, spray_scale=SPRAY_SCALE_SMALL)
        objs += parts
    objs += _far_acacias()
    return objs


def _far_acacias():
    """Acacias scattered over the plain between 45 and 650 m: four template trees, instanced."""
    templates = []
    for k in range(4):
        coll = _src("acacia_template_%d" % k)
        if not len(coll.objects):
            rng = random.Random(SEED + 900 + k)
            h = rng.uniform(4.0, 6.5)
            build_thorn_tree(PREFIX + "acacia_template_%d" % k, 0.0, 0.0, h, h * rng.uniform(1.2, 1.6), h * 0.33,
                             0.055 * h, h * rng.uniform(0.25, 0.4), SEED + 900 + k, n_limbs=rng.choice((2, 3, 4)),
                             density=FOLIAGE_DENSITY * 0.9, collection=coll, z0=0.0, spray_scale=SPRAY_SCALE_FAR)
        templates.append(coll)
    rng = random.Random(SEED + 950)
    keep_clear = [(t.x, t.y) for t in L.TREES] + [(x, y) for x, y, _ in L.SMALL_ACACIAS]
    out = []
    tries = 0
    while len(out) < N_FAR_ACACIAS and tries < 5000:
        tries += 1
        r = FAR_ACACIA_RING[0] * (FAR_ACACIA_RING[1] / FAR_ACACIA_RING[0]) ** rng.random()
        a = rng.uniform(-math.pi, math.pi)
        x, y = r * math.cos(a), r * math.sin(a)
        if any(math.hypot(x - px, y - py) < 12.0 for px, py in keep_clear):
            continue
        keep_clear.append((x, y))
        z = float(_terrain_heights(np.array([x]), np.array([y]))[0]) - 0.1
        s = rng.uniform(0.75, 1.3)
        out.append(hs.instance_collection(templates[rng.randrange(4)], name=PREFIX + "acacia_far_%02d" % len(out),
                                          location=(x, y, z), rotation_deg=(0, 0, rng.uniform(0, 360)),
                                          scale=(s, s, s * rng.uniform(0.85, 1.15)), parent_collection=_coll()))
    return out


# ------------------------------------------------------------------------------------------ pawpaw and aloes
def _simple(name, rgb, roughness=0.5, translucency=0.0, haze=False):
    mat, g = hs.new_material(name)
    rnd = g.node("ShaderNodeObjectInfo").outputs["Random"]
    col = g.vmath("SCALE", rgb, scale=g.math("MULTIPLY_ADD", rnd, 0.2, 0.9))
    bsdf = g.node("ShaderNodeBsdfPrincipled")
    g.set(bsdf.inputs["Base Color"], col)
    bsdf.inputs["Roughness"].default_value = roughness
    shader = bsdf.outputs[0]
    if translucency > 0:
        tr = g.node("ShaderNodeBsdfTranslucent")
        g.set(tr.inputs["Color"], col)
        mix = g.node("ShaderNodeMixShader")
        mix.inputs[0].default_value = translucency
        g.link(shader, mix.inputs[1])
        g.link(tr.outputs[0], mix.inputs[2])
        shader = mix.outputs[0]
    out = g.node("ShaderNodeOutputMaterial")
    g.link(shader, out.inputs["Surface"])
    if haze:
        add_haze(mat)
    return mat


def _palmate_blade(bm, origin, normal, heading, R, rng, droop=0.35):
    """A deeply seven-lobed pawpaw leaf blade, radius R, cupped and drooping at the lobe tips."""
    up = normal.normalized()
    fwd = (heading - up * heading.dot(up)).normalized()
    side = up.cross(fwd)
    n_ang, n_rad = 56, 4
    centre = bm.verts.new(origin)
    rings = []
    for j in range(1, n_rad + 1):
        f = j / n_rad
        ring = []
        for i in range(n_ang):
            th = -math.pi * 0.92 + 2 * math.pi * 0.92 * i / (n_ang - 1)
            lobe = abs(math.sin(math.pi * (th + math.pi * 0.92) / (1.84 * math.pi) * 7.0)) ** 0.7
            sub = 1.0 - 0.18 * abs(math.sin(10.5 * th))
            rho = R * f * (0.32 + 0.68 * lobe) * sub
            d = fwd * math.cos(th) + side * math.sin(th)
            p = origin + d * rho - up * (droop * (rho / R) ** 2 * R) + up * 0.04 * R * math.sin(2 * th) * f
            ring.append(bm.verts.new(p))
        rings.append(ring)
    for i in range(n_ang - 1):
        bm.faces.new((centre, rings[0][i], rings[0][i + 1]))
    for r0, r1 in zip(rings, rings[1:]):
        for i in range(n_ang - 1):
            bm.faces.new((r0[i], r1[i], r1[i + 1], r0[i + 1]))


def _pawpaw_stem_material(z0, height):
    """The pawpaw's stem: dusty grey-brown at the foot turning olive under the crown, blotched,
    ringed by shield-shaped leaf scars that are sharpest in the upper half.

    Args:
        z0: ground level at the stem (m); height: stem length above it (m).
    """
    mat, g = hs.new_material(PREFIX + "pawpaw_stem")
    pos = g.node("ShaderNodeNewGeometry").outputs["Position"]
    f = g.map_range(g.separate_xyz(pos)[2], z0, z0 + height)            # 0 at the ground, 1 at the crown
    col = g.mix(g.map_range(f, 0.35, 1.0, interpolation="SMOOTHSTEP"), PAWPAW_STEM_FOOT_RGB + (1.0,),
                PAWPAW_STEM_TOP_RGB + (1.0,), "RGBA")
    blotch = g.node("ShaderNodeTexNoise", noise_dimensions="3D")
    g.link(pos, blotch.inputs["Vector"])
    blotch.inputs["Scale"].default_value = 9.0
    blotch.inputs["Detail"].default_value = 4.0
    col = g.mix(1.0, col, g.map_range(blotch.outputs["Fac"], 0.3, 0.7, 0.70, 1.25), "RGBA", blend="MULTIPLY")
    # leaf scars: Voronoi cells squashed to shields about 50 mm wide and 25 mm tall
    vor = g.node("ShaderNodeTexVoronoi", voronoi_dimensions="3D", feature="DISTANCE_TO_EDGE")
    g.link(g.vmath("MULTIPLY", pos, (20.0, 20.0, 40.0)), vor.inputs["Vector"])
    vor.inputs["Scale"].default_value = 1.0
    outline = g.map_range(vor.outputs["Distance"], 0.0, 0.14, 1.0, 0.0, interpolation="SMOOTHSTEP")
    outline = g.math("MULTIPLY", outline, g.map_range(f, 0.1, 0.7, 0.2, 1.0))
    col = g.mix(g.math("MULTIPLY", outline, 0.6), col, PAWPAW_SCAR_RGB + (1.0,), "RGBA")
    grain = g.node("ShaderNodeTexNoise", noise_dimensions="3D")
    g.link(g.vmath("MULTIPLY", pos, (60.0, 60.0, 8.0)), grain.inputs["Vector"])     # fine vertical fibres
    grain.inputs["Scale"].default_value = 1.0
    grain.inputs["Detail"].default_value = 2.0
    bump = g.node("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.7
    bump.inputs["Distance"].default_value = 0.004
    g.link(g.math("SUBTRACT", g.math("MULTIPLY", grain.outputs["Fac"], 0.35), outline), bump.inputs["Height"])
    bsdf = g.node("ShaderNodeBsdfPrincipled")
    g.set(bsdf.inputs["Base Color"], col)
    bsdf.inputs["Roughness"].default_value = 0.82
    g.link(bump.outputs["Normal"], bsdf.inputs["Normal"])
    g.link(bsdf.outputs[0], g.node("ShaderNodeOutputMaterial").inputs["Surface"])
    return mat


def build_pawpaw():
    """The pawpaw by the tap: a scarred stem that leans out of the ground and straightens, tapering
    to the crown; long-stalked lobed leaves and a ring of green fruit under them."""
    t = next(t for t in L.TREES if t.kind == "pawpaw")
    rng = random.Random(SEED + 300)
    z0 = L.ground_z(t.x, t.y)
    top = Vector((t.x + 0.22, t.y - 0.10, z0 + t.fork_height + 0.35))
    stem = _curve(Vector((t.x, t.y, z0 - 0.15)), top, rng, rise=0.6, bend=0.85, kink=0.012, step=0.05)
    radii = []
    for p in stem:
        f = min(max((p.z - z0) / (top.z - z0), 0.0), 1.0)
        radii.append(t.trunk_dia * (0.88 - 0.38 * f))                   # 88 mm at the foot, 50 mm under the crown
    bm_stem, bm_leaf, bm_dead, bm_pet, bm_fruit = (bmesh.new() for _ in range(5))
    _tube(bm_stem, stem, radii, 16, flare=(z0, 0.15, 0.4, 4))
    n = 17
    for k in range(n):
        a = k * math.radians(137.5) + rng.uniform(-0.1, 0.1)
        age = k / n
        dead = False        # hanging dead leaves read as paper cut-outs from the hero camera; left out
        elev = math.radians(65 - 75 * age) if not dead else math.radians(-70)
        plen = rng.uniform(0.45, 0.7) * (0.7 if age < 0.2 else 1.0)
        d = Vector((math.cos(a) * math.cos(elev), math.sin(a) * math.cos(elev), math.sin(elev)))
        start = top + Vector((0, 0, -0.06 * age))
        end = start + d * plen + Vector((0, 0, -0.12 * age * plen))
        mid = start.lerp(end, 0.5) + Vector((0, 0, 0.06 * (1 - age)))
        pts = [start, mid, end]
        _tube(bm_pet, pts, [0.011, 0.009, 0.007], 6)
        heading = Vector((math.cos(a), math.sin(a), 0.0))
        nrm = Vector((0, 0, 1)) if not dead else Vector((math.cos(a), math.sin(a), 0.3))
        _palmate_blade(bm_dead if dead else bm_leaf, end, nrm.lerp(heading, 0.25 * age) if not dead else nrm,
                       heading if not dead else Vector((0, 0, -1)), rng.uniform(0.26, 0.36) * (0.6 if age < 0.15 else 1.0),
                       rng, droop=0.25 + 0.3 * age if not dead else 0.6)
    for k in range(7):
        a = k * 2 * math.pi / 7 + rng.uniform(-0.2, 0.2)
        c = top + Vector((math.cos(a) * 0.09, math.sin(a) * 0.09, -0.22 - 0.08 * (k % 3)))
        res = bmesh.ops.create_icosphere(bm_fruit, subdivisions=2, radius=1.0, matrix=Matrix.Identity(4))
        s = rng.uniform(0.85, 1.1)
        for v in res["verts"]:
            q = v.co.copy()
            v.co = c + Vector((q.x * 0.055 * s, q.y * 0.055 * s, q.z * 0.085 * s * (1.0 - 0.15 * q.z)))
    objs = []
    for bm, nm, mat in ((bm_stem, "stem", ("pawpaw_stem", lambda: _pawpaw_stem_material(z0, top.z - z0))),
                        (bm_pet, "petioles", ("pawpaw_petiole", lambda: _simple(PREFIX + "pawpaw_petiole", (0.16, 0.22, 0.06), 0.5, 0.3))),
                        (bm_leaf, "leaves", ("pawpaw_leaf", lambda: _simple(PREFIX + "pawpaw_leaf", PAWPAW_LEAF_RGB, 0.45, 0.4))),
                        (bm_dead, "dead_leaves", ("pawpaw_dead", lambda: _simple(PREFIX + "pawpaw_dead", (0.085, 0.052, 0.024), 0.85, 0.2))),
                        (bm_fruit, "fruit", ("pawpaw_fruit", lambda: _simple(PREFIX + "pawpaw_fruit", (0.12, 0.20, 0.035), 0.4)))):
        if not bm.faces:                                                # no dead leaves at present
            bm.free()
            continue
        mesh = bpy.data.meshes.new(PREFIX + "pawpaw_" + nm)
        bm.to_mesh(mesh)
        bm.free()
        mesh.shade_smooth()
        o = bpy.data.objects.new(PREFIX + "pawpaw_" + nm, mesh)
        hs.link_object(o, _coll())
        mesh.materials.append(_material(*mat))
        objs.append(o)
    return objs


def _aloe_material():
    mat, g = hs.new_material(PREFIX + "aloe")
    tip = hs.mask_attribute(g, "tip")
    dead = hs.mask_attribute(g, "dead")
    rnd = g.node("ShaderNodeObjectInfo").outputs["Random"]
    base = g.mix(g.math("MULTIPLY", rnd, 0.6), (0.085, 0.115, 0.060), (0.11, 0.12, 0.07), "RGBA")
    col = g.mix(g.map_range(tip, 0.7, 1.0, 0.0, 0.8), base, (0.22, 0.10, 0.06), "RGBA")
    spots = g.node("ShaderNodeTexVoronoi", feature="F1")
    g.link(g.node("ShaderNodeTexCoord").outputs["Object"], spots.inputs["Vector"])
    spots.inputs["Scale"].default_value = 45.0
    dots = g.map_range(spots.outputs["Distance"], 0.12, 0.25, 0.35, 0.0)
    col = g.mix(g.math("MULTIPLY", dots, g.math("SUBTRACT", 1.0, dead)), col, (0.30, 0.32, 0.25), "RGBA")
    col = g.mix(dead, col, (0.20, 0.13, 0.07), "RGBA")
    bsdf = g.node("ShaderNodeBsdfPrincipled")
    g.set(bsdf.inputs["Base Color"], col)
    g.set(bsdf.inputs["Roughness"], g.mix(dead, 0.42, 0.85, "FLOAT"))
    bsdf.inputs["Subsurface Weight"].default_value = 0.08
    out = g.node("ShaderNodeOutputMaterial")
    g.link(bsdf.outputs[0], out.inputs["Surface"])
    return mat


def build_aloes():
    """Three aloe rosettes (layout.ALOES): thick channelled leaves in a 137.5 degree spiral, the
    inner ones erect, the outer ones arching to the soil, three dead papery leaves underneath."""
    objs = []
    for k, (x, y, dia) in enumerate(L.ALOES):
        rng = random.Random(SEED + 400 + k)
        z0 = L.ground_z(x, y) - 0.01
        bm = bmesh.new()
        tips, deads = [], []
        n = rng.randint(16, 22)
        for i in range(n + 3):
            dead = i >= n
            age = 1.0 - i / n if not dead else 1.0
            a = i * math.radians(137.5) + rng.uniform(-0.1, 0.1)
            length = dia * (0.42 + 0.22 * age) * rng.uniform(0.9, 1.1)
            elev0 = math.radians(80 - 60 * age) if not dead else math.radians(4)
            width = dia * 0.12 * (0.7 + 0.5 * age)
            thick = 0.022 * dia / 0.6 * (0.5 if dead else 1.0)
            heading = Vector((math.cos(a), math.sin(a), 0.0))
            side = Vector((-heading.y, heading.x, 0.0))
            secs = 9
            prev = None
            p = Vector((x, y, z0 + 0.02)) + heading * 0.02 * age
            elev = elev0
            for s in range(secs + 1):
                f = s / secs
                w = width * (1.0 - f) ** 0.85 * (1.0 if not dead else 1.0 + 0.3 * math.sin(9 * f))
                up = Vector((0, 0, 1)) * math.cos(elev) - heading * math.sin(elev)
                ring = [p + side * w, p - up * thick * 0.25 * (1 - f) + side * 0.0, p - side * w, p - up * thick * (1 - f)]
                verts = [bm.verts.new(v) for v in ring]
                for v in verts:
                    tips.append((v, f))
                    deads.append((v, 1.0 if dead else 0.0))
                if prev is not None:
                    for m in range(4):
                        bm.faces.new((prev[m], prev[(m + 1) % 4], verts[(m + 1) % 4], verts[m]))
                prev = verts
                d = heading * math.cos(elev) + Vector((0, 0, math.sin(elev)))
                p = p + d * (length / secs)
                elev -= math.radians((25 + 55 * age) / secs) if not dead else math.radians(2)
                if p.z < z0 + 0.005:
                    p.z = z0 + 0.005
                    elev = max(elev, 0.0)
        mesh = bpy.data.meshes.new(PREFIX + "aloe_%d" % (k + 1))
        bm.verts.index_update()
        bm.to_mesh(mesh)
        tip_v = np.zeros(len(mesh.vertices), np.float32)
        dead_v = np.zeros(len(mesh.vertices), np.float32)
        for (v, f), (_, d) in zip(tips, deads):
            tip_v[v.index] = f
            dead_v[v.index] = d
        bm.free()
        mesh.shade_smooth()
        o = bpy.data.objects.new(PREFIX + "aloe_%d" % (k + 1), mesh)
        hs.link_object(o, _coll())
        _float_attribute(o, "tip", tip_v)
        _float_attribute(o, "dead", dead_v)
        mesh.materials.append(_material("aloe", _aloe_material))
        objs.append(o)
    return objs


# ------------------------------------------------------------------------------------------ outcrop and hills
def build_outcrop():
    """The granite koppie at layout.OUTCROP: a scanned boulder stack with loose boulders round it."""
    ox, oy = L.OUTCROP["centre"]
    rng = random.Random(SEED + 600)
    cliff1 = _import_sources("cliff1", "namaqualand_cliff_01", max_px=1024)
    cliff2 = _import_sources("cliff2", "namaqualand_cliff_02", max_px=512)
    blds = [_import_sources("boulder_%s" % i, "namaqualand_boulder_%s" % i, max_px=512) for i in ("03", "04")]
    out = []
    h_lo, h_hi = L.OUTCROP["height"]
    for k, (coll, dx, dy, s) in enumerate(((cliff1, 0.0, 0.0, h_hi / 5.0 * 1.05), (cliff2, -5.5, 3.0, 0.9))):
        src = list(coll.objects)[0]
        x, y = ox + dx, oy + dy
        o = hs.instance_object(src, name=PREFIX + "outcrop_%d" % k, location=(x, y, L.ground_z(x, y) - 0.4),
                               rotation_deg=(0, 0, rng.uniform(0, 360)), scale=s, collection=_coll())
        out.append(o)
    for k in range(9):
        a = rng.uniform(0, 2 * math.pi)
        r = L.OUTCROP["radius"] * rng.uniform(0.45, 1.0)
        x, y = ox + r * math.cos(a), oy + r * math.sin(a)
        src = list(blds[k % len(blds)].objects)[0]
        o = hs.instance_object(src, name=PREFIX + "outcrop_boulder_%d" % k, location=(x, y, L.ground_z(x, y) - 0.25),
                               rotation_deg=(0, 0, rng.uniform(0, 360)), scale=rng.uniform(0.7, 1.5), collection=_coll())
        out.append(o)
    return out


def _crest(az):
    """(distance, height) of the hill crest at azimuth ``az`` (degrees), as blockout._hill_ridge reads
    layout.HILL_RIDGE: eased between the layout's points, roughened by three slow sines."""
    pts = sorted(L.HILL_RIDGE)
    pts = [(pts[0][0] - 14.0, pts[0][1], 0.0)] + pts + [(pts[-1][0] + 9.0, pts[-1][1], 0.0)]
    az = min(max(az, pts[0][0]), pts[-1][0])
    k = max(i for i in range(len(pts) - 1) if pts[i][0] <= az + 1e-9)
    (a0, d0, h0), (a1, d1, h1) = pts[k], pts[k + 1]
    f = (az - a0) / (a1 - a0)
    f = f * f * (3.0 - 2.0 * f)
    dist, h = d0 + f * (d1 - d0), h0 + f * (h1 - h0)
    rough = 0.05 * math.sin(math.radians(az * 360.0 / 11.0)) + 0.035 * math.sin(math.radians(az * 360.0 / 4.6) + 1.0) \
        + 0.015 * math.sin(math.radians(az * 360.0 / 1.9) + 2.2)
    return dist, h * (1.0 + rough)


HILL_AZ_STEP = 0.2
HILL_R = (280.0, 2600.0)
HILL_EYE_Z = 2.0               # skyline matched as seen from this height above the origin
HILL_SPUR_M = 320.0            # feature size of the spurs and gullies


def build_hills():
    """The hill range as a polar height field (azimuth x distance from the origin).

    Profile: a broad concave foot rising to the layout's crest and a shorter back slope; ridged
    noise cuts spurs and gullies into the front, finer noise breaks the faces into crags, a band of
    low foothills sits in front. Each azimuth column is then scaled so that its highest elevation
    angle seen from the yard equals the crest of layout.HILL_RIDGE: the skyline does not move.
    """
    ridge = sorted(L.HILL_RIDGE)
    az0, az1 = ridge[0][0] - 14.0, ridge[-1][0] + 9.0
    azs = np.arange(az0, az1 + 1e-6, HILL_AZ_STEP)
    rs = [HILL_R[0]]
    while rs[-1] < HILL_R[1]:
        rs.append(rs[-1] + (4.0 if rs[-1] < 1300 else 4.0 + (rs[-1] - 1300) * 0.02))
    rs = np.array(rs)
    co = np.zeros((len(rs), len(azs), 3), np.float32)
    for i, az in enumerate(azs):
        d, h = _crest(az)
        c, s = math.cos(math.radians(az)), math.sin(math.radians(az))
        col = np.zeros(len(rs))
        for j, r in enumerate(rs):
            x, y = r * c, r * s
            u = (r - d) / max(h, 1.0)
            f = 1.0 / (1.0 + (u / 1.4) ** 2) ** 1.1 if u < 0 else 1.0 / (1.0 + (u / 1.0) ** 2)
            p = Vector((x / HILL_SPUR_M, y / HILL_SPUR_M, 0.3))
            warp = Vector((mnoise.fractal(p * 0.5, 0.8, 2.0, 3), mnoise.fractal(p * 0.5 + Vector((5.2, 1.3, 0)), 0.8, 2.0, 3), 0))
            spurs = min(max((mnoise.ridged_multi_fractal(p + warp * 0.8, 0.9, 2.1, 6, 1.0, 2.0) - 0.3) / 1.5, 0.0), 1.1)
            ribs = min(max((mnoise.ridged_multi_fractal(Vector((x / 85.0, y / 85.0, 2.1)) + warp, 0.9, 2.2, 4, 1.0, 2.0)
                            - 0.3) / 1.5, 0.0), 1.1)
            z = h * f * (0.38 + 0.72 * spurs) + 0.10 * h * ribs * math.sqrt(f)
            crag = mnoise.fractal(Vector((x / 40.0, y / 40.0, 1.7)), 0.7, 2.1, 4) * 5.0 * min(1.0, f * 2.5)
            foot = h * 0.25 * max(0.0, mnoise.noise(Vector((x / 150.0, y / 150.0, 5.0))) + 0.3) \
                * math.exp(-((u + 2.8) / 0.9) ** 2)
            col[j] = max(z, foot) + crag
        # keep the skyline: scale the column so its top elevation angle equals the crest's
        ang = np.max((col - HILL_EYE_Z) / rs)
        want = (h - HILL_EYE_Z) / d
        if want <= 0.0:
            col = np.minimum(col, 0.0) - 1.0
        elif ang > 1e-4:
            col = HILL_EYE_Z + (col - HILL_EYE_Z) * min(1.6, max(0.6, want / ang))
        col = np.maximum(col, -1.0)
        co[:, i, 0] = rs * c
        co[:, i, 1] = rs * s
        co[:, i, 2] = col - 2.5 * np.exp(-np.maximum(col, 0.0) / 6.0)   # low skirts go under the plain
    obj = _grid_object(PREFIX + "hills", co.reshape(-1, 3), len(rs), len(azs))
    obj.data.materials.append(_material("hills", _hill_material))
    return obj


def _hill_material():
    """Granite faces on the steep ground, dry grass with scrub speckle on the slopes, aerial haze."""
    mat, g = hs.new_material(PREFIX + "hills")
    geo = g.node("ShaderNodeNewGeometry")
    nz = g.separate_xyz(geo.outputs["Normal"])[2]
    pos = geo.outputs["Position"]
    rock = hs.pbr_layer(g, "rock_face_03", res="2k", tile_m=22.0, tint=ROCK_TINT, blend=0.2)
    grass = hs.pbr_layer(g, "ground.grass_dry", res="2k", tile_m=35.0, tint=HILL_GRASS_TINT, rotation_deg=21)
    steep = g.math("MULTIPLY_ADD", hs.mask_noise(g, scale_m=40.0, threshold=0.5, softness=0.3, seed=4.0), 0.25,
                   g.map_range(nz, 0.88, 0.68, 0.0, 1.0, interpolation="SMOOTHSTEP"))
    strata = hs.mask_noise(g, scale_m=12.0, threshold=0.62, softness=0.08, seed=6.0)
    steep = g.math("MAXIMUM", g.math("MINIMUM", steep, 1.0), g.math("MULTIPLY", strata, g.map_range(nz, 0.97, 0.8, 0.0, 1.0)))
    s = hs.mix_layers(g, grass, rock, steep)
    vor = g.node("ShaderNodeTexVoronoi", feature="F1")
    g.link(pos, vor.inputs["Vector"])
    vor.inputs["Scale"].default_value = 1.0 / 7.0
    vor.inputs["Randomness"].default_value = 1.0
    dots = g.map_range(vor.outputs["Distance"], 0.16, 0.36, 1.0, 0.0)
    thin = hs.mask_noise(g, scale_m=60.0, threshold=0.4, softness=0.3, seed=7.0)
    scrub = g.math("MULTIPLY", g.math("MULTIPLY", dots, thin), g.math("SUBTRACT", 1.0, g.math("MULTIPLY", steep, 0.7)))
    s.color = g.mix(g.math("MULTIPLY", scrub, 0.85), s.color, (0.035, 0.038, 0.020), "RGBA")
    shade = hs.mask_noise(g, scale_m=90.0, threshold=0.5, softness=0.5, seed=9.0)
    s.color = g.mix(1.0, s.color, g.math("MULTIPLY_ADD", shade, 0.35, 0.82), "RGBA", blend="MULTIPLY")
    s.roughness = 0.9
    bump_n = g.node("ShaderNodeTexNoise")
    g.link(pos, bump_n.inputs["Vector"])
    bump_n.inputs["Scale"].default_value = 1.0 / 9.0
    bump_n.inputs["Detail"].default_value = 6.0
    s.height = g.math("ADD", g.math("MULTIPLY", bump_n.outputs["Fac"], 2.5), g.math("MULTIPLY", scrub, 0.8))
    s.normal = None
    hs.finish_material(mat, g, s, displacement="bump")
    add_haze(mat)
    return mat


# ------------------------------------------------------------------------------------------ build
def _limit_texture_sizes():
    """Shrink this part's own images to save memory, which Blender and Cycles each hold once: the hero
    ground sets (seen within a few metres from S3 / S4b) keep 2048 px colour maps, every other colour map
    is capped at TEXTURE_MAX_PX, and the float maps (displacement, normal) at half that, the hero ones at
    TEXTURE_MAX_PX. Cut-out alpha maps keep TEXTURE_MAX_PX so the grass edges stay crisp. The painted
    ground maps are left alone."""
    seen = set()
    for mat in bpy.data.materials:
        if not mat.name.startswith(PREFIX) or mat.node_tree is None:
            continue
        for n in mat.node_tree.nodes:
            img = getattr(n, "image", None)
            if img is None or img.name in seen or img.name.startswith(PREFIX):
                continue
            seen.add(img.name)
            hero = any(img.name.startswith(k) for k in HERO_TEXTURES)
            if img.is_float and "alpha" not in img.name:
                cap = TEXTURE_MAX_PX if hero else TEXTURE_MAX_PX // 2
            else:
                cap = 2 * TEXTURE_MAX_PX if hero else TEXTURE_MAX_PX
            w, h = img.size
            if max(w, h) > cap:
                k = cap / max(w, h)
                img.scale(max(1, int(w * k)), max(1, int(h * k)))


def _clear(scene=None):
    coll = bpy.data.collections.get(COLLECTION)
    if coll is None:
        return

    def walk(c):
        for child in list(c.children):
            walk(child)
            bpy.data.collections.remove(child)
        for o in list(c.objects):
            bpy.data.objects.remove(o, do_unlink=True)

    walk(coll)
    _MATS.clear()


def build(scene=None, parts=None) -> list:
    """Build the environment part in ``scene`` (collection ``hs_environment``, names ``hs_env_*``).

    Args:
        parts: optional subset for look-dev, any of ``"terrain"``, ``"cover"``, ``"stones"``,
            ``"plants"``, ``"trees"``, ``"outcrop"``, ``"hills"``; default everything.

    Returns the visible objects added (scatter hosts and collection instances count once each).
    """
    scene = _scene(scene)
    _clear(scene)
    _coll(scene)
    parts = set(parts or ("terrain", "cover", "stones", "plants", "trees", "outcrop", "hills"))
    plan = _plan()
    objs = []
    terrain = None
    if "terrain" in parts or "cover" in parts:
        map_a, map_b = _ground_maps(plan)
        yard, plain, terrain = build_terrain(plan, map_a, map_b)
        objs += [yard, plain]
    if "cover" in parts:
        objs += build_ground_cover(terrain)
    if "stones" in parts:
        objs += build_stones(plan)
    if "plants" in parts:
        objs += build_aloes()
        objs += build_pawpaw()
    if "trees" in parts:
        objs += build_trees()
    if "outcrop" in parts:
        objs += build_outcrop()
    if "hills" in parts:
        objs.append(build_hills())
    for c in list(_coll(scene).children):
        if c.name.startswith(PREFIX + "src_"):
            hs.hide_collection(c, scene)
    _limit_texture_sizes()
    return [o for o in objs if o is not None]


# ------------------------------------------------------------------------------------------ lighting
def _tag(idblock):
    idblock[bo.RIG_PROPERTY] = True
    return idblock


def _camera_sky(world, sun_azimuth_deg):
    """What the camera sees of the sky: a photographed cumulus sky turned so its sun stands on the
    project sun's azimuth, graded, with a warm grey haze band at the horizon. Lighting is untouched
    (the mix is on Is Camera Ray)."""
    tree = world.node_tree
    out = next(n for n in tree.nodes if n.bl_idname == "ShaderNodeOutputWorld")
    lighting = out.inputs["Surface"].links[0].from_socket
    g = hs.Graph(tree)
    path = hs.hdri_file(CLOUD_HDRI)
    info = hs.analyse_hdri(path)
    rot = hs.hdri_rotation_for_azimuth(info["azimuth_deg"], sun_azimuth_deg + CLOUD_TURN_DEG)
    coord = g.node("ShaderNodeTexCoord")
    mapping = g.node("ShaderNodeMapping", vector_type="POINT")
    mapping.inputs["Rotation"].default_value = (0.0, 0.0, math.radians(rot))
    g.link(coord.outputs["Generated"], mapping.inputs["Vector"])
    env = g.node("ShaderNodeTexEnvironment", label="hs cloud sky", interpolation="Linear")
    env.image = bpy.data.images.load(path, check_existing=True)
    g.link(mapping.outputs["Vector"], env.inputs["Vector"])
    col = g.vmath("MINIMUM", env.outputs["Color"], (SKY_CLAMP,) * 3)
    col = g.vmath("MULTIPLY", col, SKY_GAIN)
    d = g.vmath("NORMALIZE", coord.outputs["Generated"])
    dz = g.separate_xyz(d)[2]
    elev = g.math("ARCSINE", g.math("MAXIMUM", dz, 0.0))
    band = g.math("MULTIPLY", g.math("EXPONENT", g.math("DIVIDE", elev, -math.radians(HORIZON_FALLOFF_DEG))), HORIZON_MAX)
    toward = g.math("MULTIPLY_ADD", g.vmath("DOT_PRODUCT", g.vmath("MULTIPLY", d, (1.0, 1.0, 0.0)), tuple(SUN_XY)), 0.5, 0.5, clamp=True)
    horizon = g.mix(toward, HORIZON_RGB, HORIZON_SUN_RGB, "RGBA")
    col = g.mix(band, col, horizon, "RGBA")
    seen = g.node("ShaderNodeBackground", label="hs camera sky")
    g.set(seen.inputs["Color"], col)
    is_cam = g.node("ShaderNodeLightPath").outputs["Is Camera Ray"]
    mix = g.node("ShaderNodeMixShader")
    g.link(is_cam, mix.inputs[0])
    g.link(lighting, mix.inputs[1])
    g.link(seen.outputs["Background"], mix.inputs[2])
    g.link(mix.outputs[0], out.inputs["Surface"])


def _interior_fill(scene):
    """A dim warm rectangle light under the loft: bounce light of a real room, which a 48..256
    sample render through a doorway cannot find on its own."""
    data = bpy.data.lights.new(PREFIX + "interior_fill", "AREA")
    data.shape = "RECTANGLE"
    data.size = 2 * (L.HOUSE_HALF_X - 0.4)
    data.size_y = 2 * (L.HOUSE_HALF_Y - 0.4)
    data.energy = FILL_POWER_W
    data.color = FILL_RGB
    obj = bpy.data.objects.new(PREFIX + "interior_fill", data)
    obj.location = (0.0, 0.0, L.Z_BRICK_TOP - 0.25)
    obj.visible_camera = False
    obj.visible_glossy = False
    _tag(obj)
    hs.link_object(obj, scene.collection)
    return obj


def setup_lighting(scene) -> dict:
    """The project light (blockout.setup_lighting: HDRI, sun lamp on layout.SUN_VECTOR, exposure,
    look, white balance) plus the camera-only cloud sky and the interior fill.

    Returns the dict of blockout.setup_lighting (same keys).
    """
    scene = _scene(scene)
    light = bo.setup_lighting(scene)
    _camera_sky(light["world"], light["sun_azimuth_deg"])
    _interior_fill(scene)
    return light


def grade_colours(colours, exposure_ev=0.0):
    """The grade of setup_post as arithmetic: scene-linear ``colours`` (an N x 3 array) graded as the compositor
    grades a pixel. Keep the two in step. ``exposure_ev``: the colours are given this many stops brighter than the
    compositor sees them (the view's exposure already applied), and come back so (game_view.py's table)."""
    k = 2.0 ** exposure_ev
    c = np.asarray(colours, np.float64) / k
    lum = c @ np.asarray(LUMA)
    c = lum[:, None] + (c - lum[:, None]) * GRADE_SATURATION
    t = np.minimum(lum / GRADE_SHADOW_KNEE, 1.0)
    knee = 1.0 - t * t * (3.0 - 2.0 * t)
    c = c + np.asarray(GRADE_SHADOW_LIFT) * knee[:, None]
    return np.maximum(c * np.asarray(GRADE_GAIN), 0.0) * k


def setup_post(scene):
    """Lens finish (common.setup_post: faint bloom, 0.15 stop vignette, fine grain) and the grade of
    ART_DIRECTION 5.2 in scene-linear: saturation +8 %, a slight warm lift in the shadows, gain."""
    scene = _scene(scene)
    tree = hs.setup_post(scene, bloom=0.03, bloom_threshold=1.5, vignette=0.1, grain=0.02)
    gout = next(n for n in tree.nodes if n.bl_idname == "NodeGroupOutput")
    src = gout.inputs["Image"].links[0].from_socket
    g = hs.Graph(tree)
    lum = g.vmath("DOT_PRODUCT", src, LUMA)
    lumv = g.vmath("SCALE", (1.0, 1.0, 1.0), scale=lum)
    sat = g.vmath("MULTIPLY_ADD", g.vmath("SUBTRACT", src, lumv), (GRADE_SATURATION,) * 3, c=lumv)
    t = g.math("MINIMUM", g.math("DIVIDE", lum, GRADE_SHADOW_KNEE), 1.0)
    knee = g.math("SUBTRACT", 1.0, g.math("MULTIPLY", g.math("MULTIPLY", t, t), g.math("MULTIPLY_ADD", t, -2.0, 3.0)))
    lifted = g.vmath("MULTIPLY_ADD", GRADE_SHADOW_LIFT, g.vmath("SCALE", (1.0, 1.0, 1.0), scale=knee), c=sat)
    graded = g.vmath("MULTIPLY", lifted, GRADE_GAIN)
    graded = g.vmath("MAXIMUM", graded, (0.0, 0.0, 0.0))
    g.link(graded, gout.inputs["Image"])
    return tree
