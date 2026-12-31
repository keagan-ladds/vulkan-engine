#!/usr/bin/env python3
"""Writes the sandbox scene of the Namib desert: ``scenes/desert_foliage.json`` and its heightmap.

    python3 game_scene.py [--assets DIR] [--start x,z,heading] [--preview PNG]

One and a half kilometres of the central Namib where a dry river dies in the dune sea (docs/22-desert-foliage.md),
the way the Tsauchab ends at Sossusvlei: in the north-east a gravel plain with a granite dome and two smaller
outcrops; the river crossing it from the east and running south-west into the dunes, between them, to end in a
white clay pan with dead trees standing on it; around and beyond the pan, to the south and west, the dune sea:
linear dunes tens of metres high with sharp snaking crests, and three star dunes, the tallest over a hundred.

Directions as the engine's sun has them (DayNightCycle): +x is east, +z is south (north is -z). The evening sun
(17:00) stands low in the west: the dunes' western flanks are lit, their eastern slip faces in shadow.

The heights are generated here into ``terrain/desert_dunes.png`` (16-bit, one sample a metre):

- **Sand to make dunes of**: none on the plain, all of it in the sea, the boundary wandering.
- **Linear dunes** running north to south, a crest every ``DUNE_SPACING`` metres that snakes from side to side,
  rises and falls and branches here and there; each flank rounded at its foot and steepening to a sharp crest,
  the steep side (the slip face) changing sides along the crest as the winds of the two seasons have it.
- **Star dunes**: a peak with curving arms.
- **Small dunes** across the big ones' flanks, and a sheet of sand between them.
- The river cuts a corridor through the sea and the pan clears a basin; the bed and the pan are flat.
- **Slump**: wherever sand stands steeper than ``REPOSE_DEG`` it slides until it does not. The slip faces come
  out of this at the angle of repose, as real ones do.
- Then the granite, which does not slump: a steep-sided dome and two small outcrops on the plain.

The terrain paints sand above ``DUNE_FROM``: wind ripples on the gentle slopes, smooth sand on the slip faces (the
``Dune`` and ``Slip face`` biomes), the plain's gravel below; stamps paint the granite's stony ground and the pan's
clay, splines the river. ``--preview`` writes a shaded map of the heights, north up, lit by the evening sun.

Load it with ``veplayer sandbox --scene scenes/desert_foliage.json``.
"""
import argparse
import json
import math
import os
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from convert_biomes import save_scene  # noqa: E402  (biomes and plants are files of their own)

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.abspath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))

SIZE = 1536.0               #: the terrain's side (m)
CELL = 1.0                  #: metres between height samples (the heightmap matches it)
HEIGHTMAP = "terrain/desert_dunes.png"
HEIGHT_RANGE = (0.0, 160.0)  #: metres of the heightmap's black and white
PLAIN = 8.0                 #: height of the gravel plain (m)
DUNE_FROM = 9.0             #: sand above this height, gravel below
REPOSE_DEG = 32.0           #: dry sand does not lie steeper than this: the slip faces stand at it
RIPPLED_SLOPE = 0.11        #: the wind ripples lie on slopes up to this (1 - normal.y, about 27 degrees); steeper is slip face

#: the dry river, as (x, z) from where it enters in the east to the pan
RIVER = [(800, -270), (620, -235), (470, -250), (330, -170), (200, -120), (90, -40), (-10, 20), (-90, 60), (-150, 95)]
RIVER_HALF_BED = 14.0       #: half the width of the flat bed (m)
RIVER_BANK = 10.0           #: its banks climb to the land over this (m)
RIVER_CORRIDOR = (55.0, 150.0)   #: in the dune sea: no dunes within the first distance of the river, full ones beyond the second

#: the clay pan at the river's end: centre (x, z), half-length, half-width (m), heading of its long axis (degrees from +x)
PAN = ((-215.0, 120.0), 150.0, 80.0, 25.0)
PAN_HEIGHT = 6.8            #: the pan lies lowest of all
#: the dune sea: sand everywhere south-west of this band (metres along the south-west diagonal), none north-east of it
SEA_EDGE = (-170.0, 40.0)
DUNE_SPACING = 270.0        #: metres from crest to crest
DUNE_HEIGHT = (24.0, 62.0)  #: crest heights at the sea's edge and deep in it (m above the plain)
#: star dunes: centre (x, z), height (m), radius of the peak (m), arm length (m), number of arms, seed
STARS = [((-460.0, 360.0), 112.0, 190.0, 420.0, 4, 3), ((-30.0, 470.0), 82.0, 150.0, 330.0, 3, 5),
         ((-500.0, -190.0), 78.0, 140.0, 320.0, 4, 7)]
#: granite: centre (x, z), height (m), radius (m)
GRANITE = [((330.0, -430.0), 66.0, 115.0), ((560.0, -80.0), 16.0, 38.0), ((120.0, -610.0), 12.0, 30.0)]


def _material(name, ground, size=None, **extra):
    """A terrain material of ground.py's ``name`` set (its repeat from ground.json unless ``size``); a map passed as None
    is left out."""
    m = {k: f"textures/desert/{name}_{k}.jpg" for k in ("albedo", "normal", "roughness", "ao", "height")}
    m.update(size=size or ground.get(name, {}).get("metres", [3.0])[0], tint=[1.0, 1.0, 1.0], normalStrength=1.0)
    m.update(extra)
    return {k: v for k, v in m.items() if v is not None}   # a map given as None is left out


