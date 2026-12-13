"""Showcase assets: photoscanned CC0 models from Poly Haven, made engine-ready.

    pip install bpy numpy pillow
    python3 tools/blender/showcase/make_assets.py [--cache <dir>] [--only name,name]

For every entry of ASSETS it downloads the model's glTF (2K textures) once
into the cache (default ~/.cache/showcase_assets), and writes to
sandbox/assets/models/showcase/:

    <name>.gltf + .bin      <name>_LOD0 / _LOD1 / _LOD2 and <name>_COL nodes
                            (levels of detail and the collision mesh of a
                            placed model: docs/03-conventions.md)
    <name>_<part>_albedo.jpg / _normal.jpg / _orm.jpg
                            the scan's own textures (glTF packing: R = ambient
                            occlusion, G = roughness, B = metal), 2K for
                            anything over 1.5 m and the props seen close up,
                            1K for the rest (the ORM map at half that); a PNG where the
                            colour has an alpha channel (leaves)
    assets.json             per model: triangles per level, size, source

and a prefab per model in sandbox/assets/prefabs/showcase/. The glTF's own
materials are used as they are (no .material files): the engine reads the
texture type from the file name's suffix.

Scans come at 2 000 to 1 400 000 triangles. LOD0 is the scan decimated to its
`tris` budget (untouched when under it), LOD1 and LOD2 are further collapses;
the collision mesh is the convex hull, or a box for flat things.

All models are CC0 (https://polyhaven.com/license): see CREDITS in assets.json.
"""

import argparse
import json
import os
import random
import shutil
import sys
import urllib.request

import bpy
import bmesh
from PIL import Image

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
ASSETS_DIR = os.path.join(ROOT, "sandbox", "assets")
MODELS = os.path.join(ASSETS_DIR, "models", "showcase")
PREFABS = os.path.join(ASSETS_DIR, "prefabs", "showcase")
API = "https://api.polyhaven.com/files/"
AGENT = {"User-Agent": "showcase-assets"}

# name: (kind, LOD0 triangle budget, options)
#   kind: "rock", "plant", "prop" (prefab folder in the editor, collision: plants get a trunk-sized hull)
#   options: "variants": True, or the ones to keep: the scan is several plants / rocks side by side, each becomes
#            <name>_<variant> (the budget is for each);  "col": "hull" (default) | "box" | "none";  "lods": (LOD1, LOD2) fractions of LOD0
#            "scale": factor on the scan's size;  "tex": texture size override;  "screen": (LOD0->1, LOD1->2) switch sizes
ASSETS = {
    # --- Namaqualand: granite, quiver trees, scrub ------------------------------
    "namaqualand_boulder_02": ("rock", 24000, {}),
    "namaqualand_boulder_03": ("rock", 24000, {}),
    "namaqualand_boulder_04": ("rock", 24000, {}),
    "namaqualand_boulder_05": ("rock", 12000, {}),
    "namaqualand_boulder_06": ("rock", 12000, {}),
    "namaqualand_boulders_01": ("rock", 5000, {"variants": True}),
    "namaqualand_cliff_01": ("rock", 45000, {"tex": 4096, "double": True}),
    "namaqualand_cliff_02": ("rock", 70000, {"tex": 4096, "double": True}),
    "namaqualand_rocks_01": ("rock", 2500, {"variants": True, "col": "none"}),
    "namaqualand_stones_01": ("rock", 1500, {"variants": True, "col": "none"}),
    "searsia_lucida": ("plant", 32000, {"variants": ("a", "d", "f"), "col": "none", "tex": 2048}),
    "didelta_spinosa": ("plant", 20000, {"variants": True, "col": "none", "tex": 2048}),
    # --- Props --------------------------------------------------------------------
    "Barrel_01": ("prop", 3000, {"tex": 2048}),
    "Barrel_02": ("prop", 3000, {"tex": 2048}),
    "barrel_03": ("prop", 3000, {"tex": 2048}),
    "old_tyre": ("prop", 3000, {}),
    "rusted_wheel_rim_01": ("prop", 6000, {}),
    "metal_jerrycan": ("prop", 6000, {}),
    "plastic_jerrycan": ("prop", 5000, {}),
    "wooden_crate_01": ("prop", 6600, {"tex": 2048}),
    "wooden_crate_02": ("prop", 5200, {"tex": 2048}),
    "old_military_crate": ("prop", 6000, {"variants": True, "tex": 2048}),
    "wooden_military_crate": ("prop", 8000, {}),
    "ammo_box": ("prop", 3000, {}),
    "portable_generator": ("prop", 20000, {"tex": 2048}),
    "old_military_compressor": ("prop", 30000, {"centre": True}),  # (modelled 4 m from its origin)
    "propane_tank": ("prop", 5300, {}),
    "small_lpg_tank": ("prop", 6000, {}),
    "covered_car": ("prop", 12600, {}),
    "concrete_road_barrier": ("prop", 8000, {}),
    "barrel_stove": ("prop", 8000, {"tex": 2048}),
    "plastic_monobloc_chair_01": ("prop", 3400, {}),
    "WoodenTable_03": ("prop", 2300, {"tex": 2048}),
    "wooden_stool_01": ("prop", 5000, {}),
    "steel_frame_shelves_01": ("prop", 4400, {"scale": 0.1}),  # (modelled ten times too big)
    "metal_tool_chest": ("prop", 9000, {}),
    "metal_toolbox": ("prop", 7000, {}),
    "wooden_ladder": ("prop", 6000, {}),
    "hand_truck": ("prop", 9000, {}),
    "plastic_crate_03": ("prop", 8000, {}),
    "cardboard_box_01": ("prop", 5000, {}),
    "oil_tin": ("prop", 2900, {}),
    "wooden_bucket_01": ("prop", 5200, {}),
    "industrial_pastic_container": ("prop", 7200, {}),
    "utility_box_01": ("prop", 4500, {}),
    "security_light": ("prop", 4700, {"col": "none"}),
    "caged_hanging_light": ("prop", 9000, {"col": "none"}),
}

