#!/usr/bin/env python3
"""Writes the sandbox scene of the swamp: ``scenes/swamp_foliage.json`` and its heightmap.

    python3 game_scene.py [--assets DIR] [--start x,z,heading] [--preview PNG]

A square kilometre of the Okavango Delta in flood (docs/23-swamp-foliage.md): a main channel winding from west to
east between walls of papyrus, side channels leaving it for three lagoons with water lilies on them, a floodplain a
hand's breadth either side of the water line all round, and islands a metre or two above it, each ringed by tall
evergreen trees and date palms, with fan palms over drier grass inside and a white salt pan at the heart of the
largest.

Everything in a swamp is decided by a few decimetres of height, so the heights are generated here
(``terrain/swamp_delta.png``, 16-bit, one sample a metre) and the plants are zoned by the ground's height against the
water level ``LEVEL``:

    deeper than 1.3 m   open water                                    (the channels, the lagoons' middles)
    1.0 .. 1.3 m        hippo grass, afloat on the channel's edge     (``HIPPO_SHELF``)
    0.55 .. 0.95 m      papyrus                                        (the channels' shelves)
    exactly 0.5 m       water lilies                                   (the lagoons' shelves: see below)
    0.1 .. 0.6 m        reeds, bulrushes, water figs, drowned trees
    0 .. 0.3 m          sedges and swamp grass: the flooded grassland
    0 .. +0.4 m         damp floodplain: sedge, swamp grass, lawn
    above +0.45 m       island: the tree fringe first, fan palms and dry grass higher up

Grass that grows in water (GrassLayer::inWater) roots on the bed, not at the surface, so a floating plant needs a bed
at a known depth: the lilies' "tuft" has its pads ``LILY_DEPTH`` above its root, and every lagoon has a flat shelf at
exactly that depth. A ``Lagoon`` biome stamped on the lagoons keeps the lilies there and the papyrus out.

The water is one Lake at ``LEVEL`` that does not carve: it fills whatever the heightmap has below it.

Directions as the engine's sun has them: +x is east, +z is south. Load it with
``veplayer sandbox --scene scenes/swamp_foliage.json``.
"""
import argparse
import json
import math
import os
import random
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from convert_biomes import save_scene  # noqa: E402  (biomes and plants are files of their own)

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.abspath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))

SIZE = 1024.0               #: the terrain's side (m)
CELL = 1.0                  #: metres between height samples (the heightmap matches it)
HEIGHTMAP = "terrain/swamp_delta.png"
HEIGHT_RANGE = (0.0, 32.0)  #: metres of the heightmap's black and white
LEVEL = 10.0                #: the water level (m)
LILY_DEPTH = 0.5            #: the lilies' pads lie this far above their roots (swamp.py's LILY_DEPTH)
FLOODED = 0.42              #: share of the floodplain that stands under shallow water
ISLAND_FROM = 0.45          #: ground this far above the water is island (the floodplain stays below it)

#: the main channel, west to east, and the side channels to the lagoons (x, z)
CHANNEL = [(-560, 70), (-430, 20), (-330, 75), (-215, 95), (-120, 30), (-30, -45), (80, -20), (170, 60), (285, 85), (390, 20), (470, -40), (560, -10)]
SIDE_CHANNELS = [
    [(-125, 34), (-150, -30), (-135, -95), (-165, -150)],          # north to the first lagoon
    [(172, 62), (150, 120), (95, 165), (70, 215)],                  # south to the second
    [(392, 18), (350, -50), (300, -110), (262, -165)],              # north to the third
    [(-332, 77), (-285, 140), (-195, 152), (-90, 132), (0, 150), (95, 165)],   # a distributary: it leaves the channel and joins the second's
]
CHANNEL_DEEP = 2.6          #: depth of the main channel's middle (m)
CHANNEL_HALF = (5.0, 9.5)   #: the bed climbs from the deep middle to the hippo grass's shelf between these distances
HIPPO_SHELF = (1.15, 13.0)  #: the shelf's depth and where it ends (m from the centre line)
PAPYRUS_SHELF = (0.9, 0.62, 7.0, 24.0)   #: papyrus shelf: depth at its channel side and at its land side, narrowest and widest (m)
#: the lagoons: centre, radii along and across (m), heading (degrees)
LAGOONS = [((-170.0, -205.0), 78.0, 52.0, 20.0), ((60.0, 262.0), 86.0, 54.0, -15.0), ((250.0, -215.0), 62.0, 46.0, 40.0)]
LAGOON_DEEP = 1.9           #: depth of a lagoon's middle (m)
#: the islands: centre, radii, heading, height above the water (m), salt pan radius (0 = none)
ISLANDS = [((-300.0, -90.0), 105.0, 62.0, 25.0, 2.3, 22.0), ((20.0, -190.0), 80.0, 50.0, -20.0, 1.9, 0.0),
           ((330.0, 220.0), 110.0, 70.0, 10.0, 2.4, 26.0), ((-160.0, 230.0), 85.0, 55.0, -30.0, 2.0, 0.0),
           ((70.0, 80.0), 38.0, 26.0, 60.0, 1.5, 0.0), ((-380.0, 250.0), 60.0, 40.0, 0.0, 1.7, 0.0),
           ((400.0, -150.0), 70.0, 45.0, -35.0, 1.9, 0.0), ((-20.0, -340.0), 90.0, 50.0, 5.0, 2.1, 0.0),
           ((200.0, -40.0), 32.0, 24.0, 15.0, 1.4, 0.0)]
ISLETS = 46                 #: termite-mound islets scattered over the floodplain (a few metres across: where islands begin)


def srgb(*c):
    """Linear RGB of an sRGB colour given as 0..255 values (biome colours are linear)."""
    out = []
    for v in c:
        v /= 255.0
        out.append(round(v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4, 4))
    return out


