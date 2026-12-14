"""Detailed openings of the homestead: door, windows, W5, curtains (owner "openings" in layout.py).

``build(scene=None)`` replaces the grey proxies of blockout.build_openings() and returns the objects
it made (collection ``hs_openings``):

    hs_openings_<id>_frame_*     jambs, head and bottom rail (50 x 100, set 60 mm back), slightly out of square
    hs_openings_<id>_sill        40 mm sill board projecting 60 mm, with horns built into the render
    hs_openings_<id>_leaf<k>     window leaves (stiles, rails, 22 mm glazing bars) at their layout angles;
                                 W4's open leaf has dropped on its hinges onto the sill board
    hs_openings_<id>_pane<k>     3 mm glass, or what replaced it (cardboard, tin, blue plastic), shards
    hs_openings_<id>_putty       the hard grey putty beads that survive (40 %)
    hs_openings_D1_*             threshold (worn 15 mm hollow), five boards, three ledges, Z brace,
                                 two strap hinges, hasp, staple and open padlock, the door cloth
    hs_openings_W5_*             three 12 mm steel bars and the plank shutter open 60 degrees inside
    hs_openings_<id>_curtain     faded cotton behind W2, a lace remnant behind W3 (0.10 behind the glass)

Every dimension comes from layout.py (wall_runs(), door_details(), FRAME_*, SILL_*, GLAZING_BAR).
Materials follow ART_DIRECTION 3.7 (sheltered timber, chalky teal paint on 25 % of the door and 35 %
of the frames, bare polished wood where hands go, dust on everything that faces up) and 3.8 (old
wavy glass with a dust film, a wiped arc, rain runs on the north windows, three cracked panes).
The pane states (15 intact of which 3 cracked, 4 missing, 3 replaced, 2 broken) are in PANES.
"""

import math
import os
import sys
import zlib

import bpy
import bmesh  # noqa: E402  (needs bpy first)
import numpy as np
from mathutils import Matrix, Vector, noise as mnoise

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import common as hs  # noqa: E402
import layout as L  # noqa: E402

COLLECTION = "hs_openings"
PREFIX = "hs_openings_"

FRAME_EMBED = 0.012        # frames reach this far into the reveals and the lintel (hidden), metres
OUT_OF_SQUARE_DEG = 0.45   # max lean of a jamb / tilt of a leaf
LEAF_T = 0.035             # window leaf thickness
STILE_W = 0.04             # window leaf stiles and top rail
BOTTOM_RAIL_W = 0.055
GLASS_T = 0.003
PUTTY_SHARE = 0.4          # putty is cracked and missing on 60 % of the pane edges
W4_DROP_DEG = 1.3          # W4's open leaf has dropped on its hinges onto the sill board
SHUTTER_OPEN_DEG = 60.0
CURTAIN_BEHIND_GLASS = 0.10

# Pane states per window, left to right and bottom to top along u (ART_DIRECTION 2.6 / 3.8):
# ok = intact and dusty, crack = intact with one corner-to-corner crack, gone = missing,
# card / tin / plastic = replacements, shards = broken with shards left in the rebate.
PANES = {
    "W1": ("ok", "crack", "ok", "card", "ok", "shards"),
    "W2": ("ok", "ok", "crack", "ok", "gone", "ok"),
    "W3": ("ok", "tin", "ok", "gone", "crack", "ok"),
    "W4": ("gone", "ok", "plastic", "ok", "shards", "gone"),
}
WIPED = {("W2", 0), ("W3", 5)}     # panes with a wiped arc in the dust
NORTH_WALLS = ("front",)           # rain runs through the dust on the north windows only

TEAL = "#5a9790"
TIMBER = "#7a5a3e"
DUST = "#b08a62"
RUST = "#8a4a27"


def _seed(*parts) -> int:
    return zlib.crc32("|".join(str(p) for p in parts).encode()) & 0x7FFFFFFF


def _lin(hexstr):
    h = hexstr.lstrip("#")
    c = [int(h[i:i + 2], 16) / 255.0 for i in (0, 2, 4)]
    return tuple(v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4 for v in c) + (1.0,)


def _tint(role, target_hex):
    _, _, entry = hs.find_asset(role)
    mean = _lin("#%02x%02x%02x" % tuple(entry["diffuse_mean_srgb"]))
    return tuple(t / max(m, 1e-4) for t, m in zip(_lin(target_hex)[:3], mean[:3]))


# =============================================================================================
# wall frames and placement
# =============================================================================================
class Frame:
    """Wall coordinates of one wall run: u along, z up, w inward from the outer render face."""

    def __init__(self, run):
        self.run = run
        self.long = run.axis == "x"
        self.inward = 1.0 if run.face_in > run.face_out else -1.0

    def p(self, u, z, w):
        if self.long:
            return Vector((u, self.run.face_out + self.inward * w, z))
        return Vector((self.run.face_out + self.inward * w, u, z))

    def d(self, du, dz, dw):
        if self.long:
            return Vector((du, self.inward * dw, dz))
        return Vector((self.inward * dw, du, dz))


def _basis(xdir, ydir, origin):
    x = xdir.normalized()
    y = (ydir - x * ydir.dot(x)).normalized()
    z = x.cross(y)
    if abs(z.z) > 0.5 and z.z < 0:        # keep local Z up on horizontal pieces
        y, z = -y, -z
    m = Matrix((x, y, z)).transposed().to_4x4()
    m.translation = origin
    return m


def _member(name, coll, fr, a, b, width, depth, w_centre, mat, bevel=0.004, seed=0, warp=0.0015):
    """A sawn member from wall point ``a`` to ``b`` ((u, z) pairs), ``width`` across in the wall plane,
    ``depth`` along w, centred on ``w_centre``. Built along local X so the grain follows it."""
    pa, pb = fr.p(a[0], a[1], w_centre), fr.p(b[0], b[1], w_centre)
    length = (pb - pa).length
    ob = hs.make_box(name, (length, depth, width), anchor=(-1, 0, 0), bevel=bevel, max_edge_m=0.15,
                     warp=warp, seed=seed, collection=coll)
    ob.matrix_world = _basis(pb - pa, fr.d(0, 0, 1), pa)
    ob.data.materials.append(mat)
    return ob


