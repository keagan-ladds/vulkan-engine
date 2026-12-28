"""Bake the militia outpost into game models, the way the homestead's parts are baked.

Builds the detailed look-dev (outpost.py), splits it into parts by what built each object, and
hands a part to the homestead's baker (homestead/game_export.bake_model): UVs, atlases of colour,
roughness / metallic, normal and baked occlusion, three levels of detail, a collision mesh from
the part's blockout boxes. Writes into ``sandbox/assets``:

    models/militia/<part>.gltf (+ .bin, .json report), models/militia/tex/*, materials/militia/*.material

    HOMESTEAD_THREADS=4 python3 game_models.py --part tower [--scale 0.5] [--assets DIR]
    HOMESTEAD_THREADS=4 python3 game_models.py --part all

The models stand in the look-dev's axes (x east, y north, z up; the glTF turns them to y up) about
the layout origin; game_outpost.py places them all under one object.

The patrol vehicle is two models of its own, built alone at the origin in the engine's vehicle frame
(front towards -z, the ground under the tyres at y 0, midway between the axles) for ve::Vehicle:
``jeep_body`` (without its road wheels) and ``jeep_wheel`` (one wheel at the origin, its axle along
x, outer face towards +x; its occlusion baked alone, so it can spin and steer).
"""
from __future__ import annotations

import argparse
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
HOMESTEAD = os.path.join(os.path.dirname(HERE), "homestead")
for p in (HERE, HOMESTEAD):
    if p not in sys.path:
        sys.path.insert(0, p)

import bpy  # noqa: E402
import bmesh  # noqa: E402,F401  (after bpy)
import numpy as np  # noqa: E402

import common as hs  # noqa: E402
import game_export as G  # noqa: E402  (the homestead's)
import roof as rf  # noqa: E402
import blueprint as M  # noqa: E402
import bags  # noqa: E402
import paint  # noqa: E402
import outpost as op  # noqa: E402

# part -> (atlas size, whether the player collides with it)
PARTS = {
    "guard_post": (4096, True),
    "gate": (2048, True),
    "tower": (4096, True),
    "store": (2048, True),
    "utility": (4096, True),
    "garage": (4096, True),
    "fence": (2048, False),
}
VEHICLE = {"jeep_body": 2048, "jeep_wheel": 512}   # part -> atlas size
BLOCKOUT = {"guard_post": "build_guard_post", "gate": "build_gate", "tower": "build_tower", "store": "build_store",
            "utility": "build_utility", "garage": "build_garage"}


def build_parts():
    """Build the detailed outpost; returns ({part: [objects]}, ground object)."""
    import compound
    import fence
    import jeep
    scene = hs.reset_scene()
    B = op.MB(scene)
    R = op.roof_builder(scene)
    plans = op._plans()
    spills = bags.spill_heights(plans["walls"] + plans["baffle"])
    parts = {}

    def step(name, fn):
        before = set(bpy.data.objects)
        fn()
        parts.setdefault(name, []).extend(o for o in bpy.data.objects if o not in before)
    with hs.quiet_output():
        step("ground", lambda: op.build_ground(B, spills))
        step("guard_post", lambda: op.build_guard_post(B, R, plans))
        step("gate", lambda: (op.build_gate(B, paint.sign_image()), op.build_chicane(B)))
        step("tower", lambda: op.build_tower(B, R, paint.emblem_image()))
        step("store", lambda: compound.build_store(B, R))
        step("utility", lambda: compound.build_utility(B, R))
        step("garage", lambda: compound.build_garage(B, R))
        step("fence", lambda: fence.build(B))
        j = M.JEEP
        step("jeep", lambda: jeep.build_detailed(B, j.centre[0], j.centre[1], j.yaw_deg, op.base_ground))
        step("fixings", lambda: (B.finish_fixings(), rf.build_nails(R)))
    ground = bpy.data.objects[op.PREFIX + "ground"]
    for o in parts.pop("ground"):                         # the terrain and its scatter: the engine has its own
        if o is not ground:
            bpy.data.objects.remove(o)
    fixings = parts.pop("fixings")
    for name in parts:
        parts[name] = G.prepared(parts[name])
    split_fixings(G.prepared(fixings), parts)
    return parts, ground


def _boxes(objs):
    out = []
    for o in objs:
        n = len(o.data.vertices)
        if not n:
            continue
        co = np.empty(n * 3, np.float32)
        o.data.vertices.foreach_get("co", co)
        co = co.reshape(-1, 3) @ np.array(o.matrix_world.to_3x3()).T + np.array(o.matrix_world.translation)
        if len(co):
            out.append(np.concatenate([co.min(0), co.max(0)]))
    return np.array(out)


