#!/usr/bin/env python3
"""Writes the sandbox scene of the savanna plants and grasses: ``scenes/savanna_foliage.json``.

    python3 game_scene.py [--assets DIR] [--start x,z,heading]

A square kilometre of East African thorn savanna made of what ``export.py`` writes: a red-oat sward with
patches of grazed lawn, tussock and spear grass; umbrella thorns, desert dates and stink-bark acacias
scattered over it with groves of small thorn trees, whistling thorn on the clay, corkwoods, dead trees,
candelabra euphorbias and termite mounds carrying their thickets; a dry river whose banks carry fever trees,
figs, sausage trees, guarri and tall thatching grass; kopjes of granite blocks with boulders scattered about them and
stones in the grass (``rocks.py``); and a dirt track. The numbers of the layers are in ``TREES``, ``LOWS``,
``ROCKS`` and ``GRASS``; edit them here (or in the editor, then copy them back) and run this again.

Load it with ``SAVANNA_SCENE=scenes/savanna_foliage.json`` (docs/21-savanna-foliage.md).
"""
import argparse
import json
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.abspath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
sys.path.insert(0, HERE)

import grasses  # noqa: E402

GROUND = {"albedo": "textures/ground/soil_albedo.png", "normal": "textures/ground/soil_normal.png", "roughness": "textures/ground/soil_roughness.png",
          "ao": "textures/ground/soil_ao.png", "size": 3.0, "tint": [1.0, 1.0, 1.0], "normalStrength": 1.0, "biomeColor": 0.9}
SAND = {"albedo": "textures/ground/sand_albedo.png", "normal": "textures/ground/sand_normal.png", "roughness": "textures/ground/sand_roughness.png",
        "ao": "textures/ground/sand_ao.png", "size": 4.0, "tint": [0.95, 0.9, 0.84], "normalStrength": 1.0}
TRACK = dict(GROUND, tint=[0.85, 0.75, 0.65], biomeColor=0.6)
ROCK = {"albedo": "textures/ground/rock_albedo.png", "normal": "textures/ground/rock_normal.png", "roughness": "textures/ground/rock_roughness.png",
        "ao": "textures/ground/rock_ao.png", "size": 8.0, "tint": [1.1, 1.05, 1.0], "normalStrength": 1.0}

SIZE = 1024.0
#: the big trees: impostors far away, a stump when felled
BIG = {"tint": 0.1, "sink": 0.2, "minHeight": 0.4, "maxSlope": 0.5, "biomes": "*:1, Riverbank:-1, River:-2, Track:-2", "biomeThreshold": 0.0,
       "viewDistance": 900, "shadowDistance": 180, "colliderSurface": "Wood", "farDistance": 2500, "windSway": 0.02, "windBranch": 0.05,
       "windFlutter": 0.006, "impostor": True, "meshLevels": 3, "lodThresholds": [0.3, 0.12, 0.04], "promoteDistance": 8, "promoteType": "ChoppableTree"}
#: the small trees: no impostors (they are gone before they would need one)
SMALL = dict(BIG, viewDistance=420, shadowDistance=90, impostor=False, lodThresholds=[0.25, 0.1, 0.03], windSway=0.025, windBranch=0.06)
#: shrubs and low plants: no collider
LOW = {"tint": 0.12, "sink": 0.05, "minHeight": 0.3, "maxSlope": 0.6, "biomes": "*:1, River:-2, Track:-2", "biomeThreshold": 0.0, "shadowDistance": 60,
       "collision": "None", "windSway": 0.012, "windBranch": 0.04, "windFlutter": 0.008, "impostor": False, "meshLevels": 3, "viewDistance": 260}
#: the river banks only: the bank biome's own weight (a "*" term adds to every biome, so "Riverbank:1, *:-1" is nothing)
RIVERBANK = "Riverbank:1"