def _swing(objs, pivot, angle_deg):
    """Rotate objects about the vertical axis through ``pivot`` (world)."""
    m = Matrix.Translation(pivot) @ Matrix.Rotation(math.radians(angle_deg), 4, "Z") @ Matrix.Translation(-pivot)
    for o in objs:
        o.matrix_world = m @ o.matrix_world


def _swing_sign(fr, hinge_u, free_u, toward_w):
    """Sign of a Z rotation that moves a leaf's free edge toward +w (``toward_w`` = 1) or -w (-1)."""
    v = fr.d(free_u - hinge_u, 0, 0)
    rot = Matrix.Rotation(math.radians(10.0), 3, "Z") @ v
    return 1.0 if (rot - v).dot(fr.d(0, 0, toward_w)) > 0 else -1.0


# =============================================================================================
# materials
# =============================================================================================
def _joinery_material(name, paint_share, door_hinge=None):
    """Sheltered sawn softwood, chalky teal paint in flakes, pale dust on what faces up.

    ``door_hinge`` (x, y): the door leaf gets polish along the free edge at hand height, the
    bottom 0.3 m kicked bare and the paint held in the top half.
    """
    mat, g = hs.new_material(name)
    t = hs.pbr_layer(g, "timber.structural_posts_beams", space="object", rotation_deg=90, tile_scale=2.0,
                     random_offset=1.0, random_flip=True, random_tint=(0.015, 0.12, 0.16),
                     tint=_tint("timber.structural_posts_beams", TIMBER))
    pos = g.separate_xyz(g.node("ShaderNodeNewGeometry").outputs["Position"])
    flakes = hs.mask_noise(g, scale_m=0.05, threshold=0.5, softness=0.02, detail=6, distortion=0.3, seed=3)
    keep = hs.mask_noise(g, scale_m=0.35, threshold=1.0 - paint_share * 1.4, softness=0.12, seed=4)
    paint = g.math("MULTIPLY", flakes, keep)
    col, rough = t.color, t.roughness
    if door_hinge is not None:
        zf = L.Z_FLOOR
        dx, dy = g.math("SUBTRACT", pos[0], door_hinge[0]), g.math("SUBTRACT", pos[1], door_hinge[1])
        r = g.math("SQRT", g.math("ADD", g.math("MULTIPLY", dx, dx), g.math("MULTIPLY", dy, dy)))
        paint = g.math("MULTIPLY", paint, g.map_range(pos[2], zf + 0.9, zf + 1.1, 0.25, 1.0))
        polish = g.math("MULTIPLY", g.map_range(r, 0.62, 0.8, 0.0, 1.0),
                        g.math("MULTIPLY", g.map_range(pos[2], zf + 0.8, zf + 0.9), g.map_range(pos[2], zf + 1.3, zf + 1.4, 1.0, 0.0)))
        kicked = g.math("MULTIPLY", g.map_range(pos[2], zf + 0.32, zf + 0.22, 0.0, 1.0),
                        hs.mask_noise(g, scale_m=0.08, threshold=0.4, softness=0.2, seed=6))
        paint = g.math("MULTIPLY", paint, g.math("SUBTRACT", 1.0, kicked, clamp=True))
        col = g.mix(polish, col, g.vmath("SCALE", col, scale=0.62), "RGBA")
        rough = g.mix(polish, rough, 0.38, "FLOAT")
        col = g.mix(g.math("MULTIPLY", kicked, 0.6), col, g.mix(1.0, col, (1.25, 1.2, 1.12, 1.0), "RGBA", blend="MULTIPLY"), "RGBA")
        rough = g.mix(kicked, rough, 0.92, "FLOAT")
    chalk = g.map_range(hs.mask_noise(g, scale_m=0.12, threshold=0.5, softness=0.4, seed=8), 0.0, 1.0, 0.85, 1.1)
    col = g.mix(paint, col, g.vmath("SCALE", _lin(TEAL), scale=chalk), "RGBA")
    rough = g.mix(paint, rough, 0.72, "FLOAT")
    up = hs.mask_slope(g, flat_deg=25.0, steep_deg=55.0)
    dust = g.math("MULTIPLY", up, hs.mask_noise(g, scale_m=0.1, threshold=0.35, softness=0.3, seed=9))
    col = g.mix(g.math("MULTIPLY", dust, 0.65), col, _lin(DUST), "RGBA")
    rough = g.mix(dust, rough, 0.95, "FLOAT")
    height = g.math("MULTIPLY_ADD", paint, 0.0004, t.height) if t.height is not None else None
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rough, ao=t.ao, height=height, normal=t.normal),
                       displacement="bump", ao_strength=0.5, bump_strength=0.4)
    return mat


def _rust_material():
    mat, g = hs.new_material(PREFIX + "rusted_steel")
    r = hs.pbr_layer(g, "metal.sheet_rusty_flat", space="object", blend=0.2, tile_scale=0.25, random_offset=1.0,
                     tint=_tint("metal.sheet_rusty_flat", RUST))
    r.roughness = g.math("MAXIMUM", r.roughness, 0.6)
    hs.finish_material(mat, g, r, displacement="bump", ao_strength=0.5)
    return mat


def _hardwood_material():
    mat, g = hs.new_material(PREFIX + "threshold_wood")
    t = hs.pbr_layer(g, "timber.structural_posts_beams", space="object", rotation_deg=90, tile_scale=1.5,
                     tint=_tint("timber.structural_posts_beams", "#5e4029"))
    up = hs.mask_slope(g, flat_deg=20.0, steep_deg=50.0)
    rough = g.mix(up, t.roughness, 0.32, "FLOAT")
    hs.finish_material(mat, g, hs.Layer(color=t.color, roughness=rough, ao=t.ao, height=t.height, normal=t.normal),
                       displacement="bump", ao_strength=0.5)
    return mat


