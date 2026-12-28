#!/usr/bin/env python3
"""The savanna's rocks as game meshes: granite boulders, rocks and stones from Poly Haven's Namaqualand scans.

    python3 rocks.py [kinds ...] [--render] [--quality draft] [--sheet NAME]

Each kind of ``KINDS`` is a set of variants, each one scanned rock (a scan of several pieces gives a
variant per piece). For every variant this builds:

* three levels of detail by collapsing the scan (40,000 to 110,000 triangles; welded and closed first) to the kind's budget,
* a collider, a coarser copy still, for the kinds big enough to stand against,
* a normal map baked from the full scan onto level 0 (Cycles, tangent space), in the scan's own UV
  layout, so the scan's colour and occlusion/roughness maps are used as they are and the shape lost to
  the triangle budget comes back as shading.

Each piece stands on the origin, its footprint centred. The levels go to ``.cache/rocks/<kind>/`` as
``<variant>_lod<n>.npz`` (glTF axes) with the baked normal maps beside them; ``export.py`` writes them
into the game. ``--render`` puts level 0 of every variant on dry ground by the 2 m pole: the game mesh
with its game textures. Fetch the scans first: ``../homestead/fetch_assets.py --manifest assets.json``.
"""
import argparse
import json
import math
import os
import sys
from dataclasses import dataclass, field

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

SCANS = os.path.abspath(os.path.join(HERE, "..", "homestead", ".cache", "polyhaven", "models"))
OUT = os.path.join(HERE, ".cache", "rocks")
#: edges sharper than this (degrees between the faces) are hard on the game meshes
SHARP_DEG = 60.0


@dataclass
class Kind:
    """One kind of rock: the scans it is made of and what it may cost."""
    about: str
    scans: tuple                  #: Poly Haven ids; a scan of several pieces gives one variant per piece
    lods: tuple                   #: triangles at levels 0, 1, 2
    collider: int = 0             #: triangles of the collider (0: none)
    texture: int = 2048           #: side of its textures, pixels
    pieces: dict = field(default_factory=dict)   #: scan -> which pieces to use (default: all)


#: (Poly Haven's two Namaqualand cliffs are faces scanned from the front only, open behind: no use standing free on a
#: plain, so the heart of a kopje is the large boulders, scaled up.)
KINDS = {
    "boulder_large": Kind("Man-high granite blocks: scaled up two or three times, the heart of a kopje; as they are, the loose blocks about it.",
                          ("namaqualand_boulder_03", "namaqualand_boulder_04"), (2500, 850, 260), 160),
    "boulder": Kind("Knee- to waist-high boulders, rounded, split or blocky: scattered on rocky ground.",
                    ("namaqualand_boulder_02", "namaqualand_boulder_05", "namaqualand_boulder_06"), (1500, 500, 160), 90, 1024),
    "rock": Kind("Rocks half a metre across: on stony ground and among the boulders.",
                 ("namaqualand_boulders_01",), (600, 200, 60), 40, 1024),
    "rock_small": Kind("Rocks a hand-span across, one with quartz in it: scatter in the grass.",
                       ("namaqualand_rocks_01",), (300, 100, 32), 0, 1024),
    "stones": Kind("Fist- to head-sized stones: the ground scatter, too small to collide with.",
                   ("namaqualand_stones_01",), (120, 40, 16), 0, 1024),
}


def piece_name(scan, k, n):
    """'namaqualand_boulder_03' -> 'boulder_03'; a piece of a set gets its letter ('rocks_01_b')."""
    short = scan.replace("namaqualand_", "")
    return short if n == 1 else f"{short}_{'abcdefgh'[k]}"


# ---------------------------------------------------------------------------------------------- building
def _bpy():
    import bpy
    return bpy


