#!/usr/bin/env python3
"""The tigerfish's river: ``scenes/tigerfish_river.json``, a small light scene to look at the shoal in.

    python3 river_scene.py

160 m of bushveld with one clear stream through it (docs/26-wildlife.md): the ground, the grass and the grade are the
sunset homestead's, the hour is mid-morning so that the sun reaches the bed. No Blender needed.
"""
import copy
import math
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from convert_biomes import load_scene, save_scene  # noqa: E402  (biomes and plants are files of their own)

SCENES = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "sandbox", "assets", "scenes"))
GROUND = 8.0


def ground(name, folder, texture, size, tint, height=0.03, **more):
    maps = {k: f"textures/{folder}/{texture}_{k}.jpg" for k in ("albedo", "normal", "roughness", "ao", "height")}
    return {"name": name, "color": [0.4, 0.33, 0.2], "color2": [0.4, 0.33, 0.2], "coverage": 0.0,
            "material": {**maps, "heightScale": height, "size": size, "tint": tint, "normalStrength": 1.0, "biomeColor": 0.0}, **more}


def main():
    source = {o["name"]: o for o in load_scene(os.path.join(SCENES, "homestead_sunset.json"))["objects"]}
    count = [0]

    def thing(kind, name, position=(0, 0, 0), fields=None, components=None, yaw=0.0):
        count[0] += 1
        o = {"id": f"715e4f15{count[0]:08x}", "type": kind, "name": name, "active": True, "position": list(position),
             "rotation": [0, math.sin(math.radians(yaw) / 2), 0, math.cos(math.radians(yaw) / 2)], "scale": [1, 1, 1]}
        if fields:
            o["fields"] = fields
        if components:
            o["components"] = [{"type": t, "enabled": True, "fields": f} for t, f in components]
        return o

    def like(name, **fields):
        o = copy.deepcopy(source[name])
        return thing(o["type"], o["name"], fields={**o["fields"], **fields})

    terrain = like("Terrain", size=160.0, cellSize=1.0, noiseAmplitude=0.6, noiseFrequency=0.02, baseHeight=GROUND, waves=[0, 0.01, 0.01],
                   borderHeight=0.0, borderNoise=0.0, borderStart=70.0, borderEnd=80.0, borderRockStart=1000.0, borderRockEnd=1001.0)
    plain = terrain["fields"]["biomes"][0]
    terrain["fields"]["biomes"] = [plain, ground("Bed", "desert", "river_sand", 2.2, [0.95, 0.86, 0.70], 0.02),
                                   ground("Stones", "desert", "gravel_plain", 2.0, [0.62, 0.58, 0.48], 0.05)]
    # A lazy S from north to south, wider and deeper in its middle bend.
    course = [(-14, -84, 1.0, 1.0), (-6, -56, 1.0, .9), (6, -32, 1.0, 1.0), (4, -12, 1.25, 1.15), (-5, 8, 1.2, 1.2), (-6, 30, 1.0, 1.0), (6, 56, 1.0, .9), (10, 84, 1.0, 1.0)]
    river = thing("River", "River", fields={
        "width": 9.0, "depth": 1.7, "bankFalloff": 5.0, "edgeNoise": 0.8, "edgeNoiseScale": 7.0, "smoothing": 60.0, "biome": "Stones", "biomeStrength": 1.0,
        "biomeFalloff": 1.5, "shoreMargin": 0.6, "deepColor": [0.035, 0.075, 0.055, 1.0], "shallowColor": [0.16, 0.19, 0.12, 1.0], "absorption": 0.30,
        "shoreFoam": 0.0, "rippleStrength": 0.10, "caustics": 0.6, "causticScale": 0.45, "underwaterFog": 0.4, "clearFoliage": False}, components=[("Spline", {"closed": False, "points": {
            "channels": ["depth", "bank", "noise", "speed", "lock"], "points": [[x, 0, z, w, d, 1.0, 1.0, 1.0, 0.0] for x, z, w, d in course]}})])

    def stones(name, meshes, spacing, probability, low, high, seed, biomes, sink):
        return thing("GameObject", name, components=[("FoliageType", {
            "mesh": " | ".join(meshes), "spacing": spacing, "probability": probability, "minScale": low, "maxScale": high, "jitter": 1.0, "tint": 0.06, "sink": sink,
            "alignToNormal": 0.8, "seed": seed, "biomes": biomes, "maxSlope": 0.6, "viewDistance": 60, "shadowDistance": 25, "maxInstances": 3000,
            "colliderDistance": 0})])
    foliage = thing("Foliage", "Foliage", fields={"edgeMargin": 4, "preload": True})
    foliage["children"] = [
        stones("Pebbles", [f"models/showcase/namaqualand_stones_01_{c}.gltf" for c in "abcde"], 1.1, 0.55, 0.6, 1.7, 11, "Stones:1.4, Plain:-3", 0.02),
        stones("Rocks", [f"models/showcase/namaqualand_rocks_01_{c}.gltf" for c in "abcd"], 3.4, 0.5, 0.5, 1.2, 12, "Stones:1.3, Plain:-0.8", 0.06)]
    grass = [like(n, biomes="Plain:1, Bed:-3, Stones:-3", radius=45.0, spacing=0.7, castShadows=False, colorA=[0.80, 0.86, 0.60], colorB=[0.66, 0.70, 0.52])
             for n in ("Short grass", "Tall grass")]
    shoal = thing("Flock", "Tigerfish", (0, GROUND, 0), {
        "model": "models/wildlife/tigerfish.gltf", "habitat": 0, "count": 46, "scaleRange": [0.75, 1.2], "seed": 5, "route": "River", "routeFrom": 75.0,
        "routeTo": 108.0, "routeSpeed": 0.22, "spread": 1.7, "height": [0.22, 0.28], "spacing": 0.42, "sight": 1.7, "cruiseSpeed": 0.55, "burstSpeed": 3.2,
        "viewDistance": 60.0, "shadowDistance": 30.0})
    objects = grass + [terrain, like("Weather"), like("DayNight", timeOfDay=10.2), like("SceneLook", sunDiskSize=3.0, sunDiskBrightness=1.0, haze=1.0, temperature=0.0, exposureEV=-0.3),
                       foliage, river, shoal, thing("PlayerStart", "PlayerStart", (13.0, GROUND + 0.5, 6.0), yaw=80.0)]
    path = os.path.join(SCENES, "tigerfish_river.json")
    save_scene(path, {"version": 1, "objects": objects}, indent=1)
    print("wrote", path)


main()
