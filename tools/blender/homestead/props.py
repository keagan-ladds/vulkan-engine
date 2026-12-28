"""Detail module for the part "props" (owner: props in layout.py).

    build(scene=None) -> list of objects (collection ``hs_props``, names prefixed ``hs_pr_``)

What it builds, all positions and sizes from layout.py (tank_tower, dish_and_panel, props, posters):

* tank tower: gum-pole legs, bearers, joists, platform boards, girts and X-braces (bolted at every
  crossing), pole ladder, the steel tank (ribs, chimes, conical lid with a half-open hatch), its
  timbers, the black supply pipe in wire ties, the galvanised outlet down the NE leg to the brass
  tap, tap post, bucket, flat stone, basin and soap, coiled hose; drip stains on the legs.
* dish: angle-iron foot bolted through the sheets, leaning mast, pressed-steel bowl with a rolled
  rim, bracket, feed horn with a sun-yellowed cap, three struts, a sparrow's nest of dry grass, coax
  over the roof to W2; solar panel (frame, cells, glass), two stones, wire, twin cable.
* drums (blue rain drum with water, mug and leaflets; grey drums, one cut open, one lidded with a
  board lid and a stone), tin gutter and V-chute with wire hangers, the loose R1 sheet.
* veranda: plank table and everything on and under it, bench, stool, two chairs (imported), low
  bench with blanket and basin, broom, maize bundles, posters (painted procedurally, invented
  content), wire toy car, chicken basket, bicycle; roof weights and the roof tyre.
* yard: firewood stack, chopping block with an axe struck in it and chips, three-stone hearth with
  a sooted pot, hoe and spade, washing line with garments, tyre planter, things stored under the
  deck; far goat pen and grain store.
* interior: room table and basin, bed, shelf with plates, jacket, calendar and photograph, loft
  ladder, loft sacks and rolled mat, maize hanging from the rafters.

Timber pieces reuse timber.py's builder (same shaders and fixings); roof weights sit on the crests.
Deterministic: every random choice is seeded from the object's name.
"""

import math
import random
import zlib

import bpy
import bmesh  # noqa: E402  (bmesh needs bpy imported first)
import numpy as np
from mathutils import Matrix, Vector, noise

import common as hs
import layout as L
import roof as rf
import timber as tb

COLLECTION = "hs_props"
PREFIX = "hs_pr_"
Z = Vector((0.0, 0.0, 1.0))
BIKE_LEAN_DEG = 10.0         # layout says 16; with the R5 railing at X 3.0 the bars would pass through it
BIKE_WHEEL_X = 3.45          # layout 3.32; moved out so the leaning bike clears the rim joist (see report)
BIKE_STEER_DEG = 40.0


def rng(*key):
    return random.Random(zlib.crc32(repr(key).encode()))


def _smooth(e0, e1, x):
    t = min(1.0, max(0.0, (x - e0) / (e1 - e0))) if e1 != e0 else float(x >= e0)
    return t * t * (3.0 - 2.0 * t)


# ------------------------------------------------------------------------------------- mesh helpers
def lathe(bm, profile, segs, matrix=Matrix(), jitter=None, zfn=None):
    """Surface of revolution about local Z. ``profile`` is [(r, z)], r == 0 collapses to the axis.
    Normals face outward for a profile that runs bottom-to-top on the outside. ``jitter(a, z)``
    scales the radius, ``zfn(a, z)`` returns a new z (ragged edges)."""
    rings = []
    for r, z in profile:
        if r < 1e-7:
            rings.append([bm.verts.new(matrix @ Vector((0.0, 0.0, z)))])
            continue
        ring = []
        for k in range(segs):
            a = 2.0 * math.pi * k / segs
            rr = r * (1.0 + (jitter(a, z) if jitter else 0.0))
            zz = zfn(a, z) if zfn else z
            ring.append(bm.verts.new(matrix @ Vector((rr * math.cos(a), rr * math.sin(a), zz))))
        rings.append(ring)
    for i in range(len(rings) - 1):
        A, B = rings[i], rings[i + 1]
        if len(A) == 1 and len(B) == 1:
            continue
        for k in range(segs):
            j = (k + 1) % segs
            if len(A) == 1:
                bm.faces.new((A[0], B[j], B[k]))
            elif len(B) == 1:
                bm.faces.new((A[k], A[j], B[0]))
            else:
                bm.faces.new((A[k], A[j], B[j], B[k]))
    return rings


def tube(bm, path, radius, segs=6, caps=False):
    """Round tube along a polyline (world points)."""
    pts = [Vector(p) for p in path]
    rings = []
    for i, p in enumerate(pts):
        t = (pts[min(i + 1, len(pts) - 1)] - pts[max(i - 1, 0)]).normalized()
        u, v, _ = tb._basis(t)
        rr = radius(i / max(1, len(pts) - 1)) if callable(radius) else radius
        rings.append([bm.verts.new(p + (u * math.cos(2 * math.pi * k / segs) + v * math.sin(2 * math.pi * k / segs)) * rr)
                      for k in range(segs)])
    for i in range(len(rings) - 1):
        for k in range(segs):
            j = (k + 1) % segs
            bm.faces.new((rings[i][k], rings[i][j], rings[i + 1][j], rings[i + 1][k]))
    if caps:
        bm.faces.new(list(reversed(rings[0])))
        bm.faces.new(rings[-1])


def sag_path(a, b, sag, n=10):
    a, b = Vector(a), Vector(b)
    return [a.lerp(b, i / n) - Z * (sag * 4.0 * (i / n) * (1.0 - i / n)) for i in range(n + 1)]


def box(bm, matrix, size, bevel=0.0, segments=2):
    """Box of ``size`` centred on ``matrix``'s origin, optionally with bevelled edges."""
    sx, sy, sz = size
    res = bmesh.ops.create_cube(bm, size=1.0, matrix=matrix @ Matrix.Diagonal((sx, sy, sz, 1.0)))
    if bevel > 0.0:
        verts = res["verts"]
        edges = list({e for v in verts for e in v.link_edges})
        bmesh.ops.bevel(bm, geom=edges + verts, offset=bevel, segments=segments, profile=0.5, affect="EDGES")
    return res["verts"]


def frame(origin, z_axis, x_hint=(1.0, 0.0, 0.0)):
    """Matrix with local Z along ``z_axis`` and local X as close to ``x_hint`` as possible."""
    zz = Vector(z_axis).normalized()
    xx = Vector(x_hint) - zz * zz.dot(Vector(x_hint))
    if xx.length < 1e-6:
        xx = zz.orthogonal()
    xx.normalize()
    yy = zz.cross(xx)
    m = Matrix((xx, yy, zz)).transposed().to_4x4()
    m.translation = Vector(origin)
    return m


def grid_sheet(bm, nu, nv, fn, uv_layer=None):
    """Grid surface ``fn(u, v) -> world point`` for u, v in 0..1; UVs written if a layer is given."""
    verts = [[bm.verts.new(fn(i / nu, j / nv)) for i in range(nu + 1)] for j in range(nv + 1)]
    for j in range(nv):
        for i in range(nu):
            f = bm.faces.new((verts[j][i], verts[j][i + 1], verts[j + 1][i + 1], verts[j + 1][i]))
            if uv_layer is not None:
                for loop, (di, dj) in zip(f.loops, ((0, 0), (1, 0), (1, 1), (0, 1))):
                    loop[uv_layer].uv = ((i + di) / nu, (j + dj) / nv)
    return verts


# ---------------------------------------------------------------------------------------- materials
_MATS = {}


def _attr(g, name):
    return hs.mask_attribute(g, name)


def _mul(g, col, k):
    return g.mix(1.0, col, tuple(k) + (1.0,), "RGBA", blend="MULTIPLY")


def _add_translucency(mat, g, bsdf, color, amount):
    out = next(n for n in mat.node_tree.nodes if n.bl_idname == "ShaderNodeOutputMaterial")
    tr = g.node("ShaderNodeBsdfTranslucent")
    g.set(tr.inputs["Color"], color)
    mix = g.node("ShaderNodeMixShader")
    mix.inputs[0].default_value = amount
    g.link(bsdf.outputs[0], mix.inputs[1])
    g.link(tr.outputs[0], mix.inputs[2])
    g.link(mix.outputs[0], out.inputs["Surface"])


def paint_material(name, color=(0.2, 0.2, 0.2), src=None, tint=(1, 1, 1), rough=0.5, chalk=None,
                   chalk_rough=0.72, metallic=0.0, rust_tint=(0.72, 0.64, 0.56), rust_noise=0.8,
                   bare=(0.2, 0.2, 0.19), splash=0.0, mineral=None, dust=0.35, mottle=0.12, patches=0.0,
                   patch_col=None, specular=0.5):
    """Painted or bare steel (drums, tank, dish, cans, bicycle). Per-vertex attributes drive it:
    ``sun`` chalking, ``rust`` (+ noise, ragged edge) to a rust scan, ``wear`` to bare steel,
    ``streak`` to a mineral run, ``soot``. ``patches`` adds noise rust patches over that fraction,
    ``patch_col`` remnant-paint patches; ``splash`` red mud on the bottom 0.4 m; ``dust`` on tops."""
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    mott = hs.mask_noise(g, scale_m=0.18, threshold=0.5, softness=0.4, space="object", per_object=True, seed=1)
    fine = hs.mask_noise(g, scale_m=0.02, threshold=0.5, softness=0.35, space="object", per_object=True, seed=2)
    nrm = None
    if src:
        base = hs.pbr_layer(g, src, projection="box", space="object", random_offset=1.0, random_flip=True,
                            random_tint=(0.01, 0.08, 0.12), tint=tint, use_height=False, normal_strength=0.4,
                            roughness_scale=0.0, roughness_offset=rough)
        col, nrm = base.color, base.normal
    else:
        col = g.mix(mott, tuple(c * (1 - mottle) for c in color) + (1.0,), tuple(c * (1 + mottle) for c in color) + (1.0,), "RGBA")
    rgh, met = rough, metallic
    if chalk is not None:
        sm = g.math("MULTIPLY", _attr(g, "sun"), g.map_range(mott, 0.0, 1.0, 0.55, 1.15), clamp=True)
        col = g.mix(sm, col, tuple(chalk) + (1.0,), "RGBA")
        rgh = g.mix(sm, rgh, chalk_rough, "FLOAT")
    if patch_col is not None:
        pm = hs.mask_noise(g, scale_m=0.22, threshold=0.58, softness=0.06, space="object", per_object=True, seed=7)
        col = g.mix(pm, col, tuple(patch_col) + (1.0,), "RGBA")
        rgh = g.mix(pm, rgh, 0.75, "FLOAT")
    wear = g.math("MULTIPLY", _attr(g, "wear"), hs.mask_levels(g, fine, 0.4, 0.6), clamp=True)
    col = g.mix(wear, col, tuple(bare) + (1.0,), "RGBA")
    rgh = g.mix(wear, rgh, 0.42, "FLOAT")
    met = g.mix(wear, met, 0.85, "FLOAT")
    rust_layer = hs.pbr_layer(g, "rust_coarse_01", projection="box", space="object", random_offset=1.0, seed=5,
                              normal_strength=0.6, use_height=False, tint=rust_tint)
    mid = hs.mask_noise(g, scale_m=0.06, threshold=0.5, softness=0.4, space="object", per_object=True, seed=3)
    ra = g.math("ADD", _attr(g, "rust"), g.math("MULTIPLY", g.math("SUBTRACT", g.math("ADD", g.math("MULTIPLY", mid, 0.6),
                                                                                       g.math("MULTIPLY", fine, 0.4)), 0.5), rust_noise))
    if patches > 0.0:
        pn = hs.mask_noise(g, scale_m=0.25, threshold=1.0 - patches, softness=0.15, space="object", per_object=True, seed=4)
        ra = g.math("MAXIMUM", ra, g.math("MULTIPLY", pn, g.math("ADD", 0.35, g.math("MULTIPLY", mid, 0.4))))
    rm = hs.mask_levels(g, ra, 0.45, 0.52)
    band = g.math("SUBTRACT", hs.mask_levels(g, ra, 0.3, 0.45), rm, clamp=True)
    col = g.mix(g.math("MULTIPLY", band, 0.5), col, _mul(g, col, (0.6, 0.48, 0.4)), "RGBA")
    col = g.mix(rm, col, g.vmath("SCALE", rust_layer.color, scale=g.map_range(mott, 0.0, 1.0, 0.6, 1.2)), "RGBA")
    rgh = g.mix(rm, rgh, 0.9, "FLOAT")
    met = g.mix(rm, met, 0.0, "FLOAT")
    if mineral is not None:
        st = g.math("MULTIPLY", _attr(g, "streak"), g.map_range(fine, 0.2, 0.8, 0.4, 1.0), clamp=True)
        col = g.mix(st, col, tuple(mineral) + (1.0,), "RGBA")
        rgh = g.mix(st, rgh, 0.85, "FLOAT")
    soot = _attr(g, "soot")
    col = g.mix(soot, col, (0.018, 0.016, 0.014, 1.0), "RGBA")
    rgh = g.mix(soot, rgh, 0.9, "FLOAT")
    if dust > 0.0:
        dm = g.math("MAXIMUM", hs.mask_slope(g, 25, 60), g.math("MULTIPLY", _attr(g, "dustin"), 0.9))
        dm = g.math("MULTIPLY", dm, g.math("MULTIPLY", g.map_range(mott, 0.0, 1.0, 0.4, 1.0), dust), clamp=True)
        col = g.mix(dm, col, (0.27, 0.15, 0.08, 1.0), "RGBA")
        rgh = g.mix(dm, rgh, 0.95, "FLOAT")
        met = g.mix(dm, met, 0.0, "FLOAT")
    if splash > 0.0:
        sp = g.math("MULTIPLY", hs.mask_height(g, 0.02, 0.3, noise_scale_m=0.06, noise_amount=0.6, seed=6), splash)
        sp = g.math("MULTIPLY", sp, g.map_range(fine, 0.2, 0.8, 0.3, 1.0))
        col = g.mix(sp, col, (0.11, 0.055, 0.03, 1.0), "RGBA")
        rgh = g.mix(sp, rgh, 0.93, "FLOAT")
        met = g.mix(sp, met, 0.0, "FLOAT")
    bump = g.node("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.2
    bump.inputs["Distance"].default_value = 0.0006
    g.link(g.math("ADD", g.math("MULTIPLY", rm, 0.6), g.math("MULTIPLY", fine, 0.3)), bump.inputs["Height"])
    if nrm is not None:
        g.link(nrm, bump.inputs["Normal"])
    if rust_layer.normal is not None:
        nn = g.vmath("NORMALIZE", g.mix(rm, bump.outputs["Normal"], rust_layer.normal, "VECTOR"))
    else:
        nn = bump.outputs["Normal"]
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rgh, metallic=met, normal=nn), specular=specular)
    _MATS[name] = mat
    return mat


def galv_material(name="hs_pr_galv", shade=1.0, rust=0.25):
    """Galvanised pipe / strut / tin: dull zinc, white oxide, rust freckles."""
    return paint_material(name, color=(0.24 * shade, 0.25 * shade, 0.255 * shade), rough=0.55, metallic=0.9,
                          chalk=(0.36, 0.37, 0.37), chalk_rough=0.8, patches=rust, dust=0.4)


def plastic_material(name, color, rough=0.45, fade=None, dust=0.3, translucent=0.0, transmission=0.0):
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    mott = hs.mask_noise(g, scale_m=0.08, threshold=0.5, softness=0.4, space="object", per_object=True, seed=11)
    col = g.mix(mott, tuple(c * 0.92 for c in color) + (1.0,), tuple(c * 1.06 for c in color) + (1.0,), "RGBA")
    rgh = g.map_range(mott, 0.0, 1.0, rough - 0.05, rough + 0.08)
    if fade is not None:
        fm = g.math("MULTIPLY", hs.mask_slope(g, 30, 80), 0.6)
        col = g.mix(fm, col, tuple(fade) + (1.0,), "RGBA")
    if dust:
        dm = g.math("MULTIPLY", hs.mask_slope(g, 20, 50), dust)
        col = g.mix(dm, col, (0.26, 0.15, 0.08, 1.0), "RGBA")
        rgh = g.mix(dm, rgh, 0.9, "FLOAT")
    bsdf = hs.finish_material(mat, g, hs.Layer(color=col, roughness=rgh))
    if transmission:
        bsdf.inputs["Transmission Weight"].default_value = transmission
        bsdf.inputs["IOR"].default_value = 1.45
    if translucent:
        _add_translucency(mat, g, bsdf, tuple(color) + (1.0,), translucent)
    _MATS[name] = mat
    return mat


def enamel_material(name, color=(0.62, 0.6, 0.55), rim=(0.015, 0.03, 0.09), chips=0.5):
    """Enamelware: glossy coloured glaze, a dark rim band (attribute ``rim``), chips to black iron
    with rust halos, soot (attribute ``soot``)."""
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    mott = hs.mask_noise(g, scale_m=0.05, threshold=0.5, softness=0.4, space="object", per_object=True, seed=21)
    col = g.mix(mott, tuple(c * 0.9 for c in color) + (1.0,), tuple(color) + (1.0,), "RGBA")
    col = g.mix(hs.mask_levels(g, _attr(g, "rim"), 0.4, 0.6), col, tuple(rim) + (1.0,), "RGBA")
    chip = hs.mask_noise(g, scale_m=0.012, threshold=1.0 - 0.12 * chips, softness=0.02, space="object", per_object=True, seed=22)
    halo = hs.mask_noise(g, scale_m=0.012, threshold=1.0 - 0.2 * chips, softness=0.04, space="object", per_object=True, seed=22)
    col = g.mix(g.math("MULTIPLY", halo, 0.6), col, (0.12, 0.05, 0.02, 1.0), "RGBA")
    col = g.mix(chip, col, (0.025, 0.022, 0.02, 1.0), "RGBA")
    rgh = g.mix(chip, 0.12, 0.7, "FLOAT")
    soot = _attr(g, "soot")
    col = g.mix(soot, col, (0.015, 0.013, 0.012, 1.0), "RGBA")
    rgh = g.mix(soot, rgh, 0.85, "FLOAT")
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rgh))
    _MATS[name] = mat
    return mat


def cloth_material(name, color, src="misc.canvas", translucent=0.25, fade=0.3, rough=0.85, tile=0.5, mean=0.66):
    """Cloth / sack: the scan's luminance carries the weave, coloured by ``color``; sun-faded tops."""
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    base = hs.pbr_layer(g, src, projection="box", space="object", tile_scale=tile, random_offset=1.0, use_height=False,
                        normal_strength=0.6)
    lum = g.node("ShaderNodeRGBToBW")
    g.link(base.color, lum.inputs["Color"])
    k = g.math("DIVIDE", lum.outputs["Val"], mean)
    col = g.vmath("SCALE", tuple(color) + (1.0,), scale=k)
    mott = hs.mask_noise(g, scale_m=0.15, threshold=0.5, softness=0.4, space="object", per_object=True, seed=31)
    col = g.vmath("SCALE", col, scale=g.map_range(mott, 0.0, 1.0, 0.85, 1.12))
    if fade:
        fm = g.math("MULTIPLY", hs.mask_slope(g, 20, 70), fade)
        grey = sum(color) / 3.0
        col = g.mix(fm, col, (grey * 1.2, grey * 1.15, grey * 1.05, 1.0), "RGBA")
    dm = g.math("MULTIPLY", _attr(g, "dirt"), g.map_range(mott, 0.0, 1.0, 0.5, 1.0))
    col = g.mix(dm, col, (0.16, 0.08, 0.04, 1.0), "RGBA")
    bsdf = hs.finish_material(mat, g, hs.Layer(color=col, roughness=rough, normal=base.normal))
    if translucent:
        _add_translucency(mat, g, bsdf, col, translucent)
    _MATS[name] = mat
    return mat


def straw_material(name="hs_pr_straw", color=(0.36, 0.27, 0.13), translucent=0.2):
    """Dry grass / straw / husk: streaks along the object's local Z, per-object tone."""
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    tc = g.node("ShaderNodeTexCoord").outputs["Object"]
    nz = g.node("ShaderNodeTexNoise", noise_dimensions="4D")
    g.link(g.vmath("MULTIPLY", tc, (90.0, 90.0, 4.0)), nz.inputs["Vector"])
    g.link(g.math("MULTIPLY", g.node("ShaderNodeObjectInfo").outputs["Random"], 50.0), nz.inputs["W"])
    nz.inputs["Scale"].default_value = 1.0
    s = hs.socket(nz.outputs, "Fac")
    col = g.mix(g.map_range(s, 0.3, 0.7, 0.0, 1.0), tuple(c * 0.6 for c in color) + (1.0,), tuple(c * 1.25 for c in color) + (1.0,), "RGBA")
    rnd = g.node("ShaderNodeObjectInfo").outputs["Random"]
    col = g.vmath("SCALE", col, scale=g.map_range(rnd, 0.0, 1.0, 0.8, 1.15))
    bsdf = hs.finish_material(mat, g, hs.Layer(color=col, roughness=0.8))
    if translucent:
        _add_translucency(mat, g, bsdf, col, translucent)
    _MATS[name] = mat
    return mat