def _ground(kind, **extra):
    m = {k: f"textures/ground/{kind}_{k}.png" for k in ("albedo", "normal", "roughness", "ao")}
    m.update(size=3.0, tint=[1.0, 1.0, 1.0], normalStrength=1.0)
    m.update(extra)
    return m


#: Biome order matters: later ones paint over earlier ones, the first fills the rest. A height rule fades over half a
#: metre either side of its height (Terrain's generateBiomes), which in a swamp is most of the relief: the rules are
#: set so that island ground is fully there from a metre up, and the plants are zoned by ground height, not by these
#: biomes. Under the water, and fading out over the first metre above it, the terrain shows its ``mudColor`` instead
#: (``MUD``): the peat of the floodplain and the beds.
BIOMES = [
    # damp, grazed, dark with peat between the tufts
    {"name": "Floodplain", "color": srgb(88, 98, 50), "color2": srgb(102, 104, 56), "colorNoiseFrequency": 0.015, "colorNoiseSeed": 31,
     "patchColor": srgb(74, 76, 42), "patchFrequency": 0.03, "patchSeed": 41, "patchCoverage": 0.35, "patchStrength": 0.6,
     "material": _ground("soil", biomeColor=0.9)},
    # the islands: drier, sandier, straw between the trees
    {"name": "Island", "color": srgb(146, 132, 80), "color2": srgb(128, 122, 72), "colorNoiseFrequency": 0.012, "colorNoiseSeed": 33,
     "patchColor": srgb(112, 98, 62), "patchFrequency": 0.03, "patchSeed": 43, "patchCoverage": 0.3, "patchStrength": 0.6,
     "minHeight": LEVEL + ISLAND_FROM + 0.5, "coverage": 1.0, "coverageFrequency": 0.0, "material": _ground("soil", biomeColor=0.85)},
    # where the trees' roots have drawn the ground water up and left its salts: white, bare, at the heart of a big island
    {"name": "Salt pan", "color": srgb(226, 220, 200), "color2": srgb(208, 200, 178), "colorNoiseFrequency": 0.03,
     "material": _ground("sand", size=4.0, biomeColor=0.85)},
    # the lagoons' beds (stamped): only there to tell the lilies and the papyrus where the lagoons are
    {"name": "Lagoon", "color": srgb(64, 58, 42), "color2": srgb(74, 66, 48), "material": _ground("soil", biomeColor=0.95, tint=[0.8, 0.8, 0.8])},
]

MUD = srgb(66, 68, 42)       #: wet peat: the beds, and the floodplain's ground between the tufts
#: the look: a clear, humid afternoon late in the flood. Soft haze over the water, the sun a little warm, colour left
#: in (the greens and the blue water are the picture), no grade to speak of.
LOOK = {"contactShadows": 0.35, "fogDensity": 0.0016, "fogHeightFalloff": 0.03, "fogBaseHeight": LEVEL, "sunShafts": 0.5, "multipleScattering": 1.1,
        "haze": 1.4, "sunTint": [1.0, 0.94, 0.84], "bloom": 0.06, "grading": True, "tonemapper": 8, "viewLut": "", "exposureEV": 0.3,
        "contrast": 1.0, "saturation": 1.05, "vibrance": 0.0, "temperature": -3.0}
TIME = 15.75
#: the Delta's water: clear, with a tea tint from the peat; the sand of the channels shows through it. It clears
#: neither grass nor foliage: a lake clears everything inside its shoreline, islands and all, and this one's shoreline is
#: the map's edge. The plants keep to their zones by the ground's height instead.
WATER = {"carve": False, "bankFalloff": 0.0, "edgeNoise": 0.0, "freeboard": 0.0, "clearFoliage": False, "clearGrass": False,
         "absorption": 0.9, "shoreFoam": 0.0, "rapidsFoam": 0.0, "rippleStrength": 0.06, "caustics": 0.14, "causticScale": 0.4, "deepColor": [0.03, 0.055, 0.04, 1.0],
         "shallowColor": [0.17, 0.18, 0.1, 1.0]}


def up(lo, hi=None):
    """Ground heights (m) for a band given against the water level."""
    return {"minHeight": round(LEVEL + lo, 3)} if hi is None else {"minHeight": round(LEVEL + lo, 3), "maxHeight": round(LEVEL + hi, 3)}


#: everywhere but the salt pans. The islands are the only ground more than ``ISLAND_FROM`` above the water, so a band of
#: ground heights places a plant on them, and how far up their sides
ISLAND = "*:1, Salt pan:-2"
#: the big trees: impostors far away, a stump when felled
BIG = {"tint": 0.1, "sink": 0.2, "maxSlope": 0.5, "biomes": ISLAND, "biomeThreshold": 0.0, "viewDistance": 900, "shadowDistance": 180,
       "colliderSurface": "Wood", "farDistance": 2500, "windSway": 0.02, "windBranch": 0.05, "windFlutter": 0.006, "impostor": True,
       "meshLevels": 3, "lodThresholds": [0.3, 0.12, 0.04], "promoteDistance": 8, "promoteType": "ChoppableTree"}
#: the palms: a slender trunk and a crown that moves
PALM = dict(BIG, windSway=0.03, windBranch=0.08, windFlutter=0.008)
#: shrubs and low plants: no collider, no impostor
LOW = {"tint": 0.12, "sink": 0.05, "maxSlope": 0.6, "biomes": ISLAND, "biomeThreshold": 0.0, "shadowDistance": 70, "collision": "None",
       "windSway": 0.012, "windBranch": 0.04, "windFlutter": 0.008, "impostor": False, "meshLevels": 3, "viewDistance": 320}