def _import(scan):
    """The scan's mesh objects, sorted by name, transforms applied."""
    bpy = _bpy()
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=os.path.join(SCANS, scan, scan + "_2k.gltf"))
    obs = sorted((o for o in bpy.context.scene.objects if o.type == "MESH"), key=lambda o: o.name)
    import bmesh
    for o in obs:
        o.data = o.data.copy()
        o.data.transform(o.matrix_world)
        o.matrix_world.identity()
        o.parent = None
        # glTF splits a vertex wherever its UVs do; weld them, or the collapse tears the surface open along the seams
        bm = bmesh.new()
        bm.from_mesh(o.data)
        bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-5)
        # and close what the scanner never saw (a boulder's underside), or a tilted rock shows a hole at its foot
        caps = bmesh.ops.holes_fill(bm, edges=bm.edges, sides=0)["faces"]
        uv = bm.loops.layers.uv.active
        for f in caps:              # one point of the atlas's padding: nothing baked onto it, rock colour read from it
            for loop in f.loops:
                loop[uv].uv = (0.002, 0.002)
        bm.to_mesh(o.data)
        bm.free()
    return obs


def _triangles(mesh):
    return sum(len(p.vertices) - 2 for p in mesh.polygons)


def _decimated(src, target, name):
    """A new object: ``src`` collapsed to about ``target`` triangles (UVs kept), shaded smooth."""
    bpy = _bpy()
    ob = bpy.data.objects.new(name, src.data.copy())
    bpy.context.scene.collection.objects.link(ob)
    ratio = min(1.0, target / max(1, _triangles(ob.data)))
    mod = ob.modifiers.new("decimate", "DECIMATE")
    mod.decimate_type = "COLLAPSE"
    mod.ratio = ratio
    mod.use_collapse_triangulate = True
    deps = bpy.context.evaluated_depsgraph_get()
    mesh = bpy.data.meshes.new_from_object(ob.evaluated_get(deps))
    ob.modifiers.remove(mod)
    old = ob.data
    ob.data = mesh
    bpy.data.meshes.remove(old)
    mesh.shade_smooth()
    if getattr(mesh, "has_custom_normals", False):
        mesh.normals_split_custom_set([(0.0, 0.0, 0.0)] * len(mesh.loops))    # zero: the automatic (smooth) normal
    # hard edges where the rock has them: a smooth normal across a split face needs a baked normal tilted far over
    # to undo it, which goes black where it overshoots
    mesh.set_sharp_from_angle(angle=math.radians(SHARP_DEG))
    return ob


def _bake_normals(highs, lows, size, path, reach):
    """Bakes the shading normals of ``highs`` (their normal maps included) onto ``lows`` in their UVs."""
    bpy = _bpy()
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = 4
    scene.render.threads_mode = "FIXED"
    scene.render.threads = int(os.environ.get("HOMESTEAD_THREADS", "4"))
    image = bpy.data.images.new("baked_normal", size, size, alpha=False)
    image.colorspace_settings.name = "Non-Color"
    mat = bpy.data.materials.new("bake_target")
    mat.use_nodes = True
    node = mat.node_tree.nodes.new("ShaderNodeTexImage")
    node.image = image
    mat.node_tree.nodes.active = node
    # one object of all the low pieces, so a single bake fills the shared image without margins overwriting
    joined = bpy.data.objects.new("bake_low", bpy.data.meshes.new("bake_low"))
    scene.collection.objects.link(joined)
    import bmesh
    bm = bmesh.new()
    for low in lows:
        bm.from_mesh(low.data)
    bm.to_mesh(joined.data)
    bm.free()
    joined.data.shade_smooth()
    joined.data.materials.append(mat)
    for o in scene.objects:
        o.select_set(False)
    for h in highs:
        h.select_set(True)
    joined.select_set(True)
    bpy.context.view_layer.objects.active = joined
    bpy.ops.object.bake(type="NORMAL", use_selected_to_active=True, cage_extrusion=reach, max_ray_distance=reach * 3.0, normal_space="TANGENT",
                        margin=6, use_clear=True, target="IMAGE_TEXTURES")
    image.filepath_raw = path
    image.file_format = "PNG"
    image.save()
    bpy.data.objects.remove(joined)


