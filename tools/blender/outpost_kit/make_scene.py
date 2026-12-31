"""
The outpost test scene: sandbox/assets/scenes/outpost.json, a roadside
settlement at a crossroads built from the outpost kit's prefabs
(make_kit.py).

    python3 tools/blender/outpost_kit/make_scene.py
    ./veplayer ../../sandbox --scene scenes/outpost.json        (from build-vs/veditor)

The world around it (terrain and its biomes, weather, day and night, the
savannah's trees, rocks and grass) is copied from scenes/savanna.json, so the
kit is seen in the sandbox's own light and vegetation; this script adds a
flattened clearing, two dirt roads and the settlement. Positions are in
metres, x east and z south; a piece's yaw is in degrees, 0 = its front faces
south (+z). Small jitters are seeded: the same file every run.
"""
import json
import math
import os
import random
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from convert_biomes import load_scene, save_scene  # noqa: E402  (biomes and plants are files of their own)

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
GROUND = 4.0  # height the clearing is flattened to

rng = random.Random(2024)
next_id = [0]


def new_id():
    next_id[0] += 1
    return f"0a7b05700000{next_id[0]:04x}"


def quat(yaw_deg):
    a = math.radians(yaw_deg) / 2
    return [0.0, round(math.sin(a), 6), 0.0, round(math.cos(a), 6)]


pieces = []


def place(name, x, z, yaw=0.0, y=0.0, jitter=3.0):
    """One prefab of the kit at (x, z) on the clearing, turned `yaw` degrees (+ a little)."""
    pieces.append({
        "id": new_id(), "prefab": f"prefabs/outpost/{name}.prefab",
        "position": [round(x, 3), round(GROUND + y, 3), round(z, 3)],
        "rotation": quat(yaw + rng.uniform(-jitter, jitter)), "scale": [1, 1, 1],
    })


def run(name, x0, z0, x1, z1, length=3.0, skip=()):
    """Fence panels end to end from (x0, z0) towards (x1, z1); `skip`: panel indices left out (gaps, gates)."""
    dx, dz = x1 - x0, z1 - z0
    dist = math.hypot(dx, dz)
    count = max(1, round(dist / length))
    yaw = math.degrees(math.atan2(-dz, dx))  # the panel's length is its local x
    for i in range(count):
        if i in skip:
            continue
        t = (i + 0.5) * length / dist
        place(name, x0 + dx * t, z0 + dz * t, yaw, jitter=1.0)


# --- Main street (east-west, along z = 0): north side faces south ---------------
place("shack_plank", -31.0, -8.2, -4)
place("shack_small", -22.5, -7.2, 6)
place("shack_long", -12.5, -7.4, 0)
place("stall", 6.5, -6.2, 0)
place("hall", 22.0, -10.0, 0, jitter=0.5)
# ... south side faces north.
place("shelter", -27.0, 7.6, 180)
place("shack_small", -17.5, 7.8, 186)
place("stall", -8.5, 6.4, 180)
place("shack_small", 0.5, 7.6, 176)
place("shack_long", 10.5, 8.0, 183)
place("shack_long", 23.5, 8.6, 178)
# --- The side road north (along x = 0): houses face it ---------------------------
place("shack_small", -7.0, -17.5, 90)
place("shack_plank", -8.0, -27.5, 92)
place("shack_long", 8.5, -24.0, -90)
place("water_tank", 6.2, -14.0, 20, jitter=10)
# --- Back rows --------------------------------------------------------------------
place("shack_small", -20.0, -17.5, 24, jitter=8)
place("shack_long", -6.0, 18.5, 170, jitter=6)
place("shack_small", 14.5, 18.0, 205, jitter=8)
place("shack_small", -19.0, 19.0, 150, jitter=8)
place("shelter", 31.0, 18.5, 95, jitter=8)
place("shack_plank", 34.5, -3.5 - 12.0, -80, jitter=5)

