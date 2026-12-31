#!/usr/bin/env python3
"""Writes the sandbox scene of the jungle plants: ``scenes/jungle.json``.

    python3 game_scene.py [--assets DIR]

A terrain whose only ground is forest floor, a foot trail through it, and one ``FoliageType`` layer per
plant of ``export.py`` (``models/jungle/<name>.gltf``): emergent kapoks far apart, a canopy of limbali,
umbrella trees and palms between them, and the understory in thickets. The numbers of the layers are in
``LAYERS``; edit them here (or in the editor, then copy them back) and run this again.

Load it with ``veplayer sandbox --scene scenes/jungle.json`` (docs/20-jungle-foliage.md).
"""
import argparse
import json
import math
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from convert_biomes import save_scene  # noqa: E402  (biomes and plants are files of their own)

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.abspath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))

GROUND = {"albedo": "textures/ground/leaves_albedo.png", "normal": "textures/ground/leaves_normal.png",
          "roughness": "textures/ground/leaves_roughness.png", "ao": "textures/ground/leaves_ao.png", "size": 2.5, "tint": [1.0, 1.0, 1.0],
          "normalStrength": 1.0}
SOIL = {"albedo": "textures/ground/soil_albedo.png", "normal": "textures/ground/soil_normal.png", "roughness": "textures/ground/soil_roughness.png",
        "ao": "textures/ground/soil_ao.png", "size": 3.0, "tint": [0.75, 0.7, 0.62], "normalStrength": 1.0, "biomeColor": 0.6}
ROCK = {"albedo": "textures/ground/rock_albedo.png", "normal": "textures/ground/rock_normal.png", "roughness": "textures/ground/rock_roughness.png",
        "ao": "textures/ground/rock_ao.png", "size": 8.0, "tint": [1.0, 1.05, 1.0], "normalStrength": 1.0}

#: the map's side, metres. A forest is dense everywhere, so a small map: the layers below ask for a few
#: hundred thousand plants on a square kilometre, most of them ferns and arrowroot.
SIZE = 1024.0
#: what every tree layer shares, and every understory layer
TREE = {"tint": 0.1, "sink": 0.25, "minHeight": 0.4, "maxSlope": 0.5, "biomes": "*:1", "biomeThreshold": 0.0, "viewDistance": 700,
        "shadowDistance": 160, "colliderSurface": "Wood", "farDistance": 2500, "windSway": 0.02, "windBranch": 0.05, "windFlutter": 0.006, "impostor": True,
        "meshLevels": 3, "lodThresholds": [0.3, 0.12, 0.04], "promoteDistance": 8, "promoteType": "ChoppableTree"}
LOW = {"tint": 0.12, "sink": 0.05, "minHeight": 0.3, "maxSlope": 0.6, "biomes": "*:1", "biomeThreshold": 0.0, "shadowDistance": 50,
       "collision": "None", "windSway": 0.01, "windBranch": 0.035, "windFlutter": 0.008, "impostor": False, "meshLevels": 3}