def _glass_material():
    """Old 3 mm float glass: dust film heavier at the bottom and in the corners, fly spots, wavy.

    Per-object float attributes: ``wipe`` (1 = a wiped arc), ``north`` (rain runs through the dust),
    ``cracked`` (one corner-to-corner crack).
    """
    mat, g = hs.new_material(PREFIX + "glass")
    gen = g.separate_xyz(g.node("ShaderNodeTexCoord").outputs["Generated"])
    gx, gz = gen[0], gen[2]
    film = hs.mask_noise(g, scale_m=0.12, threshold=0.42, softness=0.3, space="object", seed=1, per_object=True)
    bottom = g.map_range(gz, 0.45, 0.0, 0.0, 0.55)
    edge = g.math("MINIMUM", g.math("MINIMUM", gx, g.math("SUBTRACT", 1.0, gx)),
                  g.math("MINIMUM", gz, g.math("SUBTRACT", 1.0, gz)))
    corner = g.map_range(edge, 0.12, 0.0, 0.0, 0.5)
    dust = g.math("ADD", g.math("ADD", g.math("MULTIPLY", film, 0.55), bottom), corner, clamp=True)
    dx, dz = g.math("SUBTRACT", gx, 0.35), g.math("ADD", gz, 0.15)
    ring = g.math("SQRT", g.math("ADD", g.math("MULTIPLY", dx, dx), g.math("MULTIPLY", dz, dz)))
    arc = g.math("MULTIPLY", g.map_range(ring, 0.5, 0.56), g.map_range(ring, 0.86, 0.92, 1.0, 0.0))
    arc = g.math("MULTIPLY", arc, hs.mask_attribute(g, "wipe"))
    dust = g.math("MULTIPLY", dust, g.math("MULTIPLY_ADD", arc, -0.8, 1.0))
    runs = g.node("ShaderNodeTexNoise", noise_dimensions="3D")
    mp = g.node("ShaderNodeMapping")
    g.link(g.node("ShaderNodeTexCoord").outputs["Object"], mp.inputs["Vector"])
    mp.inputs["Scale"].default_value = (60.0, 60.0, 3.0)
    g.link(mp.outputs["Vector"], runs.inputs["Vector"])
    streak = g.math("MULTIPLY", g.map_range(runs.outputs["Fac"], 0.55, 0.7), hs.mask_attribute(g, "north"))
    dust = g.math("MULTIPLY", dust, g.math("MULTIPLY_ADD", streak, -0.7, 1.0))
    wob = g.math("MULTIPLY", g.math("SUBTRACT", hs.mask_noise(g, scale_m=0.3, threshold=0.5, softness=0.5, space="object", seed=5), 0.5), 0.04)
    crack = g.map_range(g.math("ABSOLUTE", g.math("ADD", g.math("SUBTRACT", gx, gz), wob)), 0.004, 0.0015, 0.0, 1.0)
    crack = g.math("MULTIPLY", crack, hs.mask_attribute(g, "cracked"))
    spots = g.node("ShaderNodeTexVoronoi", voronoi_dimensions="3D", feature="F1")
    g.link(g.node("ShaderNodeTexCoord").outputs["Object"], spots.inputs["Vector"])
    spots.inputs["Scale"].default_value = 90.0
    fly = g.map_range(spots.outputs["Distance"], 0.06, 0.03, 0.0, 1.0)
    fly = g.math("MULTIPLY", fly, g.map_range(spots.outputs["Color"], 0.0, 0.25, 1.0, 0.0))
    bsdf = g.node("ShaderNodeBsdfPrincipled")
    g.set(bsdf.inputs["Base Color"], g.mix(fly, g.mix(dust, (0.92, 0.94, 0.93, 1.0), _lin(DUST), "RGBA"),
                                           (0.04, 0.03, 0.02, 1.0), "RGBA"))
    g.set(bsdf.inputs["Transmission Weight"], g.math("SUBTRACT", 1.0, g.math("MAXIMUM", g.math("MULTIPLY", dust, 0.6), fly), clamp=True))
    g.set(bsdf.inputs["Roughness"], g.mix(crack, g.mix(dust, 0.03, 0.5, "FLOAT"), 0.25, "FLOAT"))
    bsdf.inputs["IOR"].default_value = 1.52
    bump = g.node("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.06
    wave = g.node("ShaderNodeTexNoise", noise_dimensions="3D")
    g.link(g.node("ShaderNodeTexCoord").outputs["Object"], wave.inputs["Vector"])
    wave.inputs["Scale"].default_value = 9.0
    g.set(bump.inputs["Height"], g.math("ADD", wave.outputs["Fac"], g.math("MULTIPLY", crack, 0.4)))
    g.link(bump.outputs["Normal"], bsdf.inputs["Normal"])
    out = g.node("ShaderNodeOutputMaterial")
    g.link(bsdf.outputs["BSDF"], out.inputs["Surface"])
    return mat


def _flat_material(name, color, roughness, transmission=0.0, noise_amount=0.25, translucency=0.0):
    mat, g = hs.new_material(name)
    n = hs.mask_noise(g, scale_m=0.08, threshold=0.5, softness=0.5, space="object", seed=_seed(name) % 50)
    col = g.vmath("SCALE", _lin(color), scale=g.map_range(n, 0.0, 1.0, 1.0 - noise_amount, 1.0 + noise_amount * 0.5))
    bsdf = hs.finish_material(mat, g, hs.Layer(color=col, roughness=roughness), displacement="bump")
    if transmission:
        bsdf.inputs["Transmission Weight"].default_value = transmission
    if translucency:
        _add_translucency(g, mat, bsdf, col, translucency)
    return mat


def _add_translucency(g, mat, bsdf, col, amount):
    out = next(n for n in mat.node_tree.nodes if n.bl_idname == "ShaderNodeOutputMaterial")
    tr = g.node("ShaderNodeBsdfTranslucent")
    g.set(tr.inputs["Color"], col)
    mix = g.node("ShaderNodeMixShader")
    mix.inputs["Fac"].default_value = amount
    g.link(bsdf.outputs["BSDF"], mix.inputs[1])
    g.link(tr.outputs["BSDF"], mix.inputs[2])
    g.link(mix.outputs["Shader"], out.inputs["Surface"])


def _cloth_material(name, base_hex, pattern_hex, role="misc.canvas", lace=False):
    """Faded printed cotton (or lace with holes) with sun showing through it."""
    mat, g = hs.new_material(name)
    c = hs.pbr_layer(g, role, space="object", tile_scale=0.6, tint=_tint(role, base_hex), use_height=True)
    gen = g.separate_xyz(g.node("ShaderNodeTexCoord").outputs["Generated"])
    blots = g.node("ShaderNodeTexVoronoi", voronoi_dimensions="3D", feature="F1")
    g.link(g.node("ShaderNodeTexCoord").outputs["Object"], blots.inputs["Vector"])
    blots.inputs["Scale"].default_value = 14.0
    print_m = g.map_range(blots.outputs["Distance"], 0.32, 0.22, 0.0, 0.55)
    col = g.mix(print_m, c.color, g.vmath("SCALE", _lin(pattern_hex), scale=1.0), "RGBA")
    hem = g.map_range(gen[2], 0.12, 0.07, 0.0, 0.6)
    col = g.mix(hem, col, g.vmath("SCALE", col, scale=0.55), "RGBA")
    alpha = None
    if lace:
        holes = g.node("ShaderNodeTexVoronoi", voronoi_dimensions="3D", feature="DISTANCE_TO_EDGE")
        g.link(g.node("ShaderNodeTexCoord").outputs["Object"], holes.inputs["Vector"])
        holes.inputs["Scale"].default_value = 70.0
        threads = g.map_range(holes.outputs["Distance"], 0.16, 0.08, 0.0, 1.0)
        solid = hs.mask_noise(g, scale_m=0.06, threshold=0.62, softness=0.05, space="object", seed=12)
        torn = g.map_range(g.math("ADD", gen[2], g.math("MULTIPLY", hs.mask_noise(g, 0.05, 0.5, 0.5, space="object", seed=13), 0.25)),
                           0.36, 0.40, 0.0, 1.0)
        alpha = g.math("MULTIPLY", g.math("MAXIMUM", threads, solid), torn)
    bsdf = hs.finish_material(mat, g, hs.Layer(color=col, roughness=0.85, height=c.height, normal=c.normal),
                              displacement="bump", alpha=alpha)
    bsdf.inputs["Sheen Weight"].default_value = 0.3
    _add_translucency(g, mat, bsdf, col, 0.35)
    return mat


# =============================================================================================
# pieces
# =============================================================================================
def _frame(o, fr, coll, mat, rng):
    """Jambs, head and (windows) bottom rail and sill board of one opening."""
    ff, w0, dep = L.FRAME_FACE, L.FRAME_SETBACK, L.FRAME_DEPTH
    wc = w0 + dep / 2
    objs = []
    lean = [rng.uniform(-OUT_OF_SQUARE_DEG, OUT_OF_SQUARE_DEG) for _ in range(2)]
    z0 = o.sill_z - (0.0 if o.kind == "door" else 0.0)
    for k, (u, s) in enumerate(((o.u0 + ff / 2, -1.0), (o.u1 - ff / 2, 1.0))):
        top_shift = math.tan(math.radians(lean[k])) * (o.head_z - z0)
        objs.append(_member("%s%s_frame_jamb%d" % (PREFIX, o.id, k), coll, fr, (u + s * FRAME_EMBED / 2, z0),
                            (u + s * FRAME_EMBED / 2 + top_shift * 0.3, o.head_z + FRAME_EMBED), ff + FRAME_EMBED, dep, wc,
                            mat, seed=_seed(o.id, "jamb", k) % 997))
    objs.append(_member("%s%s_frame_head" % (PREFIX, o.id), coll, fr, (o.u0 + ff - 0.002, o.head_z - ff / 2 + rng.normal(0, 0.002)),
                        (o.u1 - ff + 0.002, o.head_z - ff / 2 + rng.normal(0, 0.003)), ff, dep, wc, mat,
                        seed=_seed(o.id, "head") % 997))
    if o.kind == "window":
        objs.append(_member("%s%s_frame_rail" % (PREFIX, o.id), coll, fr, (o.u0 + ff - 0.002, o.sill_z + ff / 2),
                            (o.u1 - ff + 0.002, o.sill_z + ff / 2 + rng.normal(0, 0.003)), ff, dep, wc, mat,
                            seed=_seed(o.id, "rail") % 997))
        proj, t = L.SILL_BOARD_PROJECTION, L.SILL_BOARD_T
        horn = 0.03
        sill = _member("%s%s_sill" % (PREFIX, o.id), coll, fr, (o.u0 - horn, o.sill_z + t / 2 - 0.004),
                       (o.u1 + horn, o.sill_z + t / 2 - 0.004 + rng.normal(0, 0.004)), t, proj + w0, (w0 - proj) / 2, mat,
                       bevel=0.006, seed=_seed(o.id, "sill") % 997)
        sill.rotation_mode = "XYZ"
        objs.append(sill)
    return objs


def _pane_object(name, coll, fr, u0, u1, z0, z1, w, state, mats, rng, run_name, key):
    """The glazing (or its replacement) for one pane opening; returns a list of objects."""
    pw, ph = u1 - u0 + 0.008, z1 - z0 + 0.008
    centre = ((u0 + u1) / 2, (z0 + z1) / 2)
    out = []
    if state == "gone":
        return out
    if state == "shards":
        bm = bmesh.new()
        for side in range(4):
            for _ in range(rng.integers(1, 3)):
                t0 = rng.uniform(0.05, 0.6)
                t1 = min(0.98, t0 + rng.uniform(0.12, 0.35))
                depth = rng.uniform(0.03, 0.12)
                tip = (t0 + t1) / 2 + rng.normal(0, 0.05)
                def at(t, d, side=side):
                    if side == 0:
                        return (u0 - 0.004 + t * pw, z0 - 0.004 + d)
                    if side == 1:
                        return (u0 - 0.004 + t * pw, z1 + 0.004 - d)
                    if side == 2:
                        return (u0 - 0.004 + d, z0 - 0.004 + t * ph)
                    return (u1 + 0.004 - d, z0 - 0.004 + t * ph)
                pts = [at(t0, 0.0), at(tip, depth), at(t1, 0.0)]
                bm.faces.new([bm.verts.new(fr.p(a, b, w)) for a, b in pts])
        ob = hs.object_from_bmesh(name, bm, collection=coll)
        sol = ob.modifiers.new("t", "SOLIDIFY")
        sol.thickness = GLASS_T
        ob.data.materials.append(mats["glass"])
        for a, v in (("wipe", 0.0), ("north", 0.0), ("cracked", 0.0)):
            hs.set_float_attribute(ob, a, v)
        return [ob]
    thick = {"card": 0.004, "tin": 0.0015, "plastic": 0.0006}.get(state, GLASS_T)
    grow = {"card": 0.02, "tin": 0.03, "plastic": 0.05}.get(state, 0.0)
    ob = hs.make_box(name, (pw + grow, thick, ph + grow), anchor=(0, 0, 0), bevel=0.0005,
                     max_edge_m=0.03 if state in ("card", "tin", "plastic") else None, collection=coll)
    off = {"card": -0.006, "tin": -0.008, "plastic": -0.01}.get(state, 0.0)
    ob.matrix_world = _basis(fr.d(1, 0, 0), fr.d(0, 0, 1), fr.p(centre[0], centre[1], w + off))
    if state in ("card", "tin", "plastic"):
        amp = {"card": 0.004, "tin": 0.003, "plastic": 0.012}[state]
        sd = Vector(rng.uniform(-20, 20, 3))
        for v in ob.data.vertices:
            v.co.y += amp * mnoise.noise(v.co * 9.0 + sd)
    ob.data.materials.append(mats[{"ok": "glass", "crack": "glass"}.get(state, state)])
    hs.set_float_attribute(ob, "wipe", 1.0 if key in WIPED else 0.0)
    hs.set_float_attribute(ob, "north", 1.0 if run_name in NORTH_WALLS else 0.0)
    hs.set_float_attribute(ob, "cracked", 1.0 if state == "crack" else 0.0)
    return [ob]


def _window_leaf(o, fr, coll, mats, rng, index, hinge, free, deg, pane_states, putty_bm):
    """One glazed casement in its closed position, then swung open by ``deg`` (outward)."""
    ff = L.FRAME_FACE
    cz0, cz1 = o.sill_z + ff, o.head_z - ff
    gap = 0.003
    lo_u, hi_u = sorted((hinge, free))
    lo_u, hi_u = lo_u + gap, hi_u - gap
    w_leaf = L.FRAME_SETBACK + 0.01
    wc = w_leaf + LEAF_T / 2
    tag = "%s%s_leaf%d" % (PREFIX, o.id, index)
    mat = mats["frame"]
    parts = []
    jit = lambda: rng.normal(0, 0.0015)
    parts.append(_member(tag + "_s0", coll, fr, (lo_u + STILE_W / 2, cz0 + gap), (lo_u + STILE_W / 2 + jit(), cz1 - gap), STILE_W, LEAF_T, wc, mat, bevel=0.003))
    parts.append(_member(tag + "_s1", coll, fr, (hi_u - STILE_W / 2, cz0 + gap), (hi_u - STILE_W / 2 + jit(), cz1 - gap), STILE_W, LEAF_T, wc, mat, bevel=0.003))
    parts.append(_member(tag + "_rb", coll, fr, (lo_u + STILE_W, cz0 + gap + BOTTOM_RAIL_W / 2), (hi_u - STILE_W, cz0 + gap + BOTTOM_RAIL_W / 2 + jit()), BOTTOM_RAIL_W, LEAF_T, wc, mat, bevel=0.003))
    parts.append(_member(tag + "_rt", coll, fr, (lo_u + STILE_W, cz1 - gap - STILE_W / 2), (hi_u - STILE_W, cz1 - gap - STILE_W / 2 + jit()), STILE_W, LEAF_T, wc, mat, bevel=0.003))
    cols = max(1, o.panes[0] // max(1, o.leaves))
    rows = o.panes[1]
    gb = L.GLAZING_BAR
    iu0, iu1 = lo_u + STILE_W, hi_u - STILE_W
    iz0, iz1 = cz0 + gap + BOTTOM_RAIL_W, cz1 - gap - STILE_W
    pu = (iu1 - iu0 - (cols - 1) * gb) / cols
    pz = (iz1 - iz0 - (rows - 1) * gb) / rows
    for c in range(1, cols):
        u = iu0 + c * (pu + gb) - gb / 2
        parts.append(_member(tag + "_bv%d" % c, coll, fr, (u, iz0), (u + jit(), iz1), gb, LEAF_T * 0.8, wc, mat, bevel=0.002))
    for r in range(1, rows):
        z = iz0 + r * (pz + gb) - gb / 2
        parts.append(_member(tag + "_bh%d" % r, coll, fr, (iu0, z), (iu1, z + jit()), gb, LEAF_T * 0.8, wc, mat, bevel=0.002))
    leaf = hs.join_objects(parts, name=tag)
    objs = [leaf]
    k = 0
    for c in range(cols):
        for r in range(rows):
            pu0 = iu0 + c * (pu + gb)
            pz0 = iz0 + r * (pz + gb)
            state = pane_states.pop(0) if pane_states else "ok"
            key = (o.id, len(PANES[o.id]) - len(pane_states) - 1)
            objs += _pane_object("%s_pane%d" % (tag, k), coll, fr, pu0, pu0 + pu, pz0, pz0 + pz, w_leaf + 0.009,
                                 state, mats, rng, fr.run.name, key)
            if state in ("ok", "crack"):            # surviving putty beads on the outside
                for e in range(4):
                    if rng.random() > PUTTY_SHARE:
                        continue
                    a = [(pu0, pz0), (pu0 + pu, pz0), (pu0 + pu, pz0 + pz), (pu0, pz0 + pz)]
                    pa, pb = a[e], a[(e + 1) % 4]
                    t0, t1 = sorted(rng.uniform(0, 1, 2))
                    qa = (pa[0] + (pb[0] - pa[0]) * t0, pa[1] + (pb[1] - pa[1]) * t0)
                    qb = (pa[0] + (pb[0] - pa[0]) * t1, pa[1] + (pb[1] - pa[1]) * t1)
                    inset = 0.004
                    nrm = [(0, 1), (-1, 0), (0, -1), (1, 0)][e]
                    _putty(putty_bm, fr, qa, qb, nrm, w_leaf + 0.004, inset)
            k += 1
    if deg:
        pivot = fr.p(hinge, o.sill_z, w_leaf)
        if o.id == "W4":                 # dropped on its hinges: the free end sags onto the sill board
            axis = fr.d(0, 0, 1)
            sag = Matrix.Translation(fr.p(hinge, cz1, w_leaf)) @ Matrix.Rotation(
                math.radians(W4_DROP_DEG) * (1 if free > hinge else -1), 4, axis) @ Matrix.Translation(-fr.p(hinge, cz1, w_leaf))
            test = sag @ fr.p(free, cz0, w_leaf)
            if test.z > fr.p(free, cz0, w_leaf).z:
                sag = Matrix.Translation(fr.p(hinge, cz1, w_leaf)) @ Matrix.Rotation(
                    -math.radians(W4_DROP_DEG) * (1 if free > hinge else -1), 4, axis) @ Matrix.Translation(-fr.p(hinge, cz1, w_leaf))
            for ob in objs:
                ob.matrix_world = sag @ ob.matrix_world
        _swing(objs, pivot, _swing_sign(fr, hinge, free, -1.0) * deg)
    else:
        _swing(objs, fr.p(hinge, o.sill_z, w_leaf), rng.uniform(-0.6, 0.6))
    return objs


def _putty(bm, fr, a, b, nrm, w, inset):
    """A triangular putty bead along a pane edge, on the outer face (w smaller)."""
    off = lambda p, d: (p[0] + nrm[0] * d, p[1] + nrm[1] * d)
    ring = []
    for p in (a, b):
        ring.append([bm.verts.new(fr.p(*off(p, -0.001), w)), bm.verts.new(fr.p(*off(p, inset + 0.004), w)),
                     bm.verts.new(fr.p(*off(p, -0.001), w - 0.007))])
    for i in range(3):
        j = (i + 1) % 3
        try:
            bm.faces.new((ring[0][i], ring[0][j], ring[1][j], ring[1][i]))
        except ValueError:
            pass
    bm.faces.new(ring[0])
    bm.faces.new(list(reversed(ring[1])))


def _door(o, fr, coll, mats, rng):
    """Threshold, ledged and braced leaf standing open 75 degrees inward, hardware, door cloth."""
    dd = L.door_details()
    objs = []
    ff = L.FRAME_FACE
    leaf = dd["leaf"]
    n_b, bw, bt = leaf["boards"]
    hinge_u = dd["hinge_axis_xy"][0] if fr.long else dd["hinge_axis_xy"][1]
    w_h = L.FRAME_SETBACK + L.FRAME_DEPTH
    z0 = dd["clear_z"][0] + 0.008
    hgt = leaf["height"] - 0.012
    free_u = hinge_u - leaf["width"] if hinge_u > (o.u0 + o.u1) / 2 else hinge_u + leaf["width"]
    s = -1.0 if free_u < hinge_u else 1.0
    pieces = []
    # threshold: hardwood, worn hollow in the middle
    th = dd["threshold"]
    tw0 = abs(th["y"][0] - fr.run.face_out) * (-1.0)
    tw1 = abs(th["y"][1] - fr.run.face_out)
    thr = _member(PREFIX + "D1_threshold", coll, fr, (o.u0 - 0.02, th["top_z"] - 0.035), (o.u1 + 0.02, th["top_z"] - 0.035),
                  0.07, tw1 - tw0, (tw0 + tw1) / 2, mats["hardwood"], bevel=0.008)
    hollow = th["worn_hollow"]
    mw = thr.matrix_world
    for v in thr.data.vertices:
        if v.co.z > 0.03:
            pw = mw @ v.co
            uu = (pw.x if fr.long else pw.y)
            t = 1.0 - ((uu - (dd["clear_u"][0] + dd["clear_u"][1]) / 2) / ((o.u1 - o.u0) / 2)) ** 2
            v.co.z -= hollow * max(0.0, t) ** 1.5
    objs.append(thr)
    # boards (the outside face of the closed leaf lies in w = w_h)
    for k in range(n_b):
        u_a = hinge_u + s * (k * bw + 0.002)
        u_b = u_a + s * (bw - 0.004)
        uc = (u_a + u_b) / 2
        drop = rng.uniform(0.0, 0.012)
        pieces.append(_member("%sD1_board%d" % (PREFIX, k), coll, fr, (uc, z0 + drop), (uc + rng.normal(0, 0.002), z0 + hgt - rng.uniform(0, 0.008)),
                              abs(u_b - u_a), bt, w_h + bt / 2, mats["door"], bevel=0.004, seed=k + 3, warp=0.002))
    # ledges and Z brace on the room side
    span = (hinge_u + s * 0.03, hinge_u + s * (leaf["width"] - 0.03))
    ledge_z = [z0 + 0.18, z0 + hgt / 2, z0 + hgt - 0.18]
    wl = w_h + bt + 0.0125
    for k, z in enumerate(ledge_z):
        pieces.append(_member("%sD1_ledge%d" % (PREFIX, k), coll, fr, (span[0], z), (span[1], z + rng.normal(0, 0.003)), 0.14, 0.025, wl,
                              mats["door"], bevel=0.005, seed=20 + k))
    for k in range(2):
        za, zb = ledge_z[k] + 0.07, ledge_z[k + 1] - 0.07
        pieces.append(_member("%sD1_brace%d" % (PREFIX, k), coll, fr, (span[0] + s * 0.06, za), (span[1] - s * 0.06, zb), 0.12, 0.025, wl,
                              mats["door"], bevel=0.005, seed=30 + k))
    # strap hinges over the ledges (room side), hasp on the outside near the free edge
    for k in (0, 2):
        pieces.append(_member("%sD1_hinge%d" % (PREFIX, k), coll, fr, (hinge_u - s * 0.015, ledge_z[k]), (hinge_u + s * 0.30, ledge_z[k]),
                              0.035, 0.004, wl + 0.0145, mats["rust"], bevel=0.001, warp=0.0))
    hz = z0 + 1.0
    pieces.append(_member(PREFIX + "D1_hasp", coll, fr, (free_u - s * 0.16, hz), (free_u + s * 0.012, hz), 0.035, 0.004,
                          w_h - 0.002, mats["rust"], bevel=0.001, warp=0.0))
    _swing(pieces, fr.p(hinge_u, z0, w_h), _swing_sign(fr, hinge_u, free_u, 1.0) * leaf["open_deg"])
    objs += pieces
    # staple on the east jamb and the open padlock hanging from it
    jamb_u = o.u0 + ff if free_u < hinge_u else o.u1 - ff
    st = _member(PREFIX + "D1_staple", coll, fr, (jamb_u - s * 0.0, hz - 0.02), (jamb_u - s * 0.0, hz + 0.02), 0.012, 0.03,
                 L.FRAME_SETBACK - 0.012, mats["rust"], bevel=0.002, warp=0.0)
    objs.append(st)
    bm = bmesh.new()
    body = bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=(0.04, 0.015, 0.045), verts=body["verts"])
    shackle = bmesh.ops.create_circle(bm, cap_ends=False, radius=0.016, segments=12)
    bmesh.ops.rotate(bm, verts=shackle["verts"], cent=(0, 0, 0), matrix=Matrix.Rotation(math.radians(90), 3, "X"))
    bmesh.ops.translate(bm, verts=shackle["verts"], vec=(0.008, 0, 0.032))
    lock = hs.object_from_bmesh(PREFIX + "D1_padlock", bm, collection=coll)
    sk = lock.modifiers.new("wire", "SKIN") if False else None
    lock.matrix_world = _basis(fr.d(1, 0, 0), fr.d(0, 0, 1), fr.p(jamb_u - s * 0.025, hz - 0.06, L.FRAME_SETBACK - 0.03))
    lock.rotation_euler.z += math.radians(25)
    lock.data.materials.append(mats["rust"])
    objs.append(lock)
    objs.append(_door_cloth(o, fr, coll, mats, rng, dd))
    return objs


def _door_cloth(o, fr, coll, mats, rng, dd):
    """Printed cloth on a string across the door head, veiling the west half; its west corner is
    looped up on a nail. Vertical folds, gathered at the string."""
    cl = dd["cloth"]
    (sa, sb) = cl["string"]
    ua = (dd["clear_u"][0] + dd["clear_u"][1]) / 2 - 0.02
    ub = (sb[0] if fr.long else sb[1]) - 0.01
    z_top = sa[2] - 0.01
    w0 = abs((sa[1] if fr.long else sa[0]) - fr.run.face_out)
    nail = cl["looped_on_nail_at"]
    nail_u, nail_z = (nail[0] if fr.long else nail[1]), nail[2]
    nu, nz = 36, 40
    bm = bmesh.new()
    grid = []
    phase = rng.uniform(0, 6.28)
    for j in range(nz + 1):
        row = []
        for i in range(nu + 1):
            t = i / nu
            v = j / nz
            u = ua + (ub - ua) * t
            z_bot = cl["bottom_z"] + rng.normal(0, 0.002)
            lift = max(0.0, (t - 0.55) / 0.45) ** 1.6
            z_bot = z_bot + (nail_z - 0.05 - z_bot) * lift
            z = z_top - (z_top - z_bot) * v
            gather = 0.6 + 0.4 * v
            fold = 0.022 * math.sin(t * 6.283 * 5.5 + phase + 0.6 * math.sin(v * 3.1)) * gather
            fold += 0.008 * math.sin(t * 6.283 * 13 + phase * 2)
            u_draw = u + (nail_u - 0.03 - u) * lift * v ** 1.3 * 0.6
            sway = 0.012 * v * v
            row.append(bm.verts.new(fr.p(u_draw, z - 0.006 * math.sin(t * 31) * v, w0 + fold + sway)))
        grid.append(row)
    for j in range(nz):
        for i in range(nu):
            f = bm.faces.new((grid[j][i], grid[j][i + 1], grid[j + 1][i + 1], grid[j + 1][i]))
            f.smooth = True
    uvl = bm.loops.layers.uv.new("UVMap")
    ob = hs.object_from_bmesh(PREFIX + "D1_cloth", bm, collection=coll)
    sol = ob.modifiers.new("thickness", "SOLIDIFY")
    sol.thickness = 0.0015
    ob.data.materials.append(mats["cloth"])
    return ob


def _w5(o, fr, coll, mats, rng):
    """Three vertical 12 mm steel bars and the plank shutter on the inside, open 60 degrees."""
    objs = []
    for i in range(o.bars):
        u = o.u0 + (i + 1) * (o.u1 - o.u0) / (o.bars + 1) + rng.normal(0, 0.004)
        bar = hs.make_box("%sW5_bar%d" % (PREFIX, i), (o.head_z - o.sill_z + 0.04, 0.012, 0.012), anchor=(-1, 0, 0),
                          bevel=0.0055, bevel_segments=3, collection=coll)
        bar.matrix_world = _basis(Vector((rng.normal(0, 0.01), rng.normal(0, 0.01), 1.0)), fr.d(0, 0, 1),
                                  fr.p(u, o.sill_z - 0.02, L.FRAME_SETBACK + 0.05))
        bar.data.materials.append(mats["rust"])
        objs.append(bar)
    planks = []
    w_in = L.WALL_T + 0.002
    for k in range(3):
        pw = (o.u1 - o.u0 + 0.04) / 3
        ua = o.u0 - 0.02 + k * pw
        planks.append(_member("%sW5_shutter%d" % (PREFIX, k), coll, fr, (ua + pw / 2, o.sill_z - 0.03),
                              (ua + pw / 2 + rng.normal(0, 0.003), o.head_z + 0.03), pw - 0.004, 0.022, w_in + 0.011,
                              mats["door"], seed=40 + k))
    for k, z in enumerate((o.sill_z + 0.08, o.head_z - 0.08)):
        planks.append(_member("%sW5_shutter_ledge%d" % (PREFIX, k), coll, fr, (o.u0, z), (o.u1, z), 0.09, 0.022,
                              w_in + 0.033, mats["door"], seed=45 + k))
    _swing(planks, fr.p(o.u0 - 0.02, o.sill_z, w_in), _swing_sign(fr, o.u0, o.u1, 1.0) * SHUTTER_OPEN_DEG)
    return objs + planks


def _curtain(o, fr, coll, mat, rng, lace=False):
    """Gathered curtain on a string 0.10 behind the glass; drawn toward one side."""
    ff = L.FRAME_FACE
    w = L.FRAME_SETBACK + 0.01 + LEAF_T / 2 + CURTAIN_BEHIND_GLASS
    ua, ub = o.u0 + ff - 0.02, o.u1 - ff + 0.02
    z_top = o.head_z - 0.03
    z_bot = o.sill_z + (0.05 if not lace else 0.35)
    nu, nz = 40, 24
    cover = 0.62 if not lace else 0.85
    bm = bmesh.new()
    grid = []
    ph = rng.uniform(0, 6)
    for j in range(nz + 1):
        row = []
        v = j / nz
        for i in range(nu + 1):
            t = i / nu
            u = ua + (ub - ua) * cover * t
            amp = (0.03 if not lace else 0.015) * (1.0 - 0.4 * v)
            fold = amp * math.sin(t * 6.283 * (7 if not lace else 9) + ph + 0.4 * v)
            z = z_top - (z_top - z_bot) * v + (0.03 * math.sin(t * 9.0 + ph) * v if lace else 0.0)
            row.append(bm.verts.new(fr.p(u + 0.01 * v * math.sin(t * 3), z, w + fold)))
        grid.append(row)
    for j in range(nz):
        for i in range(nu):
            f = bm.faces.new((grid[j][i], grid[j][i + 1], grid[j + 1][i + 1], grid[j + 1][i]))
            f.smooth = True
    ob = hs.object_from_bmesh("%s%s_curtain" % (PREFIX, o.id), bm, collection=coll)
    ob.data.materials.append(mat)
    return ob


# =============================================================================================
def build(scene=None) -> list:
    """Build every element owned by "openings" (see the module docstring); returns the new objects."""
    coll = hs.get_collection(COLLECTION, scene=scene)
    rng = np.random.default_rng(_seed("openings"))
    mats = {
        "frame": _joinery_material(PREFIX + "frame_wood", 0.35),
        "door": _joinery_material(PREFIX + "door_wood", 0.25,
                                  door_hinge=L.door_details()["hinge_axis_xy"]),
        "rust": _rust_material(),
        "hardwood": _hardwood_material(),
        "glass": _glass_material(),
        "card": _flat_material(PREFIX + "cardboard", "#8a6c4c", 0.9, noise_amount=0.35),
        "tin": None,
        "plastic": _flat_material(PREFIX + "blue_plastic", "#2c5c95", 0.4, transmission=0.35, noise_amount=0.1),
        "cloth": _cloth_material(PREFIX + "door_cloth", "#4f6f8c", "#8a3e2a"),
    }
    mats["tin"] = mats["rust"]
    cotton = _cloth_material(PREFIX + "curtain_cotton", "#b9a48c", "#a8705c")
    lace = _cloth_material(PREFIX + "curtain_lace", "#cfc8b8", "#bdb4a2", lace=True)
    objs = []
    putty_bm = bmesh.new()
    for run in L.wall_runs().values():
        fr = Frame(run)
        for o in run.openings:
            if o.bricked_up:
                continue
            orng = np.random.default_rng(_seed("openings", o.id))
            objs += _frame(o, fr, coll, mats["frame"], orng)
            if o.kind == "door":
                objs += _door(o, fr, coll, mats, orng)
                continue
            if o.leaves:
                states = list(PANES.get(o.id, ()))
                mid = (o.u0 + o.u1) / 2
                ff = L.FRAME_FACE
                for k, (hinge, deg) in enumerate(zip(o.hinge_u, o.open_deg)):
                    if o.leaves == 1:
                        free = o.u1 - ff if hinge < mid else o.u0 + ff
                    else:
                        free = mid
                    objs += _window_leaf(o, fr, coll, mats, orng, k, hinge - (ff - 0.05 if hinge < mid else -(ff - 0.05)),
                                         free, deg, states, putty_bm)
            if o.bars or o.shutter:
                objs += _w5(o, fr, coll, mats, orng)
            if o.curtain:
                objs.append(_curtain(o, fr, coll, lace if "lace" in o.curtain else cotton, orng, lace="lace" in o.curtain))
    putty = hs.object_from_bmesh(PREFIX + "putty", putty_bm, collection=coll)
    putty.data.materials.append(_flat_material(PREFIX + "putty", "#8e8b82", 0.75, noise_amount=0.3))
    objs.append(putty)
    return objs


if __name__ == "__main__":
    hs.reset_scene()
    out = build()
    print("openings: %d objects, %d polygons" % (len(out), sum(len(o.data.polygons) for o in out)))