def _arrays(ob, offset):
    """Level data in glTF axes (Y up, V down): positions, normals, UVs, triangle indices."""
    mesh = ob.data
    mesh.calc_loop_triangles()
    n_loops = len(mesh.loops)
    co = np.zeros(len(mesh.vertices) * 3)
    mesh.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3) - offset
    vidx = np.zeros(n_loops, dtype=np.int64)
    mesh.loops.foreach_get("vertex_index", vidx)
    nrm = np.zeros(n_loops * 3)
    mesh.corner_normals.foreach_get("vector", nrm)
    nrm = nrm.reshape(-1, 3)
    uv = np.zeros(n_loops * 2)
    mesh.uv_layers.active.data.foreach_get("uv", uv)
    uv = uv.reshape(-1, 2)
    mesh.calc_tangents(uvmap=mesh.uv_layers.active.name)      # MikkTSpace, the frame the normal map was baked in
    tan = np.zeros(n_loops * 3)
    mesh.loops.foreach_get("tangent", tan)
    tan = tan.reshape(-1, 3)
    sign = np.zeros(n_loops)
    mesh.loops.foreach_get("bitangent_sign", sign)
    # one vertex per distinct (position, normal, uv, tangent)
    key = np.concatenate([vidx[:, None].astype(np.float64), np.round(nrm, 4), np.round(uv, 6), np.round(tan, 3), sign[:, None]], axis=1)
    uniq, first, inverse = np.unique(key, axis=0, return_index=True, return_inverse=True)
    tris = np.zeros(len(mesh.loop_triangles) * 3, dtype=np.int64)
    mesh.loop_triangles.foreach_get("loops", tris)
    p = co[vidx[first]]
    n = nrm[first]
    t = uv[first]
    g = tan[first]
    # glTF's TANGENT, in its axes; w as Blender's sign: cross(n, t) * w points up the image (+V in Blender, the
    # map's green), as glTF and the engine read it
    return {"t": np.concatenate([np.stack([g[:, 0], g[:, 2], -g[:, 1]], axis=1), sign[first][:, None]], axis=1).astype(np.float32),
            "p": np.stack([p[:, 0], p[:, 2], -p[:, 1]], axis=1).astype(np.float32),
            "n": np.stack([n[:, 0], n[:, 2], -n[:, 1]], axis=1).astype(np.float32),
            "uv": np.stack([t[:, 0], 1.0 - t[:, 1]], axis=1).astype(np.float32),
            "i": inverse.reshape(-1)[tris].astype(np.uint32)}