def kernel_material():
    """Maize kernels: Voronoi cells in object space, #c9a24a with a few red and pale cobs."""
    name = "hs_pr_maize_kernel"
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    tc = g.node("ShaderNodeTexCoord").outputs["Object"]
    vor = g.node("ShaderNodeTexVoronoi", feature="DISTANCE_TO_EDGE")
    g.link(g.vmath("MULTIPLY", tc, (1.0, 1.0, 0.75)), vor.inputs["Vector"])
    vor.inputs["Scale"].default_value = 140.0
    edge = g.map_range(hs.socket(vor.outputs, "Distance"), 0.0, 0.12, 1.0, 0.0)
    rnd = g.node("ShaderNodeObjectInfo").outputs["Random"]
    base = g.mix(g.map_range(rnd, 0.82, 0.9, 0.0, 1.0), (0.42, 0.25, 0.045, 1.0), (0.3, 0.07, 0.035, 1.0), "RGBA")
    base = g.mix(g.map_range(rnd, 0.1, 0.03, 0.0, 1.0), base, (0.5, 0.42, 0.25, 1.0), "RGBA")
    col = g.vmath("SCALE", base, scale=g.map_range(rnd, 0.0, 1.0, 0.85, 1.1))
    col = g.mix(g.math("MULTIPLY", edge, 0.7), col, (0.08, 0.05, 0.02, 1.0), "RGBA")
    bump = g.node("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.5
    bump.inputs["Distance"].default_value = 0.002
    g.link(g.math("SUBTRACT", 1.0, edge), bump.inputs["Height"])
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=0.55, normal=bump.outputs["Normal"]))
    _MATS[name] = mat
    return mat


def water_material():
    name = "hs_pr_water"
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    scum = g.math("MULTIPLY", _attr(g, "edge"), hs.mask_noise(g, scale_m=0.03, threshold=0.45, softness=0.25, space="object", seed=2))
    col = g.mix(scum, (0.012, 0.014, 0.01, 1.0), (0.2, 0.13, 0.07, 1.0), "RGBA")
    rgh = g.mix(scum, 0.03, 0.8, "FLOAT")
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rgh), specular=0.5)
    _MATS[name] = mat
    return mat


def char_material():
    name = "hs_pr_char"
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    v = hs.mask_noise(g, scale_m=0.015, threshold=0.55, softness=0.1, space="object", per_object=True, seed=41)
    col = g.mix(v, (0.012, 0.011, 0.01, 1.0), (0.2, 0.19, 0.17, 1.0), "RGBA")
    bump = g.node("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.6
    bump.inputs["Distance"].default_value = 0.003
    g.link(v, bump.inputs["Height"])
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=0.9, normal=bump.outputs["Normal"]))
    _MATS[name] = mat
    return mat


def leaf_material(name="hs_pr_leaf", color=(0.045, 0.1, 0.025)):
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    rnd = g.node("ShaderNodeObjectInfo").outputs["Random"]
    col = g.vmath("SCALE", tuple(color) + (1.0,), scale=g.map_range(rnd, 0.0, 1.0, 0.8, 1.25))
    bsdf = hs.finish_material(mat, g, hs.Layer(color=col, roughness=0.5))
    _add_translucency(mat, g, bsdf, (0.12, 0.2, 0.03, 1.0), 0.3)
    _MATS[name] = mat
    return mat


def solar_material():
    """Mono cells under glass: 6 x 6 cells with busbars (object X along the long side), dust on glass."""
    name = "hs_pr_solar"
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    tc = g.node("ShaderNodeTexCoord").outputs["Object"]
    x, y, _z = g.separate_xyz(tc)
    gx = g.math("ABSOLUTE", g.math("SUBTRACT", g.math("FRACT", g.math("MULTIPLY", x, 9.6)), 0.5))
    gy = g.math("ABSOLUTE", g.math("SUBTRACT", g.math("FRACT", g.math("MULTIPLY", y, 11.0)), 0.5))
    gap = g.math("MAXIMUM", g.map_range(gx, 0.46, 0.48, 0.0, 1.0), g.map_range(gy, 0.46, 0.48, 0.0, 1.0))
    bus = g.map_range(g.math("ABSOLUTE", g.math("SUBTRACT", g.math("FRACT", g.math("MULTIPLY", x, 28.8)), 0.5)), 0.47, 0.49, 0.0, 1.0)
    col = g.mix(gap, (0.008, 0.012, 0.03, 1.0), (0.5, 0.5, 0.5, 1.0), "RGBA")
    col = g.mix(g.math("MULTIPLY", bus, 0.6), col, (0.35, 0.36, 0.37, 1.0), "RGBA")
    dust = g.math("MULTIPLY", hs.mask_noise(g, scale_m=0.08, threshold=0.4, softness=0.35, space="object", seed=3), 0.55)
    col = g.mix(dust, col, (0.3, 0.19, 0.11, 1.0), "RGBA")
    rgh = g.mix(dust, 0.06, 0.8, "FLOAT")
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rgh, metallic=g.math("MULTIPLY", bus, 0.6)))
    _MATS[name] = mat
    return mat


def weave_material():
    """Wicker dome: radial strands over horizontal weavers, sun-bleached, droppings."""
    name = "hs_pr_wicker"
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    tc = g.node("ShaderNodeTexCoord").outputs["Object"]
    x, y, z = g.separate_xyz(tc)
    ang = g.math("ARCTAN2", y, x)
    s1 = g.math("SINE", g.math("MULTIPLY", ang, 48.0))
    s2 = g.math("SINE", g.math("MULTIPLY", z, 260.0))
    over = g.math("GREATER_THAN", g.math("MULTIPLY", s1, s2), 0.0)
    h = g.math("ABSOLUTE", g.mix(over, s2, s1, "FLOAT"))
    col = g.mix(over, (0.26, 0.18, 0.09, 1.0), (0.33, 0.25, 0.13, 1.0), "RGBA")
    col = g.vmath("SCALE", col, scale=g.map_range(h, 0.0, 1.0, 0.45, 1.1))
    sun = g.math("MULTIPLY", hs.mask_slope(g, 10, 80), 0.5)
    col = g.mix(sun, col, (0.42, 0.37, 0.3, 1.0), "RGBA")
    lime = g.math("MULTIPLY", hs.mask_noise(g, scale_m=0.03, threshold=0.72, softness=0.03, space="object", seed=8), hs.mask_slope(g, 10, 60))
    col = g.mix(lime, col, (0.55, 0.53, 0.48, 1.0), "RGBA")
    bump = g.node("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.8
    bump.inputs["Distance"].default_value = 0.004
    g.link(h, bump.inputs["Height"])
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=0.85, normal=bump.outputs["Normal"]))
    _MATS[name] = mat
    return mat


def poster_material(key, img):
    """Paper pasted on the wall: printed image, alpha for tears, paste shine at the edges, a little
    light through it."""
    name = "hs_pr_paper_" + key
    mat, g = hs.new_material(name)
    uv = g.node("ShaderNodeUVMap", uv_map="UVMap").outputs["UV"]
    tex = g.node("ShaderNodeTexImage", image=img, interpolation="Linear", extension="CLIP")
    g.link(uv, tex.inputs["Vector"])
    edge = _attr(g, "edge")
    rgh = g.mix(edge, 0.72, 0.42, "FLOAT")
    bsdf = hs.finish_material(mat, g, hs.Layer(color=tex.outputs["Color"], roughness=rgh), alpha=tex.outputs["Alpha"])
    _add_translucency(mat, g, bsdf, tex.outputs["Color"], 0.12)
    return mat


def tint_imported(objs, mult=(1.0, 1.0, 1.0), rough_add=0.0, dust=0.0):
    """Grade imported models toward the bible: multiply the base colour, roughen, add top dust."""
    for o in objs:
        if o.type != "MESH":
            continue
        for mat in o.data.materials:
            if mat is None or mat.get("hs_pr_tinted"):
                continue
            mat["hs_pr_tinted"] = True
            nt = mat.node_tree
            bsdf = next((n for n in nt.nodes if n.bl_idname == "ShaderNodeBsdfPrincipled"), None)
            if bsdf is None:
                continue
            inp = bsdf.inputs["Base Color"]
            src = inp.links[0].from_socket if inp.links else None
            mix = nt.nodes.new("ShaderNodeMix")
            mix.data_type = "RGBA"
            mix.blend_type = "MULTIPLY"
            mix.inputs[0].default_value = 1.0
            ca, cb = [i for i in mix.inputs if i.type == "RGBA"][:2]
            if src is not None:
                nt.links.new(src, ca)
            else:
                ca.default_value = inp.default_value
            cb.default_value = tuple(mult) + (1.0,)
            out = next(o for o in mix.outputs if o.type == "RGBA")
            if dust > 0.0:
                geo = nt.nodes.new("ShaderNodeNewGeometry")
                sep = nt.nodes.new("ShaderNodeSeparateXYZ")
                nt.links.new(geo.outputs["Normal"], sep.inputs[0])
                mr = nt.nodes.new("ShaderNodeMapRange")
                mr.inputs[1].default_value = 0.5
                mr.inputs[2].default_value = 0.95
                mr.inputs[3].default_value = 0.0
                mr.inputs[4].default_value = dust
                nt.links.new(sep.outputs[2], mr.inputs[0])
                dm = nt.nodes.new("ShaderNodeMix")
                dm.data_type = "RGBA"
                da, db = [i for i in dm.inputs if i.type == "RGBA"][:2]
                nt.links.new(mr.outputs[0], dm.inputs[0])
                nt.links.new(out, da)
                db.default_value = (0.27, 0.15, 0.08, 1.0)
                out = next(o for o in dm.outputs if o.type == "RGBA")
            nt.links.new(out, inp)
            r = bsdf.inputs["Roughness"]
            if rough_add and not r.links:
                r.default_value = min(1.0, r.default_value + rough_add)
            elif rough_add:
                add = nt.nodes.new("ShaderNodeMath")
                add.operation = "ADD"
                add.use_clamp = True
                nt.links.new(r.links[0].from_socket, add.inputs[0])
                add.inputs[1].default_value = rough_add
                nt.links.new(add.outputs[0], r)


# ------------------------------------------------------------------------------------------- builder
class PB(tb.Builder):
    """timber.Builder writing into ``hs_props``, plus props' own helpers and materials."""

    def __init__(self, scene=None):
        orig = tb.collection
        tb.collection = lambda scene=None: hs.get_collection(COLLECTION, scene=scene)
        try:
            super().__init__(scene)
        finally:
            tb.collection = orig
        self.m = {}

    def mat(self, key):
        """Named material cache for props."""
        if key in self.m:
            return self.m[key]
        f = {
            "galv": lambda: galv_material(),
            "galv_dark": lambda: galv_material("hs_pr_galv_dark", shade=0.75, rust=0.4),
            "black_pipe": lambda: plastic_material("hs_pr_black_pipe", (0.018, 0.018, 0.018), 0.5, fade=(0.06, 0.06, 0.058)),
            "rubber": lambda: plastic_material("hs_pr_rubber", (0.02, 0.02, 0.02), 0.75, dust=0.5),
            "coax": lambda: plastic_material("hs_pr_coax", (0.015, 0.015, 0.015), 0.4, fade=(0.05, 0.05, 0.05)),
            "brass": lambda: paint_material("hs_pr_brass", color=(0.32, 0.2, 0.07), rough=0.38, metallic=1.0,
                                            patches=0.15, dust=0.2, chalk=(0.12, 0.13, 0.1), chalk_rough=0.6),
            # Old chalky paint, very rough and with little specular, so the low
            # sun does not lift the sunlit side to grey (a glossier lobe out-shines so dark a diffuse).
            "tank": lambda: paint_material("hs_pr_tank", color=(0.014, 0.034, 0.037), mottle=0.22, rough=0.88,
                                           chalk=(0.032, 0.046, 0.044), chalk_rough=0.94, specular=0.10, rust_tint=(0.5, 0.42, 0.36), rust_noise=0.45,
                                           mineral=(0.4, 0.4, 0.37), dust=0.5),
            "dish": lambda: paint_material("hs_pr_dish", color=(0.15, 0.11, 0.07), rough=0.72, chalk=(0.18, 0.145, 0.10),
                                           chalk_rough=0.85, dust=0.8, mottle=0.24, patches=0.28, specular=0.25),
            "blue_drum": lambda: paint_material("hs_pr_drum_blue", src="metal.painted_blue_drum", tint=(0.11, 0.4, 0.95),
                                                rough=0.45, chalk=(0.05, 0.12, 0.24), chalk_rough=0.7, splash=0.5),
            "grey_drum": lambda: paint_material("hs_pr_drum_grey", color=(0.13, 0.125, 0.11), rough=0.6, metallic=0.5,
                                                patches=0.4, splash=0.5, mottle=0.2, rust_tint=(0.55, 0.45, 0.4)),
            "grey_drum_green": lambda: paint_material("hs_pr_drum_grey_green", color=(0.13, 0.125, 0.11), rough=0.6, metallic=0.5,
                                                      patches=0.35, splash=0.5, mottle=0.2, patch_col=(0.06, 0.11, 0.055),
                                                      rust_tint=(0.55, 0.45, 0.4)),
            "drum_inside": lambda: paint_material("hs_pr_drum_inside", color=(0.05, 0.03, 0.02), rough=0.9, patches=0.7, dust=0.0),
            "oil_can": lambda: paint_material("hs_pr_oil_can", color=(0.42, 0.27, 0.025), rough=0.5, chalk=(0.45, 0.36, 0.15),
                                              patches=0.1, mottle=0.1),
            "bike": lambda: paint_material("hs_pr_bike", color=(0.012, 0.012, 0.012), rough=0.35, chalk=(0.04, 0.04, 0.038),
                                           patches=0.12, dust=0.4),
            "chrome": lambda: paint_material("hs_pr_chrome", color=(0.45, 0.45, 0.44), rough=0.25, metallic=1.0, patches=0.35),
            "leather": lambda: plastic_material("hs_pr_leather", (0.03, 0.017, 0.01), 0.55),
            "enamel_white": lambda: enamel_material("hs_pr_enamel_white"),
            "enamel_green": lambda: enamel_material("hs_pr_enamel_green", color=(0.06, 0.16, 0.09), rim=(0.02, 0.02, 0.02)),
            "enamel_blue": lambda: enamel_material("hs_pr_enamel_blue", color=(0.04, 0.09, 0.22), rim=(0.02, 0.02, 0.02)),
            "plastic_blue": lambda: plastic_material("hs_pr_plastic_blue", (0.015, 0.09, 0.3), 0.4, fade=(0.05, 0.13, 0.3)),
            "plastic_dark": lambda: plastic_material("hs_pr_plastic_dark", (0.03, 0.03, 0.03), 0.5),
            "bottle": lambda: plastic_material("hs_pr_bottle", (0.7, 0.75, 0.72), 0.12, dust=0.2, transmission=0.9),
            "glass_brown": lambda: plastic_material("hs_pr_glass_brown", (0.12, 0.05, 0.01), 0.15, dust=0.6, transmission=0.6),
            "soap": lambda: plastic_material("hs_pr_soap", (0.05, 0.16, 0.3), 0.6, dust=0.0),
            "tarp": lambda: cloth_material("hs_pr_tarp", (0.02, 0.12, 0.12), translucent=0.0),
            "blanket": lambda: cloth_material("hs_pr_blanket", (0.1, 0.1, 0.095), translucent=0.0, tile=0.3),
            "sack": lambda: cloth_material("hs_pr_sack", (0.42, 0.4, 0.34), src="misc.burlap", mean=0.48, translucent=0.0),
            "sack_brown": lambda: cloth_material("hs_pr_sack_brown", (0.3, 0.22, 0.13), src="misc.burlap", mean=0.48, translucent=0.0),
            "mat_reed": lambda: straw_material("hs_pr_reed_mat", (0.3, 0.24, 0.13), 0.0),
            "straw": lambda: straw_material(),
            "husk": lambda: straw_material("hs_pr_husk", (0.48, 0.39, 0.2), 0.35),
            "kernel": lambda: kernel_material(),
            "water": lambda: water_material(),
            "char": lambda: char_material(),
            "leaf": lambda: leaf_material(),
            "flower": lambda: plastic_material("hs_pr_flower", (0.45, 0.03, 0.04), 0.6, dust=0.0, translucent=0.3),
            "soil": lambda: hs.pbr_material("hs_pr_soil", "ground.dirt_red", projection="box", space="object",
                                            tint=(0.6, 0.55, 0.55)),
            "solar": lambda: solar_material(),
            "alu": lambda: paint_material("hs_pr_alu", color=(0.4, 0.4, 0.39), rough=0.45, metallic=1.0, dust=0.5),
            "wicker": lambda: weave_material(),
            "thatch": lambda: hs.pbr_material("hs_pr_thatch", "misc.thatch_reed", projection="box", space="object",
                                              tint=(0.75, 0.7, 0.62)),
            "daub": lambda: hs.pbr_material("hs_pr_daub", "walls.daub_hand_smeared", projection="box", space="object",
                                            tint=(0.62, 0.5, 0.42)),
            "thorn": lambda: plastic_material("hs_pr_thorn", (0.09, 0.075, 0.06), 0.85, dust=0.2),
            "cloth_blue": lambda: cloth_material("hs_pr_cloth_blue", (0.12, 0.2, 0.3), translucent=0.35),
            "cloth_red": lambda: cloth_material("hs_pr_cloth_red", (0.34, 0.12, 0.08), translucent=0.35),
            "cloth_yellow": lambda: cloth_material("hs_pr_cloth_yellow", (0.45, 0.36, 0.12), translucent=0.35),
            "cloth_towel": lambda: cloth_material("hs_pr_cloth_towel", (0.2, 0.3, 0.24), translucent=0.3, tile=0.3),
            "jacket": lambda: cloth_material("hs_pr_jacket", (0.07, 0.065, 0.055), translucent=0.0),
            "sandal": lambda: plastic_material("hs_pr_sandal", (0.03, 0.025, 0.02), 0.7),
            "radio": lambda: plastic_material("hs_pr_radio", (0.02, 0.02, 0.022), 0.45),
            "photo": lambda: plastic_material("hs_pr_photo", (0.12, 0.1, 0.08), 0.2, dust=0.0),
            "bottle_top_r": lambda: paint_material("hs_pr_cap_red", color=(0.3, 0.03, 0.02), rough=0.4, metallic=0.6, patches=0.2),
            "bottle_top_g": lambda: paint_material("hs_pr_cap_green", color=(0.03, 0.15, 0.04), rough=0.4, metallic=0.6, patches=0.2),
            "wire": lambda: tb.metal_material("hs_tb_wire", (0.34, 0.33, 0.31), 0.55, rust=0.45),
            "feed_cap": lambda: plastic_material("hs_pr_feed_cap", (0.42, 0.36, 0.2), 0.6),
            "tyre_black": lambda: plastic_material("hs_pr_tyre_black", (0.025, 0.024, 0.023), 0.8),
        }[key]
        self.m[key] = f()
        return self.m[key]

    # -- object helpers
    def obj(self, name, bm, mats, smooth=40.0, attrs=None, solidify=0.0):
        o = hs.object_from_bmesh(PREFIX + name, bm, self.coll, smooth_angle_deg=smooth)
        for m in (mats if isinstance(mats, (list, tuple)) else [mats]):
            o.data.materials.append(m)
        if attrs:
            tb.write_attrs(o, attrs)
        if solidify:
            mod = o.modifiers.new("solidify", "SOLIDIFY")
            mod.thickness = solidify
            mod.offset = 0.0
            mod.use_even_offset = True
        self.objects.append(o)
        return o

    def imp(self, role, name, matrix, mult=None, rough_add=0.0, dust=0.0, variant=None):
        objs = hs.import_model(role, collection=self.coll, name=PREFIX + name, variant=variant)
        for o in objs:
            if o.parent is None:
                o.matrix_world = matrix @ o.matrix_world
        if mult is not None or rough_add or dust:
            tint_imported(objs, mult or (1.0, 1.0, 1.0), rough_add, dust)
        self.objects.extend(objs)
        return objs

    def timber_piece(self, name, a, b, w, d, depth_dir=(0, 0, 1), material=None, polish=None, style="sawn", **kw):
        attrs = None
        if polish is not None:
            attrs = lambda p, n: tb.timber_attrs(p, n, polish_fn=polish)
        return self.member(name, a, b, w, d, depth_dir, style=style, material=material, attrs=attrs, **kw)