#: layer name -> (model, base fields, its own fields). Order matters: a layer can only avoid the ones before it.
TREES = [
    ("Umbrella thorns", "umbrella_thorn", BIG, {"spacing": 42, "probability": 0.5, "minScale": 0.85, "maxScale": 1.2, "maxInstances": 2000,
                                                "farMaxInstances": 4000, "viewDistance": 1200}),
    ("Desert dates", "desert_date", BIG, {"spacing": 70, "probability": 0.4, "minScale": 0.85, "maxScale": 1.15, "avoid": "Umbrella thorns:8",
                                          "maxInstances": 800, "farMaxInstances": 1500}),
    ("Stink-bark acacias", "stink_bark", BIG, {"spacing": 36, "probability": 0.45, "minScale": 0.85, "maxScale": 1.15, "clusterFrequency": 0.006,
                                               "clusterCoverage": 0.35, "avoid": "Umbrella thorns:9, Desert dates:7", "maxInstances": 1500,
                                               "farMaxInstances": 3000}),
    ("Fever trees", "fever_tree", BIG, {"spacing": 14, "probability": 0.6, "minScale": 0.85, "maxScale": 1.15, "biomes": RIVERBANK,
                                        "maxInstances": 2000, "farMaxInstances": 3000, "windSway": 0.025}),
    ("Sycamore figs", "fig", BIG, {"spacing": 40, "probability": 0.5, "minScale": 0.85, "maxScale": 1.1, "biomes": RIVERBANK,
                                   "avoid": "Fever trees:9", "maxInstances": 400, "farMaxInstances": 600}),
    ("Sausage trees", "sausage_tree", BIG, {"spacing": 34, "probability": 0.5, "minScale": 0.85, "maxScale": 1.1, "biomes": RIVERBANK,
                                            "avoid": "Fever trees:7, Sycamore figs:10", "maxInstances": 500, "farMaxInstances": 800}),
    ("Candelabras", "candelabra", BIG, {"spacing": 90, "probability": 0.35, "minScale": 0.85, "maxScale": 1.2, "avoid": "Umbrella thorns:6",
                                        "colliderSurface": "Default", "promoteDistance": 0, "maxInstances": 300, "farMaxInstances": 500,
                                        "windSway": 0.004, "windBranch": 0.0, "windFlutter": 0.0}),
    ("Dead trees", "dead_tree", BIG, {"spacing": 110, "probability": 0.35, "minScale": 0.85, "maxScale": 1.2, "avoid": "Umbrella thorns:6",
                                      "maxInstances": 200, "farMaxInstances": 400, "windSway": 0.005, "windBranch": 0.01, "windFlutter": 0.0}),
    ("Small thorns", "small_thorn", SMALL, {"spacing": 13, "probability": 0.6, "minScale": 0.8, "maxScale": 1.25, "clusterFrequency": 0.012,
                                            "clusterCoverage": 0.35, "avoid": "Umbrella thorns:6, Stink-bark acacias:5", "maxInstances": 9000}),
    ("Small thorns, bare", "small_thorn_bare", SMALL, {"spacing": 24, "probability": 0.4, "minScale": 0.8, "maxScale": 1.2, "clusterFrequency": 0.012,
                                                       "clusterCoverage": 0.35, "avoid": "Small thorns:3, Umbrella thorns:6", "maxInstances": 4000}),
    ("Whistling thorns", "whistling_thorn", SMALL, {"spacing": 7, "probability": 0.6, "minScale": 0.75, "maxScale": 1.25, "clusterFrequency": 0.008,
                                                    "clusterCoverage": 0.22, "avoid": "Umbrella thorns:5, Small thorns:3", "maxInstances": 12000,
                                                    "viewDistance": 300}),
    ("Corkwoods", "corkwood", SMALL, {"spacing": 45, "probability": 0.4, "minScale": 0.85, "maxScale": 1.2, "avoid": "Umbrella thorns:6",
                                      "maxInstances": 1500}),
    ("Corkwoods, bare", "corkwood_bare", SMALL, {"spacing": 45, "probability": 0.4, "minScale": 0.85, "maxScale": 1.2,
                                                 "avoid": "Umbrella thorns:6, Corkwoods:5", "maxInstances": 1500}),
    ("Termite mounds", "termite_mound", SMALL, {"spacing": 55, "probability": 0.45, "minScale": 0.8, "maxScale": 1.3, "colliderSurface": "Default",
                                                "promoteDistance": 0, "avoid": "Umbrella thorns:7, Small thorns:3", "maxInstances": 1500,
                                                "viewDistance": 500, "windSway": 0.0, "windBranch": 0.0, "windFlutter": 0.0}),
]
LOWS = [
    ("Guarri", "guarri", LOW, {"spacing": 6, "probability": 0.5, "minScale": 0.8, "maxScale": 1.3, "biomes": RIVERBANK,
                               "avoid": "Fever trees:2.5, Sycamore figs:4, Sausage trees:3"}),
    ("Sicklebush", "sicklebush", LOW, {"spacing": 9, "probability": 0.45, "minScale": 0.8, "maxScale": 1.3, "clusterFrequency": 0.015,
                                       "clusterCoverage": 0.3, "avoid": "Umbrella thorns:3, Small thorns:2, Termite mounds:3"}),
    ("Croton", "croton", LOW, {"spacing": 14, "probability": 0.4, "minScale": 0.8, "maxScale": 1.2, "clusterFrequency": 0.02, "clusterCoverage": 0.25,
                               "avoid": "Umbrella thorns:3, Small thorns:2, Termite mounds:3"}),
    ("Raisin bushes", "raisin_bush", LOW, {"spacing": 12, "probability": 0.4, "minScale": 0.8, "maxScale": 1.3,
                                           "avoid": "Umbrella thorns:3, Small thorns:2, Termite mounds:3"}),
    ("Thorn saplings", "thorn_sapling", LOW, {"spacing": 6, "probability": 0.45, "minScale": 0.7, "maxScale": 1.3, "clusterFrequency": 0.02,
                                              "clusterCoverage": 0.35, "avoid": "Umbrella thorns:2, Small thorns:1.5", "viewDistance": 180}),
    ("Dwarf shrubs", "dwarf_shrub", LOW, {"spacing": 4, "probability": 0.35, "minScale": 0.7, "maxScale": 1.4, "avoid": "Umbrella thorns:2",
                                          "viewDistance": 120, "shadowDistance": 30}),
    ("Aloes", "aloe", LOW, {"spacing": 10, "probability": 0.3, "minScale": 0.7, "maxScale": 1.3, "clusterFrequency": 0.03, "clusterCoverage": 0.2,
                            "avoid": "Termite mounds:2", "viewDistance": 120, "shadowDistance": 30, "windSway": 0.0, "windBranch": 0.0,
                            "windFlutter": 0.002}),
    ("Wild sisal", "wild_sisal", LOW, {"spacing": 14, "probability": 0.3, "minScale": 0.7, "maxScale": 1.3, "clusterFrequency": 0.03,
                                       "clusterCoverage": 0.2, "avoid": "Termite mounds:2", "viewDistance": 120, "shadowDistance": 30,
                                       "windSway": 0.0, "windBranch": 0.005, "windFlutter": 0.002}),
]
#: the rocks of rocks.py: still, colliding as stone (the stones and small rocks do not), no impostors. They
#: come last, so they keep off the plants and the plants' placement seeds stay as they were. All share one
#: patch noise (the same seed and clusterFrequency), each kind a wider share of it: the large boulders scaled up
#: two or three times and piled at the heart of a patch, boulders round them, rocks and stones spilling out into the
#: grass. A kopje, every few hundred metres. Shadows are for what is big enough to show them: the stones and small
#: rocks cast none (contact shadows ground them), the rocks only close by.
STONE = {"tint": 0.08, "alignToNormal": 0.5, "maxSlope": 0.9, "biomes": "*:1, Riverbank:-0.5, River:-2, Track:-2", "biomeThreshold": 0.0,
         "colliderSurface": "Stone", "windSway": 0.0, "windBranch": 0.0, "windFlutter": 0.0, "impostor": False, "meshLevels": 3,
         "seed": 4202, "clusterFrequency": 0.006}