#: layer name -> (model, base fields, its own fields). Order matters: a layer can only avoid the ones before it.
LAYERS = [
    ("Kapoks", "kapok", TREE, {"spacing": 48, "probability": 0.55, "minScale": 0.85, "maxScale": 1.15, "maxInstances": 3000, "farMaxInstances": 6000,
                               "viewDistance": 1000, "lodThresholds": [0.45, 0.18, 0.05]}),
    ("Limbali", "limbali", TREE, {"spacing": 12, "probability": 0.8, "minScale": 0.8, "maxScale": 1.25, "clusterFrequency": 0.006,
                                  "clusterCoverage": 0.8, "avoid": "Kapoks:7", "maxInstances": 30000, "farMaxInstances": 40000}),
    ("Umbrella trees", "umbrella_tree", TREE, {"spacing": 15, "probability": 0.55, "minScale": 0.8, "maxScale": 1.2, "avoid": "Kapoks:5, Limbali:4",
                                              "maxInstances": 12000, "farMaxInstances": 16000, "windSway": 0.03, "windBranch": 0.06}),
    ("Oil palms", "oil_palm", TREE, {"spacing": 26, "probability": 0.45, "minScale": 0.85, "maxScale": 1.15, "avoid": "Kapoks:5, Limbali:3",
                                     "maxInstances": 6000, "farMaxInstances": 9000, "windSway": 0.03, "windBranch": 0.08, "windFlutter": 0.008}),
    ("Raffia palms", "raffia_palm", TREE, {"spacing": 34, "probability": 0.4, "minScale": 0.85, "maxScale": 1.1, "avoid": "Kapoks:6, Limbali:3, Oil palms:6",
                                           "maxInstances": 4000, "farMaxInstances": 6000, "windSway": 0.03, "windBranch": 0.08, "windFlutter": 0.008}),
    ("Dragon trees", "dragon_tree", TREE, {"spacing": 30, "probability": 0.3, "minScale": 0.8, "maxScale": 1.2,
                                           "avoid": "Kapoks:4, Limbali:2.5, Umbrella trees:3", "maxInstances": 4000, "farMaxInstances": 4000,
                                           "viewDistance": 400, "farDistance": 900}),
    ("Wild bananas", "wild_banana", LOW, {"spacing": 9, "probability": 0.45, "minScale": 0.8, "maxScale": 1.2, "clusterFrequency": 0.02,
                                          "clusterCoverage": 0.3, "avoid": "Kapoks:3, Limbali:1.5", "viewDistance": 300, "windSway": 0.02, "windBranch": 0.06, "windFlutter": 0.01}),
    ("Shrubs", "understory_shrub", LOW, {"spacing": 4.0, "probability": 0.6, "minScale": 0.7, "maxScale": 1.5, "avoid": "Kapoks:2.5, Limbali:1.2",
                                         "viewDistance": 260}),
    ("Wild ginger", "wild_ginger", LOW, {"spacing": 3.6, "probability": 0.6, "minScale": 0.7, "maxScale": 1.2, "clusterFrequency": 0.03,
                                         "clusterCoverage": 0.4, "avoid": "Kapoks:2.5, Limbali:1", "viewDistance": 220}),
    ("Arrowroot", "arrowroot", LOW, {"spacing": 1.9, "probability": 0.75, "minScale": 0.75, "maxScale": 1.25, "clusterFrequency": 0.025,
                                     "clusterCoverage": 0.55, "avoid": "Kapoks:2.5, Limbali:0.9", "viewDistance": 180}),
    ("Swamp arums", "swamp_arum", LOW, {"spacing": 4.5, "probability": 0.4, "minScale": 0.8, "maxScale": 1.3, "clusterFrequency": 0.04,
                                        "clusterCoverage": 0.3, "avoid": "Kapoks:2.5, Limbali:0.9", "viewDistance": 150}),
    ("Ferns", "sword_fern", LOW, {"spacing": 1.7, "probability": 0.55, "minScale": 0.7, "maxScale": 1.4, "avoid": "Kapoks:2, Limbali:0.8",
                                  "viewDistance": 120, "shadowDistance": 30}),
]
#: grass layer -> (grass model, shortest and tallest tuft m, spacing m, its own fields). The forest's grasses are made
#: by the savanna's grass tools (``../savanna/grasses.py``, the "forest" atlas), so their models are in models/savanna.
#: Patches of noise share the floor out: basket grass in a mat over much of it, the taller ones in clumps and stands.
GRASS = [
    ("Basket grass", "basket", (0.14, 0.26), 0.34, {"patchFrequency": 0.03, "patchContrast": 2.5, "patchOffset": 0.05, "radius": 45.0,
                                                    "fadeStart": 24.0, "farDensity": 0.35, "castShadows": False}),
    ("Forest sedge", "forest_sedge", (0.4, 0.7), 0.6, {"patchFrequency": 0.045, "patchContrast": 3.0, "patchOffset": -0.3, "radius": 70.0,
                                                       "fadeStart": 40.0, "farDensity": 0.4}),
    ("Forest grass", "forest_grass", (0.6, 1.0), 0.7, {"patchFrequency": 0.035, "patchContrast": 3.0, "patchOffset": -0.25, "radius": 80.0,
                                                       "fadeStart": 45.0, "farDensity": 0.4}),
    ("Palm grass", "palm_grass", (1.3, 1.9), 1.0, {"patchFrequency": 0.018, "patchContrast": 3.5, "patchOffset": -0.35, "radius": 120.0,
                                                   "fadeStart": 60.0, "farDensity": 0.5}),
]
#: where a tuft changes level (m): cards to 10 m, three plain cards to 26 m, then the far blades (no cut-out)
GRASS_LODS = [10.0, 26.0, 60.0]
#: the foot trail, as (x, z) across the middle of the map
TRAIL = [(-140, 60), (-95, 28), (-55, 22), (-20, 4), (14, -6), (48, 8), (85, 2), (130, -30), (170, -34)]


def obj(n, kind, name, fields=None, components=None, children=None, position=(0, 0, 0), rotation=(0, 0, 0, 1)):
    """A scene object with a stable id."""
    o = {"id": "%016x" % (0x1b09_1e00_0000_0000 + n), "type": kind, "name": name, "active": True, "position": list(position),
         "rotation": list(rotation), "scale": [1, 1, 1]}
    if fields is not None:
        o["fields"] = fields
    if components:
        o["components"] = [{"type": t, "enabled": True, "fields": f} for t, f in components]
    if children:
        o["children"] = children
    return o


