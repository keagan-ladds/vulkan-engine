#!/usr/bin/env python3
"""Writes ``scenes/menu_valley.json``: the main menu's background (docs/27-menu-scene.md). No Blender needed.

    python3 scene.py

The homestead with its yard, the light and the grade are ``scenes/homestead_sunset.json``'s and
``scenes/homestead_village.json``'s, moved into the valley of ``land.py``; ``layout.py`` says where things stand.
"""
import copy
import math
import os
import random
import sys

import layout as L

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from convert_biomes import load_scene, save_scene  # noqa: E402  (biomes and plants are files of their own)

ASSETS = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "sandbox", "assets"))
OLD_GROUND = 8.0                    # the homestead scene's yard: its height,
OLD_YAW = -105.643                  # and how its house stands there


def turn(yaw):
    return [0.0, round(math.sin(math.radians(yaw) / 2), 6), 0.0, round(math.cos(math.radians(yaw) / 2), 6)]


class Writer:
    def __init__(self):
        self.count = 0

    def thing(self, kind, name, position=(0, 0, 0), yaw=0.0, scale=1.0, fields=None, components=(), children=(), prefab=None):
        self.count += 1
        o = {"id": f"3e40a11e{self.count:08x}", "type": kind, "name": name, "active": True, "position": [round(float(v), 3) for v in position],
             "rotation": turn(yaw), "scale": [scale] * 3}
        if fields:
            o["fields"] = fields
        if components:
            o["components"] = [{"type": t, "enabled": True, "fields": f} for t, f in components]
        if children:
            o["children"] = list(children)
        return o

    def model(self, name, path, position, yaw=0.0, scale=1.0, solid=False):
        return self.thing("GameObject", name, position, yaw, scale, components=[("ModelInstance", {"path": f"models/{path}.gltf", "staticColliders": solid})])


def load(name):
    return load_scene(os.path.join(ASSETS, "scenes", name + ".json"))["objects"]


# The homestead scene's things, moved to where the house stands here.
SPIN = math.radians(L.HOUSE_YAW - OLD_YAW)


def moved(x, z):
    c, s = math.cos(SPIN), math.sin(SPIN)
    return L.HOUSE[0] + x * c + z * s, L.HOUSE[2] - x * s + z * c


def move(o):
    x, z = moved(o["position"][0], o["position"][2])
    o["position"] = [round(x, 3), round(o["position"][1] - OLD_GROUND + L.HOUSE[1], 3), round(z, 3)]
    a = math.degrees(2 * math.atan2(o["rotation"][1], o["rotation"][3])) + math.degrees(SPIN)
    o["rotation"] = turn(a)
    return o


def renumber(o, w):
    w.count += 1
    o["id"] = f"3e40a11e{w.count:08x}"
    for c in o.get("children", []):
        renumber(c, w)
    return o


def on_hill(angle, distance, up=0.0):
    x, z = L.seen(angle, distance)
    return x, L.CAMP_LEVEL + up, z


