#!/usr/bin/env python3
"""Look-dev renders of the savanna plants and grasses (Cycles).

    python3 shots.py [names ...] [--seeds 1,2] [--quality preview] [--size 900] [--sheet NAME]

One picture per plant: the game mesh itself on dry ground under a clear high-veld sky, beside a 2 m ranging
pole banded every 0.5 m, with its triangle count in the corner. A grass (a name of ``grasses.GRASSES``) is
shown as a patch of its tufts, scattered as close together as a ``GrassLayer`` would, with the pole in it.
``--sheet NAME`` tiles the pictures into ``NAME.jpg``. Output: ``.cache/renders``.
"""
import argparse
import math
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import atlas  # noqa: E402,F401
import flora  # noqa: E402,F401
import grasses  # noqa: E402
import bpy  # noqa: E402
import common as hs  # noqa: E402
import plants  # noqa: E402
from lookdev import pole  # noqa: E402
from PIL import Image, ImageDraw  # noqa: E402

OUT = os.path.join(HERE, ".cache", "renders")
HDRI = "syferfontein_18d_clear_puresky"


def dry_ground(tile_m, tint=(1.0, 1.0, 1.0)):
    """Dry grass and soil, with the scan's repetition broken up. Returns the Material."""
    mat, g = hs.new_material("dry_ground")
    layer = hs.detiled_layer(g, "grass_ground", second_scale=1.37, second_rotation_deg=73.0, macro_value=0.1, tile_m=tile_m, tint=tint,
                             roughness_offset=0.05)
    hs.finish_material(mat, g, layer)
    return mat


def stage(wide, sun_azimuth=-110.0):
    """An empty scene with ground and light."""
    scene = hs.reset_scene()
    plants._materials.clear()
    light = hs.setup_world_hdri(scene, HDRI, sun_lamp=True, sun_azimuth_deg=sun_azimuth, rotation_deg=200, background_strength=1.0, res="4k")
    hs.setup_color(scene, exposure=light["exposure_ev"] + 0.6)
    ground = hs.make_ground("ground", size=(600.0, 600.0) if wide else (40.0, 40.0), cell_m=30.0 if wide else 2.0)
    ground.data.materials.append(dry_ground(7.0 if wide else 2.5, (0.95, 0.9, 0.8)))
    return scene


def label(path, text, size):
    im = Image.open(path).convert("RGB")
    dr = ImageDraw.Draw(im)
    dr.rectangle([0, size - 22, size, size], fill=(0, 0, 0))
    dr.text((8, size - 17), text, fill=(255, 255, 255))
    im.save(path)


def render_plant(name, seed, out_dir, quality, size):
    """Renders one tree, shrub or low plant; returns the image path."""
    sp = plants.SPECIES[name]
    tall = sp.layer in plants.TREE_LAYERS
    scene = stage(tall)
    plant = plants.build(name, seed)
    h, w = plant.height, plant.spread
    p = pole()
    p.location = (0.3 * w + 0.4, -0.45 * w - 0.3, 0.0)
    hs.setup_cycles(scene, quality, resolution=(size, size))
    scene.cycles.transparent_max_bounces = 128     # a ray through a patch of grass crosses dozens of cards
    reach = max(h, w * 0.75)
    dist = reach * (2.2 if tall else 1.9) + 1.5
    eye = 1.7 if tall else 0.6 * h + 0.6
    hs.add_camera(scene, location=(dist * math.cos(math.radians(-70)), dist * math.sin(math.radians(-70)), eye), target=(0.0, 0.0, 0.5 * h),
                  focal_mm=35.0 if tall else 50.0)
    path = os.path.join(out_dir, f"{name}_{seed}.png")
    hs.render(scene, path)
    label(path, f"{name}  ({sp.latin})   {plant.triangles} tris   {h:.1f} m tall, {w:.1f} m wide", size)
    print(f"{name} seed {seed}: {plant.triangles} triangles ({plant.leaf_triangles} leaf), {h:.2f} m tall, {w:.2f} m wide -> {path}", flush=True)
    return path


def render_grass(name, out_dir, quality, size, lod=0):
    """Renders a patch of one grass; returns the image path."""
    g = grasses.GRASSES[name]
    scene = stage(False)
    rnd = random.Random(7)
    mesh = grasses.build_mesh(name, lod)
    base = mesh.to_object(name)
    base.hide_render = True
    half = max(2.2, g.height[1] * 2.2)
    n, x = 0, -half
    while x < half:
        y = -half
        while y < half * 1.6:
            s = rnd.uniform(g.height[0], g.height[1]) / g.height[1]
            o = hs.instance_object(base, location=(x + rnd.uniform(-0.5, 0.5) * g.spacing, y + rnd.uniform(-0.5, 0.5) * g.spacing, 0.0),
                                   rotation_deg=(rnd.uniform(-6, 6), rnd.uniform(-6, 6), rnd.uniform(0, 360)), scale=(s, s, s))
            o.hide_render = False
            n += 1
            y += g.spacing
        x += g.spacing
    p = pole()
    p.location = (0.0, 0.0, 0.0)
    hs.setup_cycles(scene, quality, resolution=(size, size))
    scene.cycles.transparent_max_bounces = 128     # a ray through a patch of grass crosses dozens of cards
    dist = half * 1.9 + 0.8
    hs.add_camera(scene, location=(dist * math.cos(math.radians(-78)), dist * math.sin(math.radians(-78)), 1.5), target=(0.0, 0.3, 0.3 * g.height[1] + 0.25),
                  focal_mm=35.0)
    path = os.path.join(out_dir, f"grass_{name}.png" if lod == 0 else f"grass_{name}_lod{lod}.png")
    hs.render(scene, path)
    label(path, f"{name}  ({g.latin})   {mesh.triangles} tris a tuft, {g.height[0]}-{g.height[1]} m, {n} tufts", size)
    print(f"grass {name}: {mesh.triangles} triangles a tuft, {n} tufts -> {path}", flush=True)
    return path


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("names", nargs="*", help="species or grasses to render (default: all)")
    ap.add_argument("--seeds", default="1")
    ap.add_argument("--out", default=OUT)
    ap.add_argument("--quality", default="preview")
    ap.add_argument("--size", type=int, default=900)
    ap.add_argument("--lod", type=int, default=0, help="grass: the level of detail to show")
    ap.add_argument("--sheet", default=None, help="also tile the pictures into this file name (no extension)")
    args = ap.parse_args(argv)
    os.makedirs(args.out, exist_ok=True)
    names = args.names or list(grasses.GRASSES) + list(plants.SPECIES)
    paths = []
    for name in names:
        if name in grasses.GRASSES:
            paths.append(render_grass(name, args.out, args.quality, args.size, args.lod))
        else:
            for seed in (int(s) for s in args.seeds.split(",")):
                paths.append(render_plant(name, seed, args.out, args.quality, args.size))
    if args.sheet:
        cols = 4 if len(paths) > 9 else 3 if len(paths) > 4 else 2
        tiles = [Image.open(p).convert("RGB") for p in paths]
        s = tiles[0].size[0]
        sheet = Image.new("RGB", (cols * s, ((len(tiles) + cols - 1) // cols) * s))
        for i, t in enumerate(tiles):
            sheet.paste(t, ((i % cols) * s, (i // cols) * s))
        sheet.save(os.path.join(args.out, args.sheet + ".jpg"), quality=90)


if __name__ == "__main__":
    main()
