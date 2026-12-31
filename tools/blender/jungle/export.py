#!/usr/bin/env python3
"""The jungle plants as game models for the sandbox (no Blender needed: numpy and Pillow).

(Another plant set uses this too: the folder and file names below follow ``leaves.SET``, "jungle" here.)

    python3 export.py [names ...] [--assets DIR] [--no-textures]

For every species of ``plants.SPECIES`` this writes ``models/jungle/<name>.gltf`` the way
``tools/foliage/treegen.py`` writes the savanna's trees, so a ``FoliageType`` loads it like any of them:

* its variants (one per seed) side by side, each as ``<Name><seed>_LOD0`` / ``_LOD1`` / ``_LOD2``: the plant
  as rendered in the look-dev, then with fewer, larger leaves and simpler wood (``plants.build_mesh(lod=)``),
* ``<Name><seed>_COL``, a prism round the trunk, for the plants that have one,
* ``<name>_stump.gltf``, the trunk cut at 0.6 m, for the same.

Textures go to ``textures/jungle``: the shared leaf atlas of ``pack.py`` (albedo with alpha as PNG,
normal and occlusion/roughness as JPEG) and the bark photos at 1K (Poly Haven, CC0). Materials are
``materials/jungle/jungle_<group>.material``: leaves alpha-tested, two-sided through the model, coloured by
vertex colour and translucent, as in the look-dev.

Run ``leaves.py``, ``bake.py`` and ``pack.py`` first: the atlas is read from ``.cache/textures``. Models alone
(``--no-textures``) need nothing but the committed ``sprites.json``.
"""
import argparse
import json
import math
import os
import sys
import urllib.request

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "tools", "foliage"))
sys.path.insert(0, HERE)

import plants  # noqa: E402
import treegen  # noqa: E402

ASSETS = os.path.join(REPO, "sandbox", "assets")
PHOTO_CACHE = os.path.join(HERE, ".cache", "photos")
#: distance between the variants of a species in its file, metres (the engine takes each on its own)
SPACING = 40.0
#: how far leaf normals of a tree's crown turn outwards from the crown's middle (soft, round shading)
CROWN_NORMAL_BLEND = 0.6
STUMP_HEIGHT = 0.6
COLLIDER_HEIGHT = 3.0
#: light through a leaf in the engine: (share, tint), per atlas. The look-dev's figures (plants.TRANSLUCENCY and
#: TRANSMIT_GAIN) as the engine's one factor and a colour.
#: species that get no stump file (the trunk is not wood: a termite mound); they keep their collider
NO_STUMP = set()
LEAF_THROUGH = {"understory": (0.5, (0.95, 1.0, 0.55)), "canopy": (0.6, (0.95, 1.0, 0.55)), "palm": (0.5, (0.95, 1.0, 0.55))}
#: plant set -> pixels per view of its trees' impostors (the engine's 256 unless named). The jungle's trees are 43 to
#: 54 pixels tall at 1080p where their impostor takes over (``lodThresholds``), so 128 is sharp at 4K too, for a quarter
#: of the video memory.
IMPOSTOR_PIXELS = {"jungle": 128}
LEAF_PAINT = {}      # leaf atlas -> how much of the vertex colours (the shade inside the crown) it takes; 1 unless named


def camel(name):
    """'oil_palm' -> 'OilPalm' (node names)."""
    return "".join(w.capitalize() for w in name.split("_"))


# ---------------------------------------------------------------------------------------------- textures
def fetch(url, path):
    """Downloads ``url`` to ``path`` unless it is there."""
    if os.path.exists(path):
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    request = urllib.request.Request(url, headers={"User-Agent": "vulkan-engine-tools"})
    with urllib.request.urlopen(request, timeout=120) as r, open(path + ".part", "wb") as f:
        f.write(r.read())
    os.replace(path + ".part", path)