def build(kind_name):
    """Builds every variant of one kind into .cache/rocks/<kind>/. Returns its report rows."""
    kind = KINDS[kind_name]
    out = os.path.join(OUT, kind_name)
    os.makedirs(out, exist_ok=True)
    rows = []
    for scan in kind.scans:
        highs = _import(scan)
        use = kind.pieces.get(scan, range(len(highs)))
        highs = [highs[k] for k in use]
        size = max(max(h.dimensions) for h in highs)
        lows = [[_decimated(h, kind.lods[0], f"{h.name}_lod0")] for h in highs]
        # the normal map, from the full scan onto level 0, in place (the pieces as the scan laid them out)
        _bake_normals(highs, [l[0] for l in lows], kind.texture, os.path.join(out, f"{scan}_normal.png"), max(0.004, 0.02 * size))
        for k, (h, levels) in enumerate(zip(highs, lows)):
            for lvl in (1, 2):
                levels.append(_decimated(levels[0], kind.lods[lvl], f"{h.name}_lod{lvl}"))
            if kind.collider:
                levels.append(_decimated(levels[0], kind.collider, f"{h.name}_col"))
            # stand the piece on the origin: footprint centred, lowest point at 0
            pts = np.array([v.co[:] for v in levels[0].data.vertices])
            lo, hi = pts.min(axis=0), pts.max(axis=0)
            offset = np.array([(lo[0] + hi[0]) * 0.5, (lo[1] + hi[1]) * 0.5, lo[2]])
            name = piece_name(scan, k, len(highs))
            counts = []
            for lvl, ob in enumerate(levels):
                arr = _arrays(ob, offset)
                tag = "col" if lvl == 3 else f"lod{lvl}"
                np.savez_compressed(os.path.join(out, f"{name}_{tag}.npz"), **arr)
                counts.append(len(arr["i"]) // 3)
            rows.append({"variant": name, "scan": scan, "triangles": counts[:3], "collider": counts[3] if kind.collider else 0,
                         "size": [round(float(x), 2) for x in (hi - lo)], "scan_triangles": _triangles(h.data)})
            print(f"{kind_name:13s} {name:14s} {counts[0]:5d} / {counts[1]:4d} / {counts[2]:3d} triangles"
                  + (f", collider {counts[3]}" if kind.collider else "") + f", {hi[0]-lo[0]:.2f} x {hi[1]-lo[1]:.2f} x {hi[2]-lo[2]:.2f} m"
                  f" (scan {_triangles(h.data)})", flush=True)
    with open(os.path.join(out, "report.json"), "w") as f:
        json.dump(rows, f, indent=1)
    return rows


# ------------------------------------------------------------------------------------------------- look-dev
def scan_maps(scan):
    """The scan's colour and occlusion/roughness/metal maps (2k)."""
    t = os.path.join(SCANS, scan, "textures", scan)
    return t + "_diff_2k.jpg", t + "_arm_2k.jpg"


def _rock_material(name, scan, normal_path):
    bpy = _bpy()
    diff, arm = scan_maps(scan)
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    bsdf = nt.nodes["Principled BSDF"]
    a = nt.nodes.new("ShaderNodeTexImage")
    a.image = bpy.data.images.load(diff)
    nt.links.new(a.outputs["Color"], bsdf.inputs["Base Color"])
    r = nt.nodes.new("ShaderNodeTexImage")
    r.image = bpy.data.images.load(arm)
    r.image.colorspace_settings.name = "Non-Color"
    sep = nt.nodes.new("ShaderNodeSeparateColor")
    nt.links.new(r.outputs["Color"], sep.inputs["Color"])
    nt.links.new(sep.outputs["Green"], bsdf.inputs["Roughness"])
    n = nt.nodes.new("ShaderNodeTexImage")
    n.image = bpy.data.images.load(normal_path)
    n.image.colorspace_settings.name = "Non-Color"
    nm = nt.nodes.new("ShaderNodeNormalMap")
    nt.links.new(n.outputs["Color"], nm.inputs["Color"])
    nt.links.new(nm.outputs["Normal"], bsdf.inputs["Normal"])
    return mat


def _object(path, name, mat):
    """A Blender object from a saved level (back to Blender's axes)."""
    bpy = _bpy()
    d = np.load(path)
    p = d["p"].astype(np.float64)
    verts = np.stack([p[:, 0], -p[:, 2], p[:, 1]], axis=1)
    tris = d["i"].reshape(-1, 3)
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts.tolist(), [], tris.tolist())
    uv = mesh.uv_layers.new(name="UVMap")
    loop_uv = d["uv"][tris.reshape(-1)]
    uv.data.foreach_set("uv", np.stack([loop_uv[:, 0], 1.0 - loop_uv[:, 1]], axis=1).reshape(-1))
    n = d["n"][tris.reshape(-1)]
    mesh.normals_split_custom_set(np.stack([n[:, 0], -n[:, 2], n[:, 1]], axis=1).tolist())
    mesh.materials.append(mat)
    ob = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(ob)
    return ob