def lean_matrix(centre, deg):
    c = Vector(centre)
    return Matrix.Translation(c) @ Matrix.Rotation(math.radians(deg), 4, "Y") @ Matrix.Translation(-c)


def transform_fixings(B, start, R):
    """Move nails / bolts / weeps / wires added since ``start`` by ``R`` (the tower's lean)."""
    r3 = R.to_3x3()
    n0, b0, w0, wi0 = start
    B.nails[n0:] = [(R @ Vector(l), (r3 @ Vector(n)).normalized(), k) for l, n, k in B.nails[n0:]]
    B.bolts[b0:] = [(R @ Vector(l), (r3 @ Vector(n)).normalized(), s) for l, n, s in B.bolts[b0:]]
    B.weeps[w0:] = [(R @ Vector(l), (r3 @ Vector(n)).normalized(), s) for l, n, s in B.weeps[w0:]]
    B.wires[wi0:] = [[R @ Vector(p) for p in path] for path in B.wires[wi0:]]


def fix_marks(B):
    return (len(B.nails), len(B.bolts), len(B.weeps), len(B.wires))


def ring_wire(centre, axis, radius, n=10):
    u, v, _ = tb._basis(axis)
    return [Vector(centre) + (u * math.cos(2 * math.pi * k / n) + v * math.sin(2 * math.pi * k / n)) * radius for k in range(n + 1)]


# ---------------------------------------------------------------------------------------- tank tower
def build_tower(B: PB):
    tw = L.tank_tower()
    cx, cy = tw["centre"]
    gz = L.ground_z(cx, cy)
    R = lean_matrix((cx, cy, gz), tw["lean_deg_to_west"])
    first = len(B.objects)
    marks = fix_marks(B)
    zt = tw["platform"]["top_z"]
    for m in tw["legs"]:
        B.pole("tower_" + m.name, m.a, m.b, m.width, taper=0.12, segs=14, seg_len=0.25, lump=0.04, crook=0.025,
               attrs=lambda p, n: tb.timber_attrs(p, n, wx_bias=0.15, extra={
                   "wet": 0.7 * math.exp(-max(0.0, 3.35 - p.z) / 0.9) * (1.0 - _smooth(0.3, 0.8, n.z)), "age": 0.6}))
    for grp in ("bearers", "joists", "girts"):
        for m in tw[grp]:
            B.member("tower_" + m.name, m.a, m.b, m.width, m.depth, m.depth_dir, style="sawn",
                     attrs=lambda p, n: tb.timber_attrs(p, n, wx_bias=0.1, extra={"wet": 0.4}))
    # braces: bolted at both ends and where they cross
    by_face = {}
    for m in tw["braces"]:
        B.member("tower_" + m.name, m.a, m.b, m.width, m.depth, m.depth_dir, style="sawn")
        face = m.name.split("_")[1]
        by_face.setdefault(face, []).append(m)
    outward = {"north": Vector((0, -1, 0)), "south": Vector((0, 1, 0)), "east": Vector((-1, 0, 0)), "west": Vector((1, 0, 0))}
    for face, ms in by_face.items():
        nrm = outward[face]
        for m in ms:
            a, b = Vector(m.a), Vector(m.b)
            outer = 0.019 if m.name.endswith("a") else 0.019
            d = (b - a).normalized()
            for p in (a + d * 0.12, b - d * 0.12):
                B.bolts.append((p + nrm * outer, nrm, 0.045))
        for tier in ("1", "2"):
            pair = [m for m in ms if m.name.split("_")[2].startswith(tier)]
            if len(pair) == 2:
                ma = next(m for m in pair if m.name.endswith("a"))
                mb = next(m for m in pair if m.name.endswith("b"))
                c = (Vector(ma.a) + Vector(ma.b) + Vector(mb.a) + Vector(mb.b)) / 4.0
                B.bolts.append((c + nrm * 0.057, nrm, 0.05))
    # platform boards along Y
    r = rng("platform")
    x0, y0, x1, y1 = tw["platform"]["rect"]
    t = tw["platform"]["board_thickness"]
    x = x0
    i = 0
    while x < x1 - 0.05:
        w = min(r.uniform(0.14, 0.2), x1 - x)
        B.member("tower_board_%d" % i, (x + w / 2, y0 - r.uniform(0, 0.03), zt - t / 2),
                 (x + w / 2, y1 + r.uniform(0, 0.03), zt - t / 2), w - 0.008, t, (0, 0, 1), style="board", cup=0.002)
        for jy in [j.a[1] for j in tw["joists"]]:
            for s in (-0.3, 0.3):
                B.nails.append((Vector((x + w / 2 + s * w, jy + r.uniform(-0.01, 0.01), zt)), Vector((0, 0, 1)), "rusty"))
        x += w
        i += 1
    tank = tw["tank"]
    rad = tank["dia"] / 2
    for k, dy in enumerate((-0.40, 0.40)):
        B.member("tower_tank_bearer_%d" % k, (cx - rad - 0.04, cy + dy, zt + 0.025), (cx + rad + 0.04, cy + dy, zt + 0.025),
                 0.1, 0.05, (0, 0, 1), style="sawn")
    build_tank(B, tw)
    # ladder on the west face
    lad = tw["ladder"]
    foot, top = Vector(lad["foot"]), Vector(lad["top"])
    hw = lad["width"] / 2
    rails = []
    for s in (-1, 1):
        off = Vector((0, s * hw, 0))
        rails.append(B.pole("tower_ladder_rail_%d" % (s > 0), foot + off - Vector((0.0, 0.0, 0.08)), top + off + Vector((-0.02, 0, 0.12)),
                            0.065, taper=0.15, segs=10, seg_len=0.3, lump=0.05, crook=0.03))
    for i in range(1, lad["rungs"] + 1):
        p = foot.lerp(top, i / (lad["rungs"] + 1))
        B.pole("tower_ladder_rung_%d" % i, p - Vector((0, hw, 0)), p + Vector((0, hw, 0)), 0.036, taper=0.1, segs=8,
               seg_len=0.2, lump=0.06, crook=0.006)
        for s in (-1, 1):
            if (i + s) % 3 == 0:
                q = p + Vector((0, s * hw, 0))
                B.wires.append([q + Vector((0.035 * math.cos(a), 0.0, 0.035 * math.sin(a))) +
                                Vector((0, 0.012 * (k - 3) / 3.0, 0)) for k, a in enumerate(np.linspace(0, 4 * math.pi, 9))])
    # supply pipe (black plastic) up the SW leg in wire ties, over the lid into the hatch
    sp = tw["supply_pipe"]
    gx, gy = sp["from_ground_at"]
    leg = next(m for m in tw["legs"] if m.name == "leg_SW")
    la, lb = Vector(leg.a), Vector(leg.b)

    def leg_at(z, off):
        t_ = (z - la.z) / (lb.z - la.z)
        p = la.lerp(lb, t_)
        return Vector((p.x + off, p.y + off, z))
    path = [Vector((gx + 0.08, gy + 0.08, L.ground_z(gx, gy) - 0.15))] + [leg_at(z, 0.075) for z in (0.0, 1.0, 2.0, 3.0)]
    path += [leg_at(3.25, 0.075), Vector((7.0, -0.99, 3.45)), Vector((7.0, -0.99, 5.25)), Vector((6.95, -1.04, 5.33)),
             Vector((cx + 0.14, cy + 0.14, 5.33)), Vector((cx + 0.1, cy + 0.1, 5.29)), Vector((cx + 0.09, cy + 0.09, 5.2))]
    bm = bmesh.new()
    tube(bm, path, sp["dia"] / 2, 10)
    B.obj("tower_supply_pipe", bm, B.mat("black_pipe"), smooth=60)
    for z in (0.5, 1.2, 2.3, 3.0):
        c = leg_at(z, 0.0)
        p = leg_at(z, 0.075)
        d = (p - c)
        u = Vector((-d.y, d.x, 0)).normalized()
        B.wires.append([p + d.normalized() * 0.019 + u * 0.016, p + u * 0.019, c + u * 0.078, c - d.normalized() * 0.078,
                        c - u * 0.078, p - u * 0.019, p + d.normalized() * 0.019 - u * 0.016, p + d.normalized() * 0.022])
    # outlet (galvanised) from the tank's NE side, down the NE leg
    op = tw["outlet_pipe"]
    leg = next(m for m in tw["legs"] if m.name == "leg_NE")
    la, lb = Vector(leg.a), Vector(leg.b)
    b0 = tank["base_z"] + 0.07
    path = [Vector((cx - 0.455, cy - 0.455, b0)), Vector((cx - 0.52, cy - 0.52, b0)), Vector((4.99, -3.0, b0)), Vector((4.99, -3.0, 3.25)),
            leg_at(2.95, -0.07), leg_at(1.0, -0.07), leg_at(0.18, -0.07)]
    tail = [Vector((5.02, -2.98, L.ground_z(5.02, -2.98) + 0.01))]
    tx, ty = op["to_tap"]
    tap = tw["tap"]
    run = [Vector((tx + 0.05, ty, L.ground_z(tx + 0.05, ty) + 0.01)), Vector((tx + 0.05, ty, L.ground_z(tx, ty) + tap["tap_height"]))]
    bm = bmesh.new()
    tube(bm, path, op["dia"] / 2, 8)
    for p in path[1:4]:
        tube(bm, [p - Vector((0, 0, 0.025)), p + Vector((0, 0, 0.025))], op["dia"] / 2 + 0.004, 8, caps=True)
    B.obj("tower_outlet_pipe", bm, B.mat("galv_dark"), smooth=60)
    for z in (0.6, 1.5, 2.5):
        p = leg_at(z, -0.07)
        c = leg_at(z, 0.0)
        d = (p - c)
        u = Vector((-d.y, d.x, 0)).normalized()
        B.wires.append([p - d.normalized() * 0.016 + u * 0.01, p + u * 0.016, c + u * 0.078, c + d.normalized() * 0.078,
                        c - u * 0.078, p - u * 0.016, p - d.normalized() * 0.016 - u * 0.01])
    tower_objs = B.objects[first:]
    for o in tower_objs:
        o.matrix_world = R @ o.matrix_world
    transform_fixings(B, marks, R)
    # the ground run and the tap stay put
    bm = bmesh.new()
    tube(bm, [R @ path[-1]] + tail + run, op["dia"] / 2, 8)
    B.obj("tap_pipe_run", bm, B.mat("galv_dark"), smooth=60)
    build_tap(B, tw)


def build_tank(B: PB, tw):
    tank = tw["tank"]
    cx, cy = tank["centre"]
    rad = tank["dia"] / 2
    b, rim, apex = tank["base_z"], tank["rim_z"], tank["lid_apex_z"]
    prof = [(0.0, b + 0.012), (rad - 0.01, b + 0.012), (rad - 0.006, b + 0.002), (rad + 0.002, b), (rad + 0.005, b + 0.01),
            (rad + 0.004, b + 0.022), (rad, b + 0.03)]
    for rz in tank["rib_z"]:
        prof += [(rad, rz - 0.03), (rad + 0.004, rz - 0.017), (rad + 0.011, rz), (rad + 0.004, rz + 0.017), (rad, rz + 0.03)]
    prof += [(rad, rim - 0.022), (rad + 0.006, rim - 0.014), (rad + 0.01, rim - 0.004), (rad + 0.006, rim + 0.003),
             (rad - 0.004, rim + 0.002), (rad - 0.01, rim - 0.004), (0.0, rim - 0.004)]
    r = rng("tank")
    dents = [(r.uniform(0, 2 * math.pi), r.uniform(b + 0.1, rim - 0.1)) for _ in range(4)]

    def jit(a, z):
        v = 0.0
        for da, dz in dents:
            d2 = ((a - da) * rad) ** 2 + (z - dz) ** 2
            v -= 0.012 * math.exp(-d2 / 0.012)
        return v
    bm = bmesh.new()
    lathe(bm, prof, 64, Matrix.Translation((cx, cy, 0.0)), jitter=jit)
    pipe_in = Vector((cx - 0.455, cy - 0.455, b + 0.07))

    def attrs(p, n):
        z = p.z - b
        ang = math.atan2(p.y - cy, p.x - cx)
        rust = 1.0 - _smooth(0.015, 0.06, z)
        for rz in tank["rib_z"]:
            rust = max(rust, 0.5 * (1.0 - _smooth(0.0, 0.02, abs(p.z - (rz - 0.03)))) * (1.0 if n.z < -0.05 else 0.6))
        rust = max(rust, 0.8 * (1.0 - _smooth(0.03, 0.12, (p - pipe_in).length)))
        rust = max(rust, 0.45 * (1.0 - _smooth(0.0, 0.02, abs(p.z - rim))))
        for da, dz in dents:
            rust = max(rust, 0.55 * math.exp(-(((ang - da) * rad) ** 2 + (p.z - dz) ** 2) / 0.006))
        sun = max(0.0, -0.75 * n.y + 0.6 * n.x + 0.5 * n.z)
        # mineral run 60 mm wide down the east side from the overflow
        dx = (p - Vector((cx - rad, cy + 0.12, p.z)))
        streak = (1.0 - _smooth(0.02, 0.04, abs(p.y - (cy + 0.12) + 0.01 * math.sin(p.z * 9.0)))) * (p.x < cx - rad * 0.7) * _smooth(b, rim - 0.1, p.z) * (dx.length < 0.2)
        return {"rust": rust, "sun": _smooth(0.1, 0.8, sun), "streak": float(streak)}
    B.obj("tank_body", bm, B.mat("tank"), smooth=35, attrs=attrs)
    # lid (shell, solidified) with the hatch collar; hatch cover slid half open toward the east
    hz = apex - 0.03
    lid = [(rad + 0.018, rim - 0.035), (rad + 0.019, rim + 0.01), (rad + 0.012, rim + 0.016)]
    lid += [(rad - (rad - 0.215) * k / 6.0, rim + 0.016 + (hz - rim - 0.016) * k / 6.0) for k in range(1, 7)]
    lid += [(0.215, apex), (0.2, apex), (0.2, apex - 0.04)]
    bm = bmesh.new()
    lathe(bm, lid, 64, Matrix.Translation((cx, cy, 0.0)))

    def lid_attrs(p, n):
        rr = math.hypot(p.x - cx, p.y - cy)
        return {"rust": max(0.7 * (1.0 - _smooth(0.2, 0.3, rr)), 0.5 * (1.0 - _smooth(0.0, 0.03, rr - rad - 0.01))),
                "sun": _smooth(0.1, 0.8, max(0.0, n.z * 0.7 - 0.6 * n.y + 0.5 * n.x))}
    B.obj("tank_lid", bm, B.mat("tank"), smooth=40, attrs=lid_attrs, solidify=0.0016)
    bm = bmesh.new()
    m = Matrix.Translation((cx - 0.13, cy - 0.04, apex + 0.002)) @ Matrix.Rotation(math.radians(-6.0), 4, "Y")
    lathe(bm, [(0.0, 0.012), (0.22, 0.008), (0.228, -0.004), (0.224, -0.012), (0.214, -0.012), (0.214, -0.004), (0.0, 0.0)], 40, m)
    B.obj("tank_hatch", bm, B.mat("tank"), smooth=40, attrs=lambda p, n: {"rust": 0.55, "sun": 0.8})
    # outlet socket on the tank wall
    bm = bmesh.new()
    d = Vector((-1, -1, 0)).normalized()
    tube(bm, [pipe_in - d * 0.01, pipe_in + d * 0.05], 0.022, 10, caps=True)
    B.obj("tank_socket", bm, B.mat("galv_dark"), smooth=60)


def build_tap(B: PB, tw):
    tap = tw["tap"]
    tx, ty = tap["post_xy"]
    gz = L.ground_z(tx, ty)
    B.member("tap_post", (tx, ty, gz - 0.3), (tx, ty, gz + tap["post_height"]), 0.075, 0.075, (0, 1, 0), style="adzed",
             cut_b=None, attrs=lambda p, n: tb.timber_attrs(p, n, wx_bias=0.2, extra={"wet": 0.7, "age": 0.5}))
    # brass tap on the pipe end: body, spout, handle
    h = gz + tap["tap_height"]
    bm = bmesh.new()
    tube(bm, [Vector((tx + 0.05, ty, h - 0.01)), Vector((tx + 0.05, ty, h + 0.02))], 0.016, 10, caps=True)
    tube(bm, [Vector((tx + 0.05, ty, h + 0.005)), Vector((tx + 0.05, ty - 0.06, h + 0.005)), Vector((tx + 0.05, ty - 0.075, h - 0.03))],
         0.0095, 8, caps=True)
    tube(bm, [Vector((tx + 0.05, ty, h + 0.02)), Vector((tx + 0.05, ty, h + 0.05))], 0.005, 6, caps=True)
    tube(bm, [Vector((tx + 0.02, ty, h + 0.052)), Vector((tx + 0.08, ty, h + 0.052))], 0.006, 6, caps=True)
    B.obj("tap_brass", bm, B.mat("brass"), smooth=50)
    B.wires.append([Vector((tx + 0.05 + 0.016 * math.cos(a), ty + 0.016 * math.sin(a), h - 0.06 + 0.004 * a)) for a in np.linspace(0, 6 * math.pi, 16)])
    pr = {p.key: p for p in L.props()}
    # bucket (galvanised, dented) with a wire bail
    p = pr["bucket"]
    bx, by, bz = p.pos
    rr = p.size[0] / 2
    r = rng("bucket")
    da = r.uniform(0, 6.28)
    prof = [(0.0, 0.004), (rr * 0.78, 0.004), (rr * 0.8, 0.0), (rr * 0.82, 0.01), (rr, p.size[2] - 0.012), (rr + 0.006, p.size[2] - 0.004),
            (rr + 0.004, p.size[2]), (rr - 0.002, p.size[2] - 0.006), (rr * 0.8 - 0.002, 0.012), (0.0, 0.012)]
    bm = bmesh.new()
    lathe(bm, prof, 32, Matrix.Translation((bx, by, bz - 0.005)),
          jitter=lambda a, z: -0.08 * math.exp(-(((a - da + 3.14) % 6.28 - 3.14) ** 2) / 0.12) * math.exp(-((z - 0.18) ** 2) / 0.006))
    B.obj("bucket", bm, B.mat("galv"), smooth=40, attrs=lambda q, n: {"rust": 1.0 - _smooth(0.0, 0.05, q.z - bz), "sun": max(0.0, n.z)})
    bm = bmesh.new()
    tube(bm, [Vector((bx + (rr + 0.004) * math.cos(a), by, bz + p.size[2] - 0.02 + 0.12 * math.sin(a) * 0.0 + 0.05 * (1 - abs(math.cos(a)))))
              for a in np.linspace(0.0, math.pi, 12)], 0.0025, 5)
    B.obj("bucket_bail", bm, B.mat("galv_dark"), smooth=60)
    # flat stone, basin on it, blue soap beside
    st = pr["tap_flat_stone"]
    sx, sy, sz = st.pos
    B.stone_slab("tap_flat_stone", (sx, sy, sz + st.size[2] / 2 - 0.035), st.size, 14.0)
    ba = pr["tap_basin"]
    x, y, z = ba.pos
    z = sz + st.size[2] - 0.03
    rb = ba.size[0] / 2
    bm = bmesh.new()
    lathe(bm, [(0.0, 0.0), (rb * 0.55, 0.0), (rb * 0.95, ba.size[2] * 0.85), (rb + 0.006, ba.size[2]), (rb - 0.003, ba.size[2] + 0.002),
               (rb * 0.93, ba.size[2] * 0.85), (rb * 0.53, 0.004), (0.0, 0.004)], 36, Matrix.Translation((x, y, z)))
    B.obj("tap_basin", bm, B.mat("enamel_white"), smooth=40, attrs=lambda q, n: {"rim": float(q.z > z + ba.size[2] - 0.006)})
    bm = bmesh.new()
    box(bm, Matrix.Translation((x + rb + 0.05, y + 0.08, z + 0.013)) @ Matrix.Rotation(0.4, 4, "Z"), (0.08, 0.05, 0.026), bevel=0.008)
    B.obj("tap_soap", bm, B.mat("soap"), smooth=50)
    # coiled hose
    h = pr["hose"]
    hx, hy, hz = h.pos
    pts = []
    for k in range(70):
        a = k / 70 * 2 * math.pi * 3.2
        rr = 0.17 + 0.012 * (k / 23.0) + 0.01 * math.sin(a * 3)
        pts.append(Vector((hx + rr * math.cos(a), hy + rr * math.sin(a), hz + 0.007 + 0.011 * (k % 23 > 20))))
    pts.append(pts[-1] + Vector((0.25, -0.05, 0.0)))
    bm = bmesh.new()
    tube(bm, pts, 0.0085, 8)
    B.obj("hose", bm, B.mat("black_pipe"), smooth=60)