ANY = ISLAND
#: the tall plants standing in the water, as whole plants near the camera: the grass layers of the same plant fill in
#: between them and carry on where these stop
WATERSIDE = dict(LOW, biomes="*:1, Lagoon:-2", sink=0.0, tint=0.1, viewDistance=170, shadowDistance=60, windSway=0.02, windBranch=0.07,
                 windFlutter=0.012, lodThresholds=[0.35, 0.14, 0.05])

#: layer name -> (model folder, model, base fields, its own fields). Order matters: a layer can only avoid the ones
#: before it. The fringe of an island (its first half metre) carries the big evergreens, shoulder to shoulder; inside,
#: the trees thin out to fan palms, knobthorn and grass.
FOLIAGE = [
    ("Jackalberries", "swamp", "jackalberry", BIG, {"spacing": 16, "probability": 0.55, "minScale": 0.85, "maxScale": 1.15, **up(0.5, 1.5),
                                                    "maxInstances": 1500, "farMaxInstances": 3000, "viewDistance": 1200}),
    ("Water berries", "swamp", "water_berry", BIG, {"spacing": 10, "probability": 0.55, "minScale": 0.85, "maxScale": 1.2, **up(0.3, 1.0),
                                                    "avoid": "Jackalberries:7", "maxInstances": 2500, "farMaxInstances": 4000}),
    ("Sycamore figs", "savanna", "fig", BIG, {"spacing": 48, "probability": 0.5, "minScale": 0.85, "maxScale": 1.1, **up(0.5, 1.6),
                                              "avoid": "Jackalberries:10, Water berries:8", "maxInstances": 400, "farMaxInstances": 600}),
    ("Sausage trees", "savanna", "sausage_tree", BIG, {"spacing": 44, "probability": 0.45, "minScale": 0.85, "maxScale": 1.1, **up(0.7, 2.0),
                                                       "avoid": "Jackalberries:8, Water berries:6, Sycamore figs:10", "maxInstances": 400,
                                                       "farMaxInstances": 600}),
    ("Wild date palms", "swamp", "wild_date_palm", PALM, {"spacing": 9, "probability": 0.5, "minScale": 0.8, "maxScale": 1.2, **up(0.2, 0.95),
                                                          "clusterFrequency": 0.02, "clusterCoverage": 0.45,
                                                          "avoid": "Jackalberries:4, Water berries:3.5, Sycamore figs:5", "maxInstances": 3000,
                                                          "farMaxInstances": 3000, "viewDistance": 700, "promoteDistance": 0}),
    ("Fan palms", "swamp", "fan_palm", PALM, {"spacing": 15, "probability": 0.55, "minScale": 0.75, "maxScale": 1.15, **up(0.9),
                                              "biomes": "*:1, Salt pan:-0.7", "clusterFrequency": 0.012, "clusterCoverage": 0.5,
                                              "avoid": "Jackalberries:6, Sycamore figs:8, Sausage trees:6", "maxInstances": 2500,
                                              "farMaxInstances": 4000, "viewDistance": 1400}),
    ("Knobthorns", "savanna", "stink_bark", BIG, {"spacing": 34, "probability": 0.45, "minScale": 0.85, "maxScale": 1.15, **up(1.1),
                                                  "avoid": "Jackalberries:9, Fan palms:4, Sausage trees:8",
                                                  "maxInstances": 600, "farMaxInstances": 900}),
    ("Drowned trees", "swamp", "drowned_tree", BIG, {"spacing": 38, "probability": 0.5, "minScale": 0.8, "maxScale": 1.2, **up(-0.75, -0.05),
                                                     "biomes": "*:1, Lagoon:-0.5", "sink": 0.4, "clusterFrequency": 0.008,
                                                     "clusterCoverage": 0.4, "maxInstances": 600, "farMaxInstances": 900, "windSway": 0.004,
                                                     "windBranch": 0.01, "windFlutter": 0.0, "promoteDistance": 0}),
    ("Termite mounds", "savanna", "termite_mound", BIG, {"spacing": 40, "probability": 0.5, "minScale": 0.8, "maxScale": 1.3, **up(0.7),
                                                         "colliderSurface": "Default", "promoteDistance": 0,
                                                         "avoid": "Jackalberries:5, Water berries:4, Fan palms:3", "impostor": False,
                                                         "viewDistance": 500, "shadowDistance": 90, "windSway": 0.0, "windBranch": 0.0,
                                                         "windFlutter": 0.0, "maxInstances": 800}),
    # in the water's edge: the water fig's thickets, where the herons nest
    ("Water figs", "swamp", "water_fig", LOW, {"spacing": 7, "probability": 0.55, "minScale": 0.8, "maxScale": 1.4, **up(-0.5, 0.05), "biomes": "*:1",
                                               "sink": 0.1, "clusterFrequency": 0.014, "clusterCoverage": 0.3, "avoid": "Drowned trees:2",
                                               "viewDistance": 420, "shadowDistance": 90}),
    ("Papyrus clumps", "swamp", "papyrus_clump", WATERSIDE, {"spacing": 2.3, "probability": 0.6, "minScale": 0.8, "maxScale": 1.1, **up(-0.97, -0.55),
                                                             "maxInstances": 9000}),
    ("Reed stands", "swamp", "reed_stand", WATERSIDE, {"spacing": 2.6, "probability": 0.5, "minScale": 0.8, "maxScale": 1.1, **up(-0.45, -0.1),
                                                       "clusterFrequency": 0.012, "clusterCoverage": 0.55, "maxInstances": 9000}),
    ("Bulrush clumps", "swamp", "bulrush_clump", WATERSIDE, {"spacing": 2.8, "probability": 0.45, "minScale": 0.85, "maxScale": 1.2, **up(-0.42, -0.05),
                                                             "clusterFrequency": 0.016, "clusterCoverage": 0.35, "seed": 5141,
                                                             "avoid": "Reed stands:1.2", "maxInstances": 6000}),
    # their pads lie on the water only at their own size and on the lagoons' shelf, which is level
    ("Lily patches", "swamp", "lily_patch", WATERSIDE, {"spacing": 2.6, "probability": 0.65, "minScale": 1.0, "maxScale": 1.0,
                                                        **up(-LILY_DEPTH - 0.03, -LILY_DEPTH + 0.03), "biomes": "Lagoon:1", "biomeThreshold": 0.5,
                                                        "tint": 0.06, "maxSlope": 0.2, "shadowDistance": 0, "windSway": 0.0, "windBranch": 0.0,
                                                        "windFlutter": 0.0, "viewDistance": 140, "maxInstances": 9000}),
    ("Young fan palms", "swamp", "fan_palm_young", LOW, {"spacing": 7, "probability": 0.5, "minScale": 0.7, "maxScale": 1.3, **up(0.6),
                                                         "biomes": "*:1, Salt pan:-0.5", "clusterFrequency": 0.012, "clusterCoverage": 0.55,
                                                         "seed": 5105, "avoid": "Jackalberries:3, Fan palms:1.5, Termite mounds:3"}),
    ("Fringe date palms", "swamp", "fan_palm_young", LOW, {"spacing": 16, "probability": 0.35, "minScale": 0.6, "maxScale": 1.0, **up(0.15, 0.6),
                                                           "biomes": ANY, "clusterFrequency": 0.02, "clusterCoverage": 0.3}),
    ("Fever-berry", "savanna", "croton", LOW, {"spacing": 9, "probability": 0.45, "minScale": 0.8, "maxScale": 1.3, **up(0.5, 1.6),
                                               "avoid": "Jackalberries:2, Water berries:2, Termite mounds:3"}),
    ("Guarri", "savanna", "guarri", LOW, {"spacing": 11, "probability": 0.4, "minScale": 0.8, "maxScale": 1.3, **up(0.8),
                                          "avoid": "Jackalberries:2, Fan palms:1.5, Termite mounds:3"}),
    # the map's edge rises a few metres, higher than any island: dry woodland closes the view there
    ("Edge woodland", "swamp", "jackalberry", BIG, {"spacing": 15, "probability": 0.7, "minScale": 0.8, "maxScale": 1.15, **up(2.6), "biomes": "*:1",
                                                    "maxInstances": 3000, "farMaxInstances": 5000, "viewDistance": 1400, "seed": 5131}),
    ("Edge palms", "swamp", "fan_palm", PALM, {"spacing": 22, "probability": 0.5, "minScale": 0.75, "maxScale": 1.15, **up(2.6), "biomes": "*:1",
                                               "avoid": "Edge woodland:5", "maxInstances": 1500, "farMaxInstances": 3000, "viewDistance": 1400,
                                               "seed": 5132}),
    ("Ferns", "jungle", "sword_fern", LOW, {"spacing": 2.6, "probability": 0.5, "minScale": 0.7, "maxScale": 1.2, **up(0.2, 0.9), "biomes": ISLAND,
                                            "clusterFrequency": 0.03, "clusterCoverage": 0.4, "viewDistance": 110, "shadowDistance": 30,
                                            "avoid": "Jackalberries:1, Water berries:0.8"}),
]