LOD_FRACTIONS = (0.3, 0.07)


def fetch(url, path):
    if os.path.isfile(path) and os.path.getsize(path) > 0:
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    request = urllib.request.Request(url, headers=AGENT)
    with urllib.request.urlopen(request, timeout=120) as response, open(path + ".part", "wb") as f:
        shutil.copyfileobj(response, f)
    os.replace(path + ".part", path)


def download(name, cache):
    """The model's 2K glTF with its buffers and textures, in its own cache folder. Returns the .gltf path."""
    folder = os.path.join(cache, name)
    listing = os.path.join(folder, "files.json")
    fetch(API + name, listing)
    with open(listing) as f:
        files = json.load(f)
    entry = files["gltf"]["2k"]["gltf"]
    path = os.path.join(folder, os.path.basename(entry["url"]))
    fetch(entry["url"], path)
    for relative, part in entry.get("include", {}).items():
        fetch(part["url"], os.path.join(folder, *relative.split("/")))
    return path


def triangles(obj):
    return sum(len(p.vertices) - 2 for p in obj.data.polygons)


def thin(obj, keep, seed):
    """Deletes whole loose parts (leaves, twigs, pebbles) at random until about `keep` of the triangles are left:
    what a plant made of thousands of small closed shapes needs, which edge collapse can't reduce further."""
    bm = bmesh.new()
    bm.from_mesh(obj.data)
    bm.verts.ensure_lookup_table()
    rng = random.Random(seed)
    seen = [False] * len(bm.verts)
    doomed = []
    for start in bm.verts:
        if seen[start.index]:
            continue
        island, stack = [], [start]
        seen[start.index] = True
        while stack:
            v = stack.pop()
            island.append(v)
            for e in v.link_edges:
                o = e.other_vert(v)
                if not seen[o.index]:
                    seen[o.index] = True
                    stack.append(o)
        # (Big parts stay: a trunk or a main branch, without which the rest would float.)
        if len(island) < 0.02 * len(bm.verts) and rng.random() > keep:
            doomed.extend(island)
    bmesh.ops.delete(bm, geom=doomed, context="VERTS")
    bm.to_mesh(obj.data)
    bm.free()