# ------------------------------------------------------------------------------------- dish, panel
def build_dish(B: PB):
    dp = L.dish_and_panel()
    d = dp["dish"]
    foot = Vector(d["foot"])
    pn = Vector(L.roof_planes()["main_front"].normal).normalized()
    x0, x1 = d["foot_angle_iron_x"]
    down = Vector((0.0, -1.0, 0.0)) - pn * pn.dot(Vector((0.0, -1.0, 0.0)))
    down.normalize()
    bm = bmesh.new()
    mid = Vector(((x0 + x1) / 2, foot.y, foot.z))
    box(bm, frame(mid + pn * 0.0025, pn, (1, 0, 0)), (x1 - x0, 0.045, 0.005), bevel=0.001, segments=1)
    box(bm, frame(mid - down * 0.02 + pn * 0.025, pn, (1, 0, 0)), (x1 - x0, 0.005, 0.045), bevel=0.001, segments=1)
    B.obj("dish_foot", bm, B.mat("galv_dark"), smooth=30)
    for bx in (x0 + 0.04, d["bolted_to_rafter_x"] - 0.02):
        B.bolts.append((Vector((bx, foot.y + 0.005, foot.z)) + pn * 0.005 + down * 0.005, pn, 0.035))
    lean = math.radians(d["mast_lean_deg"])
    top = foot + pn * 0.005 + Vector((0.0, -math.sin(lean), math.cos(lean))) * d["mast_length"]
    bm = bmesh.new()
    tube(bm, [foot + pn * 0.004, top + Vector((0, 0, 0.04))], d["mast_dia"] / 2, 14, caps=True)
    box(bm, frame(foot + pn * 0.012, pn, (1, 0, 0)), (0.12, 0.08, 0.01), bevel=0.002, segments=1)
    B.obj("dish_mast", bm, B.mat("galv"), smooth=45, attrs=lambda p, n: {"rust": 0.4 if p.z < foot.z + 0.05 else 0.0})
    n = Vector(d["normal"]).normalized()
    vertex = top + n * 0.05
    rad, depth = d["dia"] / 2, d["depth"]
    m = frame(vertex, n, (0.0, 0.0, 1.0))
    steps = 14
    prof = [(0.0, -0.003)] + [(rad * k / steps, depth * (k / steps) ** 2 - 0.003) for k in range(1, steps + 1)]
    prof += [(rad + 0.006, depth + 0.002), (rad + 0.004, depth + 0.009), (rad - 0.002, depth + 0.006)]
    prof += [(rad * k / steps, depth * (k / steps) ** 2) for k in range(steps - 1, 0, -1)] + [(0.0, 0.0)]
    inv = m.inverted()
    zlow = min((m @ Vector((rad * math.cos(a), rad * math.sin(a), depth))).z for a in np.linspace(0, 6.28, 64))
    r = rng("dish")
    bolt_angles = [2 * math.pi * (i + 0.25) / 3 for i in range(3)]

    def attrs(p, nn):
        lp = inv @ p
        rr = math.hypot(lp.x, lp.y)
        ang = math.atan2(lp.y, lp.x)
        rust = _smooth(rad - 0.03, rad, rr) * (0.75 + 0.25 * math.sin(ang * 7.0))
        for ba in bolt_angles:
            rust = max(rust, 0.9 * (1.0 - _smooth(0.015, 0.04, math.hypot(lp.x - 0.97 * rad * math.cos(ba), lp.y - 0.97 * rad * math.sin(ba)))))
        inner = nn.dot(n) > 0.0
        low = 1.0 - _smooth(zlow, zlow + 0.45, p.z)
        sun = max(0.0, nn.z * 0.6 - nn.y * 0.6 + nn.x * 0.4)
        return {"rust": rust, "sun": _smooth(0.1, 0.8, sun) * (1.0 - 0.6 * inner * low), "dustin": float(inner) * low}
    bm = bmesh.new()
    lathe(bm, prof, 64, m)
    B.obj("dish_bowl", bm, B.mat("dish"), smooth=35, attrs=attrs)
    focus = vertex + n * (rad * rad / (4.0 * depth))
    bm = bmesh.new()
    tube(bm, [top - n * 0.03, vertex - n * 0.004], 0.035, 12, caps=True)
    box(bm, frame(focus + n * 0.075, n, (0, 0, 1)), (0.09, 0.07, 0.08), bevel=0.008)
    B.obj("dish_bracket_lnb", bm, B.mat("galv"), smooth=40)
    bm = bmesh.new()
    lathe(bm, [(0.0, -0.002), (0.034, -0.002), (0.036, 0.004), (0.036, 0.03), (0.04, 0.034), (0.0, 0.034)], 20, frame(focus - n * 0.005, n, (0, 0, 1)))
    B.obj("dish_feed_cap", bm, B.mat("feed_cap"), smooth=40)
    bm = bmesh.new()
    tube(bm, [focus + n * 0.03, focus + n * 0.04], 0.03, 16, caps=True)
    B.obj("dish_feed_horn", bm, B.mat("galv"), smooth=40)
    bm = bmesh.new()
    feet = []
    for a in bolt_angles:
        rim_pt = m @ Vector((0.97 * rad * math.cos(a), 0.97 * rad * math.sin(a), depth * 0.94 + 0.006))
        feet.append(rim_pt)
        tube(bm, [rim_pt, focus + n * 0.06], 0.008, 8, caps=True)
        B.bolts.append((rim_pt, (m.to_3x3() @ Vector((0, 0, 1))).normalized(), 0.022))
    B.obj("dish_struts", bm, B.mat("galv"), smooth=50)
    # sparrow's nest jammed between the back of the bowl and the mast
    c = (top + vertex) / 2 - Z * 0.035 + n * 0.0
    bm = bmesh.new()
    res = bmesh.ops.create_icosphere(bm, subdivisions=3, radius=1.0)
    for v in res["verts"]:
        q = Vector(v.co)
        k = 1.0 + 0.35 * noise.noise(q * 2.5 + Vector((3, 1, 2))) + 0.15 * noise.noise(q * 9.0)
        p = c + Vector((q.x * 0.1, q.y * 0.08, q.z * 0.065)) * k
        lp = inv @ p
        lim = depth * (math.hypot(lp.x, lp.y) / rad) ** 2 - 0.007
        if lp.z > lim:
            lp.z = lim
        v.co = m @ lp
    B.obj("dish_nest", bm, B.mat("straw"), smooth=0)
    bm = bmesh.new()
    for i in range(16):
        a = r.uniform(0, 6.28)
        s = c + Vector((math.cos(a) * 0.07, math.sin(a) * 0.06, r.uniform(-0.05, 0.0)))
        ln = r.uniform(0.05, 0.17)
        drift = Vector((r.uniform(-0.03, 0.03), r.uniform(-0.03, 0.03), 0))
        tube(bm, [s + drift * (t_ ** 2) - Z * ln * t_ for t_ in (0.0, 0.35, 0.7, 1.0)], 0.0012, 4)
    B.obj("dish_nest_straws", bm, B.mat("straw"), smooth=60)
    # coax: feed -> down a strut -> round the back -> down the mast -> layout waypoints to W2
    low = min(feet, key=lambda q: q.z)
    wps = [Vector(w) for w in dp["coax"]]
    mast_side = Vector((-1.0, 0.0, 0.0)) * (d["mast_dia"] / 2 + 0.004)
    path = [focus + n * 0.1, low + (focus - low) * 0.5 - n * 0.012, low - n * 0.02, top - n * 0.05 + mast_side - Z * 0.03]
    path += [top.lerp(foot, t_) + mast_side for t_ in (0.2, 0.5, 0.8, 0.97)]
    on_roof = [w + Vector((0, 0, 0.0045)) for w in wps[2:5]]
    path += [foot + mast_side + pn * 0.01 + down * 0.08] + on_roof
    path += sag_path(on_roof[-1] + Vector((0.0, -0.06, -0.01)), wps[5], 0.06, 6)[1:] + sag_path(wps[5], wps[6], 0.05, 8)[1:]
    bm = bmesh.new()
    tube(bm, path, 0.0035, 6)
    B.obj("dish_coax", bm, B.mat("coax"), smooth=70)
    for t_ in (0.3, 0.65):
        B.wires.append(ring_wire(top.lerp(foot, t_) + mast_side * 0.5, Vector((0, 0, 1)), d["mast_dia"] / 2 + 0.009))
    build_panel(B, dp)


def build_panel(B: PB, dp):
    p = dp["panel"]
    c = Vector(p["centre"])
    lx, ly, lt = p["size"]
    pn = Vector(L.roof_planes()[p["on"]].normal).normalized()
    m = frame(c, pn, (1, 0, 0))
    bm = bmesh.new()
    fw = 0.022
    for sx, sy, w, h in ((0, ly / 2 - fw / 2, lx, fw), (0, -ly / 2 + fw / 2, lx, fw), (lx / 2 - fw / 2, 0, fw, ly - 2 * fw),
                         (-lx / 2 + fw / 2, 0, fw, ly - 2 * fw)):
        box(bm, m @ Matrix.Translation((sx, sy, lt / 2)), (w, h, lt), bevel=0.0015, segments=1)
    box(bm, m @ Matrix.Translation((0, 0.12, 0.004)), (0.1, 0.07, 0.008), bevel=0.002, segments=1)
    B.obj("solar_frame", bm, B.mat("alu"), smooth=30)
    bm = bmesh.new()
    box(bm, m @ Matrix.Translation((0, 0, lt - 0.006)), (lx - 2 * fw + 0.004, ly - 2 * fw + 0.004, 0.006))
    B.obj("solar_glass", bm, B.mat("solar"), smooth=0)
    # two stones at its lower edge, a twist of wire to a roof nail, the twin cable
    down = Vector((0, -1, 0)) - pn * pn.dot(Vector((0, -1, 0)))
    down.normalize()
    for i, sx in enumerate((-0.22, 0.2)):
        size = (0.17 + 0.03 * i, 0.12, 0.09 - 0.01 * i)
        o = B.stone_slab("solar_stone_%d" % i, (0, 0, 0), size, 0.0)
        pos = c + Vector((sx, 0, 0)) + down * (ly / 2 + size[1] / 2 + 0.004)
        o.matrix_world = frame(pos + pn * (size[2] * 0.42), pn, (1, 0, 0)) @ Matrix.Rotation(math.radians(8 * (i - 0.5)), 4, "Z") @ o.matrix_world
    corner = c + Vector((lx / 2, 0, 0)) - down * (ly / 2) + pn * 0.02
    B.wires.append([corner, corner + Vector((0.03, 0, 0.0)) - down * 0.04, corner + Vector((0.07, 0, -0.015)) - down * 0.12])
    wps = [Vector(w) for w in dp["panel_cable"]]
    path = [c - down * 0.12 + pn * 0.006, wps[1] + Vector((0, 0, 0.005))] + sag_path(wps[1] + Vector((0, -0.02, -0.02)), wps[2], 0.03, 4)[1:]
    path += sag_path(wps[2], wps[3], 0.25, 10)[1:] + sag_path(wps[3], wps[4], 0.04, 4)[1:]
    bm = bmesh.new()
    tube(bm, path, 0.003, 6)
    B.obj("solar_cable", bm, B.mat("coax"), smooth=70)


# -------------------------------------------------------------------------------------------- drums
def drum(B: PB, name, pos, material, top="closed", water=None, dents=3, seed=None):
    R = L.DRUM_DIA / 2
    H = L.DRUM_HEIGHT
    x, y, z = pos
    z -= 0.012
    r = rng("drum", name)
    dents = [(r.uniform(0, 6.28), r.uniform(0.15, H - 0.15), r.uniform(0.008, 0.02)) for _ in range(dents)]
    hoops = (H / 3, 2 * H / 3)
    prof = [(0.0, 0.016), (R - 0.012, 0.016), (R - 0.01, 0.003), (R - 0.004, 0.0), (R + 0.003, 0.006), (R + 0.003, 0.02), (R, 0.028)]
    for hz in hoops:
        prof += [(R, hz - 0.022), (R + 0.004, hz - 0.01), (R + 0.008, hz), (R + 0.004, hz + 0.01), (R, hz + 0.022)]
    if top == "closed":
        prof += [(R, H - 0.028), (R + 0.003, H - 0.02), (R + 0.003, H - 0.006), (R - 0.004, H), (R - 0.01, H - 0.003),
                 (R - 0.012, H - 0.016), (0.0, H - 0.016)]
    elif top == "open":
        wl = H - (water or 0.3)
        prof += [(R, H - 0.028), (R + 0.003, H - 0.02), (R + 0.003, H - 0.006), (R - 0.004, H), (R - 0.008, H - 0.004),
                 (R - 0.004, H - 0.02), (R - 0.0035, wl - 0.02), (0.0, wl - 0.02)]
    else:  # cut: no top chime, ragged chisel edge, rusty inside down to the bottom
        prof += [(R, H - 0.045), (R - 0.0015, H - 0.045), (R - 0.0015, 0.03), (0.0, 0.03)]

    def jit(a, zz):
        v = 0.0
        for da, dz, dd in dents:
            dA = (a - da + math.pi) % (2 * math.pi) - math.pi
            v -= dd / R * math.exp(-((dA * R) ** 2 + (zz - dz) ** 2) / 0.004)
        return v

    def zcut(a, zz):
        if top == "cut" and zz > H - 0.05:
            k = int(a / (2 * math.pi) * 64)
            return zz - 0.012 * abs(noise.noise(Vector((a * 3.0, 0.5, 0.2)))) - 0.005 * (k % 2) - 0.008 * abs(math.sin(a * 2.5))
        return zz
    bm = bmesh.new()
    lathe(bm, prof, 64, Matrix.Translation((x, y, z)) @ Matrix.Rotation(r.uniform(0, 6.28), 4, "Z"), jitter=jit, zfn=zcut)

    def attrs(p, n):
        zz = p.z - z
        rr = math.hypot(p.x - x, p.y - y)
        inside = rr < R - 0.002 and n.z < 0.5 and zz > 0.03
        rust = 1.0 - _smooth(0.05, 0.1, zz)
        if top != "closed" and zz > H - 0.06:
            rust = max(rust, 0.55)
        a = math.atan2(p.y - y, p.x - x)
        for da, dz, dd in dents:
            dA = (a - da + math.pi) % (2 * math.pi) - math.pi
            rust = max(rust, 0.8 * math.exp(-((dA * R) ** 2 + (zz - dz) ** 2) / 0.003))
        wear = max(1.0 - _smooth(0.004, 0.009, abs(zz - hz)) for hz in hoops) if rr > R + 0.005 else 0.0
        sun = max(0.0, -0.7 * n.y + 0.5 * n.x + 0.6 * n.z) * _smooth(H * 0.3, H, zz)
        return {"rust": 1.0 if inside else rust, "wear": wear, "sun": _smooth(0.05, 0.6, sun)}
    o = B.obj(name, bm, material, smooth=35, attrs=attrs)
    if top in ("open", "cut"):
        o.data.materials.append(B.mat("drum_inside"))
        for poly in o.data.polygons:
            c = o.matrix_world @ poly.center
            if math.hypot(c.x - x, c.y - y) < R - 0.0025 and poly.normal.z < 0.9 and c.z < z + H - 0.005:
                poly.material_index = 1
    if top == "open" and water is not None:
        wl = H - water
        bm = bmesh.new()
        lathe(bm, [(0.0, wl), (R - 0.0034, wl)], 64, Matrix.Translation((x, y, z)))
        B.obj(name + "_water", bm, B.mat("water"), smooth=0,
              attrs=lambda p, n: {"edge": _smooth(R - 0.05, R - 0.004, math.hypot(p.x - x, p.y - y))})
        bm = bmesh.new()
        for i in range(6):
            a, rr = r.uniform(0, 6.28), r.uniform(0.05, R - 0.06)
            c = Vector((x + rr * math.cos(a), y + rr * math.sin(a), z + wl + 0.0007))
            yaw = r.uniform(0, 3.14)
            box(bm, Matrix.Translation(c) @ Matrix.Rotation(yaw, 4, "Z"), (r.uniform(0.02, 0.035), 0.008, 0.0006))
        B.obj(name + "_leaflets", bm, B.mat("leaf"), smooth=0)
    return o, (x, y, z), R, H


def build_drums(B: PB):
    pr = {p.key: p for p in L.props()}
    _o, (x, y, z), R, H = drum(B, "drum_blue", pr["blue_rain_drum"].pos, B.mat("blue_drum"), top="open", water=0.12)
    # enamel mug hooked on the rim, hanging outside on the house side
    a = math.radians(205.0)
    out = Vector((math.cos(a), math.sin(a), 0.0))
    side = Vector((-out.y, out.x, 0.0))
    mc = Vector((x, y, z)) + out * (R + 0.006 + 0.045) + Z * (H - 0.11)
    bm = bmesh.new()
    lathe(bm, [(0.0, 0.0), (0.04, 0.0), (0.042, 0.004), (0.042, 0.08), (0.045, 0.083), (0.039, 0.082), (0.039, 0.005), (0.0, 0.005)], 24,
          Matrix.Translation(mc))
    hb = mc - out * 0.042
    tube(bm, [hb + Z * 0.068, hb - out * 0.01 + Z * 0.085, hb - out * 0.018 + Z * 0.112, hb - out * 0.032 + Z * 0.114,
              hb - out * 0.042 + Z * 0.098, hb - out * 0.044 + Z * 0.08], 0.004, 6)
    B.obj("drum_blue_mug", bm, B.mat("enamel_green"), smooth=45, attrs=lambda p, n: {"rim": float(p.z > mc.z + 0.078)})
    # grey drums: one cut open under the chute, one with a board lid and a stone
    drum(B, "drum_grey_1", pr["grey_drum_1"].pos, B.mat("grey_drum"), top="cut")
    _o, (x, y, z), R, H = drum(B, "drum_grey_2", pr["grey_drum_2"].pos, B.mat("grey_drum_green"), top="closed")
    r = rng("lid")
    for i, dy in enumerate((-0.2, 0.0, 0.205)):
        B.member("drum_lid_board_%d" % i, (x - 0.33 + r.uniform(-0.02, 0.02), y + dy, z + H + 0.011),
                 (x + 0.33 + r.uniform(-0.02, 0.02), y + dy, z + H + 0.011), 0.19, 0.022, (0, 0, 1), style="board",
                 material=B.timber, attrs=lambda p, n: tb.timber_attrs(p, n, wx_bias=0.3))
    B.member("drum_lid_cleat", (x - 0.12, y - 0.27, z + H + 0.032), (x - 0.12, y + 0.27, z + H + 0.032), 0.05, 0.022, (0, 0, 1),
             style="sawn")
    o = B.stone_slab("drum_lid_stone", (x + 0.08, y + 0.02, z + H + 0.022 + 0.05), (0.21, 0.17, 0.1), 30.0)