#: where a tuft changes level (m): cards, fewer cards, then far blades with no cut-out (../savanna/grasses.py)
GRASS_LODS = [12.0, 30.0, 70.0]
#: layer colours multiply the cards. The game's afternoon sun and the light through the blades warm everything, so
#: these pull the cards darker and greener than they are baked
GREEN = {"colorA": [0.62, 0.78, 0.6], "colorB": [0.74, 0.84, 0.62]}
REED = {"colorA": [0.7, 0.82, 0.62], "colorB": [0.84, 0.88, 0.64]}
STRAW = {"colorA": [1.0, 0.92, 0.74], "colorB": [0.92, 0.84, 0.66]}
WET = {"inWater": True, "biomes": "", "maxSlope": 0.9}


def patches(share, frequency, seed=None):
    """Patch noise for a grass layer covering about ``share`` of where it may grow, in patches ``1 / frequency`` metres
    across. (A layer's density is clamp(fbm * patchContrast - patchOffset), the noise in 0..1 around 0.5.)"""
    threshold = 0.5 + 0.2 * {0.15: 1.04, 0.3: 0.52, 0.4: 0.25, 0.5: 0.0, 0.6: -0.25, 0.7: -0.52, 0.8: -0.84}[share]
    out = {"patchFrequency": frequency, "patchContrast": 5.0, "patchOffset": round((threshold - 0.08) * 5.0, 3)}
    if seed is not None:
        out["seed"] = seed
    return out