def decimated(source, name, ratio, coll, plant=False):
    obj = source.copy()
    obj.data = source.data.copy()
    obj.name = obj.data.name = name
    coll.objects.link(obj)
    if ratio < 0.999:
        target = triangles(source) * ratio
        if plant:
            # Leaves are small separate shapes: edge collapse far below their triangle count tears them into
            # shards. So whole leaves and twigs go first (thin), and collapse only tidies what is left.
            thin(obj, min(1.0, ratio / 0.7), len(name))
            ratio = min(1.0, max(target / max(triangles(obj), 1), 0.6))
        mod = obj.modifiers.new("Decimate", "DECIMATE")
        mod.ratio = ratio
        mod.use_collapse_triangulate = True
        bpy.context.view_layer.objects.active = obj
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        bpy.ops.object.modifier_apply(modifier=mod.name)
        # (Plants only: a rock or a crate that collapse couldn't bring to the budget keeps its triangles;
        # deleting loose parts there takes away pieces of the model.)
        if plant and triangles(obj) > target * 1.25:
            thin(obj, target / triangles(obj), len(name))
    return obj


def collision(source, name, mode, kind, coll):
    """A convex hull of the model (of its lowest third for plants: the trunk), or its bounding box."""
    mesh = bpy.data.meshes.new(name)
    bm = bmesh.new()
    bm.from_mesh(source.data)
    if kind == "plant":
        zs = [v.co.z for v in bm.verts]
        cut = min(zs) + (max(zs) - min(zs)) * 0.35
        xs = sorted(abs(v.co.x) for v in bm.verts if v.co.z < cut)
        ys = sorted(abs(v.co.y) for v in bm.verts if v.co.z < cut)
        # The trunk: the middle of the low part, as a box up to two thirds of the height.
        rx, ry = xs[len(xs) // 2] * 1.2, ys[len(ys) // 2] * 1.2
        bm.clear()
        bmesh.ops.create_cube(bm, size=1.0)
        top = min(zs) + (max(zs) - min(zs)) * 0.66
        for v in bm.verts:
            v.co = (v.co.x * 2 * rx, v.co.y * 2 * ry, min(zs) if v.co.z < 0 else top)
    elif mode == "box":
        lo = [min(v.co[i] for v in bm.verts) for i in range(3)]
        hi = [max(v.co[i] for v in bm.verts) for i in range(3)]
        bm.clear()
        bmesh.ops.create_cube(bm, size=1.0)
        for v in bm.verts:
            v.co = tuple(lo[i] if v.co[i] < 0 else hi[i] for i in range(3))
    else:
        hull = bmesh.ops.convex_hull(bm, input=bm.verts)
        keep = {e for e in hull["geom"] if isinstance(e, bmesh.types.BMVert)}
        bmesh.ops.delete(bm, geom=[v for v in bm.verts if v not in keep], context="VERTS")
    bmesh.ops.triangulate(bm, faces=bm.faces)
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    coll.objects.link(obj)
    if mode != "box" and kind != "plant" and len(mesh.polygons) > 96:
        mod = obj.modifiers.new("Decimate", "DECIMATE")
        mod.ratio = 96 / len(mesh.polygons)
        bpy.context.view_layer.objects.active = obj
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        bpy.ops.object.modifier_apply(modifier=mod.name)
        # Collapsing can leave the hull slightly concave: hull it again.
        bm = bmesh.new()
        bm.from_mesh(obj.data)
        hull = bmesh.ops.convex_hull(bm, input=bm.verts)
        keep = {e for e in hull["geom"] if isinstance(e, bmesh.types.BMVert)}
        bmesh.ops.delete(bm, geom=[v for v in bm.verts if v not in keep], context="VERTS")
        bmesh.ops.triangulate(bm, faces=bm.faces)
        bm.to_mesh(obj.data)
        bm.free()
    obj.data.materials.clear()
    return obj


def texture_kind(uri):
    base = os.path.basename(uri).lower()
    for key, kind in (("_nor_gl", "normal"), ("_nor", "normal"), ("_arm", "orm"), ("_rough", "orm"), ("_metal", "orm"), ("_diff", "albedo"),
                      ("_col", "albedo")):
        if key in base:
            return kind
    return "albedo"


def write_textures(name, gltf_path, source_dir, size, kind, double=False):
    """Re-encodes the exported glTF's images at `size` under engine-style names and points the file at them."""
    with open(gltf_path) as f:
        gltf = json.load(f)
    seen = {}
    for image in gltf.get("images", []):
        uri = urllib.request.unquote(image["uri"])
        src = os.path.join(os.path.dirname(gltf_path), uri)
        if not os.path.isfile(src):
            src = os.path.join(source_dir, "textures", os.path.basename(uri))
        tex = texture_kind(uri)
        part = os.path.basename(uri).lower()
        part = part[len(name.lower()):] if part.startswith(name.lower()) else "_" + part
        for cut in ("_diff", "_nor_gl", "_nor", "_arm", "_rough", "_metal", "_col"):
            if cut in part:
                part = part[:part.index(cut)]
                break
        part = part.strip("_")
        img = Image.open(src)
        alpha = tex == "albedo" and img.mode in ("RGBA", "LA", "P") and img.convert("RGBA").getextrema()[3][0] < 250
        img = img.convert("RGBA" if alpha else "RGB")
        target = size // 2 if tex == "orm" else size
        if max(img.size) > target:
            img = img.resize((target, target), Image.LANCZOS)
        out = f"{name}_{part + '_' if part else ''}{tex}.{'png' if alpha else 'jpg'}"
        if out not in seen:
            if alpha:
                img.save(os.path.join(MODELS, out), optimize=True)
            else:
                img.save(os.path.join(MODELS, out), quality={"albedo": 88, "normal": 80, "orm": 82}[tex], optimize=True, subsampling=0 if tex == "normal" else 2)
            seen[out] = True
        image["uri"] = out
        image.pop("name", None)
        if os.path.dirname(os.path.abspath(src)) == os.path.abspath(MODELS) and os.path.basename(src) != out:
            os.remove(src)
    # The scans are solid geometry with opaque colour maps, whatever their materials say: no blending, and
    # back faces only where thin leaves need them.
    for material in gltf.get("materials", []):
        material.pop("alphaMode", None)
        material.pop("alphaCutoff", None)
        if double:
            material["doubleSided"] = True  # an open shell (a scanned cliff face): its back is seen too
        elif kind != "plant":
            material.pop("doubleSided", None)
    with open(gltf_path, "w") as f:
        json.dump(gltf, f, separators=(",", ":"))
    return sorted(seen)


def write_prefab(name, kind):
    os.makedirs(PREFABS, exist_ok=True)
    component = {"type": "ModelInstance", "enabled": True, "fields": {"path": f"models/showcase/{name}.gltf", "staticColliders": True}}
    prefab = {"version": 1,
              "object": {"type": "GameObject", "name": name.replace("_", " ").capitalize(), "active": True, "position": [0, 0, 0],
                         "rotation": [0, 0, 0, 1], "scale": [1, 1, 1], "components": [component]},
              "icon": {"size": 192, "yaw": 35.0, "pitch": 20.0}}
    with open(os.path.join(PREFABS, f"{name}.prefab"), "w") as f:
        json.dump(prefab, f, indent=2)
        f.write("\n")


def variant_key(obj_name):
    """'searsia_lucida_c_LOD0' -> 'c', 'old_military_crate_lid_b' -> 'b': the variant a scan's object belongs to."""
    tokens = obj_name.split(".")[0].split("_")
    if tokens[-1].upper().startswith("LOD"):
        tokens.pop()
    return tokens[-1].lower()


def process(name, cache):
    """One Poly Haven asset: one model, or with "variants" one per plant / rock / crate the scan holds side by side."""
    kind, budget, opt = ASSETS[name]
    source = download(name, cache)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=source)
    bpy.context.view_layer.update()
    meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    groups = {"": meshes}
    if opt.get("variants"):
        groups = {}
        for o in meshes:
            if o.data.users > 1:  # instanced parts: each needs its own mesh to be joined and decimated
                o.data = o.data.copy()
            groups.setdefault(variant_key(o.name), []).append(o)
        if isinstance(opt["variants"], (list, tuple)):
            groups = {k: v for k, v in groups.items() if k in opt["variants"]}
    results = {}
    for key in sorted(groups):
        out = f"{name}_{key}" if key else name
        results[out] = process_group(out, name, groups[key], kind, budget, opt, source, recentre=bool(key) or bool(opt.get("centre")))
    return results


