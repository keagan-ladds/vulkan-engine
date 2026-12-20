#!/usr/bin/env python3
"""The savanna plants and grasses as game models for the sandbox (no Blender needed: numpy and Pillow).

    python3 export.py [names ...] [--assets DIR] [--no-textures]

The plants of ``flora.py`` go out through the jungle's exporter (``../jungle/export.py``, which says what a
model holds): ``models/savanna/<name>.gltf`` with its variants and three levels of detail each, a stump
for the trees, materials in ``materials/savanna`` and the three atlases and the bark photos in
``textures/savanna``.

The grasses of ``grasses.py`` are written for a ``GrassLayer``: ``models/savanna/grass_<name>.gltf``, one
tuft standing on the origin as ``<Name>_LOD0`` / ``_LOD1`` / ``_LOD2`` (the engine scales level 0 to the
layer's heights). The grass shader reads only the base colour and its alpha, so the grass atlas's baked
occlusion is multiplied into its albedo, ``textures/savanna/savanna_grass_tufts.png``, which a layer names
as its ``texture``; the atlas's normal and occlusion maps are not shipped.

Run ``atlas.py`` and ``sprays.py`` first: the atlases are read from ``.cache/textures``.
"""
import argparse
import json
import os
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "jungle"))

import importlib.util  # noqa: E402

import flora  # noqa: E402,F401  (the savanna's species, barks and atlases)
import grasses  # noqa: E402
import plants  # noqa: E402

# the jungle's exporter, now writing the savanna set (loaded by path: this file has the same name)
_spec = importlib.util.spec_from_file_location("jungle_export", os.path.join(HERE, "..", "jungle", "export.py"))
jx = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(jx)

#: light through a leaf in the engine: (share, tint), per atlas
jx.LEAF_THROUGH.update({"thorn": (0.45, (0.95, 1.0, 0.55)), "broad": (0.4, (0.95, 1.0, 0.55)), "grass": (0.5, (1.0, 0.95, 0.6))})
jx.NO_STUMP |= {"termite_mound"}

GRASS_TEXTURE = "savanna_grass_tufts.png"
#: brightens the grass atlas for the grass shader, which has no light through the blades to lift it
GRASS_GAIN = 1.4


def write_grass_texture(assets):
    """The grass atlas's albedo times its baked occlusion (the grass shader has no occlusion map)."""
    src = os.path.join(plants.lv.DEFAULT_OUT, f"{plants.lv.SET}_grass_")
    albedo = np.asarray(Image.open(src + "albedo.png").convert("RGBA"), dtype=np.float32)
    ao = np.asarray(Image.open(src + "orm.png").convert("RGB"), dtype=np.float32)[..., :1] / 255.0
    # the deep parts of a tuft darker, but the cards are lit by the sky as a whole: only a share of the occlusion;
    # and the scans' colour lifted to the straw of the homestead's tufts (sRGB mean about 150 / 125 / 85 where opaque)
    albedo[..., :3] *= (0.7 + 0.3 * ao) * GRASS_GAIN
    out = os.path.join(assets, "textures", plants.lv.SET)
    os.makedirs(out, exist_ok=True)
    Image.fromarray(np.clip(albedo + 0.5, 0, 255).astype(np.uint8), "RGBA").save(os.path.join(out, GRASS_TEXTURE), optimize=True)
    with open(os.path.join(out, GRASS_TEXTURE + ".texture"), "w") as f:      # keeps the cut-out's coverage in the mips
        f.write('{"type": "Color", "alphaCutoff": 0.5}\n')


def write_grass_material(assets):
    """materials/savanna/savanna_leaf_grass.material: the tufts' cut-out texture alone (all the grass shader reads)."""
    S = plants.lv.SET
    folder = os.path.join(assets, "materials", S)
    os.makedirs(folder, exist_ok=True)
    data = {"version": 1, "mode": "Cutout", "albedo": f"textures/{S}/{GRASS_TEXTURE}", "alphaCutoff": 0.5, "baseColor": [1.0, 1.0, 1.0, 1.0],
            "roughness": 1.0, "metallic": 0.0, "vertexColorWeight": 1.0}
    with open(os.path.join(folder, f"{S}_leaf_grass.material"), "w") as f:
        json.dump(data, f, indent=2)
        f.write("\n")


def export_grass(name, assets):
    """Writes models/savanna/grass_<name>.gltf. Returns the triangles of its three levels."""
    g = jx.Writer()
    node = jx.camel(name)
    counts = []
    for lod in range(3):
        mesh = grasses.build_mesh(name, lod)
        parts = jx.buffers(mesh)
        g.node(f"{node}_LOD{lod}", g.mesh(f"{node}_LOD{lod}", parts, {gr: g.group_material(gr) for gr in parts}), (0.0, 0.0, 0.0))
        counts.append(mesh.triangles)
    folder = os.path.join(assets, "models", plants.lv.SET)
    os.makedirs(folder, exist_ok=True)
    g.write(os.path.join(folder, f"grass_{name}.gltf"))
    return counts


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("names", nargs="*", help="species and grasses to export (default: all)")
    ap.add_argument("--assets", default=jx.ASSETS, help="the game's assets folder")
    ap.add_argument("--no-textures", action="store_true", help="models and materials only")
    args = ap.parse_args(argv)
    names = args.names or list(plants.SPECIES) + list(grasses.GRASSES)
    plant_names = [n for n in names if n in plants.SPECIES]
    grass_names = [n for n in names if n in grasses.GRASSES]
    if plant_names:
        jx.main(plant_names + (["--assets", args.assets]) + (["--no-textures"] if args.no_textures else []))
    report_path = os.path.join(args.assets, "models", plants.lv.SET, "savanna_grasses.json")
    report = {}
    if os.path.exists(report_path):
        with open(report_path) as f:
            report = json.load(f)
    for name in grass_names:
        counts = export_grass(name, args.assets)
        g = grasses.GRASSES[name]
        report[name] = {"triangles": counts, "height": list(g.height), "spacing": g.spacing}
        print(f"grass {name:12s} {counts[0]} / {counts[1]} / {counts[2]} triangles, {g.height[0]}-{g.height[1]} m", flush=True)
    if grass_names:
        write_grass_material(args.assets)
        if not args.no_textures:
            write_grass_texture(args.assets)
        with open(report_path, "w") as f:
            json.dump(report, f, indent=1)
            f.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