NOT_LAGOON = "*:1, Lagoon:-2"
#: layer -> (model folder, grass, its own fields). ``depth`` is (shallowest, deepest) water; ``height`` overrides the
#: grass's own; ``ground`` is a band of ground heights against the water level.
GRASS = [
    # --- in the water ---
    ("Papyrus", "swamp", "papyrus", dict(WET, colorA=[0.78, 0.86, 0.7], colorB=[0.9, 0.94, 0.76], depth=(0.55, 0.97), biomes=NOT_LAGOON, radius=420.0, fadeStart=150.0, farDensity=0.8,
                                         shadowDistance=90.0, sway=1.0, heightVariation=0.2, maxTilt=0.06, lodDistances=[16.0, 42.0, 110.0])),
    ("Hippo grass", "swamp", "hippo_grass", dict(WET, **GREEN, **patches(0.6, 0.03), depth=(1.0, 1.32), height=(2.15, 2.45), spacing=1.1,
                                                 biomes=NOT_LAGOON, radius=200.0,
                                                 fadeStart=80.0, farDensity=0.6, heightVariation=0.0, maxTilt=0.03, sway=0.4, castShadows=False)),
    ("Reeds", "swamp", "reed", dict(WET, **REED, depth=(0.1, 0.45), **patches(0.6, 0.012), radius=340.0,
                                    fadeStart=120.0, farDensity=0.7, shadowDistance=70.0, sway=1.0, lodDistances=[14.0, 36.0, 90.0])),
    ("Bulrushes", "swamp", "bulrush", dict(WET, **GREEN, depth=(0.05, 0.42), **patches(0.3, 0.016, 31),
                                           radius=240.0, fadeStart=90.0, farDensity=0.6, shadowDistance=50.0)),
    ("Swamp grass, flooded", "swamp", "miscanthus", dict(WET, **GREEN, depth=(0.0, 0.32), **patches(0.4, 0.02),
                                                         seed=37, radius=220.0, fadeStart=80.0, farDensity=0.6)),
    ("Sedges, flooded", "swamp", "sedge", dict(WET, **GREEN, depth=(0.0, 0.4), height=(0.6, 1.05), **patches(0.8, 0.03), radius=150.0, fadeStart=60.0, farDensity=0.5)),
    ("Water lilies", "swamp", "lily", dict(WET, depth=(LILY_DEPTH - 0.03, LILY_DEPTH + 0.03), biomes="Lagoon:1", biomeThreshold=0.5,
                                           colorA=[0.95, 0.95, 0.9], colorB=[0.9, 0.94, 0.8], spacing=1.1, **patches(0.8, 0.05), radius=260.0, fadeStart=110.0, farDensity=0.7, heightVariation=0.0, maxTilt=0.0,
                                           sway=0.0, castShadows=False, selfShade=0.0, lodDistances=[18.0, 60.0, 130.0])),
    # --- the floodplain: damp ground up to the islands ---
    ("Sedges", "swamp", "sedge", dict(GREEN, ground=(-0.02, 0.3), **patches(0.7, 0.03),
                                      seed=41, radius=150.0, fadeStart=60.0, farDensity=0.5)),
    ("Swamp grass", "swamp", "miscanthus", dict(GREEN, ground=(0.0, 0.42), **patches(0.4, 0.014, 43), radius=220.0, fadeStart=80.0, farDensity=0.6)),
    ("Floodplain lawn", "savanna", "lawn", dict(colorA=[0.74, 0.9, 0.5], colorB=[0.86, 0.92, 0.54], ground=(0.02, 0.6), biomes="*:1, Salt pan:-2",
                                                **patches(0.8, 0.02), radius=60.0, fadeStart=30.0,
                                                farDensity=0.3, castShadows=False)),
    ("Guinea grass", "savanna", "guinea", dict(colorA=[0.84, 0.92, 0.6], colorB=[0.96, 0.94, 0.68], ground=(0.25, 1.1), biomes=ANY,
                                               **patches(0.3, 0.025), radius=180.0, fadeStart=70.0,
                                               farDensity=0.5)),
    # --- the islands: straw under the palms ---
    ("Red oat grass", "savanna", "red_oat", dict(STRAW, ground=(0.7, 9.0), biomes=ANY, **patches(0.8, 0.02), radius=120.0, fadeStart=60.0, farDensity=0.4)),
    ("Thatching grass", "savanna", "thatch", dict(STRAW, ground=(0.9, 9.0), biomes=ANY, **patches(0.3, 0.03), radius=150.0, fadeStart=70.0, farDensity=0.5)),
    ("Dry tussock", "savanna", "dry_tussock", dict(STRAW, ground=(0.6, 9.0), biomes="*:1, Salt pan:-0.6", patchFrequency=0.035,
                                                   patchContrast=2.5, patchOffset=-0.1, radius=70.0, fadeStart=40.0, farDensity=0.4)),
    # the salt pan's rim: spike grass, sparse and pale
    ("Spike grass", "savanna", "wire", dict(colorA=[1.3, 1.25, 1.0], colorB=[1.15, 1.1, 0.85], biomes="Salt pan:1", spacing=1.4,
                                            **patches(0.6, 0.05), radius=90.0, fadeStart=45.0, farDensity=0.4)),
]


def grass_layer(n, name, folder, grass, own, heights):
    """One GrassLayer of the tuft ``grass`` of the set ``folder``. No ``texture``: each level of the model brings its
    own material (the cards their cut-out atlas, the far blades none)."""
    own = dict(own)
    lo, hi, spacing = heights[folder][grass]
    lo, hi = own.pop("height", (lo, hi))
    fields = {"biomeThreshold": 0.0, "maxSlope": 0.45, "colorFrequency": 0.05, "heightFrequency": 0.09, "heightVariation": 0.25, "maxTilt": 0.1,
              "seed": n, "fragmentShader": "", "castShadows": True, "shadowDistance": 40.0, "spacing": spacing, "minHeight": lo, "maxHeight": hi,
              "lodDistances": GRASS_LODS, "lodBlend": 5.0, "texture": "", "alphaCutoff": 0.5, "sway": 0.7, "selfShade": 1.0,
              "mesh": f"models/{folder}/grass_{grass}.gltf"}
    if "depth" in own:
        fields["minWaterDepth"], fields["maxWaterDepth"] = own.pop("depth")
    if "ground" in own:
        a, b = own.pop("ground")
        fields["minGroundHeight"], fields["maxGroundHeight"] = round(LEVEL + a, 3), round(LEVEL + b, 3)
    fields.update(own)
    return obj(n, "GrassLayer", name, fields)


# --- the heightmap ------------------------------------------------------------------------------------------------