def build_gutter_chute(B: PB):
    """Hand-bent tin gutter wired under the east lean-to eave and the V-chute to the cut drum."""
    a, b = Vector((-5.40, 0.70, 3.04)), Vector((-5.40, -0.50, 2.98))
    pts = [a.lerp(b, i / 24) for i in range(25)] + [Vector((-5.47, -0.55, 2.975)), Vector((-5.53, -0.57, 2.96))]
    r = rng("gutter")
    jig = [Vector((r.uniform(-0.003, 0.003), 0, r.uniform(-0.003, 0.003))) for _ in pts]
    pts = [p + j for p, j in zip(pts, jig)]
    bm = bmesh.new()
    rings = []
    for i, p in enumerate(pts):
        t = (pts[min(i + 1, len(pts) - 1)] - pts[max(i - 1, 0)]).normalized()
        side = t.cross(Z).normalized()
        up = side.cross(t)
        w = 0.06 if i < 25 else 0.06 * (1.0 - 0.3 * (i - 24))
        rings.append([bm.verts.new(p + side * (w * math.sin(f)) - up * (0.055 * math.cos(f)) + up * 0.055)
                      for f in np.linspace(-math.pi / 2 - 0.15, math.pi / 2 + 0.15, 9)])
    for i in range(len(rings) - 1):
        for k in range(8):
            bm.faces.new((rings[i][k], rings[i][k + 1], rings[i + 1][k + 1], rings[i + 1][k]))
    B.obj("gutter", bm, B.mat("galv_dark"), smooth=50, solidify=0.0008,
          attrs=lambda p, n: {"rust": 0.35 + 0.4 * (p.y < -0.3), "sun": max(0.0, n.z)})
    for t in (0.08, 0.5, 0.92):
        p = a.lerp(b, t)
        top = Vector((p.x + 0.02, p.y, (L.roof_z(p.x + 0.04, p.y) or p.z + 0.08) - 0.004))
        B.wires.append([p + Vector((0.065, 0, 0.055)), p + Vector((0.06, 0, 0.08)), top])
        B.wires.append([p + Vector((-0.065, 0, 0.055)), p + Vector((-0.03, 0, 0.09)), top])
    # V-chute
    a, b = Vector((1.50, -4.33, 3.05)), Vector((1.50, -4.60, 2.75))
    bm = bmesh.new()
    rings = []
    t = (b - a).normalized()
    for i in range(9):
        p = a.lerp(b, i / 8)
        rings.append([bm.verts.new(p + Vector((s * 0.06, 0, 0)) + (Z * 0.045 if s else Vector()) + Vector((0, 0.0, 0)) * 0.0)
                      for s in (-1, 0, 1)])
    for i in range(8):
        for k in range(2):
            bm.faces.new((rings[i][k], rings[i][k + 1], rings[i + 1][k + 1], rings[i + 1][k]))
    B.obj("v_chute", bm, B.mat("galv"), smooth=20, solidify=0.0008, attrs=lambda p, n: {"rust": 0.5 if p.z < 2.8 else 0.2})
    B.wires.append([a + Vector((0.06, 0, 0.045)), a + Vector((0.07, 0.02, 0.09)), Vector((1.56, -4.31, (L.roof_z(1.56, -4.31) or 3.1) - 0.003))])
    B.wires.append([a + Vector((-0.06, 0, 0.045)), a + Vector((-0.07, 0.02, 0.09)), Vector((1.44, -4.31, (L.roof_z(1.44, -4.31) or 3.1) - 0.003))])


def build_loose_sheet(B: PB):
    """0.84 x 1.20 R1 sheet leaning on the east deck edge: true corrugation, bent corner."""
    foot = Vector((-5.52, 0.6, 0.0))
    topx, topz = -5.10, 1.12
    d = Vector((topx - foot.x, 0.0, topz - foot.z))
    length = d.length
    d.normalize()
    across = Vector((0, 1, 0))
    nrm = across.cross(d)  # faces away from the deck
    if nrm.x > 0:
        nrm = -nrm
    w = 0.84
    nu, nv = 110, 16
    bm = bmesh.new()
    crest = {}

    def fn(u, v):
        uu = u * w
        h = float(rf.profile(uu))
        corner = max(0.0, (u - 0.8) / 0.2) * max(0.0, (v - 0.85) / 0.15)
        p = foot + Vector((0, -w / 2 + uu, 0)) + d * (v * length) + nrm * (h + 0.06 * corner ** 2)
        p.z = max(p.z, foot.z)
        crest[(round(u, 4), round(v, 4))] = h / L.CORRUGATION_DEPTH
        return p
    grid_sheet(bm, nu, nv, fn)

    def attrs(p, n):
        v = (p - foot).dot(d) / length
        return {"crest": 0.5 + 0.5 * n.dot(nrm), "rust": 0.6 * (1.0 - _smooth(0.0, 0.12, v)) + 0.4 * (1.0 - _smooth(0.0, 0.08, 1 - v)),
                "dust": 0.3, "streak": 0.0}
    B.obj("loose_iron_sheet", bm, rf.sheet_material("R1"), smooth=60, solidify=L.SHEET_THICKNESS, attrs=attrs)


# ------------------------------------------------------------------------------------------ veranda
def build_table_and_things(B: PB):
    pr = {p.key: p for p in L.props()}
    t = pr["table"]
    x, y, z = t.pos
    sx, sy, sz = t.size
    top = z + sz
    r = rng("table")
    # three planks, aprons, legs
    widths = (0.21, 0.23, 0.2)
    xx = x - sx / 2
    for i, w in enumerate(widths):
        B.member("table_top_%d" % i, (xx + w / 2, y - sy / 2 - r.uniform(0, 0.02), top - 0.0125),
                 (xx + w / 2, y + sy / 2 + r.uniform(0, 0.02), top - 0.0125), w - 0.006, 0.025, (0, 0, 1), style="board", cup=0.002,
                 material=B.timber_new if i == 1 else B.timber,
                 attrs=lambda p, n: tb.timber_attrs(p, n, polish_fn=lambda q, nn: 0.6 if nn.z > 0.7 else 0.0, extra={"age": 0.4}))
        xx += w + 0.003
    for sxs in (-1, 1):
        for sys in (-1, 1):
            lx, ly = x + sxs * (sx / 2 - 0.07), y + sys * (sy / 2 - 0.08)
            B.member("table_leg_%d_%d" % (sxs > 0, sys > 0), (lx, ly, z - 0.002), (lx + r.uniform(-0.01, 0.01), ly, top - 0.025),
                     0.06, 0.06, (0, 1, 0), style="adzed")
    for sxs in (-1, 1):
        B.member("table_apron_%d" % (sxs > 0), (x + sxs * (sx / 2 - 0.07), y - sy / 2 + 0.05, top - 0.085),
                 (x + sxs * (sx / 2 - 0.07), y + sy / 2 - 0.05, top - 0.085), 0.025, 0.11, (0, 0, 1), style="sawn")
    for k in range(10):
        B.nails.append((Vector((x - sx / 2 + 0.11 + 0.215 * (k % 3), y + (sy / 2 - 0.08) * (1 if k < 5 else -1), top)), Vector((0, 0, 1)), "rusty"))
    # on the table
    p = pr["basin_blue"]
    bx, by, _bz = p.pos
    rb = p.size[0] / 2
    hh = p.size[2]
    bm = bmesh.new()
    lathe(bm, [(0.0, 0.0), (rb * 0.6, 0.0), (rb * 0.96, hh - 0.01), (rb + 0.008, hh), (rb + 0.006, hh + 0.004), (rb - 0.004, hh),
               (rb * 0.94, hh - 0.012), (rb * 0.58, 0.004), (0.0, 0.004)], 48, Matrix.Translation((bx, by, top)))
    B.obj("basin_blue", bm, B.mat("plastic_blue"), smooth=40)
    p = pr["kettle"]
    kx, ky, _kz = p.pos
    bm = bmesh.new()
    lathe(bm, [(0.0, 0.0), (0.07, 0.0), (0.082, 0.02), (0.08, 0.1), (0.055, 0.13), (0.045, 0.132), (0.046, 0.14), (0.03, 0.145),
               (0.012, 0.15), (0.012, 0.165), (0.0, 0.168)], 32, Matrix.Translation((kx, ky, top)))
    tube(bm, [Vector((kx - 0.07, ky, top + 0.04)), Vector((kx - 0.1, ky, top + 0.08)), Vector((kx - 0.125, ky, top + 0.12))],
         lambda f: 0.016 - 0.008 * f, 10, caps=True)
    tube(bm, [Vector((kx + 0.05, ky, top + 0.115)), Vector((kx + 0.03, ky, top + 0.19)), Vector((kx - 0.03, ky, top + 0.19)),
              Vector((kx - 0.05, ky, top + 0.115))], 0.005, 6)
    B.obj("kettle", bm, B.mat("enamel_white"), smooth=45,
          attrs=lambda q, n: {"soot": 1.0 - _smooth(0.0, 0.05, q.z - top), "rim": float(q.z > top + 0.13)})
    for key in ("mug_1", "mug_2", "mug_3"):
        p = pr[key]
        mx, my, _ = p.pos
        rr_ = rng(key)
        a = rr_.uniform(0, 6.28)
        bm = bmesh.new()
        lathe(bm, [(0.0, 0.0), (0.04, 0.0), (0.042, 0.004), (0.042, 0.078), (0.045, 0.081), (0.039, 0.08), (0.039, 0.006), (0.0, 0.006)],
              24, Matrix.Translation((mx, my, top)))
        hb = Vector((mx + 0.042 * math.cos(a), my + 0.042 * math.sin(a), top))
        o_ = Vector((math.cos(a), math.sin(a), 0))
        tube(bm, [hb + Z * 0.066, hb + o_ * 0.022 + Z * 0.062, hb + o_ * 0.028 + Z * 0.04, hb + o_ * 0.02 + Z * 0.018, hb + Z * 0.016], 0.004, 6)
        B.obj(key, bm, B.mat("enamel_white" if key != "mug_2" else "enamel_blue"), smooth=45,
              attrs=lambda q, n: {"rim": float(q.z > top + 0.076)})
    p = pr["plates"]
    px, py, _ = p.pos
    bm = bmesh.new()
    for k in range(2):
        zz = top + k * 0.014
        lathe(bm, [(0.0, zz), (0.07, zz), (0.085, zz + 0.012), (0.12, zz + 0.016), (0.122, zz + 0.02), (0.118, zz + 0.019),
                   (0.083, zz + 0.015), (0.066, zz + 0.004), (0.0, zz + 0.004)], 40, Matrix.Translation((px + 0.004 * k, py - 0.003 * k, 0.0)))
    B.obj("plates", bm, B.mat("enamel_white"), smooth=40, attrs=lambda q, n: {"rim": float(math.hypot(q.x - px, q.y - py) > 0.112)})
    p = pr["tarpaulin"]
    tx, ty, _ = p.pos
    bm = bmesh.new()
    for k in range(3):
        box(bm, Matrix.Translation((tx + 0.006 * (k - 1), ty + 0.004 * k, top + 0.013 + 0.026 * k)) @ Matrix.Rotation(0.03 * (k - 1), 4, "Z"),
            (p.size[0] - 0.01 * k, p.size[1] - 0.008 * k, 0.026), bevel=0.011, segments=3)
    B.obj("tarpaulin", bm, B.mat("tarp"), smooth=60)
    p = pr["radio"]
    rx, ry, _ = p.pos
    bm = bmesh.new()
    box(bm, Matrix.Translation((rx, ry, top + p.size[2] / 2)), p.size, bevel=0.01, segments=2)
    tube(bm, [Vector((rx + 0.02, ry + 0.09, top + p.size[2] - 0.005)), Vector((rx - 0.05, ry + 0.03, top + 0.45))], 0.003, 6, caps=True)
    B.obj("radio", bm, B.mat("radio"), smooth=40)
    p = pr["bottle"]
    ox, oy, _ = p.pos
    bm = bmesh.new()
    prof = [(0.0, 0.0), (0.03, 0.0), (0.045, 0.008), (0.048, 0.03), (0.048, 0.19), (0.04, 0.235), (0.016, 0.27), (0.0135, 0.29),
            (0.0135, 0.3), (0.0125, 0.3), (0.0125, 0.29), (0.0, 0.29)]
    lathe(bm, prof, 28, Matrix.Translation((ox, oy, top)))
    B.obj("bottle", bm, B.mat("bottle"), smooth=45)
    bm = bmesh.new()
    lathe(bm, [(0.0145, 0.296), (0.0145, 0.318), (0.0, 0.318)], 16, Matrix.Translation((ox, oy, top)))
    lathe(bm, [(0.0485, 0.09), (0.0485, 0.16)], 28, Matrix.Translation((ox, oy, top)))
    B.obj("bottle_cap_label", bm, B.mat("cloth_red"), smooth=45)
    p = pr["paraffin_lamp"]
    lx_, ly_, _ = p.pos
    B.imp("lighting.lantern_hurricane", "paraffin_lamp", Matrix.Translation((lx_, ly_, top)) @ Matrix.Rotation(0.6, 4, "Z") @
          Matrix.Scale(1.0, 4), mult=(0.7, 0.62, 0.55), rough_add=0.15, dust=0.4)
    # under the table
    for key in ("oil_can_1", "oil_can_2", "oil_can_3"):
        p = pr[key]
        cx_, cy_, cz_ = p.pos
        rr_ = rng(key)
        yaw = rr_.uniform(-0.25, 0.25)
        m = Matrix.Translation((cx_, cy_, cz_)) @ Matrix.Rotation(yaw, 4, "Z")
        bm = bmesh.new()
        box(bm, m @ Matrix.Translation((0, 0, 0.17)), (0.235, 0.235, 0.34), bevel=0.012, segments=2)
        for v in bm.verts:
            v.co += Vector((0.006 * noise.noise(v.co * 9.0), 0.006 * noise.noise(v.co * 9.0 + Vector((5, 1, 2)))), 0.0) if False else \
                Vector((0.006 * noise.noise(v.co * 9.0), 0.006 * noise.noise(v.co * 9.0 + Vector((5, 1, 2))), 0.0))
        tube(bm, [m @ Vector((0.07, 0.07, 0.338)), m @ Vector((0.07, 0.07, 0.37))], 0.018, 12, caps=True)
        tube(bm, [m @ Vector((-0.08, -0.05, 0.338)), m @ Vector((-0.08, -0.02, 0.4)), m @ Vector((-0.08, 0.05, 0.4)), m @ Vector((-0.08, 0.08, 0.338))],
             0.004, 6)
        B.obj(key, bm, B.mat("oil_can"), smooth=35,
              attrs=lambda q, n, cz_=cz_: {"rust": 0.6 * (1.0 - _smooth(0.0, 0.03, q.z - cz_)), "wear": 0.5 if abs(n.z) < 0.3 else 0.0,
                                           "sun": 0.3})
    p = pr["crate"]
    cx_, cy_, cz_ = p.pos
    sx_, sy_, sz_ = p.size
    for k in range(3):
        zz = cz_ + 0.02 + k * 0.1 + 0.04
        for sgn in (-1, 1):
            B.member("crate_side_%d_%d" % (k, sgn > 0), (cx_ + sgn * (sx_ / 2 - 0.006), cy_ - sy_ / 2, zz), (cx_ + sgn * (sx_ / 2 - 0.006), cy_ + sy_ / 2, zz),
                     0.012, 0.075, (0, 0, 1), style="board", material=B.timber_new)
            B.member("crate_end_%d_%d" % (k, sgn > 0), (cx_ - sx_ / 2 + 0.012, cy_ + sgn * (sy_ / 2 - 0.006), zz),
                     (cx_ + sx_ / 2 - 0.012, cy_ + sgn * (sy_ / 2 - 0.006), zz), 0.012, 0.075, (0, 0, 1), style="board", material=B.timber_new)
    for sgn in (-1, 1):
        for sgy in (-1, 1):
            B.member("crate_corner_%d_%d" % (sgn > 0, sgy > 0), (cx_ + sgn * (sx_ / 2 - 0.03), cy_ + sgy * (sy_ / 2 - 0.03), cz_),
                     (cx_ + sgn * (sx_ / 2 - 0.03), cy_ + sgy * (sy_ / 2 - 0.03), cz_ + sz_ - 0.01), 0.035, 0.035, (0, 1, 0), style="sawn",
                     material=B.timber_new)
    p = pr["maize_meal_sack"]
    sack(B, "maize_meal_sack", p.pos, p.size, lean=Vector((0.12, 0.0, 0.0)), mat=B.mat("sack"))
    p = pr["sandals"]
    sx0, sy0, sz0 = p.pos
    bm = bmesh.new()
    for k, (dx, dy, yaw) in enumerate(((-0.05, 0.0, 0.15), (0.06, 0.03, -0.25))):
        m = Matrix.Translation((sx0 + dx, sy0 + dy, sz0 + 0.006)) @ Matrix.Rotation(yaw + math.pi / 2, 4, "Z")
        box(bm, m, (0.25, 0.09, 0.012), bevel=0.004, segments=2)
        tube(bm, [m @ Vector((0.04, -0.045, 0.005)), m @ Vector((0.05, 0.0, 0.03)), m @ Vector((0.04, 0.045, 0.005))], 0.006, 6)
        tube(bm, [m @ Vector((0.09, 0.0, 0.006)), m @ Vector((0.06, 0.0, 0.025))], 0.004, 5)
    B.obj("sandals", bm, B.mat("sandal"), smooth=40)


def sack(B: PB, name, pos, size, lean=Vector(), mat=None, squash=1.0):
    """Lumpy filled sack: a subdivided box rounded and bulged, the top gathered and tied."""
    x, y, z = pos
    sx, sy, sz = size
    bm = bmesh.new()
    res = bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.subdivide_edges(bm, edges=bm.edges[:], cuts=5, use_grid_fill=True)
    r = rng("sack", name)
    s0 = r.uniform(0, 50)
    for v in bm.verts:
        q = Vector(v.co)
        rr = Vector((q.x, q.y, 0.0))
        bulge = 1.0 + 0.25 * (1.0 - (2 * q.z) ** 2)
        gather = 1.0 - 0.75 * _smooth(0.25, 0.5, q.z)
        p = Vector((q.x * bulge * gather * sx, q.y * bulge * gather * sy, (q.z + 0.5) * sz))
        p += Vector((noise.noise(q * 3 + Vector((s0, 0, 0))), noise.noise(q * 3 + Vector((0, s0, 0))), noise.noise(q * 3 + Vector((0, 0, s0))))) * 0.02
        p.z = max(0.0, p.z) * squash
        if p.z < 0.004:
            p.z = 0.0
        p += lean * (p.z / sz)
        v.co = Vector((x, y, z)) + p
    B.obj(name, bm, mat or B.mat("sack"), smooth=60)
    B.strings.append([Vector((x, y, z + sz * squash * 0.9)) + lean * 0.9 + Vector((0.03 * math.cos(a), 0.03 * math.sin(a), 0)) for a in np.linspace(0, 6.6, 12)])