def grass_layer(n, name, grass, height, spacing, own):
    """One GrassLayer of the tuft of ``grass``. No ``texture``: each level of the model brings its own material
    (the cards their cut-out atlas, the far blades none)."""
    fields = {"biomes": "*:1, Trail:-2", "biomeThreshold": 0.0, "maxSlope": 0.5, "colorFrequency": 0.06, "heightFrequency": 0.09,
              "heightVariation": 0.3, "colorA": [0.6, 0.74, 0.46], "colorB": [0.48, 0.64, 0.38], "maxTilt": 0.14, "seed": n, "fragmentShader": "",
              "castShadows": True, "shadowDistance": 30.0, "spacing": spacing, "minHeight": height[0], "maxHeight": height[1],
              "lodDistances": GRASS_LODS, "lodBlend": 5.0, "texture": "", "alphaCutoff": 0.5, "sway": 0.5, "selfShade": 1.0,
              "mesh": f"models/savanna/grass_{grass}.gltf"}
    fields.update(own)
    return obj(n, "GrassLayer", name, fields)


def scene(assets, start=(-20.0, 4.0, 90.0)):
    """The scene as a dict. start: where the player stands, (x, z, heading in degrees)."""
    with open(os.path.join(assets, "models", "jungle", "jungle_plants.json")) as f:
        plants = json.load(f)
    terrain = obj(1, "Terrain", "Terrain", {
        "seed": 7, "size": SIZE, "cellSize": 2.0,
        "biomes": [{"name": "Jungle", "color": [0.2, 0.22, 0.1], "color2": [0.27, 0.24, 0.12], "colorNoiseFrequency": 0.01, "colorNoiseSeed": 33,
                    "patchColor": [0.25, 0.18, 0.1], "patchFrequency": 0.02, "patchSeed": 43, "patchCoverage": 0.3, "patchStrength": 0.6,
                    "material": GROUND},
                   {"name": "Trail", "color": [0.3, 0.22, 0.14], "color2": [0.3, 0.22, 0.14], "material": SOIL}],
        "borderStart": SIZE * 0.4, "borderEnd": SIZE * 0.495, "borderHeight": 60.0, "borderNoise": 40.0, "borderRockStart": SIZE * 0.42,
        "borderRockEnd": SIZE * 0.49,
        "detailTexture": "textures/ground_detail.png", "rockMaterial": ROCK})
    layers = []
    for k, (name, model, base, own) in enumerate(LAYERS):
        fields = dict(base)
        fields.update(own)
        fields.update(mesh=f"models/jungle/{model}.gltf", seed=2100 + k)
        if base is TREE and any(v["trunk_radius"] for v in plants[model]):
            fields["states"] = f"Stump = models/jungle/{model}_stump.gltf"
        else:
            fields.pop("promoteDistance", None)
            fields.pop("promoteType", None)
        layers.append(obj(100 + k, "GameObject", name, components=[("FoliageType", fields)]))
    trail = obj(20, "TerrainSpline", "Trail", {"width": 1.6, "falloff": 2.5, "smoothing": 20.0, "biome": "Trail", "biomeStrength": 0.9,
                                               "biomeFalloff": 1.5, "flatten": False},
                components=[("Spline", {"closed": False, "points": [[x, 0, z, 1] for x, z in TRAIL]}),
                            ("FoliageExclusion", {"spline": True, "width": 3.2, "falloff": 1.0, "foliage": True, "grass": True})])
    return {"version": 1, "objects": [
        terrain,
        obj(2, "Weather", "Weather", {"startWeather": 0, "rainSound": "audio/rain_loop.wav", "stormSound": "audio/rain_thunder_loop.wav",
                                      "windSound": "audio/wind_loop.wav"}),
        obj(3, "DayNightCycle", "DayNight", {"timeOfDay": 14.5, "timeKeys": True}),
        # damp air between the trunks, shafts where the sun gets through, and nothing of the savanna camp
        obj(4, "SceneLook", "SceneLook", {"gameProps": False, "fogDensity": 0.006, "fogHeightFalloff": 0.02, "fogBaseHeight": 0.0, "sunShafts": 1.0,
                                          "haze": 2.2, "groundAlbedo": [0.07, 0.09, 0.035], "groundBounce": 1.5}),
        obj(5, "Foliage", "Foliage", {"edgeMargin": 45, "colliderFocus": "Player", "preload": True}, children=layers),
        trail,
        *[grass_layer(200 + k, *row) for k, row in enumerate(GRASS)],
        obj(6, "PlayerStart", "PlayerStart", position=(start[0], 6.0, start[1]),
            rotation=(0.0, round(-math.sin(math.radians(start[2]) / 2), 6), 0.0, round(math.cos(math.radians(start[2]) / 2), 6))),
    ]}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=ASSETS, help="the game's assets folder")
    ap.add_argument("--start", default="-20,4,90", help="where the player stands: x,z,heading in degrees (for a look from somewhere else)")
    args = ap.parse_args(argv)
    path = os.path.join(args.assets, "scenes", "jungle.json")
    save_scene(path, scene(args.assets, tuple(float(v) for v in args.start.split(","))), indent=2)
    print(f"{len(LAYERS)} foliage layers, {len(GRASS)} grass layers -> {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