def write_textures(assets, groups):
    """The atlases and bark photos the material groups ``groups`` need, into textures/jungle."""
    S = plants.lv.SET
    out = os.path.join(assets, "textures", S)
    os.makedirs(out, exist_ok=True)
    done = set()
    for group in sorted(groups):
        if group.startswith("leaf_"):
            atlas = plants.atlas_of(group[5:])
            if atlas in done:
                continue
            done.add(atlas)
            src = os.path.join(plants.lv.DEFAULT_OUT, f"{S}_{atlas}_")
            Image.open(src + "albedo.png").save(os.path.join(out, f"{S}_{atlas}_albedo.png"), optimize=True)
            with open(os.path.join(out, f"{S}_{atlas}_albedo.png.texture"), "w") as f:     # keeps the cut-out's coverage in the mips
                f.write('{"type": "Color", "alphaCutoff": 0.5}\n')
            Image.open(src + "normal.png").convert("RGB").save(os.path.join(out, f"{S}_{atlas}_normal.jpg"), quality=90, subsampling=0)
            Image.open(src + "orm.png").convert("RGB").save(os.path.join(out, f"{S}_{atlas}_orm.jpg"), quality=86)
            continue
        asset = plants.BARKS[group][0]
        name = f"{S}_{asset}"
        if os.path.exists(os.path.join(out, name + "_albedo.jpg")):
            continue
        folder = os.path.join(PHOTO_CACHE, asset)
        fetch("https://api.polyhaven.com/files/" + asset, os.path.join(folder, "files.json"))
        with open(os.path.join(folder, "files.json")) as f:
            files = json.load(f)
        maps = {}
        for key in ("Diffuse", "nor_gl", "Rough", "AO"):
            url = files[key]["1k"]["jpg"]["url"]
            maps[key] = os.path.join(folder, os.path.basename(url))
            fetch(url, maps[key])
        Image.open(maps["Diffuse"]).convert("RGB").save(os.path.join(out, name + "_albedo.jpg"), quality=88, optimize=True)
        Image.open(maps["nor_gl"]).convert("RGB").save(os.path.join(out, name + "_normal.jpg"), quality=86, subsampling=0, optimize=True)
        rough = Image.open(maps["Rough"]).convert("L")
        ao = Image.open(maps["AO"]).convert("L").resize(rough.size)
        Image.merge("RGB", (ao, rough, Image.new("L", rough.size, 0))).save(os.path.join(out, name + "_orm.jpg"), quality=84, optimize=True)


def write_materials(assets, groups):
    """materials/jungle/jungle_<group>.material for each material group."""
    S = plants.lv.SET
    folder = os.path.join(assets, "materials", S)
    os.makedirs(folder, exist_ok=True)
    for group in sorted(groups):
        if group.startswith("leaf_"):
            atlas = plants.atlas_of(group[5:])
            t = f"textures/{S}/{S}_{atlas}"
            share, tint = LEAF_THROUGH[group[5:]]
            data = {"version": 1, "mode": "Cutout", "albedo": t + "_albedo.png", "normal": t + "_normal.jpg", "metallicRoughness": t + "_orm.jpg",
                    "occlusion": t + "_orm.jpg", "alphaCutoff": 0.5, "baseColor": [1.0, 1.0, 1.0, 1.0], "roughness": 1.0, "metallic": 0.0,
                    "normalStrength": 1.0, "vertexColorWeight": LEAF_PAINT.get(group[5:], 1.0), "translucency": share, "translucencyColor": list(tint)}
        else:
            asset, tint = plants.BARKS[group]
            t = f"textures/{S}/{S}_{asset}"
            data = {"version": 1, "mode": "Opaque", "albedo": t + "_albedo.jpg", "normal": t + "_normal.jpg", "metallicRoughness": t + "_orm.jpg",
                    "occlusion": t + "_orm.jpg", "baseColor": list(tint) + [1.0], "roughness": 1.0, "metallic": 0.0, "normalStrength": 1.0,
                    "vertexColorWeight": 1.0}
        with open(os.path.join(folder, f"{S}_{group}.material"), "w") as f:
            json.dump(data, f, indent=2)
            f.write("\n")


