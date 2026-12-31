#!/usr/bin/env python3
"""Bakes leaf sprays and palm fronds to texture cards (Blender, Cycles).

    python3 bake.py [names ...] [--scale 1.0]

A tree crown cannot be drawn leaf by leaf in a game: it is made of cards, each showing a whole spray of
leaves on its twig. This builds those sprays in full (every leaf a bent mesh from the leaf atlases, on a
modelled twig), lays each flat, and renders it from straight above with an orthographic camera into three
pictures that ``leaves.py`` then packs into the atlases beside the single leaves:

    .cache/bakes/<name>_albedo.png    the leaves' own colour (no lighting), alpha from coverage
    .cache/bakes/<name>_normal.png    the surface normals as a tangent-space normal map of the card
    .cache/bakes/<name>_orm.png       R = ambient occlusion between the leaves, G = roughness, B = 0

The palm fronds are baked the same way from a modelled midrib and its leaflets. After baking, the
atlases are rebuilt. ``SUBJECTS`` lists what is baked: a builder and the card's size in metres.
"""
import argparse
import math
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "homestead"))
sys.path.insert(0, HERE)

import bpy  # noqa: E402
import numpy as np  # noqa: E402
import common as hs  # noqa: E402
import leaves as lv  # noqa: E402
import plants as pl  # noqa: E402
from plants import UP, arc, blade, heading, norm, palmate, side_of, tube  # noqa: E402

FLAT_UP = UP  # sprays lie in the XY plane: +Y is up the card, +Z faces the camera


# ----------------------------------------------------------------------------------------------- subjects


def spray_broad(m, rnd, dense=False):
    """A twig with alternate elliptic leaves, the end of a branch of a broad-leaved forest tree."""
    length = 0.62 if not dense else 0.42
    pts, _ = arc((0, 0, 0), (rnd.uniform(-0.12, 0.12), 1, 0.03), length, rnd.uniform(-0.25, 0.25), 6, toward=(1, 0, 0))
    tube(m, pts, [0.009 - 0.0011 * k for k in range(7)], "bark_brown", sides=6, tile=0.12)
    n = 13 if not dense else 16
    for k in range(n):
        f = 0.12 + 0.88 * (k + 0.5) / n
        seg = min(5, int(f * 6))
        p = pts[seg] + (pts[seg + 1] - pts[seg]) * (f * 6 - seg)
        axis = norm(pts[seg + 1] - pts[seg])
        sd = side_of(axis, UP)
        last = k >= n - 2
        out = norm(axis + sd * (0.0 if k == n - 1 else (1.0 if k % 2 else -1.0) * rnd.uniform(0.7, 1.4) * (0.4 if last else 1.0)))
        out = norm(out + UP * rnd.uniform(-0.12, 0.2))
        sp = rnd.choice(("elliptic_a", "elliptic_b", "elliptic_c", "elliptic_d", "elliptic_e", "elliptic_f", "elliptic_a", "elliptic_c"))
        col = pl.leaf_tint(rnd, 1.0, spread=0.1)
        blade(m, sp, p + UP * rnd.uniform(0.0, 0.03), out, UP + sd * rnd.uniform(-0.35, 0.35), rnd.uniform(0.17, 0.25),
              segs=5, cols=4, droop=rnd.uniform(0.0, 0.5), fold=rnd.uniform(0.05, 0.25), twist=rnd.uniform(-0.3, 0.3), wave=0.05, col=col)


def spray_kapok(m, rnd):
    """A kapok twig end: hand-shaped leaves on long stalks standing round the tip."""
    pts, _ = arc((0, 0, 0), (rnd.uniform(-0.1, 0.1), 1, 0.02), 0.36, 0.1, 3, toward=(1, 0, 0))
    tube(m, pts, [0.011, 0.01, 0.009, 0.008], "bark_brown", sides=6, tile=0.12)
    n = rnd.randint(6, 8)
    tip = pts[-1]
    for k in range(n):
        ang = math.radians(-115 + 230 * (k + rnd.uniform(-0.3, 0.3)) / (n - 1))
        d = norm(np.array([math.sin(ang), math.cos(ang), rnd.uniform(-0.05, 0.12)]))
        stalk_len = rnd.uniform(0.10, 0.20)
        start = tip - np.array([0, 0.12 * rnd.random(), 0])
        sp_pts, _ = arc(start, d, stalk_len, 0.1, 2, toward=(0, 0, -1))
        tube(m, sp_pts, [0.004, 0.0035, 0.003], "bark_brown", sides=4, tile=0.12, col=(1.2, 1.5, 0.7))
        col = pl.leaf_tint(rnd, 1.0, spread=0.1)
        palmate(m, rnd.choice(("palmate_a", "palmate_b", "palmate_c", "palmate_d")), sp_pts[-1] + UP * (0.01 + 0.004 * k),
                norm(UP + d * rnd.uniform(-0.15, 0.15)), d, rnd.uniform(0.2, 0.27), droop=rnd.uniform(0.1, 0.3), grid=6, col=col)