def srgb(*c):
    """Linear RGB of an sRGB colour given as 0..255 values (biome colours are linear)."""
    out = []
    for v in c:
        v /= 255.0
        out.append(round(v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4, 4))
    return out


SAND = {"color": srgb(204, 108, 58), "color2": srgb(214, 128, 70), "colorNoiseFrequency": 0.004, "colorNoiseSeed": 17,
        "patchColor": srgb(178, 86, 50), "patchFrequency": 0.008, "patchSeed": 19, "patchCoverage": 0.3, "patchStrength": 0.5,
        "minHeight": DUNE_FROM, "coverage": 1.0, "coverageFrequency": 0.0}


#: Biome order matters: later ones paint over earlier ones, the first fills the rest. The rippled sand paints over
#: the smooth where the slope allows; the granite's stony ground, the river and the pan over the sand.
def biomes(ground):
    return [
        {"name": "Gravel plain", "color": srgb(204, 182, 148), "color2": srgb(188, 166, 136), "colorNoiseFrequency": 0.008, "colorNoiseSeed": 31,
         "patchColor": srgb(170, 140, 108), "patchFrequency": 0.012, "patchSeed": 41, "patchCoverage": 0.3, "patchStrength": 0.5,
         "material": _material("gravel_plain", ground, biomeColor=0.75, heightScale=0.03, microShadow=0.5)},
        dict(SAND, name="Slip face", material=_material("dune_slip", ground, biomeColor=0.85)),
        dict(SAND, name="Dune", maxSlope=RIPPLED_SLOPE, material=_material("dune_ripples", ground, biomeColor=0.85)),
        {"name": "Stony ground", "color": srgb(176, 150, 120), "color2": srgb(160, 134, 106), "material":
         _material("stony_ground", ground, biomeColor=0.45, heightScale=0.05, microShadow=0.5)},
        {"name": "Granite", "color": srgb(198, 146, 116), "color2": srgb(180, 128, 100), "colorNoiseFrequency": 0.02, "material":
         _material("granite", ground, size=6.0, tint=[1.1, 0.6, 0.38], roughness=None, roughnessValue=0.9, biomeColor=0.35, heightScale=0.08, microShadow=0.6)},
        {"name": "Riverbank", "color": srgb(180, 160, 132), "color2": srgb(166, 148, 122), "material":
         _material("stony_ground", ground, biomeColor=0.6, heightScale=0.04, microShadow=0.4)},
        {"name": "River", "color": srgb(212, 200, 178), "color2": srgb(198, 186, 166), "colorNoiseFrequency": 0.03, "material":
         _material("river_sand", ground, biomeColor=0.55, heightScale=0.02)},
        {"name": "Clay pan", "color": srgb(236, 228, 212), "color2": srgb(224, 214, 196), "colorNoiseFrequency": 0.02,
         "material": _material("clay_pan", ground, biomeColor=0.85, heightScale=0.015, microShadow=0.3)},
    ]


#: the look: a clear evening in the dunes. A low, warm sun from the west that splits every dune at its crest into
#: lit sand and deep shade; a clean deep sky with hardly a cloud; a touch of dust on the horizon for the distance;
#: colour kept (the red of the sand is the picture), contrast a little up.
LOOK = {"contactShadows": 0.35, "fogDensity": 0.0007, "fogHeightFalloff": 0.02, "fogBaseHeight": 0.0, "sunShafts": 0.25, "multipleScattering": 1.0,
        "sunTint": [1.0, 0.9, 0.76], "bloom": 0.05, "grading": True, "tonemapper": 8, "viewLut": "", "exposureEV": 0.35,
        "contrast": 1.0, "saturation": 1.05, "vibrance": 0.0, "temperature": -3.0}
TIME = 16.25

#: Foliage biome rules add up: "Stony ground:1" is the stony ground's own weight; a "*" term is added everywhere
#: (so "Stony ground:1, *:-1" would be nothing anywhere).
STONE = {"tint": 0.08, "alignToNormal": 0.5, "maxSlope": 0.9, "biomeThreshold": 0.0, "colliderSurface": "Stone", "windSway": 0.0,
         "windBranch": 0.0, "windFlutter": 0.0, "impostor": False, "meshLevels": 3, "seed": 5203, "clusterFrequency": 0.0}