# ------------------------------------------------------------------------------------------------ meshes
def buffers(mesh, crown=False):
    """A plants.Mesh as ``{group: treegen.MeshBuf}`` in glTF's axes (Y up, V down), with smooth normals.

    crown: turn the leaf normals outwards from the middle of the leaves, as tree crowns are shaded.
    """
    v = np.array(mesh.v, dtype=np.float64)
    normals = np.zeros_like(v)
    tris = {}
    for group, faces in mesh.faces.items():
        out = tris.setdefault(group, [])
        for f in faces:
            for k in range(1, len(f) - 1):
                out.append((f[0], f[k], f[k + 1]))
    for group, ts in tris.items():
        idx = np.array(ts, dtype=np.int64)
        fn = np.cross(v[idx[:, 1]] - v[idx[:, 0]], v[idx[:, 2]] - v[idx[:, 0]])
        for c in range(3):
            np.add.at(normals, idx[:, c], fn)
    length = np.linalg.norm(normals, axis=1, keepdims=True)
    normals = np.where(length > 1e-12, normals / np.maximum(length, 1e-12), np.array([0.0, 0.0, 1.0]))
    for i, known in mesh.n.items():
        normals[i] = known
    result = {}
    for group, ts in tris.items():
        idx = np.array(ts, dtype=np.int64)
        used = np.unique(idx)
        n = normals[used].copy()
        if crown and group.startswith("leaf_") and not mesh.leaf_normals:
            p = v[used]
            lo, hi = p.min(axis=0), p.max(axis=0)
            outward = (p - (lo + hi) * 0.5) / np.maximum((hi - lo) * 0.5, 1e-6)
            outward /= np.maximum(np.linalg.norm(outward, axis=1, keepdims=True), 1e-9)
            n = np.where((np.sum(n * outward, axis=1) < 0.0)[:, None], -n, n)
            n = n * (1.0 - CROWN_NORMAL_BLEND) + outward * CROWN_NORMAL_BLEND
            n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)
        remap = np.full(len(v), -1, dtype=np.int64)
        remap[used] = np.arange(len(used))
        buf = treegen.MeshBuf()
        buf.p = [(float(a[0]), float(a[2]), float(-a[1])) for a in v[used]]
        buf.n = [(float(a[0]), float(a[2]), float(-a[1])) for a in n]
        buf.uv = [(mesh.uv[i][0], 1.0 - mesh.uv[i][1]) for i in used]
        buf.c = [mesh.col[i] for i in used]
        buf.w = [(*mesh.wind[i], 1.0) for i in used]    # painted wind weights; the 1 marks them as authored
        buf.i = [int(x) for x in remap[idx].reshape(-1)]
        result[group] = buf
    return result


def trunk_mesh(trunk, height, sides, cut=False):
    """A plain trunk of the plant's radius up to ``height`` (the collider, and with ``cut`` the stump)."""
    radius, group, tile = trunk
    m = plants.Mesh()
    plants.tube(m, [(0.0, 0.0, -0.3), (0.0, 0.0, height * 0.5), (0.0, 0.0, height)], [radius * 1.15, radius, radius * 0.97], group, sides=sides,
                tile=tile)
    if cut:     # the pale cut face
        ring = [m.vert((radius * 0.97 * math.cos(2 * math.pi * k / sides), radius * 0.97 * math.sin(2 * math.pi * k / sides), height),
                       (0.5 + 0.2 * math.cos(2 * math.pi * k / sides), 0.5 + 0.2 * math.sin(2 * math.pi * k / sides)), (1.0, 0.9, 0.72))
                for k in range(sides)]
        centre = m.vert((0.0, 0.0, height), (0.5, 0.5), (1.0, 0.9, 0.72))
        for k in range(sides):
            m.face(group, ring[k], ring[(k + 1) % sides], centre)
    return m


class Writer(treegen.Gltf):
    """treegen's glTF writer with the jungle's materials: each is a link to a ``.material`` file."""

    def group_material(self, group):
        if group not in self.mat_index:
            leaf = group.startswith("leaf_")
            S = plants.lv.SET
            m = {"name": f"{S}_{group}", "extras": {"material": f"materials/{S}/{S}_{group}.material"}, "doubleSided": leaf}
            if leaf:
                m.update(alphaMode="MASK", alphaCutoff=0.5)
            self.materials.append(m)
            self.mat_index[group] = len(self.materials) - 1
        return self.mat_index[group]

    def write(self, path):
        super().write(path)
        with open(path) as f:
            doc = json.load(f)
        doc["asset"]["generator"] = f"vulkan-engine tools/blender/{plants.lv.SET}/export.py"
        for key in ("textures", "images"):      # materials are files: no textures in the model
            if not doc.get(key):
                doc.pop(key, None)
        with open(path, "w") as f:
            json.dump(doc, f, indent=1)