TREES_AVOID = "Umbrella thorns:5, Desert dates:5, Stink-bark acacias:4, Sycamore figs:6, Sausage trees:4, Termite mounds:4"
#: share of the ground each kind's patches cover, as clusterCoverage (of this noise: 0.18 ~ 3 %, 0.25 ~ 10 %, 0.34 ~ 28 %)
ROCKS = [
    ("Kopjes", "rock_boulder_large", STONE, {"spacing": 10, "probability": 0.7, "clusterCoverage": 0.18, "minScale": 2.0, "maxScale": 3.2,
                                             "sink": 0.35, "alignToNormal": 0.2, "avoid": TREES_AVOID, "lodThresholds": [0.2, 0.07, 0.003],
                                             "viewDistance": 1200, "shadowDistance": 300, "maxInstances": 600}),
    ("Large boulders", "rock_boulder_large", STONE, {"spacing": 18, "probability": 0.55, "clusterCoverage": 0.22, "minScale": 0.7, "maxScale": 1.4,
                                                     "sink": 0.3, "avoid": TREES_AVOID + ", Kopjes:7", "lodThresholds": [0.15, 0.05, 0.003],
                                                     "viewDistance": 900, "shadowDistance": 120, "maxInstances": 1500}),
    ("Boulders", "rock_boulder", STONE, {"spacing": 9, "probability": 0.5, "clusterCoverage": 0.26, "minScale": 0.7, "maxScale": 1.5, "sink": 0.15,
                                         "avoid": TREES_AVOID + ", Kopjes:6, Large boulders:2.5", "lodThresholds": [0.12, 0.04, 0.003],
                                         "viewDistance": 600, "shadowDistance": 70, "maxInstances": 5000}),
    ("Rocks", "rock_rock", STONE, {"spacing": 5, "probability": 0.5, "clusterCoverage": 0.3, "minScale": 0.8, "maxScale": 1.9, "sink": 0.06,
                                   "avoid": "Kopjes:5, Large boulders:2, Boulders:1.2", "lodThresholds": [0.08, 0.03, 0.003],
                                   "viewDistance": 260, "shadowDistance": 25, "maxInstances": 5000}),
    ("Small rocks", "rock_rock_small", STONE, {"spacing": 2.5, "probability": 0.5, "clusterCoverage": 0.33, "minScale": 0.8, "maxScale": 2.2,
                                               "sink": 0.03, "collision": "None", "avoid": "Kopjes:4", "lodThresholds": [0.06, 0.02, 0.002],
                                               "viewDistance": 120, "castShadows": False}),
    ("Stones", "rock_stones", STONE, {"spacing": 1.6, "probability": 0.5, "clusterCoverage": 0.36, "minScale": 0.8, "maxScale": 2.0, "sink": 0.015,
                                      "collision": "None", "biomes": "*:1, River:0.5, Track:-0.5", "lodThresholds": [0.05, 0.02, 0.002],
                                      "viewDistance": 60, "castShadows": False}),
]
#: grass layer -> (grass of grasses.py, its own fields). Each is one GrassLayer; patches of noise share the ground out.
#: tints that turn the straw tufts green (they multiply the texture), for the grass along the river
GREEN = {"colorA": [0.48, 0.95, 0.32], "colorB": [0.64, 1.0, 0.42]}
#: a lighter green for the tall river grasses, whose cards are green already, and for the thatching grass of the banks
LUSH = {"colorA": [0.78, 1.05, 0.58], "colorB": [0.95, 1.02, 0.7]}
GRASS = [
    ("Red oat grass", "red_oat", {"biomes": "*:1, Floodplain:-0.75, River:-2, Track:-2", "patchFrequency": 0.02, "patchContrast": 2.0, "patchOffset": 0.3,
                                  "radius": 120.0, "fadeStart": 60.0, "farDensity": 0.4}),
    ("Dry tussock", "dry_tussock", {"biomes": "*:1, Floodplain:-0.75, River:-2, Track:-1", "patchFrequency": 0.035, "patchContrast": 2.5, "patchOffset": -0.1,
                                    "radius": 70.0, "fadeStart": 40.0, "farDensity": 0.4}),
    ("Grazed lawn", "lawn", {"biomes": "*:1, Riverbank:-1, River:-2, Track:-1", "patchFrequency": 0.012, "patchContrast": 3.0, "patchOffset": -0.35,
                             "radius": 45.0, "fadeStart": 25.0, "farDensity": 0.3, "castShadows": False}),
    ("Spear grass", "spear", {"biomes": "*:1, Riverbank:-1, River:-2, Track:-2", "patchFrequency": 0.05, "patchContrast": 3.0, "patchOffset": -0.45,
                              "radius": 90.0, "fadeStart": 50.0, "farDensity": 0.4}),
    ("Wire grass", "wire", {"biomes": "*:1, Riverbank:-1, River:-2, Track:-2", "patchFrequency": 0.03, "patchContrast": 3.0, "patchOffset": -0.5,
                            "radius": 80.0, "fadeStart": 45.0, "farDensity": 0.4}),
    ("Dropseed", "dropseed", {"biomes": "Riverbank:0.6, *:0.3, River:-2, Track:-2", "patchFrequency": 0.04, "patchContrast": 3.0, "patchOffset": -0.4,
                              "radius": 90.0, "fadeStart": 50.0, "farDensity": 0.4}),
    ("Thatching grass", "thatch", {"biomes": "Riverbank:1, *:-0.5", "biomeThreshold": 0.3, "patchFrequency": 0.03, "patchContrast": 2.0,
                                   "patchOffset": 0.2, "radius": 120.0, "fadeStart": 70.0, "farDensity": 0.5, **LUSH}),
    # the tall grasses of the plain: chest-high bristle grass in broad patches, and here and there a stand of yellow
    # thatching grass over head height (a low patch frequency: stands tens of metres across, far apart)
    ("Golden bristle grass", "bristle", {"biomes": "*:1, Floodplain:-0.5, River:-2, Track:-2", "patchFrequency": 0.018, "patchContrast": 3.0,
                                         "patchOffset": -0.3, "radius": 160.0, "fadeStart": 70.0, "farDensity": 0.5}),
    ("Yellow thatching grass", "yellow_thatch", {"biomes": "*:1, Riverbank:-0.5, River:-2, Track:-2", "patchFrequency": 0.008, "patchContrast": 4.0,
                                                 "patchOffset": -0.38, "radius": 230.0, "fadeStart": 90.0, "farDensity": 0.6}),
    # the river's green: the ground water keeps the grass growing along it. The engine has no colour that follows the
    # terrain, so the green is layers of its own that grow by the Floodplain and Riverbank biomes' weights (which fall
    # off smoothly from the river) while the dry layers thin out there by the same weights: the two cross-fade.
    ("Green red oat grass", "red_oat", {"biomes": "Floodplain:1, River:-2, Track:-2", "patchFrequency": 0.02, "patchContrast": 2.0,
                                        "patchOffset": 0.35, "radius": 120.0, "fadeStart": 60.0, "farDensity": 0.4, **GREEN}),
    ("Green tussock", "dry_tussock", {"biomes": "Floodplain:1, River:-2, Track:-1", "patchFrequency": 0.035, "patchContrast": 2.5,
                                      "patchOffset": 0.1, "radius": 70.0, "fadeStart": 40.0, "farDensity": 0.4, **GREEN}),
    ("Guinea grass", "guinea", {"biomes": "Floodplain:0.8, Riverbank:0.4, River:-2, Track:-2", "patchFrequency": 0.03, "patchContrast": 2.5,
                                "patchOffset": -0.05, "radius": 180.0, "fadeStart": 70.0, "farDensity": 0.5, **LUSH}),
    ("Elephant grass", "elephant", {"biomes": "Riverbank:1, River:-0.6, Track:-2", "biomeThreshold": 0.35, "patchFrequency": 0.025,
                                    "patchContrast": 3.0, "patchOffset": -0.1, "radius": 250.0, "fadeStart": 100.0, "farDensity": 0.6, **LUSH}),
]
#: the look: hot, dusty and washed out. Dust in the air (the Weather starts Hazy: it sets the haze, and SceneLook's
#: own haze then does nothing), a milky sky, a sun yellowed by the dust, and a grade that bleaches the frame: AgX's
#: soft shoulder, low contrast that lifts the shadows, colour pulled well down and warmed, a soft bloom round the
#: bright sky and the sunlit ground.
LOOK = {"fogDensity": 0.0015, "fogHeightFalloff": 0.02, "fogBaseHeight": 0.0, "sunShafts": 0.7, "multipleScattering": 1.15,
        "sunTint": [1.0, 0.9, 0.72], "bloom": 0.1, "grading": True, "tonemapper": 2, "exposureEV": 0.45, "contrast": 0.92, "saturation": 0.78,
        "vibrance": 0.0, "temperature": 30.0}