GRANITE_ONLY = "Stony ground:1"
PLAIN_ONLY = "Gravel plain:1, Stony ground:0.6"
#: the savanna's granite (../savanna/rocks.py): blocks piled about the granite, a scatter of stones on the plain
ROCKS = [
    ("Granite blocks", "rock_boulder_large", STONE, {"spacing": 10, "probability": 0.65, "minScale": 1.8, "maxScale": 3.2, "sink": 0.35,
                                                     "alignToNormal": 0.2, "biomes": GRANITE_ONLY, "clusterFrequency": 0.012,
                                                     "clusterCoverage": 0.45, "lodThresholds": [0.2, 0.07, 0.003],
                                                     "viewDistance": 1400, "shadowDistance": 300, "maxInstances": 900}),
    ("Large boulders", "rock_boulder_large", STONE, {"spacing": 14, "probability": 0.5, "minScale": 0.7, "maxScale": 1.4, "sink": 0.3,
                                                     "biomes": GRANITE_ONLY, "clusterFrequency": 0.015, "clusterCoverage": 0.5, "seed": 5204,
                                                     "avoid": "Granite blocks:7", "lodThresholds": [0.15, 0.05, 0.003],
                                                     "viewDistance": 900, "shadowDistance": 120, "maxInstances": 1500}),
    ("Boulders", "rock_boulder", STONE, {"spacing": 7, "probability": 0.5, "minScale": 0.7, "maxScale": 1.5, "sink": 0.15,
                                         "biomes": GRANITE_ONLY, "clusterFrequency": 0.02, "clusterCoverage": 0.55, "seed": 5205,
                                         "avoid": "Granite blocks:6, Large boulders:2.5", "lodThresholds": [0.12, 0.04, 0.003],
                                         "viewDistance": 600, "shadowDistance": 70, "maxInstances": 6000}),
    ("Rocks", "rock_rock", STONE, {"spacing": 7, "probability": 0.35, "minScale": 0.8, "maxScale": 1.8, "sink": 0.06, "biomes": PLAIN_ONLY,
                                   "avoid": "Granite blocks:5, Large boulders:2, Boulders:1.2", "lodThresholds": [0.08, 0.03, 0.003],
                                   "viewDistance": 260, "shadowDistance": 25, "maxInstances": 8000}),
    ("Small rocks", "rock_rock_small", STONE, {"spacing": 3.5, "probability": 0.35, "minScale": 0.8, "maxScale": 2.0, "sink": 0.03,
                                               "collision": "None", "biomes": PLAIN_ONLY, "avoid": "Granite blocks:4",
                                               "lodThresholds": [0.06, 0.02, 0.002], "viewDistance": 120, "castShadows": False}),
    ("Stones", "rock_stones", STONE, {"spacing": 2.0, "probability": 0.45, "minScale": 0.8, "maxScale": 2.0, "sink": 0.015, "collision": "None",
                                      "biomes": "Gravel plain:1, Stony ground:1, River:0.4", "lodThresholds": [0.05, 0.02, 0.002],
                                      "viewDistance": 60, "castShadows": False}),
]
#: dead trees: the savanna's, standing in for dead camel thorns until stage 4 builds them. A stand of them on the
#: pan, centuries dead where the river stopped reaching; a few more along the river.
DEAD = {"tint": 0.1, "sink": 0.3, "maxSlope": 0.5, "biomeThreshold": 0.0, "viewDistance": 1200, "shadowDistance": 250,
        "colliderSurface": "Wood", "farDistance": 2500, "impostor": True, "meshLevels": 3, "lodThresholds": [0.3, 0.12, 0.04],
        "windSway": 0.0, "windBranch": 0.0, "windFlutter": 0.0}
TREES = [
    ("Dead trees on the pan", "dead_tree", DEAD, {"biomes": "Clay pan:1", "spacing": 17, "probability": 0.5, "minScale": 1.0, "maxScale": 1.5,
                                                  "maxInstances": 300, "seed": 5101}),
    ("Dead trees by the river", "dead_tree", DEAD, {"biomes": "Riverbank:1", "spacing": 45, "probability": 0.3, "minScale": 0.9,
                                                    "maxScale": 1.3, "maxInstances": 200, "seed": 5102}),
]


#: The living plants are the savanna's models (../savanna) standing in for their Namib kin until the desert has
#: its own: the umbrella thorn for the camel thorn of the river, the corkwood for the Commiphoras of the rocks, the
#: candelabra for Euphorbia virosa, the dwarf shrub for the pencil and dollar bushes of the plain.
WOODY = {"tint": 0.1, "sink": 0.2, "maxSlope": 0.5, "biomeThreshold": 0.0, "viewDistance": 1200, "shadowDistance": 200, "colliderSurface": "Wood",
         "farDistance": 2500, "windSway": 0.02, "windBranch": 0.05, "windFlutter": 0.006, "impostor": True, "meshLevels": 3,
         "lodThresholds": [0.3, 0.12, 0.04]}
BUSH = {"tint": 0.14, "sink": 0.05, "maxSlope": 0.6, "biomeThreshold": 0.0, "shadowDistance": 70, "collision": "None", "windSway": 0.012,
        "windBranch": 0.04, "windFlutter": 0.008, "impostor": False, "meshLevels": 3, "viewDistance": 320}