def crown_like(sp):
    """Whether the game draws this species as an impostor far away: the trees and the palms."""
    return sp.layer in plants.TREE_LAYERS or sp.layer == "palm"


def export_species(name, assets):
    """Writes models/jungle/<name>.gltf (and its stump). Returns (rows for the report, material groups used)."""
    sp = plants.SPECIES[name]
    crown = sp.layer in plants.TREE_LAYERS
    folder = os.path.join(assets, "models", plants.lv.SET)
    os.makedirs(folder, exist_ok=True)
    g, stump = Writer(), Writer()
    rows, groups, has_stump = [], set(), False
    for k, seed in enumerate(sp.seeds):
        node = f"{camel(name)}{seed}"
        at = (SPACING * k, 0.0, 0.0)
        counts, trunk, height = [], None, 0.0
        for lod in range(3):
            mesh = plants.build_mesh(name, seed, lod)
            parts = buffers(mesh, crown)
            groups |= set(parts)
            g.node(f"{node}_LOD{lod}", g.mesh(f"{node}_LOD{lod}", parts, {gr: g.group_material(gr) for gr in parts}), at)
            counts.append(mesh.triangles)
            if lod == 0:
                trunk, height = mesh.trunk, float(mesh.bounds()[1][2])
        if trunk:
            col = buffers(trunk_mesh(trunk, min(COLLIDER_HEIGHT, height), 8))
            g.node(f"{node}_COL", g.mesh(f"{node}_COL", col, None), at)
        if trunk and name not in NO_STUMP:
            cut = buffers(trunk_mesh(trunk, STUMP_HEIGHT, 10, cut=True))
            stump.node(f"{node}Stump_LOD0", stump.mesh(f"{node}Stump_LOD0", cut, {gr: stump.group_material(gr) for gr in cut}), at)
            stump.node(f"{node}Stump_COL", stump.mesh(f"{node}Stump_COL", buffers(trunk_mesh(trunk, STUMP_HEIGHT, 8)), None), at)
            has_stump = True
        rows.append((seed, counts, height, trunk[0] if trunk else 0.0))
    g.write(os.path.join(folder, name + ".gltf"))
    if crown_like(sp) and plants.lv.SET in IMPOSTOR_PIXELS:
        with open(os.path.join(folder, name + ".gltf.model"), "w", newline="\n") as f:
            json.dump({"impostorResolution": IMPOSTOR_PIXELS[plants.lv.SET]}, f)
            f.write("\n")
    if has_stump:
        stump.write(os.path.join(folder, name + "_stump.gltf"))
    return rows, groups


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("names", nargs="*", help="species to export (default: all)")
    ap.add_argument("--assets", default=ASSETS, help="the game's assets folder")
    ap.add_argument("--no-textures", action="store_true", help="models and materials only")
    args = ap.parse_args(argv)
    names = args.names or list(plants.SPECIES)
    report_path = os.path.join(args.assets, "models", plants.lv.SET, f"{plants.lv.SET}_plants.json")
    report = {}
    if args.names and os.path.exists(report_path):     # a few species: keep the others' rows
        with open(report_path) as f:
            report = json.load(f)
    groups = set()
    for name in names:
        rows, used = export_species(name, args.assets)
        groups |= used
        report[name] = [{"seed": s, "triangles": c, "height": round(h, 2), "trunk_radius": round(r, 3)} for s, c, h, r in rows]
        s, c, h, r = rows[0]
        print(f"{name:18s} {len(rows)} variants, seed {s}: {c[0]} / {c[1]} / {c[2]} triangles, {h:.1f} m" + (f", trunk {r:.2f} m" if r else ""),
              flush=True)
    write_materials(args.assets, groups)
    if not args.no_textures:
        write_textures(args.assets, groups)
    with open(report_path, "w") as f:
        json.dump({k: report[k] for k in plants.SPECIES if k in report}, f, indent=1)
        f.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