def value_noise(x, z, freq, seed):
    """Smooth value noise in -1..1 at arrays (x, z) metres, ``freq`` cycles a metre."""
    rng = np.random.default_rng(seed)
    table = rng.uniform(-1.0, 1.0, (256, 256))
    u, v = x * freq, z * freq
    i, j = np.floor(u).astype(np.int64), np.floor(v).astype(np.int64)
    fu, fv = u - i, v - j
    fu, fv = fu * fu * (3 - 2 * fu), fv * fv * (3 - 2 * fv)
    i0, j0, i1, j1 = i & 255, j & 255, (i + 1) & 255, (j + 1) & 255
    a = table[i0, j0] * (1 - fu) + table[i1, j0] * fu
    b = table[i0, j1] * (1 - fu) + table[i1, j1] * fu
    return a * (1 - fv) + b * fv


def fbm(x, z, freq, seed, octaves=3):
    """Fractal value noise, about -1..1."""
    total, amp, norm = 0.0, 1.0, 0.0
    for o in range(octaves):
        total = total + amp * value_noise(x, z, freq * (2.0 ** o), seed + 101 * o)
        norm += amp
        amp *= 0.5
    return total / norm


def smoothstep(lo, hi, x):
    t = np.clip((x - lo) / (hi - lo), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def curve(points, step=8.0):
    """A smooth line through ``points`` (Catmull-Rom), as points about ``step`` metres apart."""
    p = [points[0]] + list(points) + [points[-1]]
    out = []
    for a, b, c, d in zip(p, p[1:], p[2:], p[3:]):
        n = max(2, int(math.hypot(c[0] - b[0], c[1] - b[1]) / step))
        for k in range(n):
            t = k / n
            out.append(tuple(0.5 * ((2 * b[i]) + (-a[i] + c[i]) * t + (2 * a[i] - 5 * b[i] + 4 * c[i] - d[i]) * t * t
                                    + (-a[i] + 3 * b[i] - 3 * c[i] + d[i]) * t ** 3) for i in (0, 1)))
    out.append(tuple(points[-1]))
    return out


def line_distance(x, z, points):
    """Distance (m) from each point to the line through ``points``."""
    best = np.full(x.shape, np.inf)
    for (ax, az), (bx, bz) in zip(points[:-1], points[1:]):
        dx, dz = bx - ax, bz - az
        t = np.clip(((x - ax) * dx + (z - az) * dz) / (dx * dx + dz * dz), 0.0, 1.0)
        best = np.minimum(best, np.hypot(x - (ax + t * dx), z - (az + t * dz)))
    return best


def ellipse(x, z, centre, a, b, heading):
    """Where each point lies against an ellipse: < 1 inside it, 1 on its edge."""
    c, s = math.cos(math.radians(heading)), math.sin(math.radians(heading))
    u, v = (x - centre[0]) * c + (z - centre[1]) * s, -(x - centre[0]) * s + (z - centre[1]) * c
    return np.sqrt((u / a) ** 2 + (v / b) ** 2)


def channel_depth(d, shelf, scale=1.0):
    """Depth of the water (m, negative = bank above it) ``d`` metres from a channel's centre line: the deep middle, the
    hippo grass's shelf, the papyrus shelf ``shelf`` metres wide (an array), then the bank. ``scale`` narrows the lot."""
    near, far = CHANNEL_HALF[0] * scale, CHANNEL_HALF[1] * scale
    hippo_depth, hippo_end = HIPPO_SHELF[0], HIPPO_SHELF[1] * scale
    deep = CHANNEL_DEEP * (0.55 + 0.45 * scale) - (CHANNEL_DEEP * (0.55 + 0.45 * scale) - hippo_depth) * smoothstep(near, far, d)
    front, back = PAPYRUS_SHELF[0], PAPYRUS_SHELF[1]
    step = hippo_depth - (hippo_depth - front) * smoothstep(hippo_end, hippo_end + 1.5, d)
    papyrus = front - (front - back) * np.clip((d - hippo_end - 1.5) / shelf, 0.0, 1.0)
    bank = back - (back + 0.12) * smoothstep(0.0, 1.0, (d - hippo_end - 1.5 - shelf) / 9.0)
    return np.where(d < hippo_end, deep, np.where(d < hippo_end + 1.5, step, np.where(d < hippo_end + 1.5 + shelf, papyrus, bank)))


def lagoon_depth(rho):
    """Depth of a lagoon's water where its ellipse measures ``rho``: a deep middle, the lilies' flat shelf at exactly
    ``LILY_DEPTH``, a rim of shallows."""
    deep = LAGOON_DEEP - (LAGOON_DEEP - LILY_DEPTH) * smoothstep(0.42, 0.54, rho)
    rim = LILY_DEPTH - (LILY_DEPTH + 0.08) * smoothstep(0.86, 1.04, rho)
    return np.where(rho < 0.54, deep, np.where(rho < 0.86, LILY_DEPTH, rim))


def islets():
    """The termite islets: (centre, radius, height above the water), kept off the open water."""
    rnd = random.Random(7)
    lines = [curve(CHANNEL)] + [curve(c) for c in SIDE_CHANNELS]
    out = []
    while len(out) < ISLETS:
        at = (rnd.uniform(-440, 440), rnd.uniform(-440, 440))
        p = np.array([at[0]]), np.array([at[1]])
        if min(float(line_distance(p[0], p[1], line)[0]) for line in lines) < 52.0:
            continue
        if any(float(ellipse(p[0], p[1], c, a, b, h)[0]) < 1.35 for c, a, b, h in LAGOONS):
            continue
        if any(float(ellipse(p[0], p[1], c, a, b, h)[0]) < 1.2 for c, a, b, h, _, _ in ISLANDS):
            continue
        out.append((at, rnd.uniform(5.0, 13.0), rnd.uniform(0.75, 1.25)))
    return out


def grid(n):
    """x and z (m) of an n x n grid over the terrain, first row at the lowest z (the north edge)."""
    c = (np.arange(n) / (n - 1) - 0.5) * SIZE
    return np.meshgrid(c, c)


def heights(n):
    """The terrain heights (m) on an n x n grid over the terrain, first row at the lowest z (the north edge)."""
    x, z = grid(n)
    # the floodplain: a hand's breadth either side of the water line, never as high as an island
    land = 0.55 * fbm(x, z, 0.0035, 7) + 0.22 * fbm(x, z, 0.015, 9) + 0.04 * fbm(x, z, 0.09, 13, 2)
    land = land - np.percentile(land, FLOODED * 100.0)  # that share of it under water
    land = np.maximum(land, -0.38)                      # the flooded grassland is ankle to knee deep, no more
    land = np.minimum(land, ISLAND_FROM - 0.07)
    # the islands: broad and flat-topped, their edges wandering; a shallow salt pan in the largest
    for k, (centre, a, b, heading, height, pan) in enumerate(ISLANDS):
        rho = ellipse(x, z, centre, a, b, heading) + 0.22 * fbm(x, z, 0.012, 50 + k)
        top = (height + 0.4) * (0.82 + 0.18 * fbm(x, z, 0.02, 70 + k)) * smoothstep(1.05, 0.5, rho) - 0.4   # from the floodplain's floor
        if pan:
            top = top - 0.45 * smoothstep(pan * 1.5, pan * 0.6, np.hypot(x - centre[0], z - centre[1]))
        land = np.maximum(land, top)
    for k, (centre, radius, height) in enumerate(islets()):
        r = np.hypot(x - centre[0], z - centre[1]) / radius + 0.2 * fbm(x, z, 0.06, 90 + k, 2)
        land = np.maximum(land, (height + 0.4) * smoothstep(1.2, 0.35, r) - 0.4)
    h = land
    # the water: each channel and lagoon lowers the land to its own bed and gives it back to the land at its bank
    shelf = PAPYRUS_SHELF[2] + (PAPYRUS_SHELF[3] - PAPYRUS_SHELF[2]) * smoothstep(-0.35, 0.45, fbm(x, z, 0.006, 21, 2))
    wander = 3.0 * fbm(x, z, 0.02, 23, 2)
    beds = []
    for k, (line, scale) in enumerate([(CHANNEL, 1.0)] + [(c, 0.5) for c in SIDE_CHANNELS]):
        d = line_distance(x, z, curve(line)) + wander * scale
        w = shelf * (1.0 if k == 0 else 0.4)
        end = HIPPO_SHELF[1] * scale + 1.5 + w + 9.0
        beds.append((-channel_depth(d, w, scale), smoothstep(end - 2.0, end + 5.0, d)))
    for k, (centre, a, b, heading) in enumerate(LAGOONS):
        rho = ellipse(x, z, centre, a, b, heading) + 0.1 * fbm(x, z, 0.012, 30 + k, 2) * smoothstep(0.7, 1.0, ellipse(x, z, centre, a, b, heading))
        beds.append((-lagoon_depth(rho), smoothstep(1.0, 1.12, rho)))
    for bed, back in beds:
        h = np.minimum(h, bed + (land - bed) * back)
    return LEVEL + h


def write_heightmap(path, n):
    h = heights(n)
    lo, hi = HEIGHT_RANGE
    q = np.clip((h - lo) / (hi - lo), 0.0, 1.0) * 65535.0 + 0.5
    os.makedirs(os.path.dirname(path), exist_ok=True)
    Image.fromarray(q.astype(np.uint16)).save(path)
    return h


def preview(h, path):
    """A map of the zones, north up: open water dark blue, the shelves lighter, the floodplain green, islands straw."""
    d = LEVEL - h
    bands = [(1.32, (26, 52, 92)), (0.98, (58, 110, 120)), (0.55, (60, 140, 70)), (LILY_DEPTH + 0.03, (40, 86, 110)),
             (LILY_DEPTH - 0.03, (230, 170, 210)), (0.1, (96, 176, 160)), (0.0, (150, 200, 180)), (-ISLAND_FROM, (110, 140, 70)),
             (-0.9, (70, 100, 50)), (-99.0, (196, 176, 120))]
    img = np.zeros(h.shape + (3,), np.uint8)
    for limit, colour in reversed(bands):
        img[d > limit] = colour
    Image.fromarray(img).resize((1024, 1024), Image.LANCZOS).save(path)


# --- the scene ----------------------------------------------------------------------------------------------------

def obj(n, kind, name, fields=None, components=None, children=None, position=(0, 0, 0), rotation=(0, 0, 0, 1)):
    """A scene object with a stable id."""
    o = {"id": "%016x" % (0x5a3b_0000_0000_0000 + n), "type": kind, "name": name, "active": True, "position": list(position),
         "rotation": list(rotation), "scale": [1, 1, 1]}
    if fields is not None:
        o["fields"] = fields
    if components:
        o["components"] = [{"type": t, "enabled": True, "fields": f} for t, f in components]
    if children:
        o["children"] = children
    return o


def painter(n, name, biome, centre, radius, falloff):
    """A stamp that only paints ``biome`` (it raises nothing) in a circle."""
    return obj(n, "GameObject", name, components=[("TerrainStamp", {"mode": 1, "radius": 0.0, "falloff": 1.0, "height": 0.0, "biome": biome,
                                                                    "biomeRadius": radius, "biomeFalloff": falloff, "biomeStrength": 1.0})],
               position=(centre[0], 0.0, centre[1]))


def scene(assets, start):
    """The scene as a dict. start: where the player stands, (x, z, heading in degrees)."""
    plants, heights_of = {}, {}
    for folder in ("swamp", "savanna", "jungle"):
        with open(os.path.join(assets, "models", folder, f"{folder}_plants.json")) as f:
            plants[folder] = json.load(f)
    for folder in ("swamp", "savanna"):
        with open(os.path.join(assets, "models", folder, f"{folder}_grasses.json")) as f:
            heights_of[folder] = {name: (g["height"][0], g["height"][1], g["spacing"]) for name, g in json.load(f).items()}
    rock = _ground("rock", size=8.0)
    terrain = obj(1, "Terrain", "Terrain", {
        "seed": 29, "size": SIZE, "cellSize": CELL, "heightmap": HEIGHTMAP, "heightRange": list(HEIGHT_RANGE), "proceduralOnHeightmap": 0.0,
        "biomes": BIOMES, "borderStart": SIZE * 0.455, "borderEnd": SIZE * 0.5, "borderHeight": 5.0, "borderNoise": 3.0,
        "borderNoiseFrequency": 0.01, "borderRockStart": SIZE * 0.6, "borderRockEnd": SIZE * 0.7, "borderRock": 0.0,
        "mudColor": MUD, "detailTexture": "textures/ground_detail.png", "rockMaterial": rock})
    # the lagoons, each an ellipse as three circles along its long axis; the salt pans
    paint = []
    for k, (centre, a, b, heading) in enumerate(LAGOONS):
        ux, uz = math.cos(math.radians(heading)), math.sin(math.radians(heading))
        for j, along in enumerate((-0.45, 0.0, 0.45)):
            radius = b * math.sqrt(1.0 - along * along) * 0.97
            paint.append(painter(10 + 3 * k + j, f"Lagoon {k + 1}.{j + 1}", "Lagoon", (centre[0] + ux * along * a, centre[1] + uz * along * a),
                                 radius, 5.0))
    for k, (centre, _, _, _, _, pan) in enumerate(ISLANDS):
        if pan:
            paint.append(painter(30 + k, f"Salt pan {k + 1}", "Salt pan", centre, pan, 9.0))
    # the water: one sheet over the whole map at the water level, filling what lies below it
    edge = SIZE * 0.5 - 4.0
    ring = [(-edge, -edge), (0, -edge), (edge, -edge), (edge, 0), (edge, edge), (0, edge), (-edge, edge), (-edge, 0)]
    water = obj(40, "Lake", "Delta water", dict(WATER), position=(0.0, LEVEL, 0.0),
                components=[("Spline", {"closed": True, "points": {"channels": ["bank", "noise"], "points": [[x, 0, z, 1.0, 1.0, 1.0] for x, z in ring]}})])
    layers = []
    for k, (name, folder, model, base, own) in enumerate(FOLIAGE):
        fields = dict(base)
        fields.update(own)
        fields.update(mesh=f"models/{folder}/{model}.gltf", seed=own.get("seed", 5100 + k))
        stump = os.path.join(assets, "models", folder, f"{model}_stump.gltf")
        if fields.get("promoteDistance") and any(v["trunk_radius"] for v in plants[folder][model]) and os.path.exists(stump):
            fields["states"] = f"Stump = models/{folder}/{model}_stump.gltf"
        else:
            fields.pop("promoteDistance", None)
            fields.pop("promoteType", None)
        layers.append(obj(100 + k, "GameObject", name, components=[("FoliageType", fields)]))
    return {"version": 1, "objects": [
        terrain,
        obj(2, "Weather", "Weather", {"startWeather": 0, "coverageScale": 0.6, "storms": 0.3, "rainSound": "audio/rain_loop.wav",
                                      "stormSound": "audio/rain_thunder_loop.wav", "windSound": "audio/wind_loop.wav"}),
        obj(3, "DayNightCycle", "DayNight", {"timeOfDay": TIME, "timeKeys": True}),
        obj(4, "SceneLook", "SceneLook", {"gameProps": False, "groundAlbedo": [0.1, 0.13, 0.05], "groundBounce": 1.0, **LOOK}),
        obj(5, "Foliage", "Foliage", {"edgeMargin": 20, "colliderFocus": "Player", "preload": True}, children=layers),
        *paint, water,
        *[grass_layer(200 + k, name, folder, grass, own, heights_of) for k, (name, folder, grass, own) in enumerate(GRASS)],
        obj(6, "PlayerStart", "PlayerStart", position=(start[0], LEVEL + 4.0, start[1]),
            rotation=(0.0, round(-math.sin(math.radians(start[2]) / 2), 6), 0.0, round(math.cos(math.radians(start[2]) / 2), 6))),
    ]}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=ASSETS, help="the game's assets folder")
    ap.add_argument("--start", default="52,62,250", help="where the player stands: x,z,heading in degrees (default: an island by the main channel)")
    ap.add_argument("--preview", help="also write a map of the zones here")
    args = ap.parse_args(argv)
    n = int(round(SIZE / CELL)) + 1
    h = write_heightmap(os.path.join(args.assets, HEIGHTMAP), n)
    if args.preview:
        preview(h, args.preview)
    path = os.path.join(args.assets, "scenes", "swamp_foliage.json")
    save_scene(path, scene(args.assets, tuple(float(v) for v in args.start.split(","))), indent=2)
    d = LEVEL - h
    share = lambda m: f"{100.0 * float(np.mean(m)):.0f} %"   # noqa: E731
    print(f"heights {h.min():.2f}-{h.max():.2f} m, {n}x{n} -> {HEIGHTMAP}; open water {share(d > 1.32)}, papyrus {share((d > 0.55) & (d < 0.97))}, "
          f"lily shelf {share(np.abs(d - LILY_DEPTH) < 0.03)}, shallows {share((d > 0.0) & (d <= 0.55))}, "
          f"floodplain {share((d <= 0.0) & (d > -ISLAND_FROM))}, island {share(d <= -ISLAND_FROM)}")
    print(f"{len(FOLIAGE)} foliage layers, {len(GRASS)} grass layers -> {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
