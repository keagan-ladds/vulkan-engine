#!/usr/bin/env python3
"""A patch of rainforest made of the jungle plants, for a look at them together (Cycles).

    python3 scene.py [--out FILE] [--quality preview] [--size 1600x900] [--seed 1]

A trail through open-canopy forest at eye height: arrowroot, ginger, fern and arum thickets and shade
shrubs to both sides, an umbrella tree on its stilt roots, a kapok's buttresses, limbali crowns overhead
and a wall of forest behind. Every plant is an instance of a game mesh from ``plants.py``; nothing is
modelled for this picture only. Output: ``.cache/renders/jungle_scene.png``.
"""
import argparse
import math
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "homestead"))
sys.path.insert(0, HERE)

import common as hs  # noqa: E402
import lookdev  # noqa: E402
import plants  # noqa: E402

#: hand-placed trees: (species, seed, x, y, scale)
TREES = [
    ("kapok", 1, -9.0, 7.0, 1.0),
    ("limbali", 1, 9.0, 15.0, 1.0), ("limbali", 2, -5.0, 26.0, 1.05), ("limbali", 3, 17.0, -3.0, 0.95), ("limbali", 2, -16.0, -7.0, 1.0),
    ("umbrella_tree", 1, 5.5, 3.0, 0.9), ("umbrella_tree", 2, -5.5, -5.0, 0.8),
    ("oil_palm", 1, 2.5, 31.0, 1.0), ("oil_palm", 2, 13.0, 27.0, 1.0),
    ("raffia_palm", 1, -14.0, 16.0, 1.0), ("dragon_tree", 1, 10.5, 6.5, 1.0), ("wild_banana", 1, 6.5, -4.5, 1.0), ("wild_banana", 2, -9.5, 0.5, 1.0),
]
#: understory scattered round the trail: species -> how many
UNDERSTORY = {"arrowroot": 130, "wild_ginger": 60, "sword_fern": 220, "swamp_arum": 40, "understory_shrub": 90, "wild_banana": 10}
#: the thicket that closes the view between the trunks of the forest wall: species -> how many
THICKET = {"understory_shrub": 320, "arrowroot": 200, "wild_ginger": 140, "umbrella_tree": 70, "limbali": 170}
#: the forest wall behind: species -> share
WALL = {"limbali": 0.6, "kapok": 0.12, "umbrella_tree": 0.16, "oil_palm": 0.12}


def build(seed=1):
    """Fills the current scene with the forest. Returns the number of triangles instanced."""
    rnd = random.Random(seed)
    masters = {}
    total = 0

    def place(name, variant, x, y, scale, yaw=None):
        nonlocal total
        key = (name, variant)
        if key not in masters:
            masters[key] = plants.build(name, variant)
            masters[key].object.hide_render = True
        hs.instance_object(masters[key].object, location=(x, y, 0.0), rotation_deg=(0, 0, rnd.uniform(0, 360) if yaw is None else yaw),
                           scale=(scale, scale, scale))
        total += masters[key].triangles

    trunks = []
    for name, variant, x, y, scale in TREES:
        place(name, variant, x, y, scale)
        trunks.append((x, y))
    for name, count in UNDERSTORY.items():
        placed = 0
        while placed < count:
            r = 26.0 * math.sqrt(rnd.random())
            a = rnd.uniform(0, 2 * math.pi)
            x, y = r * math.cos(a), 3.0 + r * math.sin(a)
            trail = 1.3 + 0.5 * math.sin(y * 0.25)      # the trail wanders a little
            if abs(x - 0.6 * math.sin(y * 0.15)) < trail:
                continue
            if any(math.hypot(x - tx, y - ty) < 1.0 for tx, ty in trunks):
                continue
            place(name, rnd.choice(plants.SPECIES[name].seeds), x, y, rnd.uniform(0.75, 1.2))
            placed += 1
    for name, count in THICKET.items():
        for _ in range(count):
            r, a = rnd.uniform(27.0, 75.0), rnd.uniform(0, 2 * math.pi)
            scale = rnd.uniform(0.28, 0.6) if name == "limbali" else rnd.uniform(0.9, 1.5)   # limbali here are saplings and poles
            place(name, rnd.choice(plants.SPECIES[name].seeds), r * math.cos(a), 3.0 + r * math.sin(a), scale)
    for _ in range(260):
        r = rnd.uniform(28.0, 130.0)
        a = rnd.uniform(0, 2 * math.pi)
        pick, acc = rnd.random(), 0.0
        for name, share in WALL.items():
            acc += share
            if pick <= acc:
                break
        place(name, rnd.choice(plants.SPECIES[name].seeds), r * math.cos(a), 3.0 + r * math.sin(a), rnd.uniform(0.85, 1.2))
    return total


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--out", default=os.path.join(HERE, ".cache", "renders", "jungle_scene.png"))
    ap.add_argument("--quality", default="preview")
    ap.add_argument("--size", default="1600x900")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--sun", type=float, default=-150.0, help="sun azimuth, degrees")
    ap.add_argument("--sun-strength", type=float, default=0.35, help="1 = a clear-sky sun; the wet tropics' is hazed")
    ap.add_argument("--haze", type=float, default=0.0035, help="density of the air, 1/m; 0 = clear")
    ap.add_argument("--exposure", type=float, default=3.0, help="stops over the open-sky meter reading (it is dim under trees)")
    args = ap.parse_args(argv)
    w, h = (int(v) for v in args.size.split("x"))
    scene = hs.reset_scene()
    light = hs.setup_world_hdri(scene, "kloofendal_48d_partly_cloudy_puresky", sun_lamp=True, sun_azimuth_deg=args.sun, sun_elevation_deg=58,
                                sun_angle_deg=3.0, sun_strength=args.sun_strength, res="4k")
    hs.setup_color(scene, exposure=light["exposure_ev"] + args.exposure)
    ground = hs.make_ground("ground", size=(300.0, 300.0), cell_m=10.0)
    ground.data.materials.append(lookdev.forest_floor(3.0, (0.55, 0.5, 0.42)))
    if args.haze > 0.0:     # damp air: it greys the far trunks and catches the light between them
        box = hs.add_box("air", size=(280.0, 280.0, 70.0), location=(0.0, 0.0, 35.0)) if hasattr(hs, "add_box") else None
        if box is None:
            import bpy
            bpy.ops.mesh.primitive_cube_add(size=1.0, location=(0.0, 0.0, 35.0))
            box = bpy.context.active_object
            box.scale = (280.0, 280.0, 70.0)
        mat, g = hs.new_material("air")
        vol = g.node("ShaderNodeVolumeScatter")
        vol.inputs["Density"].default_value = args.haze
        vol.inputs["Anisotropy"].default_value = 0.6
        vol.inputs["Color"].default_value = (0.82, 0.9, 0.86, 1.0)
        g.link(vol.outputs[0], g.node("ShaderNodeOutputMaterial").inputs["Volume"])
        box.data.materials.clear()
        box.data.materials.append(mat)
    tris = build(args.seed)
    hs.setup_cycles(scene, args.quality, resolution=(w, h))
    hs.add_camera(scene, location=(0.5, -15.5, 1.65), target=(-1.5, 4.0, 4.2), focal_mm=24.0)
    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    hs.render(scene, args.out)
    print(f"{tris} triangles instanced -> {args.out}")


if __name__ == "__main__":
    main()