PLANTS = [
    # the river: a ribbon of camel thorns on its banks, living on the water under the sand, with bushes below them
    ("Camel thorns", "umbrella_thorn", WOODY, {"biomes": "Riverbank:1", "spacing": 20, "probability": 0.55, "minScale": 0.9, "maxScale": 1.4,
                                               "avoid": "Dead trees by the river:6", "maxInstances": 600, "seed": 5110}),
    ("Young thorns", "small_thorn", dict(WOODY, impostor=False, viewDistance=500), {
        "biomes": "Riverbank:1, River:0.25", "spacing": 12, "probability": 0.4, "minScale": 0.7, "maxScale": 1.2, "avoid": "Camel thorns:4",
        "maxInstances": 1500, "seed": 5111}),
    ("River bushes", "guarri", BUSH, {"biomes": "Riverbank:1, River:0.2", "spacing": 7, "probability": 0.4, "minScale": 0.7, "maxScale": 1.3,
                                      "avoid": "Camel thorns:2", "seed": 5112}),
    # the rocks: water runs off the granite into its foot, so the plain's few trees stand there
    ("Corkwoods", "corkwood_bare", dict(WOODY, impostor=False, viewDistance=500), {
        "biomes": "Stony ground:1, Granite:0.25", "spacing": 22, "probability": 0.5, "minScale": 0.7, "maxScale": 1.15,
        "avoid": "Granite blocks:3, Large boulders:2", "maxInstances": 600, "seed": 5113}),
    ("Euphorbias", "candelabra", dict(WOODY, colliderSurface="Default", windSway=0.004, windBranch=0.0, windFlutter=0.0), {
        "biomes": "Stony ground:1, Granite:0.3", "spacing": 38, "probability": 0.45, "minScale": 0.45, "maxScale": 0.8,
        "avoid": "Granite blocks:3, Corkwoods:5", "maxInstances": 300, "seed": 5114}),
    ("Aloes", "aloe", dict(BUSH, windSway=0.0, windBranch=0.0, windFlutter=0.002, viewDistance=160), {
        "biomes": "Stony ground:1, Granite:0.4", "spacing": 9, "probability": 0.35, "minScale": 0.7, "maxScale": 1.3, "clusterFrequency": 0.03,
        "clusterCoverage": 0.4, "avoid": "Granite blocks:2", "seed": 5115}),
    # the plain: low grey bushes metres apart, thicker along the faint drainage lines (the patch noise)
    ("Plain bushes", "dwarf_shrub", BUSH, {"biomes": "Gravel plain:1, Stony ground:0.8, Riverbank:0.6", "spacing": 6, "probability": 0.4,
                                           "minScale": 0.8, "maxScale": 1.7, "clusterFrequency": 0.01, "clusterCoverage": 0.4, "seed": 5116,
                                           "viewDistance": 220}),
    ("Bare thorn bushes", "small_thorn_bare", dict(WOODY, impostor=False, viewDistance=500), {
        "biomes": "Gravel plain:1", "spacing": 55, "probability": 0.35, "minScale": 0.6, "maxScale": 1.0, "clusterFrequency": 0.006,
        "clusterCoverage": 0.4, "maxInstances": 600, "seed": 5117}),
]

#: Grass: the savanna's tufts, bleached. The Namib's grasses (Stipagrostis) stand as separate pale tufts with bare
#: ground between: thin on the gravel plain and thicker in its drainage lines, a fringe along the river, and on the
#: dunes big clumps metres apart on some of the lower flanks and none on most of the sand.
GRASS_LODS = [10.0, 26.0, 60.0]     #: cards, fewer cards, then far blades with no cut-out (../savanna/grasses.py)
PALE = {"colorA": [1.5, 1.4, 1.1], "colorB": [1.3, 1.15, 0.85]}
GRASS = [
    ("Plain tufts", "wire", dict(PALE, biomes="Gravel plain:1, Stony ground:0.7, Riverbank:0.5", spacing=1.1, minHeight=0.25, maxHeight=0.5,
                                 patchFrequency=0.012, patchContrast=3.0, patchOffset=-0.15, radius=140.0, fadeStart=50.0, farDensity=0.5)),
    ("Plain grass", "dry_tussock", dict(PALE, biomes="Gravel plain:1, Stony ground:0.6, Riverbank:0.8", spacing=0.9, minHeight=0.18,
                                        maxHeight=0.36, patchFrequency=0.02, patchContrast=3.5, patchOffset=-0.35, radius=110.0,
                                        fadeStart=45.0, farDensity=0.5, seed=13)),
    ("River grass", "dropseed", dict(PALE, biomes="Riverbank:1, River:0.15", spacing=1.0, minHeight=0.6, maxHeight=1.0, patchFrequency=0.04,
                                     patchContrast=2.5, patchOffset=-0.1, radius=150.0, fadeStart=60.0, farDensity=0.5)),
    ("Dune grass", "thatch", dict(PALE, biomes="Dune:1", spacing=2.6, minHeight=0.7, maxHeight=1.3, maxSlope=0.2, patchFrequency=0.007,
                                  patchContrast=4.0, patchOffset=-0.42, radius=260.0, fadeStart=90.0, farDensity=0.7, sway=1.0)),
    ("Dune tufts", "spear", dict(PALE, biomes="Dune:1, Slip face:0.2", spacing=1.6, minHeight=0.35, maxHeight=0.6, maxSlope=0.25,
                                 patchFrequency=0.009, patchContrast=4.0, patchOffset=-0.45, radius=160.0, fadeStart=60.0, farDensity=0.6,
                                 seed=17)),
]


def grass_layer(n, name, grass, own):
    """One GrassLayer of the savanna tuft ``grass``. No ``texture``: each level of the model brings its own material."""
    fields = {"biomeThreshold": 0.0, "maxSlope": 0.45, "colorFrequency": 0.05, "heightFrequency": 0.09, "heightVariation": 0.3, "maxTilt": 0.12,
              "seed": n, "fragmentShader": "", "castShadows": True, "shadowDistance": 40.0, "lodDistances": GRASS_LODS, "lodBlend": 5.0,
              "texture": "", "alphaCutoff": 0.5, "sway": 0.7, "selfShade": 0.3, "mesh": f"models/savanna/grass_{grass}.gltf"}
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


def river_distance(x, z):
    """Distance (m) from each point to the river's centre line, and how far along it (0 in the east, 1 at the pan)."""
    best = np.full(x.shape, np.inf)
    along = np.zeros(x.shape)
    total = sum(math.hypot(b[0] - a[0], b[1] - a[1]) for a, b in zip(RIVER[:-1], RIVER[1:]))
    start = 0.0
    for (ax, az), (bx, bz) in zip(RIVER[:-1], RIVER[1:]):
        dx, dz = bx - ax, bz - az
        length = math.hypot(dx, dz)
        t = np.clip(((x - ax) * dx + (z - az) * dz) / (length * length), 0.0, 1.0)
        d = np.hypot(x - (ax + t * dx), z - (az + t * dz))
        closer = d < best
        best = np.where(closer, d, best)
        along = np.where(closer, (start + t * length) / total, along)
        start += length
    return best, along


