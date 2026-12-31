#!/usr/bin/env python3
"""Writes the sandbox scene of the roadside bar: ``scenes/dusty_heron.json`` (docs/25-village-kit.md).

    python3 game_scene.py [--assets DIR]

``bar.py``'s Dusty Heron in the world of the homestead (``scenes/homestead_hero.json``: its plain, soil, sky and
photographic grade): a dirt road passes the front, boulders lie behind the kitchen, and tufts, weeds and stones are
scattered by ``cover`` where feet and wheels leave them alone: along the walls, round the pylon, out towards the grass.
Late afternoon, the lamps and the neon lit. Load it with ``veplayer sandbox --scene scenes/dusty_heron.json``. Needs no Blender.
"""
import argparse
import math
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.abspath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
sys.path.insert(0, HERE)

import bar      # noqa: E402

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from convert_biomes import load_scene, save_scene  # noqa: E402  (biomes and plants are files of their own)

GROUND = 8.0                                    # the yard's height (m), the homestead's
TIME = 16.35
TURN = -40.0                                    # degrees the site is turned, so the afternoon sun falls on the front
KEPT = ("Savanna grass", "Short grass", "Tall grass", "Terrain", "Weather", "DayNight", "SceneLook", "Foliage")
#: the road, in the site's plan (the bar at 0, 0, its front along +Z)
ROAD = [(-300, 60), (-160, 26), (-80, 15), (-30, 13), (0, 13), (35, 14), (90, 22), (170, 24), (300, 0)]
#: lamp -> (colour, intensity, range)
LAMPS = {"heron": ([0.1, 0.9, 0.85], 12.0, 8.0), "beak": ([1.0, 0.42, 0.1], 5.0, 5.0), "hatch": ([1.0, 0.68, 0.36], 22.0, 6.0),
         "terrace_front": ([1.0, 0.66, 0.34], 12.0, 7.0), "terrace_back": ([1.0, 0.66, 0.34], 12.0, 7.0), "door": ([1.0, 0.68, 0.36], 9.0, 5.0)}
#: boulders behind the bar: (x, z, sink, scale, turn in degrees)
BOULDERS = [(17, -17, 0.9, 2.7, 20), (21, -14, 0.6, 1.7, 130), (13.5, -19, 0.7, 1.9, 250), (22, -19.5, 0.8, 2.3, 80), (15, -12.5, 0.35, 0.9, 310)]
#: what stands about, from the outpost kit: (name, model, x, height, z, turn)
PROPS = [("Drums", "oil_drums", 7.2, 0, 0.9, 25), ("Drum by the pylon", "oil_drum", -5.9, 0, 5.6, 70), ("Tyres", "tyre_stack", 9.4, 0, 0.2, 10),
         ("Tyre", "tyre", -10.2, 0, 6.2, 40), ("Crates", "crate_stack", 4.0, bar.FLOOR, 0.62, 8), ("Bench", "bench", -2.9, bar.FLOOR, 0.62, 0),
         ("Pole 1", "utility_pole", -22, 0, 8.6, 0), ("Pole 2", "utility_pole", 14, 0, 8.4, 0)]
TREES = [("Thorn tree", "thorn_t1", -17.0, -6.5, 120), ("Thorn tree behind", "thorn_t2", 4.5, -14.5, 200)]
#: the building's footprints: (x0, x1, z0, z1)
FOOTPRINTS = [(-5.1, 5.1, -7.1, 1.5), (5.0, 8.7, -6.1, -1.2), (-11.3, -5.0, -6.5, 1.0)]
FOOT = [((5.2, 1.75), (2.3, 1.75)), ((-0.8, 1.7), (-4.9, 1.7)), ((-5.2, 1.3), (-7.4, 1.25)), ((-8.2, 1.2), (-11.3, 1.2)), ((-11.5, 0.8), (-11.5, -6.4)),
        ((5.3, 1.2), (5.3, -1.0)), ((5.5, -1.05), (8.8, -1.05)), ((8.95, -1.3), (8.95, -6.0)), ((-9.4, 5.2), (-7.0, 5.2)), ((9.4, -6.4), (11.8, -6.4))]

#: cover layer of the homestead -> (smallest, largest scale, its model's variants)
COVER = {"Tufts": (2.0, 4.6, 8), "Weeds": (1.8, 3.4, 6), "Green weeds": (0.75, 1.2, 5), "Green grass": (1.2, 2.2, 17), "Yard rocks": (0.3, 1.0, 4),
         "Trench pebbles": (0.2, 0.55, 5), "Twigs": (0.12, 0.3, 3)}


