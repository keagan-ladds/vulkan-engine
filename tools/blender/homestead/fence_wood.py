"""A farm post-and-rail fence for the homestead, made to be repeated along a spline.

One bay is a round gum post with three rough-sawn boards nailed to one face, reaching to where
the next post stands. The engine's SplineInstancer (world/SplineInstancer.hpp) stands a bay every
``spacing`` metres along a spline (+X along the path, +Y up, +Z to the right), so a run of bays is
a fence whose boards butt-join on every post. The model holds four variants it picks between at
random:

    a  sound
    b  the bottom board split off its far nail and dropped to the ground
    c  the middle board replaced by a gum-pole rail wired to the posts
    d  a new board (pale, unweathered) in the top row, the post leaning

    HOMESTEAD_THREADS=4 python3 fence_wood.py --render          # look-dev: a curved run of bays
    HOMESTEAD_THREADS=4 python3 fence_wood.py --export          # models/homestead/fence_wood.gltf

In the engine: a SplineInstancer with ``mesh = "models/homestead/fence_wood.gltf"``,
``spacing = 2.5`` (SPACING), ``fitEnds`` off on a closed spline. The boards are SPACING long, so a
stretched spacing (``fitEnds`` on an open spline) leaves gaps of the stretch at the joints.
"""
from __future__ import annotations

import argparse
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import bpy  # noqa: E402
import bmesh  # noqa: E402,F401  (after bpy)
from mathutils import Matrix, Vector  # noqa: E402

import common as hs  # noqa: E402
import timber as tb  # noqa: E402

SPACING = 2.5            # metres from post to post: the instancer's ``spacing``
POST_DIA = 0.13
POST_TOP = 1.18          # above the ground
POST_SINK = 0.25         # below it: uneven ground never shows its foot
RAILS = (0.30, 0.66, 1.02)          # board centre heights
BOARD_H, BOARD_T = 0.14, 0.028
VARIANTS = ("a", "b", "c", "d")
ASIDE_M = 4.0            # variants are built this far apart along y (for the bake), each at its own origin


def _attrs(p, n):
    """Weathering for a fence in the open: full exposure; dirt splashed up the lowest 0.35 m (the
    variants stand on z = 0)."""
    return tb.timber_attrs(p, n, exposure_fn=lambda q: 1.0, soot_fn=lambda q: 0.0,
                           grime_fn=lambda q, m: 0.5 * max(0.0, min(1.0, (0.35 - q[2]) / 0.35)))


def build_bay(scene, variant, origin=(0.0, 0.0, 0.0)):
    """One bay's objects (post, boards, nails, wire) with its post foot at ``origin``."""
    o = Vector(origin)
    B = tb.Builder(scene, collection_name="hs_fence", prefix="hs_fence_%s_" % variant, attrs_fn=_attrs)
    lean = Vector((0.035, -0.03, 0.0)) if variant == "d" else Vector((0.008, 0.006, 0.0)) * (VARIANTS.index(variant) - 1.5)
    top = o + Vector((0, 0, POST_TOP)) + lean * POST_TOP
    B.pole("post", o - Vector((0, 0, POST_SINK)), top, POST_DIA, taper=0.06, segs=14, lump=0.04, crook=0.01)
    face = POST_DIA / 2 + BOARD_T / 2                     # boards on the post's +y face (the left of the path)
    for k, h in enumerate(RAILS):
        a = o + Vector((0.0, face, h)) + lean * h
        b = o + Vector((SPACING, face, h))
        mat = None
        if variant == "c" and k == 1:                        # a pole rail in place of the board, wired on
            pa, pb = a + Vector((0.0, 0.02, 0.0)), b + Vector((0.04, 0.02, -0.03))
            B.pole("rail_pole", pa, pb, 0.075, taper=0.12, segs=10, lump=0.05, crook=0.02)
            for c in (pa + Vector((0.04, 0, 0)), pb - Vector((0.05, 0, 0))):
                for t in range(4):
                    ang = [2 * math.pi * i / 10 for i in range(11)]
                    B.wires.append([c + Vector((0.004 * t, 0.06 * math.cos(q) - 0.03, 0.06 * math.sin(q))) for q in ang])
            continue
        if variant == "b" and k == 0:                        # split off its far nail: the far end lies on the ground
            b = o + Vector((SPACING - 0.25, face + 0.05, 0.05))
        if variant == "d" and k == 2:
            mat = B.timber_new
        board = B.member("board_%d" % k, a, b, BOARD_H, BOARD_T, (0, 1, 0), style="board", material=mat)
        out = Vector((0, face + BOARD_T, 0))
        for x in ((0.035,) if (variant == "b" and k == 0) else (0.035, SPACING - 0.035)):
            for dz in (-0.04, 0.04):
                at = a.lerp(b, x / SPACING) if x > 0.1 else a + Vector((x, 0, 0))
                B.nail_on(board, Vector((at.x, o.y + out.y + 0.05, at.z + dz)), Vector((0, -1, 0)),
                          kind="rusty" if (k + int(x)) % 2 else "nail", weep=0.04 if k == 2 else None)
    B.finish_fixings()
    return [x for x in B.objects if x is not None and x.type == "MESH"]