def pan_radius(x, z):
    """Where each point lies against the pan's ellipse: < 1 inside it, 1 on its edge."""
    (cx, cz), a, b, heading = PAN
    c, s = math.cos(math.radians(heading)), math.sin(math.radians(heading))
    u, v = (x - cx) * c + (z - cz) * s, -(x - cx) * s + (z - cz) * c
    return np.sqrt((u / a) ** 2 + (v / b) ** 2)


def flank(s):
    """A dune flank from its foot (0) to its crest (1): rounded at the foot, steepening to a sharp crest."""
    return np.clip(s, 0.0, 1.0) ** 1.6


def linear_dunes(x, z, tall):
    """Linear dunes running north-south: heights (m) for crest heights ``tall`` (an array)."""
    warp = 55.0 * fbm(x, z, 0.0022, 11) + 18.0 * fbm(x, z, 0.007, 13) + 4.0 * fbm(x, z, 0.03, 14)
    phase = (x + warp) / DUNE_SPACING
    t = phase - np.floor(phase)
    # where the crest stands across each dune: it swings from one side to the other along the dune, the slip face with it
    crest = 0.5 + 0.2 * np.tanh(2.5 * fbm(x, z, 0.0035, 15))
    street = 0.12 + 0.08 * fbm(x, z, 0.004, 18)            # the sand flats between dunes widen and narrow
    up = flank((t - street) / (crest - street))
    down = flank((1.0 - t) / (1.0 - crest))
    profile = np.where(t < crest, up, down)
    own = 0.8 + 0.3 * value_noise(np.floor(phase) * 250.0, z, 0.003, 25)   # each dune its own height, changing along it
    along = 0.62 + 0.38 * fbm(x, z, 0.005, 17)                              # crests rise and fall
    main = profile * tall * own * along
    # here and there a second crest branches off between two (the Y-junctions of linear dunes)
    branch = smoothstep(0.25, 0.6, fbm(x, z, 0.003, 21))
    t2 = (phase + 0.5) - np.floor(phase + 0.5)
    second = flank(1.0 - np.abs(t2 - 0.5) / 0.32)
    return np.maximum(main, branch * 0.55 * tall * own * along * second)


def star_dune(x, z, centre, height, radius, arm_length, arms, seed):
    """A star dune: a pyramid of a peak with ``arms`` sinuous arms reaching out from it, each a sharp-crested ridge
    that falls away as it runs out."""
    rng = np.random.default_rng(seed)
    # work only on the box the dune covers
    reach = arm_length * 1.15 + 60.0
    box = (np.abs(x - centre[0]) < reach) & (np.abs(z - centre[1]) < reach)
    rows, cols = np.any(box, axis=1), np.any(box, axis=0)
    r0, r1 = np.argmax(rows), len(rows) - np.argmax(rows[::-1])
    c0, c1 = np.argmax(cols), len(cols) - np.argmax(cols[::-1])
    bx, bz = x[r0:r1, c0:c1], z[r0:r1, c0:c1]
    r = np.hypot(bx - centre[0], bz - centre[1])
    part = height * flank(1.0 - r / radius)
    first = rng.uniform(0, 2 * np.pi)
    for k in range(arms):
        heading = first + k * 2 * np.pi / arms + rng.uniform(-0.4, 0.4)
        bend = rng.uniform(-0.9, 0.9)                     # how far the arm curves over its length (radians)
        length = arm_length * rng.uniform(0.75, 1.1)
        steps = int(length / 8.0)
        px, pz, ps = [centre[0]], [centre[1]], [0.0]
        for i in range(1, steps + 1):
            f = i / steps
            turn = heading + bend * f ** 1.5 + 0.25 * math.sin(6.0 * f + seed + k)   # the crest snakes as it goes
            px.append(px[-1] + 8.0 * math.cos(turn))
            pz.append(pz[-1] + 8.0 * math.sin(turn))
            ps.append(f)
        for i in range(steps):
            ax, az, bx2, bz2 = px[i], pz[i], px[i + 1], pz[i + 1]
            dx, dz = bx2 - ax, bz2 - az
            t = np.clip(((bx - ax) * dx + (bz - az) * dz) / (dx * dx + dz * dz), 0.0, 1.0)
            d = np.hypot(bx - (ax + t * dx), bz - (az + t * dz))
            f = ps[i] + t * (ps[i + 1] - ps[i])           # 0 at the peak, 1 where the arm runs out
            crest = height * (0.92 - 0.5 * f) * flank(1.0 - f) ** 0.35
            width = 55.0 + 35.0 * (1.0 - f)                # broad where it leaves the peak
            part = np.maximum(part, crest * flank(1.0 - d / width))
    out = np.zeros_like(x)
    out[r0:r1, c0:c1] = blur(part, 3, 2)                 # round off the joins between the arms' straight pieces
    return out