# --- The crossroads: a market -----------------------------------------------------
place("signpost", 3.4, -3.6, 30, jitter=10)
place("market_table", -3.4, 4.6, 180, jitter=6)
place("market_table", -1.0, -5.2, 8, jitter=6)
place("market_table", 4.8, 4.4, 172, jitter=6)
place("bench", 2.2, -8.6, 85, jitter=10)
place("bench", -11.5, 4.2, 5, jitter=10)
place("crate_stack", 9.6, -4.6, 40, jitter=20)
place("crate", 11.3, -5.2, 15, jitter=30)
place("crate", -5.6, 5.4, 60, jitter=30)
place("oil_drums", -27.5, -5.0, 120, jitter=30)
place("oil_drum", -29.2, -4.4, 0, jitter=90)
place("tyre_stack", -33.8, -5.4, 0, jitter=90)
place("tyre", -25.6, 4.2, 0, jitter=90)
place("tyre", 16.5, 5.2, 0, jitter=90)
place("oil_drum", 15.4, -5.6, 0, jitter=90)
place("oil_drum", 3.2, 5.6, 0, jitter=90)
place("crate_stack", 27.5, -4.4, 200, jitter=20)
place("tyre_stack", -9.5, -13.0, 0, jitter=90)
place("oil_drums", 12.5, -20.5, 250, jitter=30)
place("crate", -11.6, -25.0, 0, jitter=40)

# --- Power line along the main street ---------------------------------------------
for x in (-38.0, -19.0, 14.0, 33.0):
    place("utility_pole", x, -3.9, 90, jitter=4)
for z in (-12.0, -31.0):
    place("utility_pole", -3.6, z, 0, jitter=4)

# --- Checkpoints at the three ways in ---------------------------------------------
# West: a lookout, a chicane of barriers, sandbags either side of the road.
place("watchtower", -41.5, -7.2, 95, jitter=2)
place("sandbag_wall", -45.0, -4.6, 95)
place("sandbag_corner", -44.2, 4.2, 180, jitter=4)
place("sandbag_low", -40.2, 4.4, 5)
place("barrier", -47.5, -1.6, 82)
place("barrier", -51.5, 1.5, 98)
place("barrier", -55.5, -1.4, 85)
place("oil_drums", -43.0, 6.6, 40, jitter=30)
place("tyre_stack", -46.6, 5.0, 0, jitter=90)
place("crate", -39.6, -4.0, 20, jitter=30)
# East.
place("sandbag_wall", 42.0, 4.6, 88)
place("sandbag_low", 42.4, -4.4, 92)
place("barrier", 45.0, 1.5, 84)
place("barrier", 49.0, -1.5, 96)
place("oil_drum", 43.2, -6.0, 0, jitter=90)
place("oil_drum", 43.9, -5.3, 0, jitter=90)
place("tyre", 41.2, 6.6, 0, jitter=90)
place("shelter", 38.0, 8.5, 270, jitter=5)
# North.
place("sandbag_wall", -4.4, -39.0, 2)
place("sandbag_corner", 3.6, -39.4, 270, jitter=4)
place("barrier", 1.3, -42.5, 6)
place("barrier", -1.4, -46.0, -8)
place("oil_drums", 5.8, -37.0, 300, jitter=30)

# --- Yards: tin and reed fences ------------------------------------------------------
run("fence_tin", 16.5, -16.0, 34.5, -16.0)             # behind the hall
run("fence_tin", 16.5, -16.0, 16.5, -13.0)
run("fence_tin", -27.5, -13.5, -15.5, -13.5, skip=(2,))  # behind the north-side shacks
run("fence_tin", -36.5, -12.0, -27.5, -13.5)
run("fence_reed", -12.5, 12.5, -0.5, 12.5, skip=(1,))    # south-side yards
run("fence_reed", 5.5, 13.5, 17.5, 13.0)
run("fence_reed", -23.5, 12.5, -23.5, 21.5)
run("fence_reed", -12.5, -21.5, -12.5, -33.5, skip=(2,))  # along the side road's plots
run("fence_tin", 13.5, -18.0, 13.5, -30.0, skip=(1,))
run("fence_reed", 28.5, 13.5, 36.5, 13.5)