#: the dry river and the track, as (x, z) across the map
RIVER = [(-480, -260), (-330, -170), (-210, -190), (-90, -120), (20, -140), (140, -60), (260, -80), (380, 20), (490, 60)]
TRACK_PTS = [(-470, 210), (-300, 150), (-160, 90), (-60, 40), (30, 0), (120, 10), (230, -20), (320, -70), (470, -110)]


def obj(n, kind, name, fields=None, components=None, children=None, position=(0, 0, 0), rotation=(0, 0, 0, 1)):
    """A scene object with a stable id."""
    o = {"id": "%016x" % (0x5a7a_0000_0000_0000 + n), "type": kind, "name": name, "active": True, "position": list(position),
         "rotation": list(rotation), "scale": [1, 1, 1]}
    if fields is not None:
        o["fields"] = fields
    if components:
        o["components"] = [{"type": t, "enabled": True, "fields": f} for t, f in components]
    if children:
        o["children"] = children
    return o


#: where a tuft changes level (m): cards to 10 m, three plain cards to 26 m, then the far blades (no cut-out),
#: the broadest past 60 m
GRASS_LODS = [10.0, 26.0, 60.0]


def grass_layer(n, name, grass, own):
    """One GrassLayer of the tuft of ``grass``. No ``texture``: each level of the model brings its own material
    (the cards their cut-out atlas, the far blades none)."""
    g = grasses.GRASSES[grass]
    fields = {"biomeThreshold": 0.0, "maxSlope": 0.45, "colorFrequency": 0.05, "heightFrequency": 0.09, "heightVariation": 0.25,
              "colorA": [1.0, 0.9, 0.78], "colorB": [0.93, 0.8, 0.68], "maxTilt": 0.12, "seed": n, "fragmentShader": "", "castShadows": True,
              "shadowDistance": 40.0, "spacing": g.spacing, "minHeight": g.height[0], "maxHeight": g.height[1], "lodDistances": GRASS_LODS,
              "lodBlend": 5.0, "texture": "", "alphaCutoff": 0.5, "sway": 0.7, "selfShade": 1.2,
              "mesh": f"models/savanna/grass_{grass}.gltf"}
    fields.update(own)
    return obj(n, "GrassLayer", name, fields)