def blur(h, radius, passes):
    """``passes`` box blurs ``radius`` samples each way (near enough a Gaussian), the edges held."""
    for _ in range(passes):
        for axis in (0, 1):
            pad = np.pad(h, [(radius, radius) if a == axis else (0, 0) for a in (0, 1)], mode="edge")
            c = np.cumsum(pad, axis=axis, dtype=np.float64)
            c = np.insert(c, 0, 0.0, axis=axis)
            n = 2 * radius + 1
            h = (np.take(c, range(n, c.shape[axis]), axis=axis) - np.take(c, range(0, c.shape[axis] - n), axis=axis)) / n
    return h


def slump(h, degrees, cell=CELL, passes=600):
    """Lets sand slide wherever the ground is steeper than ``degrees`` (its angle of repose) until it is not: each
    pass moves a share of the excess from every sample to its lower neighbours (none past the edge)."""
    talus = math.tan(math.radians(degrees)) * cell
    a, b, every = slice(1, None), slice(None, -1), slice(None)
    # the eight neighbours, the diagonal ones too (else the sand settles in streaks along the grid)
    pairs = [((every, a), (every, b), 1.0), ((every, b), (every, a), 1.0), ((a, every), (b, every), 1.0), ((b, every), (a, every), 1.0),
             ((a, a), (b, b), math.sqrt(2.0)), ((b, b), (a, a), math.sqrt(2.0)), ((a, b), (b, a), math.sqrt(2.0)), ((b, a), (a, b), math.sqrt(2.0))]
    h = h.astype(np.float32)
    for _ in range(passes):
        moved = np.zeros_like(h)
        for here, there, reach in pairs:
            excess = h[here] - h[there] - talus * reach
            share = np.where(excess > 0.0, 0.12 * excess, 0.0)
            moved[here] -= share
            moved[there] += share
        if np.abs(moved).max() < 1e-3:
            break
        h += moved
    return h


def upsample(d, factor):
    """Bilinear: an m x m grid to ((m - 1) * factor + 1) squared, the samples of ``d`` kept where they fall."""
    f = np.arange((d.shape[0] - 1) * factor + 1) / factor
    i = np.minimum(np.floor(f).astype(np.int64), d.shape[0] - 2)
    t = (f - i)[:, None]
    d = d[i] * (1 - t) + d[i + 1] * t
    return d[:, i] * (1 - t.T) + d[:, i + 1] * t.T


def settle(h, degrees):
    """``slump`` from coarse to fine (8, 4, 2 and 1 cells), so that sand piled tens of metres too steep can move
    that far: each level settles the grid's every factor-th sample and hands the change down."""
    for factor in (8, 4, 2):
        if (h.shape[0] - 1) % factor:
            continue
        coarse = h[::factor, ::factor]
        change = upsample(slump(coarse, degrees, CELL * factor, 1500) - coarse, factor)
        h = h + blur(change, factor, 2)                   # no facets of the coarse grid left in it
    return blur(slump(h, degrees, CELL, 600), 1, 1)


def dome(x, z, centre, height, radius, seed):
    """One granite dome: steep sides rising straight from the plain to a rounded top, its outline irregular."""
    dx, dz = x - centre[0], z - centre[1]
    r = np.hypot(dx, dz)
    angle = np.arctan2(dz, dx)
    edge = radius * (1.0 + 0.2 * value_noise(np.cos(angle) * 60.0 + 500.0, np.sin(angle) * 60.0 + 500.0, 0.03, seed))
    k = np.clip(r / edge, 0.0, 1.0)
    return height * np.clip(1.0 - k * k, 0.0, 1.0) ** 0.55, r / edge


def granite(x, z, centre, height, radius, seed):
    """A granite inselberg (a bornhardt): a few domes run together with saddles between them, split by a few deep
    clefts along the joints and rounded by sheets peeling off, with grit and fallen blocks at the foot."""
    rng = np.random.default_rng(seed)
    top, r = dome(x, z, centre, height, radius * 0.62, seed)
    first = rng.uniform(0, 2 * np.pi)
    for k in range(4):                                    # the lower domes round the highest
        a = first + k * np.pi / 2 + rng.uniform(-0.5, 0.5)
        off = radius * rng.uniform(0.4, 0.55)
        part, rk = dome(x, z, (centre[0] + off * math.cos(a), centre[1] + off * math.sin(a)), height * rng.uniform(0.5, 0.85),
                        radius * rng.uniform(0.4, 0.55), seed + 7 * k + 3)
        top, r = np.maximum(top, part), np.minimum(r, rk)
    # the joints: a few clefts across the rock, nearly straight, a few metres wide, deepest high up
    warp = 8.0 * fbm(x, z, 0.012, seed + 2)
    clefts = np.zeros_like(top)
    turn = rng.uniform(0, np.pi)
    for k in range(3):
        a = turn + k * np.pi / 3 + rng.uniform(-0.25, 0.25)
        through = rng.uniform(-0.4, 0.4) * radius
        d = np.abs((x - centre[0]) * math.cos(a) + (z - centre[1]) * math.sin(a) - through + warp)
        clefts = np.maximum(clefts, rng.uniform(0.6, 1.0) * (1.0 - smoothstep(0.0, rng.uniform(4.0, 7.0), d)))
    sheets = 1.0 - np.abs(fbm(x, z, 0.02, seed + 1))      # the exfoliation sheets: low ridges and hollows
    rock = top * (0.92 + 0.08 * sheets) - np.minimum(top * 0.3, 12.0) * clefts * smoothstep(4.0, 16.0, top)
    apron = 0.1 * height * (1.0 - smoothstep(0.8, 1.45, r))
    return np.maximum(rock, 0.0) + apron