def frond(m, rnd, length=4.6, pairs=92, longest=0.85, raffia=False):
    """A feather palm frond lying flat: the midrib up the card, leaflets to both sides.

    Oil palm leaflets stand in two planes (alternately lifted and lowered), which gives the frond its
    ruffled look; raffia leaflets lie in one plane and hang a little.
    """
    pts = [np.array([0.0, length * k / 12, 0.0]) for k in range(13)]
    tube(m, pts, [0.03 * (1.0 - 0.9 * k / 12) + 0.003 for k in range(13)], "leaf_palm", sides=6, sprite="stalk")
    for i in range(pairs):
        f = 0.13 + 0.87 * (i + 0.5) / pairs
        y = length * f
        size = longest * (0.35 + 0.65 * math.sin(math.pi * min(1.0, (f - 0.05) / 0.9) ** 0.75)) * (0.55 if f > 0.93 else 1.0)
        sweep = math.radians(62 - 34 * f)  # leaflets lean towards the tip, more so near it
        for side in (-1, 1):
            jitter = rnd.uniform(-0.16, 0.16)
            plane = 0.0 if raffia else (0.42 if (i + (side > 0)) % 2 else -0.3) + rnd.uniform(-0.12, 0.12)
            d = norm(np.array([side * math.sin(sweep + jitter), math.cos(sweep + jitter), math.sin(plane)]))
            col = pl.leaf_tint(rnd, 1.0, spread=0.12)
            blade(m, "leaflet", np.array([side * 0.012, y + rnd.uniform(-0.012, 0.012), 0.004]), d, UP,
                  size * rnd.uniform(0.9, 1.08), segs=6, cols=2, droop=rnd.uniform(0.25, 0.6) if raffia else rnd.uniform(0.05, 0.4),
                  fold=-0.35, twist=rnd.uniform(-0.3, 0.3), width_scale=0.8 if raffia else 0.62, col=col)


#: name -> (builder(mesh, rnd), seed, card width m, card height m, pixels per metre)
SUBJECTS = {
    "spray_broad_a": (lambda m, r: spray_broad(m, r), 11, 0.66, 0.78, 660),
    "spray_broad_b": (lambda m, r: spray_broad(m, r), 23, 0.66, 0.78, 660),
    "spray_broad_c": (lambda m, r: spray_broad(m, r, dense=True), 5, 0.58, 0.58, 690),
    "spray_kapok_a": (spray_kapok, 3, 0.8, 0.8, 575),
    "spray_kapok_b": (spray_kapok, 8, 0.8, 0.8, 575),
    "frond_oil_a": (lambda m, r: frond(m, r), 2, 1.38, 4.6, 304),
    "frond_oil_b": (lambda m, r: frond(m, r, pairs=84, longest=0.8), 9, 1.38, 4.6, 304),
    "frond_raffia": (lambda m, r: frond(m, r, length=5.4, pairs=100, longest=0.8, raffia=True), 4, 1.36, 5.4, 278),
}


# ------------------------------------------------------------------------------------------------- passes