def process_group(name, asset, meshes, kind, budget, opt, source, recentre):
    bpy.ops.object.select_all(action="DESELECT")
    for o in meshes:
        o.select_set(True)
    bpy.context.view_layer.objects.active = meshes[0]
    if len(meshes) > 1:
        bpy.ops.object.join()
    base = bpy.context.view_layer.objects.active
    if base.data.shape_keys:
        base.shape_key_clear()
    # Out of its parents, transform applied: the model's own origin stays where the scan put it (on the ground).
    world = base.matrix_world.copy()
    base.parent = None
    base.matrix_world = world
    s = opt.get("scale", 1.0)
    base.scale = (base.scale[0] * s, base.scale[1] * s, base.scale[2] * s)
    base.location = base.location * s
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    if recentre:  # a variant from a row of them: its own middle over the origin
        xs = [v.co.x for v in base.data.vertices]
        ys = [v.co.y for v in base.data.vertices]
        cx, cy = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2
        for v in base.data.vertices:
            v.co.x -= cx
            v.co.y -= cy
    coll = bpy.context.scene.collection
    full = triangles(base)
    fractions = opt.get("lods", (0.5, 0.2) if kind == "plant" else LOD_FRACTIONS)
    lod0_ratio = min(1.0, budget / full)
    plant = kind == "plant"
    objects = [decimated(base, f"{name}_LOD0", lod0_ratio, coll, plant)]
    objects.append(decimated(base, f"{name}_LOD1", lod0_ratio * fractions[0], coll, plant))
    objects.append(decimated(base, f"{name}_LOD2", max(lod0_ratio * fractions[1], min(1.0, 60 / full)), coll, plant))
    if "screen" in opt:
        objects[0]["lodScreenSize"], objects[1]["lodScreenSize"] = opt["screen"]
    elif kind == "prop" and max(base.dimensions) < 1.0:
        objects[0]["lodScreenSize"], objects[1]["lodScreenSize"] = 0.1, 0.03
    counts = [triangles(o) for o in objects]
    mode = opt.get("col", "hull")
    if mode != "none":
        objects.append(collision(base, f"{name}_COL", mode, kind, coll))
    dims = [round(d, 3) for d in base.dimensions]
    bpy.data.objects.remove(base)
    for o, wanted in zip(objects, [f"{name}_LOD0", f"{name}_LOD1", f"{name}_LOD2", f"{name}_COL"]):
        o.name = wanted  # (the scan's own object may have held the name)

    bpy.ops.object.select_all(action="DESELECT")
    for o in objects:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objects[0]
    path = os.path.join(MODELS, f"{name}.gltf")
    bpy.ops.export_scene.gltf(filepath=path, export_format="GLTF_SEPARATE", use_selection=True, export_yup=True, export_apply=True,
                              export_extras=True, export_animations=False, export_tangents=True, export_cameras=False, export_lights=False,
                              export_vertex_color="NONE", export_image_format="AUTO")
    for o in objects:
        bpy.data.objects.remove(o)
    size = opt.get("tex", 2048 if max(dims) >= 1.5 else 1024)
    textures = write_textures(asset, path, os.path.dirname(source), size, kind, bool(opt.get("double")))
    write_prefab(name, kind)
    print(f"{name:28s} {full:8d} -> LOD0 {counts[0]:6d}  LOD1 {counts[1]:6d}  LOD2 {counts[2]:5d}  {size}px  {len(textures)} textures", flush=True)
    return {"kind": kind, "triangles": counts, "sourceTriangles": full, "size": dims, "textureSize": size, "textures": textures,
            "source": f"https://polyhaven.com/a/{asset}", "license": "CC0"}


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    parser = argparse.ArgumentParser()
    parser.add_argument("--cache", default=os.path.join(os.path.expanduser("~"), ".cache", "showcase_assets"))
    parser.add_argument("--only", default="")
    args = parser.parse_args(argv)
    os.makedirs(MODELS, exist_ok=True)
    report_path = os.path.join(MODELS, "assets.json")
    report = {}
    if os.path.isfile(report_path):
        with open(report_path) as f:
            report = json.load(f)
    names = [n for n in args.only.split(",") if n] or list(ASSETS)
    for name in names:
        try:
            report = {k: v for k, v in report.items() if v["source"].rsplit("/", 1)[1] != name}
            report.update(process(name, args.cache))
        except Exception as e:  # one broken download shouldn't lose the rest
            print(f"{name}: FAILED: {e}", flush=True)
    order = {asset: i for i, asset in enumerate(ASSETS)}
    report = dict(sorted(report.items(), key=lambda kv: (order.get(kv[1]["source"].rsplit("/", 1)[1], 999), kv[0])))
    with open(report_path, "w") as f:
        json.dump(report, f, indent=2)
        f.write("\n")


if __name__ == "__main__":
    main()