def build_seating(B: PB):
    pr = {p.key: p for p in L.props()}
    # bench: plank seat on two splayed trestles, polished top
    p = pr["bench"]
    x, y, z = p.pos
    sx, sy, sz = p.size
    pol = lambda q, n: 0.85 if n.z > 0.7 else 0.25
    B.member("bench_seat", (x, y - sy / 2, z + sz - 0.022), (x, y + sy / 2, z + sz - 0.022), sx - 0.02, 0.045, (0, 0, 1), style="adzed",
             attrs=lambda q, n: tb.timber_attrs(q, n, polish_fn=pol, extra={"age": 0.7}))
    for k, yy in enumerate((y - sy / 2 + 0.18, y + sy / 2 - 0.18)):
        for s in (-1, 1):
            B.member("bench_leg_%d_%d" % (k, s > 0), (x + s * 0.12, yy, z - 0.002), (x + s * 0.06, yy, z + sz - 0.045), 0.05, 0.06, (0, 1, 0),
                     style="adzed")
        B.member("bench_rail_%d" % k, (x - 0.1, yy, z + 0.2), (x + 0.1, yy, z + 0.2), 0.035, 0.05, (0, 0, 1), style="sawn")
    # stool: round seat on three splayed legs
    p = pr["stool"]
    x, y, z = p.pos
    rr = p.size[0] / 2
    h = p.size[2]
    bm = bmesh.new()
    lathe(bm, [(0.0, h - 0.035), (rr - 0.01, h - 0.035), (rr, h - 0.025), (rr, h - 0.01), (rr - 0.008, h), (0.0, h)], 32,
          Matrix.Translation((x, y, z)), jitter=lambda a, zz: 0.02 * math.sin(a * 3 + 1))
    seat = B.obj("stool_seat", bm, [B.timber, B.endgrain], smooth=40,
                 attrs=lambda q, n: tb.timber_attrs(q, n, polish_fn=lambda qq, nn: 0.9 if nn.z > 0.7 else 0.3, extra={"age": 0.8}))
    for k in range(3):
        a = 2 * math.pi * k / 3 + 0.3
        foot = Vector((x + 0.16 * math.cos(a), y + 0.16 * math.sin(a), z - 0.005))
        top_ = Vector((x + 0.08 * math.cos(a), y + 0.08 * math.sin(a), z + h - 0.03))
        B.pole("stool_leg_%d" % k, foot, top_, 0.038, taper=0.15, segs=8, seg_len=0.1, lump=0.05, crook=0.006, material=B.timber)
    # chairs (imported, re-graded): wooden left of D1, white monobloc right of D1
    p = pr["chair_wood"]
    m = Matrix.Translation(p.pos) @ Matrix.Rotation(math.radians(p.yaw_deg), 4, "Z") @ Matrix.Scale(0.9, 4)
    B.imp("furniture.chair_wooden", "chair_wood", m, mult=(0.42, 0.36, 0.28), rough_add=0.2, dust=0.35)
    B.wires.append([Vector(p.pos) + Vector((0.17 + 0.012 * math.cos(a), -0.05 + 0.012 * math.sin(a), 0.2 + 0.006 * a)) for a in np.linspace(0, 12, 20)])
    p = pr["chair_plastic"]
    m = Matrix.Translation(p.pos) @ Matrix.Rotation(math.radians(p.yaw_deg - 4), 4, "Z") @ Matrix.Scale(0.87, 4)
    B.imp("furniture.chair_plastic", "chair_plastic", m, mult=(0.78, 0.7, 0.52), rough_add=0.2, dust=0.4)
    # splint on the front-left leg: a stick and wire turns
    lx, ly = p.pos[0] - 0.24, p.pos[1] - 0.21
    B.member("chair_plastic_splint", (lx - 0.025, ly, p.pos[2] + 0.05), (lx - 0.025, ly, p.pos[2] + 0.3), 0.018, 0.012, (1, 0, 0), style="light")
    for zz in (0.1, 0.24):
        B.wires.append(ring_wire(Vector((lx - 0.012, ly, p.pos[2] + zz)), Vector((0, 0, 1)), 0.03, 12))
    # low bench under W2 with blanket and basin
    p = pr["low_bench"]
    x, y, z = p.pos
    sx, sy, sz = p.size
    B.member("low_bench_seat", (x - sx / 2, y, z + sz - 0.02), (x + sx / 2, y, z + sz - 0.02), sy, 0.04, (0, 0, 1), style="board")
    for s in (-1, 1):
        B.member("low_bench_block_%d" % (s > 0), (x + s * (sx / 2 - 0.15), y, z - 0.002), (x + s * (sx / 2 - 0.15), y, z + sz - 0.04), 0.2, 0.08,
                 (1, 0, 0), style="adzed")
    top = z + sz
    q = pr["blanket"]
    bm = bmesh.new()
    for k in range(3):
        box(bm, Matrix.Translation((q.pos[0] + 0.004 * k, q.pos[1] - 0.003 * k, top + 0.017 + 0.033 * k)), (q.size[0] - 0.012 * k, q.size[1], 0.033),
            bevel=0.014, segments=3)
    B.obj("blanket", bm, B.mat("blanket"), smooth=60)
    q = pr["enamel_basin"]
    rb = q.size[0] / 2
    bm = bmesh.new()
    lathe(bm, [(0.0, 0.0), (rb * 0.6, 0.0), (rb * 0.95, q.size[2] * 0.85), (rb + 0.005, q.size[2]), (rb - 0.003, q.size[2] + 0.001),
               (rb * 0.93, q.size[2] * 0.85), (rb * 0.58, 0.004), (0.0, 0.004)], 32, Matrix.Translation((q.pos[0], q.pos[1], top)))
    B.obj("enamel_basin", bm, B.mat("enamel_white"), smooth=40, attrs=lambda pp, n: {"rim": float(pp.z > top + q.size[2] - 0.006)})


def build_broom(B: PB):
    """Grass-head broom leaning in the corner: a bundle of straws bound with string, short stick."""
    foot = Vector((0.52, -2.32, L.Z_DECK))
    top = Vector((0.50, -L.FACE_OUT_Y - 0.02, 2.09))
    d = (top - foot).normalized()
    r = rng("broom")
    side = d.cross(Vector((1, 0, 0))).normalized()
    bm = bmesh.new()
    head_len = 0.55
    for i in range(70):
        u = r.uniform(-1, 1)
        v = r.uniform(-1, 1)
        spread = Vector((u * 0.11, 0, 0)) + side * (v * 0.03)
        a = foot + spread + Vector((0, 0, 0.002 + r.uniform(0, 0.01)))
        b = foot + d * head_len + Vector((u * 0.018, 0, 0)) + side * (v * 0.012)
        m_ = a.lerp(b, 0.45) + Vector((u * 0.02, 0, 0))
        tube(bm, [a, m_, b], 0.0016, 4)
    B.obj("broom_head", bm, B.mat("straw"), smooth=60)
    B.pole("broom_stick", foot + d * (head_len - 0.12), top, 0.026, taper=0.1, segs=8, seg_len=0.15, lump=0.04, crook=0.008,
           material=B.timber, attrs=lambda p, n: tb.timber_attrs(p, n, polish_fn=lambda q, nn: 0.7, extra={"age": 0.5}))
    for t in (0.36, 0.44, 0.52):
        B.strings.append(ring_wire(foot + d * t, d, 0.025 if t < 0.5 else 0.02, 10))


def maize_bundle(B: PB, name, hang, drop, count=None):
    """Cobs tied by their husks on sisal, hanging ``drop`` below ``hang``."""
    r = rng("maize", name)
    hang = Vector(hang)
    n = count or r.randint(8, 12)
    tie = hang - Z * 0.05
    B.strings.append([hang + Vector((0, 0, 0.02)), tie])
    B.strings.append(ring_wire(tie, Z, 0.02, 8))
    bm_c = bmesh.new()
    bm_h = bmesh.new()
    for i in range(n):
        a = 2 * math.pi * i / n + r.uniform(-0.2, 0.2)
        rad = r.uniform(0.035, 0.07)
        ln = r.uniform(0.15, 0.21)
        butt = tie - Z * (drop - ln - 0.02) * r.uniform(0.75, 1.0) + Vector((math.cos(a), math.sin(a), 0)) * rad
        axis = (Vector((math.cos(a) * 0.25, math.sin(a) * 0.25, -1.0)) + Vector((r.uniform(-0.1, 0.1), r.uniform(-0.1, 0.1), 0))).normalized()
        m = frame(butt, -axis, (1, 0, 0))
        dia = r.uniform(0.042, 0.052)
        prof = [(0.0, 0.0)] + [(dia / 2 * (math.sin(math.pi * (0.12 + 0.88 * k / 8)) ** 0.35) * (1.0 - 0.35 * k / 8), -ln * k / 8)
                               for k in range(1, 8)] + [(0.0, -ln)]
        lathe(bm_c, prof, 12, m)
        for h in range(3):
            b = 2 * math.pi * h / 3 + r.uniform(0, 1)
            base = butt + Vector((math.cos(b), math.sin(b), 0)) * dia * 0.45

            def fn(u, v, base=base, b=b):
                p = base.lerp(tie, v)
                bulge = math.sin(math.pi * v) * 0.04
                out = Vector((math.cos(b), math.sin(b), 0))
                tang = Vector((-out.y, out.x, 0))
                w = 0.03 * (1.0 - 0.8 * v)
                return p + out * bulge + tang * ((u - 0.5) * w) + out * (0.006 * math.sin(u * math.pi))
            grid_sheet(bm_h, 2, 6, fn)
    o = B.obj(name + "_cobs", bm_c, B.mat("kernel"), smooth=60)
    B.obj(name + "_husks", bm_h, B.mat("husk"), smooth=60)
    return o


def build_hanging(B: PB):
    for p in L.props():
        if p.key.startswith("maize_bundle"):
            maize_bundle(B, p.key, p.pos, p.size[2])


def build_roof_weights(B: PB):
    for p in L.props():
        if not p.rests_on.startswith("roof:"):
            continue
        n = Vector(L.roof_planes()[p.rests_on[5:]].normal).normalized()
        pos = Vector(p.pos)
        if p.key == "roof_tyre":
            s = p.size[0] / 0.6
            m = frame(pos + n * (0.0825 * s - 0.004), n, (1, 0, 0)) @ Matrix.Rotation(math.pi / 2, 4, "X") @ Matrix.Scale(s, 4)
            B.imp("yard_dressing.tyre", "roof_tyre", m, mult=(0.8, 0.78, 0.76), rough_add=0.1, dust=0.6)
        else:
            o = B.stone_slab("roof_" + p.key, (0, 0, 0), p.size, 0.0)
            o.matrix_world = frame(pos + n * (p.size[2] * 0.42), n, (1, 0, 0)) @ Matrix.Rotation(rng(p.key).uniform(0, 3), 4, "Z") @ o.matrix_world