def turn(degrees):
    return [0.0, round(math.sin(math.radians(degrees) / 2), 6), 0.0, round(math.cos(math.radians(degrees) / 2), 6)]


def place(x, z):
    """A point of the site's plan in the world."""
    a = math.radians(TURN)
    return round(x * math.cos(a) + z * math.sin(a), 3), round(z * math.cos(a) - x * math.sin(a), 3)


def spot(x, y, z):
    x, z = place(x, z)
    return [x, y, z]


class Objects:
    """Scene objects with stable ids."""

    def __init__(self):
        self.count = 0

    def __call__(self, kind, name, position=(0, 0, 0), rotation=(0, 0, 0, 1), scale=1.0, fields=None, components=(), children=()):
        self.count += 1
        o = {"id": "%016x" % (0x4e20_0000_0000_0000 + self.count), "type": kind, "name": name, "active": True, "position": list(position),
             "rotation": list(rotation), "scale": [scale] * 3}
        if fields is not None:
            o["fields"] = fields
        if components:
            o["components"] = [{"type": t, "enabled": True, "fields": f} for t, f in components]
        if children:
            o["children"] = list(children)
        return o


def road_distance(x, z):
    best = 1e9
    for (ax, az), (bx, bz) in zip(ROAD, ROAD[1:]):
        t = min(1, max(0, ((x - ax) * (bx - ax) + (z - az) * (bz - az)) / ((bx - ax) ** 2 + (bz - az) ** 2)))
        best = min(best, math.hypot(x - ax - t * (bx - ax), z - az - t * (bz - az)))
    return best


def cover():
    """The scattered plants and stones as FoliageEdits.added entries (the homestead's hand-placed layers)."""
    rng = random.Random(41)
    items = []

    def free(x, z, margin):
        return road_distance(x, z) > 2.9 and not any(x0 - margin < x < x1 + margin and z0 - margin < z < z1 + margin for x0, x1, z0, z1 in FOOTPRINTS)

    def put(layer, x, z, size=1.0, margin=0.0):
        low, high, variants = COVER[layer]
        if free(x, z, margin):
            wx, wz = place(x, z)
            items.append({"layer": layer, "x": wx, "z": wz, "yaw": round(rng.uniform(0, 6.283), 3), "scale": round(size * rng.uniform(low, high), 3),
                          "variant": rng.randrange(variants)})

    for (ax, az), (bx, bz) in FOOT:                             # along the walls, in clumps
        length = math.hypot(bx - ax, bz - az)
        for _ in range(int(length * 1.3) + 1):
            t = rng.random()
            x, z = ax + (bx - ax) * t, az + (bz - az) * t
            for _ in range(rng.randint(2, 7)):
                put(rng.choice(("Tufts", "Tufts", "Weeds", "Green weeds", "Green grass")), x + rng.gauss(0, 0.28), z + rng.gauss(0, 0.16), 0.8)
            for _ in range(3):
                put(rng.choice(("Yard rocks", "Trench pebbles", "Trench pebbles", "Twigs")), x + rng.gauss(0, 0.6), z + rng.gauss(0, 0.35))
    for _ in range(5200):                                       # the yard: the farther from the door, the more grows
        x, z = rng.uniform(-30, 27), rng.uniform(-24, 27)
        away = math.hypot((x + 1) * 0.8, z - 5)
        edge = max(0.0, 1.0 - abs(road_distance(x, z) - 3.6) / 1.0) * 0.35      # and along the road's edge
        if rng.random() < min(0.9, max(0.0, (away - 5.0) / 10)) + edge:
            layer = rng.choices(("Tufts", "Weeds", "Green weeds", "Green grass", "Yard rocks", "Twigs"), (12, 2, 0.8, 0.8, 1.6, 0.8))[0]
            put(layer, x, z, margin=0.2)
    return items