def grid(n):
    """x and z (m) of an n x n grid over the terrain, first row at the lowest z (the north edge)."""
    c = (np.arange(n) / (n - 1) - 0.5) * SIZE
    return np.meshgrid(c, c)


def heights(n):
    """The terrain heights (m) on an n x n grid over the terrain, first row at the lowest z (the north edge)."""
    x, z = grid(n)
    # the gravel plain: nearly flat, with long low swells
    h = PLAIN + 0.7 * fbm(x, z, 0.003, 7) + 0.2 * fbm(x, z, 0.02, 9)
    # the sand: none on the plain, all of it in the sea
    sw = (-x + z) / math.sqrt(2.0)
    sand = smoothstep(SEA_EDGE[0], SEA_EDGE[1], sw + 150.0 * fbm(x, z, 0.0018, 5) + 40.0 * fbm(x, z, 0.008, 6))
    tall = DUNE_HEIGHT[0] + (DUNE_HEIGHT[1] - DUNE_HEIGHT[0]) * smoothstep(0.0, 650.0, sw)
    dunes = linear_dunes(x, z, tall)
    for centre, height, radius, arm, arms, seed in STARS:
        dunes = np.maximum(dunes, star_dune(x, z, centre, height, radius, arm, arms, seed))
    # small dunes across the flanks of the big ones, and a sheet of sand between them
    small = flank(1.0 - np.abs(((z + 25.0 * fbm(x, z, 0.008, 19)) / 46.0) % 1.0 - 0.6) / 0.6) * 3.0 * (0.4 + 0.6 * fbm(x, z, 0.015, 23))
    on_flank = smoothstep(4.0, 14.0, dunes) * (1.0 - smoothstep(0.75, 0.95, dunes / np.maximum(tall, 1.0)))
    sheet = 2.6 + 0.8 * fbm(x, z, 0.006, 29)              # thick enough to stay sand (above DUNE_FROM) in the hollows
    # the river's corridor through the sea and the pan's basin: the dunes give way
    river, along = river_distance(x, z)
    river = river + 5.0 * fbm(x, z, 0.03, 31)
    pan = pan_radius(x, z)
    clear = smoothstep(RIVER_CORRIDOR[0], RIVER_CORRIDOR[1], river) * smoothstep(1.02, 1.5, pan)
    h = h + sand * (dunes * clear + small * on_flank * clear + sheet * smoothstep(0.98, 1.2, pan))
    # the river's bed, falling gently to the pan, and the pan's flat floor
    bed = PAN_HEIGHT + 0.25 + 0.6 * (1.0 - along) + 0.15 * fbm(x, z, 0.05, 37)
    bank = smoothstep(RIVER_HALF_BED, RIVER_HALF_BED + RIVER_BANK, river)
    h = np.where(h > bed, bed + (h - bed) * bank, h)
    floor = PAN_HEIGHT + 0.06 * fbm(x, z, 0.05, 41)
    h = floor + (h - floor) * smoothstep(0.97, 1.1, pan)
    h = settle(h, REPOSE_DEG)
    # the granite, which stands where it is
    for k, (centre, height, radius) in enumerate(GRANITE):
        h = h + granite(x, z, centre, height, radius, 61 + 10 * k)
    return h


def write_heightmap(path, n):
    h = heights(n)
    lo, hi = HEIGHT_RANGE
    q = np.clip((h - lo) / (hi - lo), 0.0, 1.0) * 65535.0 + 0.5
    os.makedirs(os.path.dirname(path), exist_ok=True)
    Image.fromarray(q.astype(np.uint16)).save(path)
    return h


def sun_direction(hours):
    """Towards the sun (x, y, z), as DayNightCycle::sunDirection."""
    theta = (hours - 6.0) / 24.0 * 2.0 * math.pi
    tilt = math.radians(25.0)
    v = np.array([math.cos(theta), math.sin(theta) * math.cos(tilt), math.sin(theta) * math.sin(tilt)])
    return v / np.linalg.norm(v)


def preview(h, path):
    """A map of the heights, north up, lit by the scene's sun: sand red, the pan white, the rest grey."""
    gz, gx = np.gradient(h, CELL)
    normal = np.stack([-gx, np.ones_like(h), -gz], -1)
    normal /= np.linalg.norm(normal, axis=-1, keepdims=True)
    light = np.clip(normal @ sun_direction(TIME), 0.0, 1.0)
    tint = np.where(h[..., None] > DUNE_FROM, [1.0, 0.55, 0.32], [0.85, 0.8, 0.72])
    tint = np.where(pan_radius(*grid(h.shape[0]))[..., None] < 1.0, [0.97, 0.95, 0.9], tint)
    img = np.clip((0.25 + 0.9 * light)[..., None] * tint, 0.0, 1.0)
    Image.fromarray((img * 255).astype(np.uint8)).resize((768, 768), Image.LANCZOS).save(path)


# --- the scene ----------------------------------------------------------------------------------------------------