# ------------------------------------------------------------------------------------------ posters
def _paint_text(img, x0, y0, h, length, col, r, bold=False):
    """Pseudo-print: glyph-like strokes in rows (no real words)."""
    H, W, _ = img.shape
    x = x0
    while x < x0 + length:
        word = r.randint(2, 7)
        for _ in range(word):
            gw = max(1, int(h * r.uniform(0.45, 0.7)))
            if x + gw >= min(W, x0 + length):
                break
            t = max(1, int(h * (0.22 if bold else 0.13)))
            for _k in range(r.randint(2, 3)):
                kind = r.randint(0, 3)
                if kind == 0:
                    xx = x + r.randint(0, max(0, gw - t))
                    img[y0:y0 + h, xx:xx + t] = col
                elif kind == 1:
                    yy = y0 + r.choice((0, h // 2, h - t))
                    img[yy:yy + t, x:x + gw] = col
                elif kind == 2:
                    for s in range(h):
                        xx = x + int(s / h * (gw - t))
                        img[y0 + s, xx:xx + t] = col
                else:
                    cy, cx = y0 + h // 2, x + gw // 2
                    yy, xx = np.ogrid[y0:y0 + h, x:x + gw]
                    ring = np.abs(np.hypot((yy - cy) / (h / 2), (xx - cx) / (gw / 2)) - 0.8) < 0.25
                    img[y0:y0 + h, x:x + gw][ring] = col
            x += gw + max(1, int(h * 0.15))
        x += int(h * 0.6)


def _ellipse(img, cy, cx, ry, rx, col, mask=None):
    H, W, _ = img.shape
    yy, xx = np.ogrid[:H, :W]
    m = ((yy - cy) / ry) ** 2 + ((xx - cx) / rx) ** 2 <= 1.0
    img[m] = col
    return m


def _fbm(h, w, cell, r, octaves=4):
    out = np.zeros((h, w))
    amp = 1.0
    for o in range(octaves):
        c = max(2, int(cell / (2 ** o)))
        gh, gw = h // c + 2, w // c + 2
        grid = np.array([[r.random() for _ in range(gw)] for _ in range(gh)])
        yy = np.linspace(0, h / c, h)
        xx = np.linspace(0, w / c, w)
        y0, x0 = np.floor(yy).astype(int), np.floor(xx).astype(int)
        fy, fx = (yy - y0)[:, None], (xx - x0)[None, :]
        fy, fx = fy * fy * (3 - 2 * fy), fx * fx * (3 - 2 * fx)
        a = grid[y0][:, x0]
        b = grid[y0][:, x0 + 1]
        cc = grid[y0 + 1][:, x0]
        d = grid[y0 + 1][:, x0 + 1]
        out += amp * ((a * (1 - fx) + b * fx) * (1 - fy) + (cc * (1 - fx) + d * fx) * fy)
        amp *= 0.5
    return out / (2.0 - 2.0 ** (1 - octaves))


def paint_poster(key, w_m, h_m, r):
    """RGBA (sRGB) array, top row first: invented content, faded, with tide lines and tears."""
    ppm = 900
    W, H = int(w_m * ppm), int(h_m * ppm)
    paper = np.array([0.84, 0.8, 0.7, 1.0])
    img = np.ones((H, W, 4)) * paper
    ink = np.array([0.16, 0.2, 0.24, 1.0])
    teal = np.array([0.45, 0.62, 0.66, 1.0])
    if key == "poster_1":                                     # hand-washing chart: 2 x 3 numbered panels
        img[int(H * 0.03):int(H * 0.13), int(W * 0.04):int(W * 0.96)] = teal
        _paint_text(img, int(W * 0.08), int(H * 0.06), int(H * 0.04), int(W * 0.8), np.array([0.85, 0.88, 0.85, 1.0]), r, bold=True)
        for i in range(6):
            cx = int(W * (0.27 + 0.46 * (i % 2)))
            cy = int(H * (0.27 + 0.25 * (i // 2)))
            img[cy - int(H * 0.09):cy + int(H * 0.1), cx - int(W * 0.2)] = teal
            img[cy - int(H * 0.09):cy + int(H * 0.1), cx + int(W * 0.2)] = teal
            img[cy - int(H * 0.09), cx - int(W * 0.2):cx + int(W * 0.2)] = teal
            img[cy + int(H * 0.1), cx - int(W * 0.2):cx + int(W * 0.2)] = teal
            skin = np.array([0.72, 0.58, 0.45, 1.0])
            _ellipse(img, cy - int(H * 0.01), cx - int(W * 0.04), int(H * 0.04), int(W * 0.06), skin)
            _ellipse(img, cy - int(H * 0.025), cx + int(W * 0.05), int(H * 0.035), int(W * 0.06), skin * 0.95)
            for k in range(3):
                _ellipse(img, cy + int(H * 0.04) + k * 4, cx - int(W * 0.1) + k * int(W * 0.08), int(H * 0.008), int(W * 0.012),
                         np.array([0.55, 0.7, 0.8, 1.0]))
            _ellipse(img, cy - int(H * 0.07), cx - int(W * 0.16), int(H * 0.018), int(W * 0.025), teal)
            _paint_text(img, cx - int(W * 0.18), cy + int(H * 0.065), int(H * 0.012), int(W * 0.36), ink, r)
        for k in range(3):
            _paint_text(img, int(W * 0.06), int(H * (0.86 + 0.035 * k)), int(H * 0.014), int(W * 0.88), ink, r)
        fade = 0.45
    elif key == "poster_2":                                   # seed-maize advertisement with a painted cob
        red = np.array([0.73, 0.4, 0.35, 1.0])
        green = np.array([0.54, 0.62, 0.45, 1.0])
        yellow = np.array([0.85, 0.76, 0.48, 1.0])
        img[:int(H * 0.2)] = red
        _paint_text(img, int(W * 0.06), int(H * 0.04), int(H * 0.06), int(W * 0.88), np.array([0.93, 0.9, 0.82, 1.0]), r, bold=True)
        _paint_text(img, int(W * 0.1), int(H * 0.13), int(H * 0.025), int(W * 0.8), yellow, r)
        for k in range(5):
            ang = -0.9 + k * 0.45
            for s in np.linspace(0, 1, 60):
                yy = int(H * (0.62 - 0.32 * s))
                xx = int(W * (0.5 + 0.28 * s * math.sin(ang)) + 30 * math.sin(s * 3 + k))
                _ellipse(img, yy, xx, int(H * 0.012), int(W * 0.035 * (1 - s) + 6), green)
        cob = _ellipse(img, int(H * 0.45), int(W * 0.5), int(H * 0.2), int(W * 0.12), yellow)
        yy, xx = np.mgrid[:H, :W]
        kern = ((np.sin(yy * 0.5) * np.sin(xx * 0.6)) > 0.3) & cob
        img[kern] = yellow * np.array([0.8, 0.72, 0.55, 1.0])
        img[int(H * 0.72):int(H * 0.8), int(W * 0.08):int(W * 0.92)] = green
        _paint_text(img, int(W * 0.12), int(H * 0.745), int(H * 0.03), int(W * 0.76), np.array([0.9, 0.9, 0.82, 1.0]), r, bold=True)
        img[int(H * 0.83):int(H * 0.95), int(W * 0.6):int(W * 0.92)] = yellow
        _paint_text(img, int(W * 0.63), int(H * 0.86), int(H * 0.06), int(W * 0.26), red * np.array([0.7, 0.5, 0.5, 1.0]), r, bold=True)
        for k in range(3):
            _paint_text(img, int(W * 0.06), int(H * (0.84 + 0.035 * k)), int(H * 0.014), int(W * 0.5), ink, r)
        fade = 0.18
    elif key == "poster_3":                                   # top half of an old calendar: a picture and a header
        img[int(H * 0.05):int(H * 0.75), int(W * 0.05):int(W * 0.95)] = np.array([0.62, 0.72, 0.74, 1.0])
        img[int(H * 0.45):int(H * 0.75), int(W * 0.05):int(W * 0.95)] = np.array([0.7, 0.62, 0.45, 1.0])
        _ellipse(img, int(H * 0.47), int(W * 0.3), int(H * 0.15), int(W * 0.3), np.array([0.55, 0.55, 0.42, 1.0]))
        img[int(H * 0.8):int(H * 0.95), int(W * 0.05):int(W * 0.95)] = teal
        _paint_text(img, int(W * 0.1), int(H * 0.83), int(H * 0.08), int(W * 0.8), paper, r, bold=True)
        fade = 0.55
    else:                                                     # torn remnant, colour blocks only
        img[:, :int(W * 0.45)] = np.array([0.5, 0.64, 0.62, 1.0])
        img[int(H * 0.5):, int(W * 0.45):] = np.array([0.8, 0.72, 0.5, 1.0])
        img[:int(H * 0.2), int(W * 0.5):int(W * 0.9)] = np.array([0.62, 0.45, 0.42, 1.0])
        fade = 0.6
    # sun fade (magenta and yellow first): toward pale blue-green and cream
    lum = img[..., :3].mean(axis=2, keepdims=True)
    faded = np.concatenate([lum * 0.92 + 0.06, lum * 0.98 + 0.05, lum * 0.95 + 0.06], axis=2)
    img[..., :3] = img[..., :3] * (1 - fade) + faded * fade
    n1 = _fbm(H, W, 120, r)
    n2 = _fbm(H, W, 18, r, 3)
    img[..., :3] *= (0.88 + 0.18 * n1)[..., None]
    # brown tide lines and damp blooms from the bottom
    yy = np.arange(H)[:, None] / H
    for k in range(2):
        line = 0.82 - 0.1 * k + 0.05 * (n1 - 0.5)
        band = np.exp(-((yy - line) / 0.006) ** 2)
        img[..., :3] = img[..., :3] * (1 - 0.35 * band[..., None]) + np.array([0.42, 0.3, 0.17]) * 0.35 * band[..., None]
    damp = np.clip((yy - 0.75) / 0.25, 0, 1) * (n1 > 0.45)
    img[..., :3] *= (1 - 0.15 * damp)[..., None]
    # specks and grime
    img[..., :3] *= (1 - 0.25 * (n2 > 0.82))[..., None]
    # tears / lost paper: ragged edge and chunks
    xx = np.arange(W)[None, :] / W
    edge = np.minimum(np.minimum(xx, 1 - xx), np.minimum(yy, 1 - yy))
    ragged = 0.012 + 0.03 * n2
    alpha = (edge > ragged).astype(float)
    if key == "poster_4":
        alpha *= (n1 + 0.5 * (1 - yy) > 0.62)
    elif key == "poster_3":
        alpha *= ~((yy > 0.7) & (n1 > 0.62))
    else:
        alpha *= ~((xx > 0.75) & (yy > 0.8) & (n1 + n2 > 1.15))
    img[..., 3] = alpha
    return np.clip(img, 0.0, 1.0)


def build_posters(B: PB):
    """Paper sheets pasted on the east wall (X = -FACE_OUT_X, facing -X), corners curled, off level,
    nails at the top corners and one rusty drawing pin."""
    wx = -L.FACE_OUT_X - 0.0045
    for q in L.posters():
        r = rng("poster", q["key"])
        y0, y1 = q["y"]
        z0, z1 = q["z"]
        w, h = y1 - y0, z1 - z0
        arr = paint_poster(q["key"], w, h, r)
        img = bpy.data.images.new("hs_pr_" + q["key"], arr.shape[1], arr.shape[0], alpha=True)
        img.pixels.foreach_set(np.ascontiguousarray(arr[::-1]).ravel().astype(np.float32))
        img.pack()
        tilt = math.radians(r.uniform(-1.8, 1.8))
        curls = {(r.random() < 0.5, True): r.uniform(0.012, 0.04), (r.random() < 0.5, False): r.uniform(0.0, 0.025)}
        cy, cz = (y0 + y1) / 2, (z0 + z1) / 2
        extra = 0.0012 * (q["key"] == "poster_3")

        def fn(u, v):
            yy = (0.5 - u) * w                       # (whoever reads the east wall has -Y on the right)
            zz = (v - 0.5) * h
            ry = yy * math.cos(tilt) - zz * math.sin(tilt)
            rz = yy * math.sin(tilt) + zz * math.cos(tilt)
            lift = 0.0015 * noise.noise(Vector((u * 4, v * 4, 3.0))) + 0.0015
            for (right, bottom), amt in curls.items():
                du = u if right else 1 - u
                dv = (1 - v) if bottom else v
                k = max(0.0, (du + dv - 1.55) / 0.45)
                lift += amt * k ** 2
            return Vector((wx - lift - extra, cy + ry, cz + rz))
        bm = bmesh.new()
        uvl = bm.loops.layers.uv.new("UVMap")
        grid_sheet(bm, 12, 16, fn, uvl)
        o = B.obj(q["key"], bm, poster_material(q["key"], img), smooth=60,
                  attrs=lambda p, n: {"edge": float(min(abs(p.y - y0), abs(p.y - y1), abs(p.z - z0), abs(p.z - z1)) < 0.015)})
        for u in (0.06, 0.94):
            p = fn(u, 0.96)
            B.nails.append((Vector((wx - 0.0005, p.y, p.z)), Vector((-1, 0, 0)), "rusty"))


# --------------------------------------------------------------------------------------- yard props
def build_yard(B: PB):
    pr = {p.key: p for p in L.props()}
    r = rng("yard")
    # firewood stack against the back plinth: split logs along Y, rows staggered
    p = pr["firewood_stack"]
    x, y, z = p.pos
    sx, sy, sz = p.size
    row = 0
    zz = L.ground_z(x, y)
    while zz < z + sz - 0.04:
        xx = x - sx / 2 + (0.03 if row % 2 else 0.0)
        hmax = 0.0
        k = 0
        while xx < x + sx / 2 - 0.05:
            dia = r.uniform(0.07, 0.13)
            ln = r.uniform(0.34, 0.44)
            yc = y + r.uniform(-0.03, 0.03)
            a = Vector((xx + dia / 2, yc - ln / 2, zz + dia * 0.32))
            b = Vector((xx + dia / 2 + r.uniform(-0.03, 0.03), yc + ln / 2, zz + dia * 0.32 + r.uniform(-0.01, 0.01)))
            o = B.pole("firewood_%d_%d" % (row, k), a, b, dia, taper=0.05, segs=7, seg_len=0.2, lump=0.08, crook=0.01,
                       attrs=lambda q, n: tb.timber_attrs(q, n, wx_bias=0.1, extra={"age": 0.3}))
            o.matrix_world = o.matrix_world @ Matrix.Diagonal((1.0, 1.0, 0.62, 1.0)) if row % 2 == 0 else o.matrix_world @ Matrix.Diagonal((1.0, 0.62, 1.0, 1.0))
            hmax = max(hmax, dia * 0.62)
            xx += dia * 0.95
            k += 1
        zz += hmax * 0.92
        row += 1
    # chopping block, the axe struck into it, chips
    p = pr["chopping_block"]
    x, y, z = p.pos
    B.pole("chopping_block", (x, y, z - 0.08), (x, y, z + p.size[2]), p.size[0], taper=0.03, segs=20, seg_len=0.12, lump=0.04, crook=0.01,
           attrs=lambda q, n: tb.timber_attrs(q, n, wx_bias=0.3, extra={"age": 0.8}))
    yaw = math.radians(pr["axe"].yaw_deg)
    dvec = Vector((math.cos(yaw) * math.cos(0.45), math.sin(yaw) * math.cos(0.45), math.sin(0.45)))
    zl = -dvec
    yl = Z - zl * zl.dot(Z)
    yl.normalize()
    xl = yl.cross(zl)
    Rm = Matrix((xl, yl, zl)).transposed().to_4x4()
    head = Vector((0.0, -0.09, 0.36))
    target = Vector((x + 0.04, y - 0.03, z + p.size[2] - 0.035))
    Rm.translation = target - Rm.to_3x3() @ head
    B.imp("tools.axe", "axe", Rm, mult=(0.85, 0.8, 0.75), rough_add=0.1)
    bm = bmesh.new()
    for i in range(30):
        a, rr = r.uniform(0, 6.28), r.uniform(0.25, 0.8)
        cxp, cyp = x + rr * math.cos(a), y + rr * math.sin(a)
        box(bm, Matrix.Translation((cxp, cyp, L.ground_z(cxp, cyp) + 0.002)) @ Matrix.Rotation(r.uniform(0, 3), 4, "Z") @
            Matrix.Rotation(r.uniform(-0.2, 0.2), 4, "X"), (r.uniform(0.03, 0.08), r.uniform(0.015, 0.03), 0.006))
    B.obj("wood_chips", bm, B.timber_new, smooth=0, attrs=lambda q, n: tb.timber_attrs(q, n))
    # three-stone hearth, sooted pot, charred log ends
    p = pr["hearth"]
    x, y, z = p.pos
    gz = L.ground_z(x, y)
    for k in range(3):
        a = 2 * math.pi * k / 3 + 0.4
        B.stone_slab("hearth_stone_%d" % k, (x + 0.21 * math.cos(a), y + 0.21 * math.sin(a), gz + 0.07), (0.22, 0.17, 0.2), math.degrees(a) + 90,
                     material=B.mat("char") if False else None)
    bm = bmesh.new()
    lathe(bm, [(0.0, 0.0), (0.09, 0.0), (0.13, 0.05), (0.145, 0.12), (0.135, 0.19), (0.12, 0.205), (0.125, 0.212), (0.118, 0.212),
               (0.11, 0.2), (0.0, 0.2)], 32, Matrix.Translation((x, y, gz + 0.165)))
    lathe(bm, [(0.125, 0.205), (0.1, 0.225), (0.02, 0.235), (0.02, 0.255), (0.0, 0.258)], 32, Matrix.Translation((x, y, gz + 0.165)))
    B.obj("hearth_pot", bm, B.mat("enamel_blue"), smooth=40, attrs=lambda q, n: {"soot": 1.0 - 0.6 * _smooth(gz + 0.3, gz + 0.42, q.z)})
    for k in range(4):
        a = 2 * math.pi * k / 4 + 0.9
        B.pole("hearth_log_%d" % k, (x + 0.65 * math.cos(a), y + 0.65 * math.sin(a), gz + 0.035), (x + 0.1 * math.cos(a), y + 0.1 * math.sin(a), gz + 0.05),
               0.07, segs=8, seg_len=0.15, lump=0.08, material=B.mat("char") if k % 2 else B.pole_mat,
               attrs=lambda q, n, a=a: {"wx": 0.6, "soot": _smooth(0.45, 0.15, math.hypot(q.x - x, q.y - y))})
    # hoe and spade on the west wall
    p = pr["hoe"]
    foot = Vector(p.pos)
    top = Vector((L.FACE_OUT_X + 0.018, foot.y, 1.45))
    B.pole("hoe_handle", foot + Vector((-0.03, 0, 0.11)), top, 0.034, taper=0.08, segs=8, seg_len=0.2, lump=0.03, crook=0.01,
           attrs=lambda q, n: tb.timber_attrs(q, n, polish_fn=lambda qq, nn: 0.8 if qq.z > 0.6 else 0.3))
    bm = bmesh.new()
    box(bm, Matrix.Translation(foot + Vector((0.05, 0, 0.003))) @ Matrix.Rotation(0.08, 4, "Y"), (0.15, 0.2, 0.004), bevel=0.001, segments=1)
    tube(bm, [foot + Vector((-0.01, 0, 0.008)), foot + Vector((-0.04, 0, 0.12))], 0.014, 8, caps=True)
    B.obj("hoe_blade", bm, B.mat("grey_drum"), smooth=40, attrs=lambda q, n: {"rust": 0.6})
    p = pr["spade"]
    foot = Vector(p.pos)
    top = Vector((L.FACE_OUT_X + 0.02, foot.y, 1.20))
    d = (top - foot).normalized()
    theta = math.atan2(d.x, d.z)
    s = 1.1
    Rm = Matrix.Rotation(theta, 4, "Y") @ Matrix.Rotation(math.pi / 2, 4, "Z") @ Matrix.Scale(s, 4)
    Rm.translation = foot + Vector((0, 0, -0.012)) - Rm.to_3x3() @ Vector((0, 0, -0.503))
    B.imp("tools.spade", "spade", Rm, mult=(0.85, 0.75, 0.65), rough_add=0.05, dust=0.3)
    # washing line from the tower's SW leg to the forked pole; three garments and a towel
    p = pr["washing_pole"]
    px, py, pz = p.pos
    fork = Vector((px, py, pz + p.size[2] - 0.08))
    B.pole("washing_pole", (px, py, pz - 0.25), fork, p.size[0], taper=0.15, segs=10, seg_len=0.2, lump=0.05, crook=0.03,
           attrs=lambda q, n: tb.timber_attrs(q, n, wx_bias=0.3))
    for s_ in (-1, 1):
        B.pole("washing_pole_fork_%d" % (s_ > 0), fork - Vector((0, 0, 0.02)), fork + Vector((0.08 * s_, -0.06 * s_, 0.16)), 0.035, taper=0.2, segs=7,
               seg_len=0.1, lump=0.05, crook=0.01)
    a = Vector((6.82, -1.18, 1.90)) + Vector((0.075, 0.075, 0.0))
    b = fork + Vector((0, 0, 0.02))
    line = sag_path(a, b, 0.09, 24)
    B.wires.append(line)
    along = (b - a).normalized()
    along.z = 0
    along.normalize()
    side = Z.cross(along)
    cloths = (("cloth_blue", 0.22, 0.5, 0.6), ("cloth_red", 0.42, 0.6, 0.75), ("cloth_yellow", 0.6, 0.45, 0.5), ("cloth_towel", 0.8, 0.7, 0.9))
    for k, (mk, t, width, drop) in enumerate(cloths):
        c = sag_path(a, b, 0.09, 1000)[int(t * 1000)] + Z * 0.0
        rr_ = rng("cloth", k)

        def fn(u, v, c=c, width=width, drop=drop, rr_=rr_, k=k):
            fold = 0.012 if v < 0.06 else 0.0
            back = 1.0 if v < 0.5 else -1.0
            vv = v * 2 if v < 0.5 else (1 - v) * 2
            hang = drop * (1 - vv) if k == 3 else drop * (1 - vv)
            depth = (0.012 + 0.03 * vv) * back * (0.4 if k == 3 else 1.0)
            wav = 0.025 * math.sin(u * 9 + k) * (1 - vv) + 0.01 * noise.noise(Vector((u * 5, vv * 4, k)))
            hem = 0.6 if (back < 0 and k != 3) else 1.0
            return c + along * ((u - 0.5) * width) - Z * (hang * hem + 0.006) + side * (depth + wav) - Z * (0.02 * (1 - abs(2 * u - 1)) * (1 - vv))
        bm = bmesh.new()
        grid_sheet(bm, 10, 16, fn)
        B.obj("washing_%d" % k, bm, B.mat(mk), smooth=60, solidify=0.0015, attrs=lambda q, n: {"dirt": 0.0})
        bm = bmesh.new()
        for u in (0.12, 0.88):
            pp = c + along * ((u - 0.5) * width) + Z * 0.012
            box(bm, Matrix.Translation(pp) @ Matrix.Rotation(math.atan2(along.y, along.x), 4, "Z"), (0.012, 0.022, 0.06), bevel=0.003, segments=1)
        B.obj("washing_pegs_%d" % k, bm, B.timber_new, smooth=40, attrs=lambda q, n: tb.timber_attrs(q, n))
    # tyre planter with a geranium
    p = pr["tyre_planter"]
    x, y, z = p.pos
    s = p.size[0] / 0.6
    B.imp("yard_dressing.tyre", "tyre_planter", Matrix.Translation((x, y, z + 0.12 - 0.0825 * s)) @ Matrix.Rotation(math.pi / 2, 4, "X") @ Matrix.Scale(s, 4),
          mult=(0.75, 0.72, 0.7), rough_add=0.1, dust=0.7)
    bm = bmesh.new()
    lathe(bm, [(0.0, 0.07), (0.15, 0.066), (0.22, 0.05), (0.235, 0.02)], 24, Matrix.Translation((x, y, z)),
          jitter=lambda a, zz: 0.03 * math.sin(a * 5))
    B.obj("planter_soil", bm, B.mat("soil"), smooth=50)
    bm_l = bmesh.new()
    bm_f = bmesh.new()
    for i in range(26):
        a = r.uniform(0, 6.28)
        rr = r.uniform(0.0, 0.14)
        hh = r.uniform(0.08, 0.3)
        base = Vector((x + rr * 0.4 * math.cos(a), y + rr * 0.4 * math.sin(a), z + 0.06))
        tip = Vector((x + rr * math.cos(a), y + rr * math.sin(a), z + 0.06 + hh))
        tube(bm_l, [base, base.lerp(tip, 0.5) + Vector((0, 0, 0.02)), tip], 0.0025, 4)
        n_ = (Vector((math.cos(a), math.sin(a), 1.5)) + Vector((r.uniform(-0.4, 0.4), r.uniform(-0.4, 0.4), 0))).normalized()
        m = frame(tip, n_, (math.cos(a), math.sin(a), 0))
        lr = r.uniform(0.03, 0.05)
        lathe(bm_l, [(0.0, 0.0), (lr * 0.6, 0.004), (lr, 0.0)], 9, m, jitter=lambda aa, zz: 0.12 * math.sin(aa * 9))
    for i in range(5):
        a = r.uniform(0, 6.28)
        c = Vector((x + 0.08 * math.cos(a), y + 0.08 * math.sin(a), z + 0.06 + r.uniform(0.3, 0.38)))
        tube(bm_l, [Vector((c.x * 0.5 + x * 0.5, c.y * 0.5 + y * 0.5, z + 0.06)), c], 0.002, 4)
        for j in range(9):
            q = c + Vector((r.uniform(-0.025, 0.025), r.uniform(-0.025, 0.025), r.uniform(0.0, 0.02)))
            bmesh.ops.create_icosphere(bm_f, subdivisions=1, radius=0.009, matrix=Matrix.Translation(q))
    B.obj("planter_leaves", bm_l, B.mat("leaf"), smooth=50)
    B.obj("planter_flowers", bm_f, B.mat("flower"), smooth=50)


def build_bicycle(B: PB):
    """Black roadster leaning on the R5 railing: wheels with spokes, frame, fork, swept bars,
    sprung saddle, mudguards, chainring, carrier."""
    p = next(q for q in L.props() if q.key == "bicycle")
    pos = Vector((BIKE_WHEEL_X, p.pos[1], p.pos[2]))
    M = Matrix.Translation(pos) @ Matrix.Rotation(math.radians(-BIKE_LEAN_DEG), 4, "Y")
    wr = 0.34
    ra, fa = Vector((0, -0.56, wr)), Vector((0, 0.56, wr))
    bb, st, ht, hb = Vector((0, -0.12, 0.29)), Vector((0, -0.24, 0.84)), Vector((0, 0.36, 0.86)), Vector((0, 0.41, 0.7))
    steer = math.radians(BIKE_STEER_DEG)
    axis = (ht - hb).normalized()
    S = Matrix.Translation(hb) @ Matrix.Rotation(steer, 4, axis) @ Matrix.Translation(-hb)
    fa_s = S @ fa
    tyres, rims, spokes, frame_, chrome = bmesh.new(), bmesh.new(), bmesh.new(), bmesh.new(), bmesh.new()
    for name, c, Mw in (("rear", ra, M), ("front", fa, M @ S)):
        mw = Mw @ Matrix.Translation(c) @ Matrix.Rotation(math.pi / 2, 4, "Y")
        tor = [mw @ Vector(((wr - 0.019) * math.cos(a) + 0.019 * math.cos(b) * math.cos(a), (wr - 0.019) * math.sin(a) + 0.019 * math.cos(b) * math.sin(a),
                            0.019 * math.sin(b))) for a in np.linspace(0, 2 * math.pi, 49)[:-1] for b in np.linspace(0, 2 * math.pi, 9)[:-1]]
        vs = [tyres.verts.new(v) for v in tor]
        for i in range(48):
            for j in range(8):
                a0, a1 = i, (i + 1) % 48
                b0, b1 = j, (j + 1) % 8
                tyres.faces.new((vs[a0 * 8 + b0], vs[a1 * 8 + b0], vs[a1 * 8 + b1], vs[a0 * 8 + b1]))
        lathe(rims, [(wr - 0.045, -0.012), (wr - 0.03, -0.014), (wr - 0.03, 0.014), (wr - 0.045, 0.012)], 48, mw)
        tube(chrome, [mw @ Vector((0, 0, -0.05)), mw @ Vector((0, 0, 0.05))], 0.018, 10, caps=True)
        for k in range(32):
            a = 2 * math.pi * k / 32
            side = 0.028 if k % 2 else -0.028
            tube(spokes, [mw @ Vector((0.02 * math.cos(a + 0.4), 0.02 * math.sin(a + 0.4), side)),
                          mw @ Vector(((wr - 0.046) * math.cos(a), (wr - 0.046) * math.sin(a), 0.0))], 0.0011, 3)
        # mudguard over the wheel
        guard = [Mw @ (c + Vector((s_ * 0.025, (wr + 0.03) * math.cos(a), (wr + 0.03) * math.sin(a)))) for a in np.linspace(0.3, 2.6, 14)
                 for s_ in (-1, 1)]
        gv = [frame_.verts.new(v) for v in guard]
        for i in range(13):
            frame_.faces.new((gv[2 * i], gv[2 * i + 1], gv[2 * i + 3], gv[2 * i + 2]))
    for a, b, rr in ((st, bb, 0.015), (ht, st + Vector((0, 0.03, 0.0)), 0.014), (hb, bb, 0.016), (ht, hb, 0.018)):
        tube(frame_, [M @ a, M @ b], rr, 10, caps=True)
    for s_ in (-1, 1):
        o = Vector((s_ * 0.045, 0, 0))
        tube(frame_, [M @ (ra + o), M @ (bb + o * 0.5)], 0.009, 8, caps=True)
        tube(frame_, [M @ (ra + o), M @ (st + o * 0.3)], 0.008, 8, caps=True)
        tube(frame_, [M @ (hb + o * 0.2), M @ (S @ (fa + o * 0.9 + Vector((0, 0.04, 0.12)))), M @ (fa_s + S.to_3x3() @ (o * 0.9))], 0.01, 8, caps=True)
        tube(frame_, [M @ (ra + o + Vector((0, 0.0, 0.0))), M @ (ra + o * 1.3 + Vector((0, 0.05, wr + 0.12))), M @ (ra + Vector((s_ * 0.06, 0.25, wr + 0.12)))],
             0.005, 6)
    tube(frame_, [M @ (ra + Vector((-0.06, -0.15, wr + 0.12))), M @ (ra + Vector((0.06, -0.15, wr + 0.12)))], 0.005, 6)
    for yy in (-0.2, 0.0, 0.2):
        tube(frame_, [M @ (ra + Vector((0, yy, wr + 0.122)) + Vector((-0.06, 0, 0))), M @ (ra + Vector((0, yy, wr + 0.122)) + Vector((0.06, 0, 0)))],
             0.004, 6)
    # stem and swept-back bars, turned with the fork
    stem_top = ht + axis * 0.12
    bar = [Vector((-0.28, 0.24, 1.03)), Vector((-0.2, 0.3, 1.04)), Vector((-0.08, 0.4, 1.0)), Vector((0.08, 0.4, 1.0)), Vector((0.2, 0.3, 1.04)),
           Vector((0.28, 0.24, 1.03))]
    tube(chrome, [M @ ht, M @ stem_top, M @ (S @ Vector((0, 0.4, 1.0)))], 0.011, 8)
    tube(chrome, [M @ (S @ q) for q in bar], 0.011, 8, caps=True)
    grips = bmesh.new()
    for q0, q1 in ((bar[0], bar[1]), (bar[5], bar[4])):
        tube(grips, [M @ (S @ q0), M @ (S @ q0.lerp(q1, 0.9))], 0.016, 10, caps=True)
    # seat post, sprung saddle
    sp_top = st + Vector((0, -0.02, 0.1))
    tube(chrome, [M @ st, M @ sp_top], 0.0125, 8, caps=True)
    for s_ in (-1, 1):
        tube(chrome, [M @ (sp_top + Vector((s_ * 0.05, -0.08, 0.0)) + Vector((0, 0, 0.005 * k))) for k in range(1)] +
             [M @ (sp_top + Vector((s_ * 0.05 + 0.012 * math.cos(a), -0.08 + 0.012 * math.sin(a), 0.006 * a))) for a in np.linspace(0, 12, 14)], 0.0025, 5)
    sad = bmesh.new()
    res = bmesh.ops.create_icosphere(sad, subdivisions=2, radius=1.0)
    for v in res["verts"]:
        q = Vector(v.co)
        w = 0.1 - 0.06 * max(0.0, q.y)
        v.co = M @ (sp_top + Vector((q.x * w, q.y * 0.14 - 0.03, max(-0.3, q.z) * 0.035 + 0.085)))
    # chainring, cranks, pedals
    mw = M @ Matrix.Translation(bb + Vector((0.055, 0, 0))) @ Matrix.Rotation(math.pi / 2, 4, "Y")
    lathe(chrome, [(0.0, -0.002), (0.1, -0.002), (0.1, 0.002), (0.0, 0.002)], 36, mw)
    tube(chrome, [M @ (bb + Vector((0.07, 0, 0))), M @ (bb + Vector((0.07, 0.1, -0.13)))], 0.008, 6, caps=True)
    tube(chrome, [M @ (bb + Vector((-0.07, 0, 0))), M @ (bb + Vector((-0.07, -0.1, 0.13)))], 0.008, 6, caps=True)
    box(grips, M @ Matrix.Translation(bb + Vector((0.12, 0.1, -0.13))), (0.09, 0.05, 0.022), bevel=0.003, segments=1)
    box(grips, M @ Matrix.Translation(bb + Vector((-0.12, -0.1, 0.13))), (0.09, 0.05, 0.022), bevel=0.003, segments=1)
    tube(frame_, [M @ (ra + Vector((0.06, 0, 0.04))), M @ (bb + Vector((0.06, 0, 0.1))), M @ (bb + Vector((0.06, 0, -0.1))),
                  M @ (ra + Vector((0.06, 0, -0.04)))], 0.004, 5)
    B.obj("bicycle_tyres", tyres, B.mat("tyre_black"), smooth=60)
    B.obj("bicycle_rims_hubs", rims, B.mat("chrome"), smooth=40)
    B.obj("bicycle_spokes", spokes, B.mat("chrome"), smooth=60)
    B.obj("bicycle_frame", frame_, B.mat("bike"), smooth=45, attrs=lambda q, n: {"sun": max(0.0, n.z), "rust": 0.0})
    B.obj("bicycle_chrome", chrome, B.mat("chrome"), smooth=45, attrs=lambda q, n: {"rust": 0.25})
    B.obj("bicycle_grips_pedals", grips, B.mat("rubber"), smooth=40)
    B.obj("bicycle_saddle", sad, B.mat("leather"), smooth=60)


def build_small_deck_things(B: PB):
    pr = {p.key: p for p in L.props()}
    # wire toy car with bottle-top wheels and a long steering wire
    p = pr["wire_toy_car"]
    x, y, z = p.pos
    m = Matrix.Translation((x, y, z + 0.001)) @ Matrix.Rotation(math.radians(p.yaw_deg), 4, "Z")
    lx, ly, lz = p.size
    pts = [(-lx / 2, -ly / 2), (lx / 2, -ly / 2), (lx / 2, ly / 2), (-lx / 2, ly / 2)]
    for zz in (0.022, 0.07):
        B.wires.append([m @ Vector((px_, py_, zz)) for px_, py_ in pts + pts[:1]])
    for px_, py_ in pts:
        B.wires.append([m @ Vector((px_, py_, 0.022)), m @ Vector((px_ * 0.8, py_ * 0.8, 0.09))])
    B.wires.append([m @ Vector((-lx / 2, 0, 0.09)), m @ Vector((lx / 2, 0, 0.09))])
    bm_r, bm_g = bmesh.new(), bmesh.new()
    for k, (px_, py_) in enumerate(pts):
        mw = m @ Matrix.Translation((px_ * 0.85, py_ + (0.008 if py_ > 0 else -0.008), 0.016)) @ Matrix.Rotation(math.pi / 2, 4, "X")
        lathe(bm_r if k % 2 else bm_g, [(0.0, -0.003), (0.015, -0.003), (0.016, 0.003), (0.0, 0.003)], 12, mw)
    B.obj("toy_car_wheels_r", bm_r, B.mat("bottle_top_r"), smooth=30)
    B.obj("toy_car_wheels_g", bm_g, B.mat("bottle_top_g"), smooth=30)
    front = m @ Vector((lx / 2, 0, 0.03))
    tip = front + Vector((0.8, 0.0, 0.0))
    B.wires.append([front, front + Vector((0.1, 0, -0.026)), tip + Vector((0, 0, -0.027))] +
                   [tip + Vector((0.03 * math.cos(a) + 0.03, 0.03 * math.sin(a), -0.027 + 0.02 * (a > 3))) for a in np.linspace(math.pi, 3 * math.pi, 10)])
    # chicken basket: upturned woven dome, feathers, droppings
    p = pr["chicken_basket"]
    x, y, z = p.pos
    rr = p.size[0] / 2
    hh = p.size[2]
    prof = [(rr + 0.01, 0.0), (rr + 0.012, 0.02), (rr, 0.03)] + [(rr * math.cos(t), hh * math.sin(t)) for t in np.linspace(0.12, math.pi / 2 - 0.08, 8)] + [(0.0, hh)]
    bm = bmesh.new()
    lathe(bm, prof, 40, Matrix.Translation((x, y, z)), jitter=lambda a, zz: 0.015 * math.sin(a * 5 + 1.0))
    B.obj("chicken_basket", bm, B.mat("wicker"), smooth=45, solidify=0.008)
    r = rng("droppings")
    bm = bmesh.new()
    for i in range(10):
        a, d = r.uniform(0, 6.28), r.uniform(rr + 0.05, rr + 0.5)
        if not L.on_deck(x + d * math.cos(a), y + d * math.sin(a), 0.05):
            continue
        bmesh.ops.create_icosphere(bm, subdivisions=1, radius=0.008,
                                   matrix=Matrix.Translation((x + d * math.cos(a), y + d * math.sin(a), z + 0.002)) @ Matrix.Diagonal((1.3, 1.0, 0.4, 1.0)))
    B.obj("droppings", bm, B.mat("enamel_white"), smooth=40, attrs=lambda q, n: {"soot": 0.4})
    bm = bmesh.new()
    for i in range(7):
        a, d = r.uniform(0, 6.28), r.uniform(rr + 0.02, rr + 0.6)
        c = Vector((x + d * math.cos(a), y + d * math.sin(a), z + 0.003))
        yaw = r.uniform(0, 6.28)
        mw = Matrix.Translation(c) @ Matrix.Rotation(yaw, 4, "Z")
        grid_sheet(bm, 3, 2, lambda u, v, mw=mw: mw @ Vector(((u - 0.5) * 0.05, (v - 0.5) * 0.018 * math.sin(math.pi * u + 0.2), 0.004 * u * u)))
    B.obj("feathers", bm, B.mat("enamel_white"), smooth=60)


def build_under_deck(B: PB):
    p = next(q for q in L.props() if q.key == "under_deck_store")
    x, y, _z = p.pos
    r = rng("under_deck")
    for k in range(3):
        yy = y - 0.3 + 0.2 * k
        gz = L.ground_z(x, yy)
        B.member("store_plank_%d" % k, (x - 0.7 + r.uniform(0, 0.1), yy, gz + 0.012 + 0.025 * k), (x + 0.65, yy + r.uniform(-0.05, 0.05), gz + 0.012 + 0.025 * k),
                 0.15, 0.025, (0, 0, 1), style="board", material=B.timber)
    gz = L.ground_z(x - 0.35, y + 0.3)
    B.imp("yard_dressing.wheel_rim", "store_rim", Matrix.Translation((x - 0.35, y + 0.32, gz + 0.2)) @ Matrix.Rotation(0.25, 4, "X"),
          mult=(0.7, 0.6, 0.55), rough_add=0.1)
    bm = bmesh.new()
    for k in range(3):
        c = Vector((x + 0.2 + 0.12 * k, y + 0.35, L.ground_z(x, y) + 0.035))
        m = frame(c, Vector((0.3 * (k - 1), 1.0, 0.0)), (0, 0, 1))
        lathe(bm, [(0.0, -0.12), (0.034, -0.12), (0.035, 0.05), (0.013, 0.09), (0.012, 0.12), (0.0, 0.12)], 14, m)
    B.obj("store_bottles", bm, B.mat("glass_brown"), smooth=45)
    c = Vector((x + 0.4, y - 0.15, L.ground_z(x + 0.4, y - 0.15)))
    bm = bmesh.new()
    lathe(bm, [(0.0, 0.11), (0.08, 0.11), (0.17, 0.015), (0.18, 0.0), (0.172, 0.0), (0.163, 0.013), (0.076, 0.104), (0.0, 0.104)], 32,
          Matrix.Translation(c))
    B.obj("store_basin", bm, B.mat("enamel_white"), smooth=40, attrs=lambda q, n: {"rim": float(q.z < c.z + 0.008)})


# -------------------------------------------------------------------------------------------- interior
def build_interior(B: PB):
    pr = {p.key: p for p in L.props()}
    p = pr["room_table"]
    x, y, z = p.pos
    sx, sy, sz = p.size
    top = z + sz
    B.member("room_table_top", (x - sx / 2, y, top - 0.015), (x + sx / 2, y, top - 0.015), sy, 0.03, (0, 0, 1), style="board",
             attrs=lambda q, n: tb.timber_attrs(q, n, extra={"soot": 0.3}))
    for sxs in (-1, 1):
        for sys in (-1, 1):
            B.member("room_table_leg_%d_%d" % (sxs > 0, sys > 0), (x + sxs * (sx / 2 - 0.06), y + sys * (sy / 2 - 0.06), z),
                     (x + sxs * (sx / 2 - 0.06), y + sys * (sy / 2 - 0.06), top - 0.03), 0.05, 0.05, (0, 1, 0), style="sawn")
    bm = bmesh.new()
    lathe(bm, [(0.0, 0.0), (0.09, 0.0), (0.15, 0.08), (0.158, 0.09), (0.152, 0.091), (0.145, 0.082), (0.088, 0.004), (0.0, 0.004)], 32,
          Matrix.Translation((x - 0.2, y + 0.05, top)))
    B.obj("room_basin", bm, B.mat("enamel_white"), smooth=40, attrs=lambda q, n: {"rim": float(q.z > top + 0.085)})
    p = pr["bed"]
    x, y, z = p.pos
    B.imp("furniture.bed_frame", "bed", Matrix.Translation((x, y, z)) @ Matrix.Scale(0.95, 4), mult=(0.7, 0.68, 0.65), rough_add=0.1)
    bm = bmesh.new()
    box(bm, Matrix.Translation((x, y + 0.02, z + 0.48)), (0.82, 1.78, 0.1), bevel=0.04, segments=3)
    B.obj("bed_mattress", bm, B.mat("sack_brown"), smooth=50)
    bm = bmesh.new()
    grid_sheet(bm, 8, 14, lambda u, v: Vector((x + (u - 0.5) * 0.96, y - 0.85 + v * 1.25,
                                               z + 0.535 - 0.2 * max(0.0, abs(u - 0.5) * 2 - 0.85) / 0.15 + 0.01 * math.sin(v * 12 + u * 3))))
    B.obj("bed_blanket", bm, B.mat("blanket"), smooth=60, solidify=0.008)
    p = pr["shelf"]
    x, y, z = p.pos
    B.member("shelf_plank", (x - p.size[0] / 2, y, z + 0.015), (x + p.size[0] / 2, y, z + 0.015), p.size[1], 0.03, (0, 0, 1), style="board",
             attrs=lambda q, n: tb.timber_attrs(q, n, extra={"soot": 0.6}))
    for s in (-1, 1):
        B.member("shelf_bracket_%d" % (s > 0), (x + s * 0.35, y + 0.08, z - 0.2), (x + s * 0.35, y + 0.08, z), 0.03, 0.04, (0, 1, 0), style="sawn")
    bm = bmesh.new()
    for k in range(3):
        m = Matrix.Translation((x - 0.3 + 0.2 * k, y + 0.05, z + 0.03 + 0.115)) @ Matrix.Rotation(math.radians(-80), 4, "X")
        lathe(bm, [(0.0, 0.0), (0.07, 0.0), (0.085, 0.012), (0.115, 0.016), (0.117, 0.02), (0.113, 0.019), (0.083, 0.015), (0.066, 0.004),
                   (0.0, 0.004)], 32, m)
    B.obj("shelf_plates", bm, B.mat("enamel_white"), smooth=40)
    p = pr["jacket"]
    x, y, z = p.pos
    w, _d, h = p.size
    bm = bmesh.new()
    grid_sheet(bm, 8, 10, lambda u, v: Vector((x + (u - 0.5) * w * (0.75 + 0.25 * v) + 0.02 * math.sin(v * 5), L.FACE_IN_Y - 0.03 - 0.04 * math.sin(math.pi * u) * (1 - v * 0.6),
                                               z + v * h - 0.06 * (abs(u - 0.5) * 2) * v)))
    B.obj("jacket", bm, B.mat("jacket"), smooth=60, solidify=0.01)
    B.nails.append((Vector((x, L.FACE_IN_Y - 0.002, z + h + 0.01)), Vector((0, -1, 0)), "rusty"))
    p = pr["calendar"]
    x, y, z = p.pos
    rr_ = rng("calendar")
    arr = paint_poster("poster_3", p.size[0], p.size[2], rr_)
    img = bpy.data.images.new("hs_pr_calendar", arr.shape[1], arr.shape[0], alpha=True)
    img.pixels.foreach_set(np.ascontiguousarray(arr[::-1]).ravel().astype(np.float32))
    img.pack()
    bm = bmesh.new()
    uvl = bm.loops.layers.uv.new("UVMap")
    grid_sheet(bm, 2, 2, lambda u, v: Vector((x + (u - 0.5) * p.size[0], L.FACE_IN_Y - 0.004, z + v * p.size[2])), uvl)
    B.obj("calendar", bm, poster_material("calendar", img), smooth=0)
    bm = bmesh.new()
    box(bm, Matrix.Translation((x + 0.35, L.FACE_IN_Y - 0.012, z + 0.25)), (0.22, 0.02, 0.28), bevel=0.004, segments=1)
    B.obj("photo_frame", bm, B.mat("photo"), smooth=30)
    # loft ladder and the loft
    p = pr["loft_ladder"]
    foot = Vector(p.pos)
    top = Vector((-0.93, 0.95, 3.75))
    for s in (-1, 1):
        B.pole("loft_ladder_rail_%d" % (s > 0), foot + Vector((0, s * 0.2, 0)), top + Vector((0, s * 0.2, 0.08)), 0.055, taper=0.12, segs=8, seg_len=0.3,
               lump=0.05, crook=0.02, attrs=lambda q, n: tb.timber_attrs(q, n, extra={"soot": 0.4}))
    for i in range(1, 10):
        q = foot.lerp(top, i / 10)
        B.pole("loft_ladder_rung_%d" % i, q - Vector((0, 0.2, 0)), q + Vector((0, 0.2, 0)), 0.032, segs=7, seg_len=0.2, lump=0.05, crook=0.005)
    p = pr["loft_sacks"]
    x, y, z = p.pos
    for k, (dx, dy) in enumerate(((-0.4, -0.15), (0.05, 0.1), (0.4, -0.2))):
        sack(B, "loft_sack_%d" % k, (x + dx, y + dy, z), (0.22, 0.32, 0.42), lean=Vector((0.03 * k, 0, 0)), mat=B.mat("sack_brown"), squash=0.9)
    bm = bmesh.new()
    lathe(bm, [(0.0, -0.45), (0.06, -0.45), (0.065, 0.45), (0.0, 0.45)], 16, frame((x, y + 0.3, z + 0.065), (0, 1, 0), (1, 0, 0)))
    B.obj("loft_rolled_mat", bm, B.mat("mat_reed"), smooth=50)
    rafters = [m for m in L.rafters_main() if m.name.startswith("rafter_")]
    for k, xr in enumerate((-2.0, -1.0 if any(abs(m.a[0] + 1.0) < 0.2 for m in rafters) else -2.0)):
        rft = min(rafters, key=lambda m: abs(m.a[0] - xr) + (0 if m.a[1] * (0.4 if k == 0 else -0.4) >= 0 else 5))
        a, b = Vector(rft.a), Vector(rft.b)
        yy = 0.55 if b.y > 0 else -0.55
        t = (yy - a.y) / (b.y - a.y)
        pz = a.z + t * (b.z - a.z) - rft.depth / 2 / math.cos(math.atan2(abs(b.z - a.z), abs(b.y - a.y)))
        maize_bundle(B, "loft_maize_%d" % k, (a.x, yy, pz), 0.4)


# ---------------------------------------------------------------------------------------- far props
def build_far(B: PB):
    pr = {p.key: p for p in L.props()}
    p = pr["goat_pen"]
    x, y, z = p.pos
    rad = p.size[0] / 2
    r = rng("goat_pen")
    bm = bmesh.new()
    for i in range(110):
        a = 2 * math.pi * i / 110 + r.uniform(-0.03, 0.03)
        rr = rad - r.uniform(0.0, 0.6)
        bx, by = x + rr * math.cos(a), y + rr * math.sin(a)
        gz = L.ground_z(bx, by)
        tang = Vector((-math.sin(a), math.cos(a), 0))
        ln = r.uniform(1.0, 2.0)
        d = (tang * r.choice((-1, 1)) + Vector((0, 0, r.uniform(0.2, 0.9)))).normalized()
        base = Vector((bx, by, gz - 0.05))
        tip = base + d * ln
        tip.z = min(tip.z, gz + p.size[2] * r.uniform(0.7, 1.05))
        tube(bm, [base, base.lerp(tip, 0.5) + Vector((0, 0, 0.05)), tip], lambda f: 0.025 * (1 - 0.7 * f), 5)
        for j in range(3):
            s = base.lerp(tip, r.uniform(0.3, 0.9))
            tw = s + Vector((r.uniform(-0.4, 0.4), r.uniform(-0.4, 0.4), r.uniform(0.0, 0.35)))
            tube(bm, [s, tw], lambda f: 0.008 * (1 - 0.8 * f), 4)
    B.obj("goat_pen", bm, B.mat("thorn"), smooth=50)
    p = pr["grain_store"]
    x, y, z = p.pos
    sx, _sy, sz = p.size
    for sxs in (-1, 1):
        for sys in (-1, 1):
            B.pole("grain_store_stilt_%d_%d" % (sxs > 0, sys > 0), (x + sxs * 0.6, y + sys * 0.6, z - 0.3), (x + sxs * 0.6, y + sys * 0.6, z + 0.9), 0.13,
                   segs=9, seg_len=0.3, lump=0.05, crook=0.02)
    for k in range(5):
        B.pole("grain_store_floor_%d" % k, (x - 0.8, y - 0.6 + 0.3 * k, z + 0.92), (x + 0.8, y - 0.6 + 0.3 * k, z + 0.92), 0.09, segs=8, seg_len=0.4)
    bm = bmesh.new()
    rr = sx / 2 - 0.3
    lathe(bm, [(0.0, 0.97), (rr, 0.97), (rr + 0.05, 1.2), (rr + 0.03, sz - 1.0), (rr - 0.05, sz - 0.92)], 32, Matrix.Translation((x, y, z)),
          jitter=lambda a, zz: 0.02 * math.sin(a * 6 + zz * 4))
    B.obj("grain_store_bin", bm, B.mat("daub"), smooth=50)
    bm = bmesh.new()
    lathe(bm, [(sx / 2 + 0.25, sz - 1.05), (sx / 2 + 0.2, sz - 0.95), (0.25, sz - 0.1), (0.0, sz)], 32, Matrix.Translation((x, y, z)),
          jitter=lambda a, zz: 0.04 * noise.noise(Vector((a * 2, zz, 0.3))))
    B.obj("grain_store_thatch", bm, B.mat("thatch"), smooth=50, solidify=0.06)


# ------------------------------------------------------------------------------------------- build
def build(scene=None) -> list:
    """Build every prop; returns the new objects (collection ``hs_props``)."""
    B = PB(scene)
    build_tower(B)
    build_dish(B)
    build_drums(B)
    build_gutter_chute(B)
    build_loose_sheet(B)
    build_table_and_things(B)
    build_seating(B)
    build_broom(B)
    build_hanging(B)
    build_roof_weights(B)
    build_posters(B)
    build_small_deck_things(B)
    build_bicycle(B)
    build_yard(B)
    build_under_deck(B)
    build_interior(B)
    build_far(B)
    B.finish_fixings()
    out = []
    for o in B.objects:
        if o.name.startswith(tb.PREFIX):
            base = o.name[len(tb.PREFIX):].split(".")[0]
            o.name = PREFIX + base
            if o.data is not None and o.type == "MESH" and o.data.users == 1:
                o.data.name = o.name
        out.append(o)
    return out


if __name__ == "__main__":
    import time
    t0 = time.time()
    objs = build()
    nv = sum(len(o.data.vertices) for o in objs if o.type == "MESH")
    print("props: %d objects, %d vertices, %.1f s" % (len(objs), nv, time.time() - t0))