def scene(assets):
    base = load_scene(os.path.join(assets, "scenes", "homestead_hero.json"))["objects"]
    make = Objects()
    named = {o["name"]: o for o in base if o["name"] in KEPT}
    hills = next(c for o in base if o["name"] == "Homestead" for c in o["children"] if c["name"] == "Hills")
    named["DayNight"]["fields"]["timeOfDay"] = TIME
    named["Terrain"]["children"] = [make("GameObject", "Yard", spot(-1.0, GROUND, 5.5), components=[("TerrainStamp", {
        "mode": 0, "radius": 58, "falloff": 75, "noiseAmplitude": 0.0, "biome": "Yard", "biomeRadius": 9.5, "biomeFalloff": 7.0, "biomeStrength": 1.0})])]
    items = cover()
    for component in named["Foliage"]["components"]:
        if component["type"] == "FoliageEdits":
            near = [i for i in component["fields"]["added"] if i["layer"] == "Acacias" and math.hypot(i["x"], i["z"]) > 34]
            component["fields"] = {"removed": [], "added": near + items}
    for layer in named["Foliage"]["children"]:
        fields = layer["components"][0]["fields"]
        fields["maxInstances"] = max(fields["maxInstances"], 64 + sum(i["layer"] == layer["name"] for i in items))

    def model(name, path, position, rotation, scale=1.0):
        return make("GameObject", name, position, rotation, scale, components=[("ModelInstance", {"path": path, "staticColliders": True})])

    def clear(x, z, width, depth, falloff, foliage, grass):
        return "FoliageExclusion", {"box": True, "size": [width, depth], "offset": [x, z], "falloff": falloff, "foliage": foliage, "grass": grass}

    lamps = [make("GameObject", f"Lamp: {name}", at, components=[("PointLight", {
        "color": LAMPS[name][0], "intensity": LAMPS[name][1], "range": LAMPS[name][2], "castShadows": name == "hatch"})])
        for name, at in bar.layout().items()]
    building = make("GameObject", "The Dusty Heron", (0, GROUND, 0), turn(TURN), components=[
        ("ModelInstance", {"path": "models/village/dusty_heron.gltf", "staticColliders": True})], children=[
        *lamps,
        make("GameObject", "Under the terrace roof", (-8.1, 1.4, -2.7), components=[("AmbientProbe", {"size": [6.4, 2.6, 7.6], "intensity": 0.6})]),
        make("GameObject", "Footprint", components=[clear(-1.3, -2.8, 20.5, 8.5, 0.2, False, True)]),
        make("GameObject", "Yard kept open", components=[clear(-1.5, 6.0, 22, 9, 4.0, False, True)]),
        make("GameObject", "No trees by the house", components=[clear(-1.0, 0.0, 34, 34, 2.0, True, False)])])
    road = make("TerrainSpline", "Road", fields={"width": 4.6, "falloff": 1.5, "flatten": False, "biome": "Dust", "biomeStrength": 0.9, "biomeFalloff": 1.6},
                components=[("Spline", {"closed": False, "points": [[*(lambda w: (w[0], 0, w[1]))(place(*p)), 0] for p in ROAD]}),
                            ("FoliageExclusion", {"spline": True, "width": 9.0, "falloff": 1.0, "foliage": True, "grass": False}),
                            ("FoliageExclusion", {"spline": True, "width": 5.0, "falloff": 1.5, "foliage": False, "grass": True})])
    boulders = [model(f"Boulder {k + 1}", "models/savanna/rock_boulder_large.gltf", spot(x, GROUND - sink, z), turn(TURN + degrees), scale)
                for k, (x, z, sink, scale, degrees) in enumerate(BOULDERS)]
    props = [model(name, f"models/outpost/{path}.gltf", spot(x, GROUND + y, z), turn(TURN + degrees)) for name, path, x, y, z, degrees in PROPS]
    trees = [model(name, f"models/homestead/{path}.gltf", spot(x, GROUND, z), turn(degrees)) for name, path, x, z, degrees in TREES]
    back = make("GameObject", "Hills", (0, GROUND, 0), turn(36), components=[(c["type"], c["fields"]) for c in hills["components"]])
    start = make("PlayerStart", "PlayerStart", spot(-12.0, GROUND + 0.1, 12.0), turn(TURN - 40))
    return {"version": 1, "objects": [*named.values(), road, building, make("GameObject", "Boulders", children=boulders),
                                      make("GameObject", "Dressing", children=props), *trees, back, start]}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=ASSETS, help="the game's assets folder")
    args = ap.parse_args(argv)
    path = os.path.join(args.assets, "scenes", "dusty_heron.json")
    save_scene(path, scene(args.assets), separators=(",", ":"))
    print(path)


if __name__ == "__main__":
    main()