def split_fixings(fixings, parts):
    """Nails, bolts and wire were joined across the whole outpost: hand each face to the part whose
    objects lie nearest it."""
    names = list(parts)
    boxes = {n: _boxes(parts[n]) for n in names}
    for obj in fixings:
        me = obj.data
        cen = np.empty(len(me.polygons) * 3, np.float32)
        me.polygons.foreach_get("center", cen)
        cen = cen.reshape(-1, 3) @ np.array(obj.matrix_world.to_3x3()).T + np.array(obj.matrix_world.translation)
        best = np.full(len(cen), 1e9)
        owner = np.zeros(len(cen), np.int32)
        for k, n in enumerate(names):
            b = boxes[n]
            if not len(b):
                continue
            for i in range(0, len(cen), 20000):
                c = cen[i:i + 20000, None, :]
                d = np.linalg.norm(np.maximum(np.maximum(b[None, :, :3] - c, c - b[None, :, 3:]), 0.0), axis=2).min(1)
                sel = d < best[i:i + 20000]
                best[i:i + 20000][sel] = d[sel]
                owner[i:i + 20000][sel] = k
        for k, n in enumerate(names):
            idx = np.nonzero(owner == k)[0]
            if not len(idx):
                continue
            part = obj.copy()
            part.data = me.copy()
            part.name = "%s_%s" % (obj.name, n)
            hs.link_object(part)
            bm = bmesh.new()
            bm.from_mesh(part.data)
            bm.faces.ensure_lookup_table()
            keep = set(idx.tolist())
            bmesh.ops.delete(bm, geom=[f for i, f in enumerate(bm.faces) if i not in keep], context="FACES")
            bm.to_mesh(part.data)
            bm.free()
            parts[n].append(part)
        bpy.data.objects.remove(obj)


def collider(part):
    """The part's blockout boxes (outpost_blockout.py) joined as ``<part>_COL``."""
    def make(model):
        if part in BLOCKOUT:
            import outpost_blockout as ob
            with hs.quiet_output():
                boxes = [o for o in getattr(ob, BLOCKOUT[part])() if o is not None and o.type == "MESH"]
        else:
            return None
        for o in boxes:
            if o.modifiers:
                hs.apply_modifiers(o, keep_adaptive_subdivision=False)
        base = bpy.data.objects.new(model + "_COL", bpy.data.meshes.new(model + "_COL"))
        hs.link_object(base)
        G.select_only(boxes + [base], base)
        bpy.ops.object.join()
        base.data.materials.clear()
        while base.data.uv_layers:
            base.data.uv_layers.remove(base.data.uv_layers[0])
        return base
    return make


def export(part, scale, threads):
    t0 = time.time()
    parts, ground = build_parts()
    G.log("built the outpost in %.0f s: %s" % (time.time() - t0, ", ".join("%s %d" % (p, len(o)) for p, o in parts.items())))
    G.setup_bake_scene(threads)
    all_objects = [o for objs in parts.values() for o in objs]
    size, solid = PARTS[part]
    return G.bake_model(parts[part], all_objects, ground, part, ((part, size * scale, r""),), "militia_" + part,
                        np.random.default_rng(11), scale=1.0, collider_fn=collider(part) if solid else None,
                        material_prefix="militia_")


def export_vehicle(part, scale, threads):
    """``jeep_body`` or ``jeep_wheel``: the vehicle built alone (jeep.build_vehicle), no collider (the
    game gives the chassis a box and the wheels are ray cast by ve::Vehicle)."""
    import jeep
    scene = hs.reset_scene()
    B = op.MB(scene)
    with hs.quiet_output():
        body, wheel, centre = jeep.build_vehicle(B)
    bm = bmesh.new()                                    # (the baker wants a ground; it is hidden for the occlusion)
    bmesh.ops.create_grid(bm, x_segments=1, y_segments=1, size=6.0)
    ground = hs.object_from_bmesh(op.PREFIX + "vehicle_ground", bm, B.coll)
    body, wheel = G.prepared(body), G.prepared(wheel)
    G.setup_bake_scene(threads)
    rng = np.random.default_rng(11)
    if part == "jeep_body":                             # the wheels shade the arches
        return G.bake_model(body, body + wheel, ground, part, ((part, VEHICLE[part] * scale, r""),), "militia_" + part, rng,
                            material_prefix="militia_")
    return G.bake_model(wheel, wheel, ground, part, ((part, VEHICLE[part] * scale, r""),), "militia_" + part, rng,
                        variants={part: (wheel, centre)}, material_prefix="militia_")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--part", required=True, choices=tuple(PARTS) + tuple(VEHICLE) + ("all",))
    ap.add_argument("--scale", type=float, default=1.0, help="atlas size factor (0.5 = half size, for quick tests)")
    ap.add_argument("--threads", type=int, default=int(os.environ.get("HOMESTEAD_THREADS", "0")) or os.cpu_count() or 4)
    ap.add_argument("--assets", metavar="DIR", help="write into this assets folder instead of sandbox/assets")
    args = ap.parse_args(argv)
    if args.part == "all":                    # one process a part: a bake leaves the scene changed
        for part in tuple(PARTS) + tuple(VEHICLE):
            cmd = [sys.executable, os.path.abspath(__file__), "--part", part, "--scale", str(args.scale), "--threads", str(args.threads)]
            subprocess.run(cmd + (["--assets", args.assets] if args.assets else []), check=True)
        return 0
    G.set_assets(args.assets or G.ASSETS, "militia")
    (export_vehicle if args.part in VEHICLE else export)(args.part, args.scale, args.threads)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