def obj(n, kind, name, fields=None, components=None, children=None, position=(0, 0, 0), rotation=(0, 0, 0, 1)):
    """A scene object with a stable id."""
    o = {"id": "%016x" % (0x0de5_0000_0000_0000 + n), "type": kind, "name": name, "active": True, "position": list(position),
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
    ground_json = os.path.join(assets, "textures", "desert", "ground.json")
    ground = json.load(open(ground_json)) if os.path.isfile(ground_json) else {}
    # matte: the scan's roughness map (0.63 on average) shines white with the sky at grazing angles
    rock = _material("granite", ground, size=6.0, tint=[1.1, 0.6, 0.38], roughness=None, roughnessValue=0.9)   # the Namib's granite weathers a warm orange-brown
    terrain = obj(1, "Terrain", "Terrain", {
        "seed": 23, "size": SIZE, "cellSize": CELL, "heightmap": HEIGHTMAP, "heightRange": list(HEIGHT_RANGE), "proceduralOnHeightmap": 0.0,
        "biomes": biomes(ground), "borderStart": SIZE * 0.43, "borderEnd": SIZE * 0.5, "borderHeight": 24.0, "borderNoise": 25.0,
        "borderNoiseFrequency": 0.005, "borderRockStart": SIZE * 0.44, "borderRockEnd": SIZE * 0.47, "borderRock": 1.0,
        "steepStart": 0.36, "steepEnd": 0.5, "detailTexture": "textures/ground_detail.png", "rockMaterial": rock})
    # around each granite its grit and fallen blocks, and on it bare rock (the domes' tops too, not only the steep sides)
    paint = [painter(10 + k, f"Granite apron {k + 1}", "Stony ground", centre, radius * 1.9, 70.0) for k, (centre, _, radius) in enumerate(GRANITE)]
    paint += [painter(30 + k, f"Granite {k + 1}", "Granite", centre, radius * 0.95, 15.0) for k, (centre, _, radius) in enumerate(GRANITE)]
    # the pan's ellipse, as three circles along its long axis
    (cx, cz), a, b, heading = PAN
    ux, uz = math.cos(math.radians(heading)), math.sin(math.radians(heading))
    for k, along in enumerate((-0.55, 0.0, 0.55)):
        radius = max(b * math.sqrt(1.0 - along * along), b * 0.8)
        at = (cx + ux * along * a, cz + uz * along * a)
        paint.append(painter(15 + k, f"Clay pan {k + 1}", "Clay pan", at, radius, 6.0))
        # the sand comes down to the pan's edge: the low rim round it is sand, not the plain's gravel (the rippled
        # sand still takes the gentle slopes, being painted after the slip faces' plain sand)
        paint.append(painter(40 + k, f"Pan sand {k + 1}", "Slip face", at, radius + 30.0, 12.0))
    river_bed = obj(20, "TerrainSpline", "Dry river", {"width": 2 * RIVER_HALF_BED, "falloff": 6.0, "smoothing": 30.0, "biome": "River",
                                                        "biomeStrength": 1.0, "biomeFalloff": 5.0, "flatten": False},
                    components=[("Spline", {"closed": False, "points": [[x, 0, z, 1] for x, z in RIVER]})])
    banks = obj(21, "TerrainSpline", "River banks", {"width": 2 * (RIVER_HALF_BED + RIVER_BANK) + 6.0, "falloff": 8.0, "smoothing": 30.0,
                                                     "biome": "Riverbank", "biomeStrength": 1.0, "biomeFalloff": 8.0, "flatten": False},
                components=[("Spline", {"closed": False, "points": [[x, 0, z, 1] for x, z in RIVER[:-1]]})])
    layers = []
    for k, (name, model, base, own) in enumerate(ROCKS + TREES + PLANTS):
        fields = dict(base)
        fields.update(own)
        fields["mesh"] = f"models/savanna/{model}.gltf"
        layers.append(obj(100 + k, "GameObject", name, components=[("FoliageType", fields)]))
    return {"version": 1, "objects": [
        terrain,
        obj(2, "Weather", "Weather", {"startWeather": 0, "coverageScale": 0.08, "windSound": "audio/wind_loop.wav"}),
        obj(3, "DayNightCycle", "DayNight", {"timeOfDay": TIME, "timeKeys": True}),
        obj(4, "SceneLook", "SceneLook", {"gameProps": False, "groundAlbedo": [0.5, 0.24, 0.12], "groundBounce": 1.0, **LOOK}),
        obj(5, "Foliage", "Foliage", {"edgeMargin": 45, "colliderFocus": "Player", "preload": True}, children=layers),
        *paint, river_bed, banks,
        *[grass_layer(200 + k, name, grass, own) for k, (name, grass, own) in enumerate(GRASS)],
        obj(6, "PlayerStart", "PlayerStart", position=(start[0], 12.0, start[1]),
            rotation=(0.0, round(-math.sin(math.radians(start[2]) / 2), 6), 0.0, round(math.cos(math.radians(start[2]) / 2), 6))),
    ]}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=ASSETS, help="the game's assets folder")
    ap.add_argument("--start", default="-330,90,-95", help="where the player stands: x,z,heading in degrees (default: on the pan, looking east)")
    ap.add_argument("--preview", help="also write a shaded map of the heights here")
    args = ap.parse_args(argv)
    n = int(round(SIZE / CELL)) + 1
    h = write_heightmap(os.path.join(args.assets, HEIGHTMAP), n)
    if args.preview:
        preview(h, args.preview)
    path = os.path.join(args.assets, "scenes", "desert_foliage.json")
    save_scene(path, scene(args.assets, tuple(float(v) for v in args.start.split(","))), indent=2)
    print(f"heights {h.min():.1f}-{h.max():.1f} m, {n}x{n} -> {HEIGHTMAP}; {len(ROCKS) + len(TREES) + len(PLANTS)} foliage layers, {len(GRASS)} grass layers -> {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