def scene():
    base = load_scene(os.path.join(ASSETS, "scenes", "savanna.json"))
    by_name = {o.get("name"): o for o in base["objects"]}
    objects = []

    terrain = dict(by_name["Terrain"])
    terrain["fields"] = dict(terrain["fields"])
    terrain["fields"].pop("subBiomes", None)
    terrain["children"] = [{
        "id": new_id(), "type": "GameObject", "name": "Outpost clearing", "active": True,
        "position": [0, GROUND, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1],
        "components": [
            {"type": "TerrainStamp", "enabled": True, "fields": {
                "mode": 0, "radius": 64, "falloff": 60, "noiseAmplitude": 0.0, "biome": "Camp", "biomeRadius": 38, "biomeFalloff": 30,
                "biomeStrength": 0.85}},
            # Trees and rocks stay out of the settlement; grass only out of the market (roads and buildings keep it out themselves).
            {"type": "FoliageExclusion", "enabled": True, "fields": {"radius": 52, "falloff": 4, "foliage": True, "grass": False}},
            {"type": "FoliageExclusion", "enabled": True, "fields": {"radius": 11, "falloff": 6, "foliage": False, "grass": True}},
        ]}]
    objects.append(terrain)

    weather = dict(by_name["Weather"])
    weather["fields"] = dict(weather["fields"], startWeather=0)
    objects.append(weather)
    day = dict(by_name["DayNight"])
    day["fields"] = dict(day["fields"], timeOfDay=15.5)
    objects.append(day)

    foliage = dict(by_name["Foliage"])
    keep = ("Baobabs", "Acacias", "Rocks", "Bushes")
    foliage["children"] = json.loads(json.dumps([c for c in foliage["children"] if c["name"] in keep]))
    for layer in foliage["children"]:  # (layers may only avoid layers that are still here)
        fields = layer["components"][0]["fields"]
        if "avoid" in fields:
            fields["avoid"] = ", ".join(a.strip() for a in fields["avoid"].split(",") if a.split(":")[0].strip() in keep)
    objects.append(foliage)
    objects.append(by_name["Grass"])

    def road(name, points, width):
        r = json.loads(json.dumps(by_name["Dirt road"]))
        r["id"] = new_id()
        r["name"] = name
        r["fields"]["width"] = width
        for c in r["components"]:
            if c["type"] == "Spline":
                c["fields"]["points"] = [[x, 0, z, 1] for (x, z) in points]
            elif c["fields"].get("grass"):
                c["fields"]["width"] = width + 2.0
            else:
                c["fields"]["width"] = width + 8.0
        return r

    objects.append(road("Main street", [(-230, 30), (-150, 8), (-90, -4), (-50, 0), (0, 0), (50, 0), (95, 6), (160, -14), (240, 10)], 6.0))
    objects.append(road("North road", [(0, 2), (0, -45), (-6, -85), (10, -150), (-4, -230)], 5.0))

    objects.append({
        "id": new_id(), "type": "GameObject", "name": "Outpost", "active": True,
        "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1], "children": pieces})
    objects.append({
        "id": new_id(), "type": "PlayerStart", "name": "PlayerStart", "active": True,
        "position": [-62.0, GROUND, 1.5], "rotation": quat(-90), "scale": [1, 1, 1]})
    return {"version": base["version"], "objects": objects}


def main():
    path = os.path.join(ASSETS, "scenes", "outpost.json")
    save_scene(path, scene(), indent=1)
    print(f"{len(pieces)} pieces -> {os.path.normpath(path)}")


if __name__ == "__main__":
    main()