def render_kind(kind_name, quality, size):
    """All variants of a kind at level 0 in a row by the 2 m pole; returns the image path."""
    import shots
    import common as hs
    from lookdev import pole
    kind = KINDS[kind_name]
    folder = os.path.join(OUT, kind_name)
    with open(os.path.join(folder, "report.json")) as f:
        rows = json.load(f)
    scene = shots.stage(False)
    mats = {s: _rock_material(f"rock_{s}", s, os.path.join(folder, f"{s}_normal.png")) for s in kind.scans}
    gap = max(r["size"][0] for r in rows) * 0.25 + 0.1
    width = sum(r["size"][0] for r in rows) + gap * (len(rows) - 1)
    x = -width * 0.5
    tall = max(r["size"][2] for r in rows)
    for r in rows:
        ob = _object(os.path.join(folder, f"{r['variant']}_lod0.npz"), r["variant"], mats[r["scan"]])
        ob.location = (x + r["size"][0] * 0.5, 0.0, 0.0)
        x += r["size"][0] + gap
    p = pole()
    p.location = (width * 0.5 + 0.35, -0.6, 0.0)
    hs.setup_cycles(scene, quality, resolution=(size, size))
    reach = max(width * 0.6 + 0.3, tall, 0.6)
    dist = reach * 2.5 + 0.5
    eye = max(0.5, tall * 0.9) + 0.25 * reach
    hs.add_camera(scene, location=(dist * math.cos(math.radians(-70)), dist * math.sin(math.radians(-70)), eye), target=(0.0, 0.0, tall * 0.4),
                  focal_mm=50.0)
    path = os.path.join(shots.OUT, f"rocks_{kind_name}.png")
    hs.render(scene, path)
    tri = " / ".join(str(r["triangles"][0]) for r in rows)
    shots.label(path, f"{kind_name}  ({len(rows)} variants)   {tri} tris at level 0", size)
    print(f"rendered {kind_name} -> {path}", flush=True)
    return path


def render_levels(kind_name, variant, quality, size):
    """One variant at its three levels side by side, to judge what each level loses; returns the image path."""
    import shots
    import common as hs
    from lookdev import pole
    folder = os.path.join(OUT, kind_name)
    with open(os.path.join(folder, "report.json")) as f:
        row = next(r for r in json.load(f) if r["variant"] == variant)
    scene = shots.stage(False)
    mat = _rock_material(f"rock_{row['scan']}", row["scan"], os.path.join(folder, f"{row['scan']}_normal.png"))
    w, tall = row["size"][0], row["size"][2]
    gap = w * 0.2
    for lvl in range(3):
        ob = _object(os.path.join(folder, f"{variant}_lod{lvl}.npz"), f"{variant}_{lvl}", mat)
        ob.location = ((lvl - 1) * (w + gap), 0.0, 0.0)
    p = pole()
    p.location = (1.5 * w + gap + 0.35, -0.6, 0.0)
    hs.setup_cycles(scene, quality, resolution=(size, size))
    reach = 1.5 * w + gap + 0.3
    dist = reach * 3.1 + 0.5
    hs.add_camera(scene, location=(dist * math.cos(math.radians(-70)), dist * math.sin(math.radians(-70)), tall * 0.9 + 0.25 * reach),
                  target=(0.0, 0.0, tall * 0.4), focal_mm=50.0)
    path = os.path.join(shots.OUT, f"rocks_{variant}_levels.png")
    hs.render(scene, path)
    shots.label(path, f"{variant} at levels 0 / 1 / 2:  " + " / ".join(str(t) for t in row["triangles"]) + " tris", size)
    print(f"rendered {variant} levels -> {path}", flush=True)
    return path


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("kinds", nargs="*", help="kinds to build (default: all)")
    ap.add_argument("--render", action="store_true", help="also render each kind")
    ap.add_argument("--render-only", action="store_true", help="render what was built, build nothing")
    ap.add_argument("--quality", default="preview")
    ap.add_argument("--size", type=int, default=800)
    ap.add_argument("--sheet", default=None, help="tile the renders into this file (no extension) in .cache/renders")
    args = ap.parse_args(argv)
    names = args.kinds or list(KINDS)
    if not args.render_only:
        for name in names:
            build(name)
    if args.render or args.render_only:
        paths = [render_kind(n, args.quality, args.size) for n in names]
        if args.sheet and len(paths) % 3:      # fill the sheet's last row with what the levels lose
            paths.append(render_levels("boulder_large", "boulder_04", args.quality, args.size))
        if args.sheet:
            import shots
            from PIL import Image
            cols = min(3, len(paths))
            rows = (len(paths) + cols - 1) // cols
            sheet = Image.new("RGB", (cols * args.size, rows * args.size))
            for k, p in enumerate(paths):
                sheet.paste(Image.open(p).convert("RGB"), ((k % cols) * args.size, (k // cols) * args.size))
            sheet.save(os.path.join(shots.OUT, args.sheet + ".jpg"), quality=90)
    return 0


if __name__ == "__main__":
    sys.exit(main())
