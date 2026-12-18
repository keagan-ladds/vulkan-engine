#!/usr/bin/env python3
"""Look-dev renders of the jungle plants (Cycles).

    python3 lookdev.py [names ...] [--seeds 1,2] [--out DIR] [--quality preview] [--size 900] [--sheet]

One picture per plant: the game mesh itself (``plants.build``) on wet forest ground under the rainforest
HDRI, with a 2 m ranging pole banded every 0.5 m for scale, and its triangle count in the corner.
``--sheet`` also tiles the pictures into ``jungle_sheet.jpg``. Trees and palms are lit by the forest-road
HDRI (open sky and sun) instead. Output: ``.cache/renders``. Needs bpy 5.x, numpy, Pillow and the Poly
Haven cache (see README.md).
"""
import argparse
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "homestead"))
sys.path.insert(0, HERE)

import bpy  # noqa: E402
import common as hs  # noqa: E402
import plants  # noqa: E402
from PIL import Image, ImageDraw  # noqa: E402

OUT = os.path.join(HERE, ".cache", "renders")
#: plant layer -> (hdri, sun lamp split out of it, exposure bias in stops, background strength)
LIGHT = {
    "low": ("rainforest_trail", False, 1.5, 0.6),
    "tall": ("kloofendal_48d_partly_cloudy_puresky", True, 1.0, 1.0),
}


def forest_floor(tile_m, tint):
    """The leaf-litter ground of the pictures, with the scan's repetition broken up. Returns the Material."""
    mat, g = hs.new_material("forest_floor")
    layer = hs.detiled_layer(g, "forest_leaves_02", second_scale=1.37, second_rotation_deg=73.0, macro_value=0.1, tile_m=tile_m,
                             tint=tint, roughness_offset=0.05)
    hs.finish_material(mat, g, layer)
    return mat


def pole(height=2.0):
    """A ranging pole: red and white bands of 0.5 m."""
    objs = []
    for k in range(int(height / 0.5)):
        bpy.ops.mesh.primitive_cylinder_add(vertices=12, radius=0.018, depth=0.5, location=(0, 0, 0.25 + 0.5 * k))
        o = bpy.context.object
        o.data.materials.append(hs.simple_material("pole_red" if k % 2 == 0 else "pole_white",
                                                   (0.75, 0.05, 0.04) if k % 2 == 0 else (0.9, 0.9, 0.9), roughness=0.5))
        objs.append(o)
    return hs.join_objects(objs, "pole")


def stage(tall):
    """An empty scene with ground and light. Returns the exposure to render at."""
    scene = hs.reset_scene()
    hdri, lamp, bias, back = LIGHT["tall" if tall else "low"]
    light = hs.setup_world_hdri(scene, hdri, sun_lamp=lamp, sun_azimuth_deg=-15 if lamp else None, rotation_deg=200,
                                background_strength=back, res="4k")
    hs.setup_color(scene, exposure=light["exposure_ev"] + bias)
    ground = hs.make_ground("ground", size=(400.0, 400.0) if tall else (24.0, 24.0), cell_m=20.0 if tall else 2.0)
    ground.data.materials.append(forest_floor(3.0 if not tall else 9.0, (0.75, 0.72, 0.66) if not tall else (0.5, 0.55, 0.4)))
    return scene


def render_plant(name, seed, out_dir, quality, size):
    """Renders one plant; returns (image path, Plant)."""
    sp = plants.SPECIES[name]
    tall = sp.layer in ("emergent", "canopy", "understory tree", "palm")
    scene = stage(tall)
    plant = plants.build(name, seed)
    h, w = plant.height, plant.spread
    p = pole()
    p.location = (0.55 * w + 0.25, -0.2 * w, 0.0)
    hs.setup_cycles(scene, quality, resolution=(size, size))
    reach = max(h, w * 0.9)
    dist = reach * (1.75 if not tall else 2.1) + 1.0
    eye = 0.8 * h + 0.5 if not tall else 1.7 + 0.12 * h
    hs.add_camera(scene, location=(dist * math.cos(math.radians(-62)), dist * math.sin(math.radians(-62)), eye),
                  target=(0.0, 0.0, 0.47 * h), focal_mm=50.0 if not tall else 35.0)
    path = os.path.join(out_dir, f"{name}_{seed}.png")
    hs.render(scene, path)
    im = Image.open(path).convert("RGB")
    dr = ImageDraw.Draw(im)
    label = f"{name}  ({sp.latin})   {plant.triangles} tris   {h:.1f} m tall"
    dr.rectangle([0, size - 22, size, size], fill=(0, 0, 0))
    dr.text((8, size - 17), label, fill=(255, 255, 255))
    im.save(path)
    return path, plant


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("names", nargs="*", help="species to render (default: all)")
    ap.add_argument("--seeds", default="1")
    ap.add_argument("--out", default=OUT)
    ap.add_argument("--quality", default="preview")
    ap.add_argument("--size", type=int, default=900)
    ap.add_argument("--sheet", action="store_true")
    args = ap.parse_args(argv)
    os.makedirs(args.out, exist_ok=True)
    names = args.names or list(plants.SPECIES)
    paths = []
    for name in names:
        for seed in (int(s) for s in args.seeds.split(",")):
            path, plant = render_plant(name, seed, args.out, args.quality, args.size)
            print(f"{name} seed {seed}: {plant.triangles} triangles ({plant.leaf_triangles} leaf), {plant.height:.2f} m tall, "
                  f"{plant.spread:.2f} m wide -> {path}", flush=True)
            paths.append(path)
    if args.sheet:
        cols = 3 if len(paths) > 4 else 2
        tiles = [Image.open(p).convert("RGB") for p in paths]
        s = tiles[0].size[0]
        sheet = Image.new("RGB", (cols * s, ((len(tiles) + cols - 1) // cols) * s))
        for i, t in enumerate(tiles):
            sheet.paste(t, ((i % cols) * s, (i // cols) * s))
        sheet.save(os.path.join(args.out, "jungle_sheet.jpg"), quality=90)


if __name__ == "__main__":
    main()