def _pass_material(mat, mode):
    """An emission stand-in for a look-dev material: 'albedo', 'normal' or 'orm'."""
    g = hs.Graph(mat.node_tree)
    nodes = mat.node_tree.nodes
    out = next(n for n in nodes if n.bl_idname == "ShaderNodeOutputMaterial")
    bsdf = next(n for n in nodes if n.bl_idname == "ShaderNodeBsdfPrincipled")

    def source(name):
        s = bsdf.inputs[name]
        return s.links[0].from_socket if s.is_linked else s.default_value

    emit = g.node("ShaderNodeEmission")
    if mode == "albedo":
        g.set(emit.inputs["Color"], source("Base Color"))
    elif mode == "normal":
        geo = g.node("ShaderNodeNewGeometry")
        n = source("Normal") if bsdf.inputs["Normal"].is_linked else geo.outputs["Normal"]
        flip = g.math("MULTIPLY_ADD", geo.outputs["Backfacing"], -2.0, 1.0)  # 1 in front, -1 behind
        n = g.vmath("SCALE", n, scale=flip)
        n = g.vmath("ADD", g.vmath("SCALE", n, scale=0.5), (0.5, 0.5, 0.5))
        g.set(emit.inputs["Color"], n)
    else:
        ao = g.node("ShaderNodeAmbientOcclusion")
        ao.samples = 16
        ao.inputs["Distance"].default_value = 0.12
        comb = g.node("ShaderNodeCombineColor")
        g.link(ao.outputs["AO"], comb.inputs["Red"])
        g.set(comb.inputs["Green"], source("Roughness"))
        comb.inputs["Blue"].default_value = 0.0
        g.link(comb.outputs["Color"], emit.inputs["Color"])
    surface = emit.outputs["Emission"]
    cut = next((n for n in nodes if n.bl_idname == "ShaderNodeMixShader" and n.inputs[1].is_linked
                and n.inputs[1].links[0].from_node.bl_idname == "ShaderNodeBsdfTransparent"), None)
    if cut is not None:  # keep the leaf cut-out
        g.link(surface, cut.inputs[2])
        surface = cut.outputs["Shader"]
    g.link(surface, out.inputs["Surface"])


def bake(name, scale=1.0, out_dir=None):
    """Renders one subject's three maps. Returns the triangle count of the model it was baked from."""
    out_dir = out_dir or lv.BAKES
    fn, seed, w, h, ppm = SUBJECTS[name]
    os.makedirs(out_dir, exist_ok=True)
    px = (int(round(w * ppm * scale)), int(round(h * ppm * scale)))
    tris = 0
    for mode, view in (("albedo", "Standard"), ("normal", "Raw"), ("orm", "Raw")):
        scene = hs.reset_scene()
        pl._materials.clear()
        m = pl.Mesh()
        fn(m, random.Random(seed))
        tris = m.triangles
        obj = m.to_object(name)
        for slot in obj.material_slots:
            _pass_material(slot.material, mode)
        hs.setup_cycles(scene, "draft", samples=32 if mode != "orm" else 48, resolution=px, denoise=False)
        scene.cycles.use_adaptive_sampling = False
        scene.cycles.filter_width = 1.2
        scene.render.film_transparent = True
        hs.setup_color(scene, view=view, look="None")
        scene.world.node_tree.nodes.clear() if scene.world else None
        cam = bpy.data.cameras.new("bake")
        cam.type = "ORTHO"
        cam.ortho_scale = max(w, h)
        cam_obj = bpy.data.objects.new("bake", cam)
        scene.collection.objects.link(cam_obj)
        cam_obj.location = (0.0, h * 0.5, 5.0)
        scene.camera = cam_obj
        scene.render.image_settings.file_format = "PNG"   # (hs.render writes RGB: the coverage is needed here)
        scene.render.image_settings.color_mode = "RGBA"
        scene.render.filepath = os.path.join(out_dir, f"{name}_{mode}.png")
        with hs.quiet_output():
            bpy.ops.render.render(write_still=True)
    return tris


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("names", nargs="*", help="subjects to bake (default: all)")
    ap.add_argument("--scale", type=float, default=1.0, help="resolution multiplier")
    ap.add_argument("--no-atlas", action="store_true", help="do not rebuild the atlases afterwards")
    args = ap.parse_args(argv)
    pl.use_raw_atlases()  # the single leaves must be packed before sprays can be built from them (by leaves.py: pack.py comes last)
    names = args.names or list(SUBJECTS)
    for name in names:
        tris = bake(name, args.scale)
        print(f"{name}: baked from {tris} triangles", flush=True)
    if not args.no_atlas:
        atlases = sorted({a for a, spec in lv.ATLASES.items() for sp in spec["sprites"] if sp["src"][5:] in names})
        lv.build(only=atlases, sheet=True)


if __name__ == "__main__":
    main()