def scene(assets, start=(-60.0, 40.0, 60.0)):
    """The scene as a dict. start: where the player stands, (x, z, heading in degrees)."""
    with open(os.path.join(assets, "models", "savanna", "savanna_plants.json")) as f:
        plants = json.load(f)
    terrain = obj(1, "Terrain", "Terrain", {
        "seed": 11, "size": SIZE, "cellSize": 2.0,
        "biomes": [{"name": "Savanna", "color": [0.72, 0.56, 0.29], "color2": [0.55, 0.5, 0.25], "colorNoiseFrequency": 0.012, "colorNoiseSeed": 31,
                    "patchColor": [0.6, 0.33, 0.18], "patchFrequency": 0.02, "patchSeed": 41, "patchCoverage": 0.35, "patchStrength": 0.85,
                    "material": GROUND},
                   # the river's ground water: a broad band of greener ground along it (the grass there is green too)
                   {"name": "Floodplain", "color": [0.4, 0.4, 0.2], "color2": [0.36, 0.38, 0.17], "material": GROUND},
                   {"name": "Riverbank", "color": [0.5, 0.42, 0.24], "color2": [0.42, 0.4, 0.2], "material": GROUND},
                   {"name": "River", "color": [0.78, 0.66, 0.5], "color2": [0.74, 0.62, 0.46], "material": SAND},
                   {"name": "Track", "color": [0.6, 0.36, 0.2], "color2": [0.6, 0.36, 0.2], "material": TRACK}],
        "borderStart": SIZE * 0.4, "borderEnd": SIZE * 0.495, "borderHeight": 50.0, "borderNoise": 40.0, "borderRockStart": SIZE * 0.42,
        "borderRockEnd": SIZE * 0.49, "detailTexture": "textures/ground_detail.png", "rockMaterial": ROCK})
    layers = []
    for k, (name, model, base, own) in enumerate(TREES + LOWS + ROCKS):
        fields = dict(base)
        fields.update(own)
        fields.update(mesh=f"models/savanna/{model}.gltf", seed=own.get("seed", base.get("seed", 3100 + k)))
        stump = os.path.join(assets, "models", "savanna", f"{model}_stump.gltf")
        if fields.get("promoteDistance") and (base is BIG or base is SMALL) and any(v["trunk_radius"] for v in plants[model]) and os.path.exists(stump):
            fields["states"] = f"Stump = models/savanna/{model}_stump.gltf"
        else:
            fields.pop("promoteDistance", None)
            fields.pop("promoteType", None)
        layers.append(obj(100 + k, "GameObject", name, components=[("FoliageType", fields)]))
    river_bed = obj(20, "TerrainSpline", "Dry river", {"width": 9.0, "falloff": 5.0, "smoothing": 30.0, "biome": "River", "biomeStrength": 1.0,
                                                        "biomeFalloff": 2.0, "flatten": False},
                    components=[("Spline", {"closed": False, "points": [[x, 0, z, 1] for x, z in RIVER]})])
    plain = obj(23, "TerrainSpline", "Floodplain", {"width": 130.0, "falloff": 20.0, "smoothing": 30.0, "biome": "Floodplain", "biomeStrength": 1.0,
                                                    "biomeFalloff": 45.0, "flatten": False},
                components=[("Spline", {"closed": False, "points": [[x, 0, z, 1] for x, z in RIVER]})])
    banks = obj(21, "TerrainSpline", "River banks", {"width": 46.0, "falloff": 20.0, "smoothing": 30.0, "biome": "Riverbank", "biomeStrength": 1.0,
                                                     "biomeFalloff": 14.0, "flatten": False},
                components=[("Spline", {"closed": False, "points": [[x, 0, z, 1] for x, z in RIVER]})])
    track = obj(22, "TerrainSpline", "Track", {"width": 3.2, "falloff": 2.5, "smoothing": 20.0, "biome": "Track", "biomeStrength": 0.95,
                                               "biomeFalloff": 1.5, "flatten": False},
                components=[("Spline", {"closed": False, "points": [[x, 0, z, 1] for x, z in TRACK_PTS]}),
                            ("FoliageExclusion", {"spline": True, "width": 7.0, "falloff": 1.0, "foliage": True, "grass": False}),
                            ("FoliageExclusion", {"spline": True, "width": 3.6, "falloff": 1.0, "foliage": False, "grass": True})])
    grass_objs = [grass_layer(200 + k, name, grass, own) for k, (name, grass, own) in enumerate(GRASS)]
    return {"version": 1, "objects": [
        terrain,
        obj(2, "Weather", "Weather", {"startWeather": 1, "rainSound": "audio/rain_loop.wav", "stormSound": "audio/rain_thunder_loop.wav",
                                      "windSound": "audio/wind_loop.wav"}),
        obj(3, "DayNightCycle", "DayNight", {"timeOfDay": 15.5, "timeKeys": True}),
        # dusty air and a washed-out grade (LOOK), and nothing of the sandbox camp
        obj(4, "SceneLook", "SceneLook", {"gameProps": False, "groundAlbedo": [0.3, 0.24, 0.14], "groundBounce": 1.0, **LOOK}),
        obj(5, "Foliage", "Foliage", {"edgeMargin": 45, "colliderFocus": "Player", "preload": True}, children=layers),
        plain, river_bed, banks, track,
        *grass_objs,
        obj(6, "PlayerStart", "PlayerStart", position=(start[0], 6.0, start[1]),
            rotation=(0.0, round(-math.sin(math.radians(start[2]) / 2), 6), 0.0, round(math.cos(math.radians(start[2]) / 2), 6))),
    ]}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=ASSETS, help="the game's assets folder")
    ap.add_argument("--start", default="-60,40,60", help="where the player stands: x,z,heading in degrees (for a look from somewhere else)")
    args = ap.parse_args(argv)
    path = os.path.join(args.assets, "scenes", "savanna_foliage.json")
    with open(path, "w") as f:
        json.dump(scene(args.assets, tuple(float(v) for v in args.start.split(","))), f, indent=2)
        f.write("\n")
    print(f"{len(TREES) + len(LOWS) + len(ROCKS)} foliage layers, {len(GRASS)} grass layers -> {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