def main():
    w, rng = Writer(), random.Random(4)
    source = {o["name"]: o for o in load("homestead_village")}
    grade = {o["name"]: o for o in load("homestead_sunset")}
    out = []

    # ---- land ---------------------------------------------------------------------------------
    terrain = copy.deepcopy(source["Terrain"])
    old = terrain["fields"]
    terrain["fields"] = {"seed": 9, "size": L.TERRAIN_SIZE, "cellSize": 1.0, "heightmap": "terrain/menu_valley.png", "heightRange": list(L.HEIGHT_RANGE),
                         "proceduralOnHeightmap": 0.0, "borderHeight": 0.0, "borderNoise": 0.0, "borderStart": 10000.0, "borderEnd": 10001.0,
                         "borderRockStart": 10000.0, "borderRockEnd": 10001.0,
                         **{k: old[k] for k in ("biomes", "steepStart", "steepEnd", "brightnessVariation", "detailTexture", "rockMaterial")}}
    for b in terrain["fields"]["biomes"]:
        if "microShadow" in b["material"]:
            b["material"]["microShadow"] = 0.15                     # (more would black out the soil's grain under so low a sun)
    terrain["fields"]["steepStart"], terrain["fields"]["steepEnd"] = 0.5, 0.75
    for c in terrain["children"]:
        move(c)
        f = c["components"][0]["fields"]
        f["radius"], f["falloff"] = 0.0, 0.01                       # (the height map has the yard's level already)
        if c["name"] == "Yard":
            f["biomeRadius"], f["biomeFalloff"] = 13.0, 12.0
    # The camp's trodden earth.
    for k, (a, d, r) in enumerate(((-21, 7.0, 1.3), (-14, 5.9, 0.6), (-27, 8.0, 2.2))):
        x, z = L.seen(a, d)
        terrain["children"].append(w.thing("GameObject", f"Camp {k + 1}", (x, L.CAMP_LEVEL, z), components=[("TerrainStamp", {
            "mode": 0, "radius": 0.0, "falloff": 0.01, "noiseAmplitude": 0.0, "biome": "Dust", "biomeRadius": r, "biomeFalloff": 1.2, "biomeStrength": 0.75})]))
    out.append(terrain)
    points = [[round(x, 2), 0, round(z, 2), round(width / 24.0, 3), 1.0, 1.0, 1.0, 1.0, 0.0] for x, z, width in L.river_points()]
    out.append(w.thing("River", "River", fields={
        "width": 24.0, "depth": 1.9, "bankFalloff": 9.0, "edgeNoise": 3.0, "edgeNoiseScale": 26.0, "smoothing": 400.0, "biome": "Dust", "biomeStrength": 0.7,
        "biomeFalloff": 2.5, "shoreMargin": 1.2, "deepColor": [0.055, 0.052, 0.034, 1.0], "shallowColor": [0.17, 0.13, 0.075, 1.0], "absorption": 0.8,
        "shoreFoam": 0.0, "rippleStrength": 0.10, "caustics": 0.0},
        components=[("Spline", {"closed": False, "points": {"channels": ["depth", "bank", "noise", "speed", "lock"], "points": points}})]))
    out.append(w.model("Mountain", "menu/mountain", (L.MOUNTAIN_AT[0], L.VALLEY, L.MOUNTAIN_AT[1]), scale=L.MOUNTAIN_SCALE))
    out.append(w.model("Ranges", "menu/ranges", (0, 0, 0)))

    # ---- light and grade: the sunset homestead's --------------------------------------------------
    for name in ("Weather", "DayNight", "SceneLook"):
        out.append(renumber(copy.deepcopy(grade[name]), w))
    out[-3]["fields"]["coverageScale"] = 1.32
    out[-2]["fields"].update(timeOfDay=17.77, sunPathYaw=L.SUN_AT - 137.0, timeKeys=False)
    out[-1]["fields"].update(fogBaseHeight=L.VALLEY, fogDensity=0.00028, fogTint=[0.68, 0.66, 1.1], fogHeightFalloff=0.004, fogDistance=7600.0, sunShafts=0.5, cloudScale=11000.0, sunClearing=3.0, cloudOffset=list(L.CLOUDS), cloudWisps=0.9, sunDiskSize=3.5, bloom=0.04, ambient=2.0, exposureEV=0.3)

    # ---- grass, bushes, trees, stones -----------------------------------------------------------
    # Real blades (tools/blender/savanna/blades.py), lit one by one: the sun stands right behind them. Shadows from a
    # simpler level, and only close by: a low sun draws every tuft into several cascades.
    common = {"maxSlope": 0.5, "colorFrequency": 0.05, "heightFrequency": 0.09, "heightVariation": 0.35, "colorA": [1.0, 1.0, 1.0], "colorB": [0.85, 0.8, 0.8], "maxTilt": 0.16,
              "lodDistances": [7.0, 18.0, 45.0], "lodBlend": 3.0, "sway": 0.7, "selfShade": 0.9, "backlight": 3.0, "bladeLight": 1.0, "fadeStart": 30.0}
    near = {"biomes": "*:1, Yard:-2.2, Dust:-2", "shadowDistance": 12.0, "shadowLod": 1, "radius": 130.0, "farDensity": 0.45}
    for name, mesh, seed, fields in (
            ("Thatching grass", "blades_thatch", 200, {**near, "spacing": 0.42, "minHeight": 0.45, "maxHeight": 0.85, "patchFrequency": 0.09, "patchContrast": 2.6, "patchOffset": 0.45}),
            ("Red oat grass", "blades_red_oat", 201, {**near, "spacing": 0.38, "minHeight": 0.40, "maxHeight": 0.72, "patchFrequency": 0.07, "patchContrast": 2.4, "patchOffset": 0.2}),
            ("Tussock", "blades_tussock", 202, {"biomes": "*:1, Yard:-1.6, Dust:-1.4", "spacing": 0.30, "minHeight": 0.16, "maxHeight": 0.36, "radius": 90.0, "farDensity": 0.4,
                                                "castShadows": False}),
            # The plain's, beyond them.
            ("Dropseed", "grass_dropseed", 205, {"maxGroundHeight": L.CAMP_LEVEL - 5.0, "biomes": "*:0.8, Yard:-2, Dust:-0.6", "spacing": 0.8, "minHeight": 0.6, "maxHeight": 0.95, "castShadows": False,
                                                 "colorA": [1.3, 1.06, 0.62], "colorB": [1.1, 0.86, 0.47], "lodDistances": [9.0, 24.0, 60.0],
                                                 "patchFrequency": 0.03, "patchContrast": 3.0, "patchOffset": 0.4, "radius": 260.0, "fadeStart": 90.0, "farDensity": 0.4})):
        out.append(w.thing("GrassLayer", name, fields={**common, "mesh": f"models/savanna/{mesh}.gltf", "seed": seed, **fields}))
    foliage = copy.deepcopy(source["Foliage"])
    foliage["children"] = [c for c in foliage["children"] if c["name"] not in ("Trench pebbles",)]
    edits = foliage["components"][0]["fields"]
    added = []
    for a in edits["added"]:
        if a["layer"] in ("Acacias", "Trench pebbles"):
            continue
        a["x"], a["z"] = (round(v, 3) for v in moved(a["x"], a["z"]))
        a["yaw"] = round(a["yaw"] + SPIN, 3)
        added.append(a)
    placed = {"spacing": 0.5, "probability": 0.0, "minScale": 1.0, "maxScale": 1.0, "jitter": 1.0, "tint": 0.0, "alignToNormal": 0.0, "biomes": "*:0",
              "maxSlope": 1.0, "colliderDistance": 0}

    def layer(name, meshes, seed, **fields):
        return w.thing("GameObject", name, components=[("FoliageType", {"mesh": " | ".join(f"models/{m}.gltf" for m in meshes), "seed": seed, **fields})])
    # Trees by hand, where the picture wants them: (degrees, metres, height, model).
    foliage["children"].append(layer("Flat crowns", ["savanna/umbrella_thorn"], 71, **{**placed, "tint": 0.08}, sink=0.05, viewDistance=1500, shadowDistance=160, maxInstances=256))
    foliage["children"].append(layer("Camp tree", ["savanna/camp_thorn"], 70, **placed, sink=0.05, viewDistance=300, shadowDistance=60, maxInstances=8))
    for a, d, height in L.TREES + (L.CAMP_TREE,):
        x, z = L.seen(a, d)
        turn, camp = round(rng.uniform(0, 6.28), 2), (a, d, height) == L.CAMP_TREE     # (the camp's was drawn for this view: not turned)
        added.append({"layer": "Camp tree" if camp else "Flat crowns", "x": round(x, 2), "z": round(z, 2), "yaw": 0.0 if camp else turn,
                      "scale": round(height / (7.9 if camp else 7.96), 3), "variant": 0})
    # And by rule over the plain: thorn trees, bushes along the river and in patches.
    wild = {"jitter": 1.0, "alignToNormal": 0.0, "maxSlope": 0.45, "colliderDistance": 0}
    foliage["children"] += [
        layer("Plain trees", ["savanna/umbrella_thorn", "savanna/desert_date", "savanna/small_thorn"], 72, spacing=30.0, probability=0.45, minScale=0.5, maxScale=0.95, tint=0.12,
              sink=0.05, biomes="Plain:1, Yard:-3, Dust:-1", viewDistance=1500, shadowDistance=170, maxInstances=4000, **wild),
        # The dark scrub: closed clumps that run together into thickets, on every rise and along the river.
        # (Shadows only close by: a clump that shades itself lets none of the evening sun through and turns black.)
        layer("Thickets", ["savanna/thicket"], 74, spacing=5.0, probability=0.85, clusterFrequency=0.014, clusterCoverage=0.42, minScale=0.45, maxScale=1.5,
              tint=0.16, sink=0.12, biomes="Plain:1, Yard:-3, Dust:-0.8", viewDistance=1500, shadowDistance=40, maxInstances=40000, **wild),
        layer("Lone thickets", ["savanna/thicket"], 75, spacing=8.5, probability=0.5, minScale=0.22, maxScale=1.0,
              tint=0.16, sink=0.12, biomes="Plain:1, Yard:-2, Dust:-0.5", viewDistance=1200, shadowDistance=40, maxInstances=30000, **wild),
        layer("Plain bushes", ["savanna/raisin_bush", "savanna/sicklebush", "savanna/guarri", "savanna/croton"], 73, spacing=11.0, probability=0.6, minScale=0.6, maxScale=1.4,
              tint=0.14, sink=0.04, biomes="Plain:1, Yard:-2, Dust:-0.6", viewDistance=300, shadowDistance=100, maxInstances=8000, **wild)]
    # (None of them on the hilltop: the camera and the camp are there.)
    out.append(w.thing("GameObject", "Hilltop", (L.HILL[0], L.CAMP_LEVEL, L.HILL[1]), components=[("FoliageExclusion", {"radius": 21.0, "foliage": True, "grass": False})]))
    for c in foliage["children"]:
        if c["name"] == "Acacias":
            c["components"][0]["fields"].update(spacing=70.0, viewDistance=600, maxHeight=L.VALLEY + 1.0)
    edits["added"] = added
    renumber(foliage, w)
    out.append(foliage)

    # ---- the homestead --------------------------------------------------------------------------
    house = move(copy.deepcopy(source["Homestead"]))
    house["children"] = [c for c in house["children"] if c["name"] not in ("Hills", "Thorn tree T2")]
    out.append(renumber(house, w))
    for name in ("Path back", "Path main", "Path to_tap"):
        p = copy.deepcopy(source[name])
        for q in p["components"][0]["fields"]["points"]:
            q[0], q[2] = (round(v, 2) for v in moved(q[0], q[2]))
        out.append(renumber(p, w))
    out.append(renumber(move(copy.deepcopy(source["Yard cover"])), w))
    x, z = L.seen(*L.JEEP[:2])
    jeep = w.thing("", "Jeep", (x, L.HOUSE[1], z), L.JEEP[2])
    out.append({"prefab": "prefabs/militia/jeep.prefab", **{k: jeep[k] for k in ("id", "position", "rotation", "scale")}})
    for name, posts in L.FENCES.items():
        out.append(w.thing("SplineInstancer", name, fields={"mesh": "models/homestead/fence_wood.gltf", "spacing": 2.44, "followGround": True, "alignToPath": True,
                                                         "viewDistance": 250.0, "shadowDistance": 90.0, "collision": False},
                           components=[("Spline", {"closed": False, "points": [[round(v, 2) for v in (L.seen(a, d)[0], 0, L.seen(a, d)[1])] + [0] for a, d in posts]})]))
    a, d, yaw = L.SHED
    x, z = L.seen(a, d)
    out.append(w.model("Shed", "outpost/shack_plank", (x, L.HOUSE[1], z), yaw, 0.8))
    # A lamp under the porch roof, on the side of the house that looks at the hill.
    x, z = (h + (e - h) * 5.0 / 57.0 for h, e in ((L.HOUSE[0], L.EYE[0]), (L.HOUSE[2], L.EYE[2])))
    out.append(w.thing("GameObject", "Porch light", (x, L.HOUSE[1] + 2.5, z), components=[("PointLight", {
        "color": [1.0, 0.6, 0.26], "intensity": 14.0, "range": 9.0, "castShadows": False, "sourceRadius": 0.05})]))
    # The rubbish fire behind the house: black smoke that leans with the wind.
    x, z = L.seen(*L.SMOKE)
    out.append(w.thing("GameObject", "Smoke", (x, L.HOUSE[1] + 0.8, z), components=[("ParticleEmitter", {
        "rate": 60.0, "maxParticles": 1200, "prewarm": 40.0, "lifetimeMin": 10.0, "lifetimeMax": 18.0, "spawnRadius": 0.12, "velocity": [-0.6, 2.0, 0.0],
        "velocityRandom": [0.1, 0.25, 0.1], "gravity": [-0.05, -0.05, 0.0], "windInfluence": 0.0, "sizeStart": 0.25, "sizeEnd": 1.3, "sizeRandom": 0.6,
        "colorStart": [0.036, 0.029, 0.025, 0.3], "colorMid": [0.036, 0.029, 0.025, 0.9], "colorEnd": [0.045, 0.037, 0.032, 0.0], "midPoint": 0.1,
        "rotationSpeed": 0.35, "softness": 1.5, "sprite": "Smoke"})]))

    # ---- the hilltop ----------------------------------------------------------------------------
    for name, path, a, d, up, yaw, size in L.CAMP:
        out.append(w.model(name, path, on_hill(a, d, up), yaw, size))

    out.append(w.model("Man", "menu/man", L.MAN, L.MAN_YAW))
    lantern = next(c for c in L.CAMP if c[0] == "Lantern")
    out.append(w.thing("GameObject", "Lantern light", on_hill(lantern[2], lantern[3], lantern[4] + 0.17), components=[("PointLight", {
        "color": [1.0, 0.62, 0.28], "intensity": 4.0, "range": 5.0, "castShadows": True, "sourceRadius": 0.03})]))

    for name, (at, color, bright, reach, size) in L.LIGHTS.items():
        out.append(w.thing("GameObject", name, at, components=[("PointLight", {
            "color": list(color), "intensity": bright, "range": reach, "castShadows": False, "sourceRadius": size})]))

    # ---- life --------------------------------------------------------------------------------------
    # The egrets' round: a long oval across the picture, from its left edge over the river and back.
    x, z = L.seen(2.0, 50.0)
    oval = [[round(-32.0 * math.cos(k * math.tau / 10), 2), 0.0, round(14.0 * math.sin(k * math.tau / 10), 2), 0.0] for k in range(10)]
    out.append(w.thing("Flock", "Egrets", (x, L.VALLEY, z), fields={
        "model": "models/wildlife/cattle_egret.gltf", "habitat": 1, "count": 24, "seed": 3, "height": [20.0, 25.0], "spread": 5.0,
        # (the fields' defaults are a fish's)
        "routeSpeed": 8.5, "cruiseSpeed": 8.5, "burstSpeed": 14.0, "turnRate": 70.0, "spacing": 1.6, "sight": 8.0, "fleeDistance": 0.0,
        "beatRate": 3.2, "beatSize": 0.6,
        "viewDistance": 900.0, "shadowDistance": 0.0}, components=[("Spline", {"closed": True, "points": oval})]))
    # The camera of the picture: the menu looks from here (MainMenu.cpp), and the player starts here in a test.
    view = w.thing("GameObject", "Menu view", L.EYE)
    p = math.radians(L.PITCH) / 2
    view["rotation"] = [round(math.sin(p), 6), 0.0, 0.0, round(math.cos(p), 6)]
    out.append(view)
    out.append(w.thing("PlayerStart", "PlayerStart", (L.EYE[0], L.CAMP_LEVEL + 0.3, L.EYE[2] + 1.0)))

    path = os.path.join(ASSETS, "scenes", "menu_valley.json")
    save_scene(path, {"version": 1, "objects": out}, indent=1)
    print("wrote", path, len(added), "placed plants")


main()