def build_all(scene=None, aside=True):
    """{variant: objects}, variant ``i`` standing ASIDE_M * i along y when ``aside``."""
    scene = scene or bpy.context.scene
    return {v: build_bay(scene, v, (0.0, ASIDE_M * i if aside else 0.0, 0.0)) for i, v in enumerate(VARIANTS)}


def _ground(z=0.0, r=30.0):
    me = bpy.data.meshes.new("hs_fence_ground")
    me.from_pydata([(-r, -r, z), (r, -r, z), (r, r, z), (-r, r, z)], [], [(0, 1, 2, 3)])
    obj = bpy.data.objects.new("hs_fence_ground", me)
    hs.link_object(obj)
    return obj


def export(threads, assets=None):
    import numpy as np
    import game_export as G
    if assets:
        G.set_assets(assets)
    hs.reset_scene()
    groups = {v: G.prepared(objs) for v, objs in build_all().items()}
    objects = [o for objs in groups.values() for o in objs]
    ground = _ground()
    G.setup_bake_scene(threads)
    variants = {"fence_wood_" + v: (groups[v], (0.0, ASIDE_M * i, 0.0)) for i, v in enumerate(VARIANTS)}
    report = G.bake_model(objects, objects, ground, "fence_wood", (("fence_wood", 1024, r""),), "fence",
                          np.random.default_rng(3), variants=variants)
    print("fence_wood:", report)


def render(threads, samples):
    """A curved run of twelve bays as the instancer would stand them, variants in a fixed shuffle."""
    import blockout as bo
    scene = hs.reset_scene()
    order = "aabacadaabca"
    radius = 22.0
    made = {}
    for i, v in enumerate(order):
        ang = i * SPACING / radius
        p = Vector((radius * math.sin(ang), radius * (1 - math.cos(ang)), 0.0))
        m = Matrix.Translation(p) @ Matrix.Rotation(ang, 4, "Z")
        if v not in made:
            made[v] = build_bay(scene, v)
            for o in made[v]:
                o.hide_render = o.hide_viewport = True
        for o in made[v]:
            c = o.copy()
            c.matrix_world = m @ o.matrix_world
            scene.collection.objects.link(c)
            c.hide_render = c.hide_viewport = False
    g = _ground()
    g.data.materials.append(bo.ground_material())
    hs.setup_cycles(scene, "preview", samples=samples, resolution=(1280, 720))
    hs.clear_post(scene)
    bo.setup_lighting(scene)
    out = os.path.join(os.environ.get("HOMESTEAD_OUT", os.path.join(HERE, "out")), "renders")
    os.makedirs(out, exist_ok=True)
    paths = []
    for name, loc, tgt, lens in (("fence_wood", (14.0, -5.5, 1.5), (7.0, 1.6, 0.6), 35.0),
                                 ("fence_wood_close", (3.4, -1.6, 1.25), (1.4, 0.2, 0.6), 35.0)):
        cam = bpy.data.objects.new("cam_" + name, bpy.data.cameras.new("cam_" + name))
        scene.collection.objects.link(cam)
        cam.location = loc
        cam.rotation_euler = (Vector(tgt) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
        cam.data.lens = lens
        path = os.path.join(out, name + ".png")
        hs.render(scene, path, camera=cam)
        paths.append(path)
        print("rendered", path)
    print("sheet", hs.contact_sheet(paths, os.path.join(out, "fence_wood_sheet.jpg"), columns=2))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--render", action="store_true")
    ap.add_argument("--export", action="store_true")
    ap.add_argument("--assets")
    ap.add_argument("--samples", type=int, default=96)
    ap.add_argument("--threads", type=int, default=int(os.environ.get("HOMESTEAD_THREADS", "4")))
    args = ap.parse_args(argv)
    if args.render:
        render(args.threads, args.samples)
    if args.export:
        export(args.threads, args.assets)
    return 0


if __name__ == "__main__":
    sys.exit(main())
