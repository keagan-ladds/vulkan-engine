"""Write the sandbox scene that shows the baked homestead: ``scenes/homestead_hero.json``.

The scene is the showcase scene's world (terrain, grass, foliage, sky) without its waystation, road and
ridges, with the models ``game_export.py`` wrote in its yard, turned so that the engine's afternoon sun
falls on the house as the look-dev's sun does (``layout.SUN_VECTOR``). The yard is the layout's: bare
earth round the house, the layout's two thorn trees and small acacias (``game_trees.py``'s models) where
it has them, and the look-dev's own ground cover (``game_cover.py``): its tufts, weeds and stones stand
where the look-dev scattered them near the house, placed by hand, and the same tufts grow by rule on the
plain beyond. The player starts at the look-dev's hero camera::

    python3 game_scene.py [--assets DIR] [--set FIELD=VALUE ...] [--out FILE]

It prints, for every layout camera, the ``SAVANNA_POSE`` and ``SAVANNA_FOV`` that give the same view in
the sandbox. Needs no Blender.
"""
import argparse
import copy
import json
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import interior
import layout as L      # noqa: E402

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from convert_biomes import load_scene, save_scene  # noqa: E402  (biomes and plants are files of their own)

SOURCE_ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
SCENE = "homestead_hero.json"
# The same house for looking at its room (interior.py): it starts indoors late in the afternoon, exposed for the room.
INTERIOR_SCENE = "homestead_interior.json"
INTERIOR_SET = {"timeOfDay": 17.6, "exposureEV": 1.5, "saturation": 1.1, "temperature": 2.0}
INTERIOR_LEFT_OUT = ("Savanna grass", "Short grass", "Tall grass", "Foliage", "Yard cover", "Plants")
INTERIOR_START = ((-1.75, 0.35, 2.5), (1.5, 0.3, 1.9))      # eye and aim, layout points
# The same house against a big setting sun, to judge tonemappers by (docs/16: "The sunset"): the sun's path is turned
# so that it goes down left of the house in the hero camera's view, and the exposure opens as it gets dark.
SUNSET_SCENE = "homestead_sunset.json"
SUNSET_SET = {"timeOfDay": 17.82, "sunPathYaw": 143.0, "sunDiskSize": 10.0, "sunDiskBrightness": 4.0, "exposureEV": 0.8,
              "nightExposure": 2.4}
# The look-dev's own display transform (game_view.py writes it) in place of the scene's, for game_compare.py:
# ``--lookdev-view``. Everything else about the light is the same.
LOOKDEV_VIEW = {"viewLut": "textures/homestead/view_lookdev.png", "exposureEV": 0.8, "saturation": 1.0, "temperature": 0.0}
# The hero scene with the house from the village's shared textures (tools/blender/village/homestead.py).
VILLAGE_SCENE = "homestead_village.json"
VARIANTS = {"hero": (SCENE, {}), "interior": (INTERIOR_SCENE, INTERIOR_SET), "sunset": (SUNSET_SCENE, SUNSET_SET), "village": (VILLAGE_SCENE, {})}
# game_export.py's models: (name, whether the player collides with it)
MODELS = (("walls", True), ("timber", True), ("roof", True), ("openings", True), ("props", True), ("plants", False), ("hills", False))
VILLAGE_MODELS = ("walls", "timber", "roof", "openings")     # those the village kit has a version of

GROUND = 8.0                    # the showcase yard's level: the layout's Z_GROUND
SITE_X, SITE_Z = 0.0, 0.0       # where the layout's origin stands in the world
EYE_HEIGHT = 1.7                # the sandbox player's eyes above its feet (SAVANNA_POSE gives the feet)
SUN_TILT_DEG = 25.0             # vfx::DayNightCycle::sunDirection: the sun's arc leans this far south

# What the scene's SceneLook is set to (the rest stays as the showcase has it).
LOOK = {
    # Colour: the Gran Turismo 7 tonemapper, with the grade that brings the hero frame, the room and the Dusty Heron
    # nearest to how the look-dev's display transform (LOOKDEV_VIEW) showed them. Light by light the scene matches the
    # look-dev at 0.8 stops, where the sun on a white card facing it reads what the look-dev's does (4.5 in red).
    "viewLut": "", "tonemapper": 8, "exposureEV": 0.7, "contrast": 1.0, "saturation": 1.05, "vibrance": 0.0,
    "temperature": -3.0, "bloom": 0.06,
    # The sun: as bright as the sky's own (DAY), and as yellow as the look-dev's (its HDRI's sun has 0.54 of its
    # red in blue, the sky model's clean air leaves 0.67).
    "sunTint": [1.0, 1.0, 0.8],
    # The sky: no second scattering, which is a deep blue above a pale horizon like the look-dev's graded sky
    # (with it the low sky this view sees is twice as bright and milky). The fog lies low: it hazes the hills
    # and the horizon and leaves the sky above them clear.
    "multipleScattering": 0.0, "fogDensity": 0.0011, "fogHeightFalloff": 0.03,
    # Fill light: the sky's as strong against the sun as the look-dev's, and the ground's bounce the colour of
    # this red earth (the look-dev's sunlit yard reflects 0.18, 0.09, 0.045 of a white card's light).
    "ambient": 0.75, "groundBounce": 1.7, "groundAlbedo": [0.18, 0.09, 0.045], "giIntensity": 2.0}
# ... and its DayNightCycle, besides the time of day.
DAY = {"sunIntensity": 9.0}
# ... and its Weather: fewer clouds than the presets' (the look-dev's sky has a few cumulus in the blue).
WEATHER = {"coverageScale": 0.7}
DAY_FIELDS = ("timeOfDay", "sunPathYaw", "dayLengthMinutes", "sunIntensity", "moonIntensity", "nightExposure")    # of ``--set``: the rest is the look's
# The showcase's objects that are not part of this scene.
LEFT_OUT = ("Waystation", "Dressing", "Lamps", "PlayerStart", "Road")
# ... and its foliage layers that are not: the look-dev's veld has no boulders (its only rock is the hills').
LEFT_OUT_LAYERS = ("Boulders a", "Boulders b", "Big boulders", "Kopjes", "Kopje boulders")
# Terrain: the showcase's plain with a lower rim (the look-dev's hills stand on one side only).
TERRAIN = {"borderHeight": 10.0, "borderNoise": 12.0}
YARD_CENTRE = (-1.5, -3.5)      # layout x, y: the middle of the swept apron and the house
YARD_BARE_M = 9.0               # bare earth this far from it, fading into the plain over YARD_FADE_M
YARD_FADE_M = 8.0
# Thorn trees (game_trees.py): the layout's two as models of their own, the small ones of the plain as the
# variants of the showcase's acacia layer.
ACACIA_LAYER = "Acacias"
YARD_TREES = {"T1": "thorn_t1", "T2": "thorn_t2"}              # layout tree -> model
SMALL_TREES = ("thorn_small_a", "thorn_small_b", "thorn_small_c")
ACACIAS = {"minScale": 0.75, "maxScale": 1.3, "shadowDistance": 140}     # the look-dev's range of sizes on the plain
# The plain's ground between the tufts and past the last of them: the showcase's dry grass litter in the colour of
# the look-dev's (environment.py's VELD_TINT on its withered grass: 0.227, 0.117, 0.046 in linear light; the
# showcase's map is 0.159, 0.120, 0.050). Its stony patches are left out: the look-dev's veld is one plain.
PLAIN = "Plain"                 # the showcase terrain's biome this scene keeps
PLAIN_TINT = (1.43, 0.975, 0.92)
# The yard's soil, as terrain biomes after the plain (a later one paints over the earlier ones).
# A terrain node blends its three heaviest layers and shows the rest as flat colour, so the yard has two soils and
# no more: with the plain that makes three. The tints are set on the hero frame against the look-dev's, in linear
# light (game_compare.py). They are well over 1 because the terrain shows a stony soil far darker than its map: the
# pits' micro shadows, the occlusion and the relief take half of it. game_ground.py makes the maps (ground.json has
# a composed soil's relief).
# (name, texture set, tint, metres per repeat, relief in metres, its mean colour)
SOIL = (
    ("Yard", "textures/homestead/yard_soil", (1.9, 1.75, 1.0), 6.0, 0.028, (0.81, 0.43, 0.16)),   # red earth and stony ground
    ("Dust", "textures/homestead/yard_dust", (1.46, 1.02, 0.49), 2.53, 0.03, (0.95, 0.54, 0.23)),   # loose, swept dust
)
PATH_SOIL = "Dust"              # what the paths are trodden into: paler than the earth round them
# How far a soil's occlusion map also shadows the sun (TerrainMaterial::microShadow): the look-dev's ground is
# displaced, and under its low sun every pit between the stones is dark.
SOIL_MICRO_SHADOW = 0.6
# Where the dust lies: the layout's swept apron (6 m out from the front of the deck, from 3 m east of it to x = 5, and the
# strip along its east side) and the swept back yard, as discs (layout x, y, radius, fade, strength). environment.py
# lays the apron's dust in patches, 0.3 of full on average and never over 0.7, and lets the earth's stones stand
# through. A disc has no patches and carries less than that average: the smooth dust has no pits to shade it, so
# here it is brighter against the stony earth than in the look-dev, and at 0.3 the apron was brighter than the
# yard beside it.
DUST = ((-6.5, -7.1, 2.6, 2.0, 0.2), (-3.0, -7.1, 2.6, 2.0, 0.2), (0.5, -7.1, 2.6, 2.0, 0.2), (3.6, -7.1, 2.6, 2.0, 0.2),
        (-6.6, -2.6, 1.4, 1.2, 0.2), (-6.6, 0.6, 1.4, 1.2, 0.2), (1.0, 5.2, 2.2, 1.2, 0.4))
PATH_WIDTH_M = 1.2              # the layout's 0.5 m paths, as wide and as soft as the terrain's 1 m cells can show
PATH_FADE_M = 1.4
PATH_STRENGTH = 0.3
# The plain's grass: the showcase's three layers of blades grow the look-dev's tufts instead, a scan each
# (game_cover.py's field tufts; environment.py scatters them 13 to the square metre in clumps over six tenths of the
# ground). Grass layers sway, thin out with distance and have no instance limit.
# layer -> (model, metres between tufts)
VELD = {"Savanna grass": ("veld_tuft_tall", 0.5), "Tall grass": ("veld_tuft_mid", 0.5), "Short grass": ("veld_tuft_low", 0.5)}
# A tuft's height, of its scan's: the look-dev's field (1.9 to 3.3; its strips by the house start at 1.4, and at that
# size the field's cards stood knee-high and far apart, with the ground showing between them to the horizon).
VELD_SCALE = (1.9, 3.3)
# The levels' distances: scan, thinned scan, crossed cards (the last number is past any radius: cards to the end).
# The tints multiply the scans' own colours and are set on the hero frame against the look-dev's field, with the
# layers' shadows (to 50 m: from 25 m on the crossed cards cast them) and, past those, the field's own shade
# (GrassLayer::selfShade): without either the far field is a flat sheet a third brighter than the look-dev's.
VELD_FIELDS = {"lodDistances": [8.0, 25.0, 10000.0], "lodBlend": 4.0, "texture": "", "fragmentShader": "", "alphaCutoff": 0.5,
               "colorA": [0.88, 0.73, 0.73], "colorB": [0.72, 0.60, 0.61], "colorFrequency": 0.08, "heightFrequency": 0.11,
               "heightVariation": 0.2, "patchFrequency": 0.3, "patchContrast": 3.0, "patchOffset": 1.0, "maxTilt": 0.1, "sway": 0.6,
               "radius": 160.0, "fadeStart": 45.0, "farDensity": 0.5, "castShadows": True, "shadowDistance": 50.0, "selfShade": 1.25}
# The space under the deck. The engine's fill light learns what is overhead from a map drawn straight down, and that
# map shows the veranda's roof, not the deck under it: the ground and the stumps under the deck get the sky's light
# and the yard's bounce of a veranda's floor, where the look-dev's crawl space is black. An ambient probe is the
# engine's means for a shut-in space: its light of the open air's, its tint, and over how far it sets in across the
# deck's edges (metres). The box ends under the joists, so nothing that stands on the deck is inside it.
UNDER_DECK = (0.08, (1.0, 0.8, 0.6), 0.3)
# Nothing grows through the house: the deck and the tank tower (layout x0, y0, x1, y1).
FOOTPRINTS = ((L.DECK_EDGE_EAST_X - 0.15, L.DECK_EDGE_FRONT_Y - 0.15, L.DECK_EDGE_WEST_X + 0.15, L.DECK_EDGE_SOUTH_Y + 0.15),
              (L.TOWER_CENTRE[0] - 1.1, L.TOWER_CENTRE[1] - 1.1, L.TOWER_CENTRE[0] + 1.1, L.TOWER_CENTRE[1] + 1.1))
# Plants and stones by soil: what the showcase's layers get in the yard besides their own rule.
YARD_GRASS = "Yard:-1.5, Dust:-3"
YARD_FOLIAGE = "Yard:-3, Dust:-3"
YARD_STONES = "Yard:1, Dust:0.5"
# Ground cover (game_cover.py's cover.json). A layer of hand-placed instances: its rule places nothing.
PLACED = {"spacing": 0.5, "probability": 0.0, "minScale": 1.0, "maxScale": 1.0, "jitter": 1.0, "tint": 0.0, "alignToNormal": 0.0,
          "biomes": "*:0", "maxSlope": 1.0, "colliderDistance": 0}
# layer -> (how far its instances sink into the ground at scale 1, view distance, shadow distance: metres; the look-dev's sinks)
COVER = {"Tufts": (0.015, 110, 70), "Green grass": (0.01, 70, 50), "Weeds": (0.01, 70, 50), "Green weeds": (0.01, 60, 40),
         "Trench pebbles": (0.0255, 60, 45), "Yard rocks": (0.035, 110, 70), "Twigs": (0.004, 45, 25), "Yard stones": (0.03, 110, 70)}
# A tuft's levels: the scan, the scan thinned, two crossed cards. Where each takes over, as the tuft's size on screen (its
# radius over half the screen's height): the tufts by the house keep their scans long.
TUFT_LODS = [0.10, 0.045, 0.0]
# By rule: the look-dev's ten pebbles to the square metre of yard.
PEBBLES = {"mesh": "models/homestead/yard_pebbles.gltf", "spacing": 0.32, "probability": 0.6, "minScale": 0.15, "maxScale": 0.55,
           "jitter": 1.0, "tint": 0.05, "sink": 0.008, "alignToNormal": 1.0, "seed": 41, "biomes": YARD_STONES, "maxSlope": 0.3,
           "viewDistance": 60, "shadowDistance": 45, "maxInstances": 16000, "colliderDistance": 0}
HAND_PLACED_M = 22.0            # game_cover.py's reach: its tufts end here, the grass layers' begin (layout metres from COVER_CENTRE)
COVER_CENTRE = (-1.5, -1.0)     # game_cover.HOUSE
VELD_FADE_M = 3.0               # ...over this far

_next_id = [0]


def new_id():
    _next_id[0] += 1
    return "405e57ead%07x" % _next_id[0]


def afternoon_sun(elevation_deg):
    """(time of day in hours, unit vector towards the sun) when the engine's afternoon sun stands this high."""
    tilt = math.radians(SUN_TILT_DEG)
    theta = math.pi - math.asin(math.sin(math.radians(elevation_deg)) / math.cos(tilt))
    return 6.0 + theta / math.pi * 12.0, (math.cos(theta), math.sin(theta) * math.cos(tilt), math.sin(theta) * math.sin(tilt))


def model_axes(p):
    """A layout point (x right, y back, z up) in the model's axes (the glTF's: x right, y up, z to the front)."""
    return (p[0], p[2], -p[1])


TIME_OF_DAY, SUN_WORLD = afternoon_sun(L.SUN_ELEVATION)
_sun_model = model_axes(L.SUN_VECTOR)
YAW = math.atan2(SUN_WORLD[0], SUN_WORLD[2]) - math.atan2(_sun_model[0], _sun_model[2])   # radians about +Y


def to_world(p):
    """A layout point in the scene's world."""
    x, y, z = model_axes(p)
    c, s = math.cos(YAW), math.sin(YAW)
    return (SITE_X + x * c + z * s, GROUND + y, SITE_Z - x * s + z * c)


def quat_y(angle):
    return [0.0, round(math.sin(angle / 2.0), 6), 0.0, round(math.cos(angle / 2.0), 6)]


def view(camera):
    """(feet position, yaw degrees, pitch degrees, vertical field of view in degrees) of a layout camera."""
    eye, aim = to_world(camera.pos), to_world(camera.aim)
    d = [aim[i] - eye[i] for i in range(3)]
    length = math.sqrt(sum(v * v for v in d))
    w, h = camera.resolution
    fov = 2.0 * math.degrees(math.atan(camera.sensor_mm * 0.5 * h / w / camera.focal_mm))
    return ((eye[0], eye[1] - EYE_HEIGHT, eye[2]), math.degrees(math.atan2(-d[0], -d[2])), math.degrees(math.asin(d[1] / length)), fov)


def comp(kind, **fields):
    return {"type": kind, "enabled": True, "fields": fields}


def game_object(name, position=(0, 0, 0), rotation=(0.0, 0.0, 0.0, 1.0), components=(), children=()):
    o = {"id": new_id(), "type": "GameObject", "name": name, "active": True, "position": [round(v, 4) for v in position],
         "rotation": list(rotation), "scale": [1.0, 1.0, 1.0]}
    if components:
        o["components"] = list(components)
    if children:
        o["children"] = list(children)
    return o


def soil_biome(name, textures, tint, metres, relief, colour, measured=None):
    """A terrain biome of one soil. ``measured``: game_ground.py's ground.json, whose figures win over the table's."""
    entry = (measured or {}).get(os.path.basename(textures), {})
    metres = entry.get("metres", [metres])[0]
    relief = entry.get("relief", relief)
    return {"name": name, "color": list(colour), "color2": list(colour), "coverage": 0.0,
            "material": dict({k: "%s_%s.jpg" % (textures, k) for k in ("albedo", "normal", "roughness", "ao", "height")},
                             heightScale=relief, size=metres, tint=list(tint), normalStrength=1.0, biomeColor=0.0,
                             microShadow=SOIL_MICRO_SHADOW)}


def stamp(name, x, y, **fields):
    """A TerrainStamp at a layout point (it flattens nothing unless ``radius`` says so)."""
    w = to_world((x, y, 0.0))
    return game_object(name, (w[0], GROUND, w[2]), components=[comp("TerrainStamp", **dict({"mode": 0, "radius": 0.0, "falloff": 0.01,
                                                                                          "noiseAmplitude": 0.0}, **fields))])


def yard():
    """The flat yard and its soils: compacted earth round the house, dust where it is swept, the main path."""
    out = [stamp("Yard", YARD_CENTRE[0], YARD_CENTRE[1], radius=58, falloff=75, biome="Yard", biomeRadius=YARD_BARE_M,
                 biomeFalloff=YARD_FADE_M, biomeStrength=1.0)]
    for i, (x, y, radius, fade, strength) in enumerate(DUST):
        out.append(stamp("Dust %d" % (i + 1), x, y, biome="Dust", biomeRadius=radius, biomeFalloff=fade, biomeStrength=strength))
    return out


def paths():
    """The layout's paths: a strip of trodden earth each (TerrainSpline without a surface mesh)."""
    out = []
    for name, points in sorted(L.yard()["paths"].items()):
        world = [to_world((x, y, 0.0)) for x, y in points]
        out.append({"id": new_id(), "type": "TerrainSpline", "name": "Path " + name, "active": True, "position": [0, 0, 0],
                    "rotation": [0, 0, 0, 1], "scale": [1, 1, 1],
                    "fields": {"width": PATH_WIDTH_M, "falloff": 0.5, "flatten": False, "biome": PATH_SOIL, "biomeStrength": PATH_STRENGTH,
                               "biomeFalloff": PATH_FADE_M},
                    "components": [comp("Spline", closed=False, points=[[round(w[0], 2), 0, round(w[2], 2), 0] for w in world])]})
    return out


def footprints():
    """Boxes no grass or stone grows in, in the house's own axes (children of the Homestead object)."""
    out = []
    for i, (x0, y0, x1, y1) in enumerate(FOOTPRINTS):
        centre = model_axes((0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.0))
        out.append(game_object("Footprint %d" % (i + 1), components=[comp(
            "FoliageExclusion", box=True, size=[round(x1 - x0, 3), round(y1 - y0, 3)], offset=[round(centre[0], 3), round(centre[2], 3)],
            falloff=0.3, foliage=True, grass=True)]))
    return out


def with_rule(biomes, more):
    """A layer's biome rule with the yard's soils set to ``more`` ("Yard:0, Dust:0").

    Rules for the showcase's biomes this terrain does not have (its stony plain) are dropped: the engine warns
    about a rule that names no biome of the terrain.
    """
    kept = [r.strip() for r in (biomes or "*:1").split(",") if r.strip() and r.split(":")[0].strip() in ("*", PLAIN)]
    return ", ".join(kept + [more])


def small_trees(report):
    """The layout's small acacias as hand-placed instances of the acacia layer (FoliageEdits.added).

    ``report``: game_trees.py's trees.json; each acacia takes the model nearest its height.
    """
    out = []
    for i, (x, y, height) in enumerate(L.SMALL_ACACIAS):
        variant = min(range(len(SMALL_TREES)), key=lambda k: abs(report[SMALL_TREES[k]]["height"] - height))
        w = to_world((x, y, 0.0))
        out.append({"layer": ACACIA_LAYER, "x": round(w[0], 2), "z": round(w[2], 2), "yaw": round(1.7 * i, 2),
                    "scale": round(height / report[SMALL_TREES[variant]]["height"], 2), "variant": variant})
    return out


def cover_layers(cover):
    """game_cover.py's layers as FoliageType objects, and their instances as FoliageEdits.added entries."""
    layers, added = [], []
    for seed, (name, data) in enumerate(sorted(cover["layers"].items())):
        sink, see, shade = COVER[name]
        models = data.get("models") or [data["model"]]
        fields = dict(PLACED, mesh=" | ".join("models/homestead/%s.gltf" % m for m in models), sink=sink, seed=60 + seed, viewDistance=see,
                      shadowDistance=shade, maxInstances=max(64, len(data["items"])))
        if "tufts" in models:
            fields["lodThresholds"] = TUFT_LODS
        layers.append(game_object(name, components=[comp("FoliageType", **fields)]))
        for x, y, yaw, scale, variant in data["items"]:
            w = to_world((x, y, 0.0))
            added.append({"layer": name, "x": round(w[0], 3), "z": round(w[2], 3), "yaw": round(yaw + YAW, 3), "scale": scale,
                          "variant": variant})
    layers.append(game_object("Pebbles", components=[comp("FoliageType", **PEBBLES)]))
    return layers, added


def cover_bounds():
    """Where the hand-placed cover ends and the plain's grass layers begin."""
    w = to_world((COVER_CENTRE[0], COVER_CENTRE[1], 0.0))
    return game_object("Yard cover", (w[0], GROUND, w[2]), components=[
        comp("FoliageExclusion", box=False, radius=HAND_PLACED_M - 0.5 * VELD_FADE_M, falloff=VELD_FADE_M, foliage=False, grass=True)])


def veld(layer, fields, cover):
    """A showcase grass layer's fields as the look-dev's tufts (``cover``: game_cover.py's cover.json)."""
    model, spacing = VELD[layer]
    height = cover["models"]["tufts"]["field"][model]["height"]
    fields.update(VELD_FIELDS, mesh="models/homestead/%s.gltf" % model, spacing=spacing,
                  minHeight=round(height * VELD_SCALE[0], 3), maxHeight=round(height * VELD_SCALE[1], 3))


def yard_trees():
    """The layout's two thorn trees: a model each, standing where the layout has them (children of the Homestead object)."""
    return [game_object("Thorn tree " + t.key, model_axes((t.x, t.y, 0.0)),
                        components=[comp("ModelInstance", path="models/homestead/%s.gltf" % YARD_TREES[t.key], staticColliders=True)])
            for t in L.TREES if t.key in YARD_TREES]


def world(showcase, report, cover, tries=None, ground=None):
    """The showcase's world objects, reshaped for the homestead.

    ``report``: game_trees.py's trees.json. ``cover``: game_cover.py's cover.json, or None for a bare yard.
    ``tries``: fields to set besides (``--set``). ``ground``: game_ground.py's ground.json, or None.
    """
    objects = [copy.deepcopy(o) for o in showcase["objects"] if o.get("name") not in LEFT_OUT]    # (a scene of several)
    tries = dict(tries or {})
    named = {k: v for k, v in tries.items() if "." in k}          # "Terrain.borderHeight": a field of the object of that name
    for o in objects:
        if o["type"] == "SceneLook":
            o["fields"].update(LOOK)
            o["fields"].update({k: v for k, v in tries.items() if k not in DAY_FIELDS and k not in named})
        elif o["type"] == "DayNightCycle":
            o["fields"].update(dict(DAY, timeOfDay=round(TIME_OF_DAY, 3)))
            o["fields"].update({k: v for k, v in tries.items() if k in DAY_FIELDS})
        elif o["type"] == "Weather":
            o["fields"].update(WEATHER)
            o["fields"].update({k.split(".", 1)[1]: v for k, v in named.items() if k.split(".", 1)[0] == "Weather"})
    for o in objects:
        if o["name"] == "Terrain":
            o["fields"].update(TERRAIN)
            o["fields"].update({k.split(".", 1)[1]: v for k, v in named.items() if k.split(".", 1)[0] == "Terrain"})
            plain = next(b for b in o["fields"]["biomes"] if b["name"] == PLAIN)
            plain["material"]["tint"] = list(PLAIN_TINT)
            o["fields"]["biomes"] = [plain] + [soil_biome(*b, measured=ground) for b in SOIL]
            o["children"] = yard()
        elif o["type"] == "GrassLayer":
            o["fields"]["biomes"] = PLAIN + ":1, " + YARD_GRASS
            if cover is not None and o["name"] in VELD:
                veld(o["name"], o["fields"], cover)
        elif o["name"] == "Foliage":
            o["children"] = [layer for layer in o["children"] if layer["name"] not in LEFT_OUT_LAYERS]
            added = small_trees(report)
            for layer in o["children"]:
                fields = layer["components"][0]["fields"]
                fields["biomes"] = with_rule(fields.get("biomes", ""), YARD_FOLIAGE)
                if layer["name"] == ACACIA_LAYER:
                    fields.update(ACACIAS, mesh=" | ".join("models/homestead/%s.gltf" % m for m in SMALL_TREES))
            if cover:
                layers, placed = cover_layers(cover)
                o["children"].extend(layers)
                added.extend(placed)
            o.setdefault("components", []).append(comp("FoliageEdits", removed=[], added=added))
    return objects + paths() + ([cover_bounds()] if cover else [])


def homestead(assets, village=False):
    folder = {m: "village/homestead_" if village and m in VILLAGE_MODELS else "homestead/" for m, _ in MODELS}
    parts = [game_object(m.capitalize(), components=[comp("ModelInstance", path="models/%s%s.gltf" % (folder[m], m), staticColliders=solid)])
             for m, solid in MODELS if os.path.exists(os.path.join(assets, "models", "homestead", m + ".gltf"))]
    # The room: the inside of the walls, floor to wall plate (layout axes -> the model's).
    room = (2.0 * L.HOUSE_HALF_X - 0.3, 2.5, 2.0 * L.HOUSE_HALF_Y - 0.3)
    probes = [game_object("Room light", components=[comp("AmbientProbe", size=list(room), offset=[0.0, L.Z_FLOOR + room[1] / 2.0, 0.0],
                                                         intensity=0.35, tint=[1.0, 0.9, 0.78])])]
    if UNDER_DECK:
        light, tint, fade = UNDER_DECK
        x0, y0, x1, y1 = L.DECK_EDGE_EAST_X, L.DECK_EDGE_FRONT_Y, L.DECK_EDGE_WEST_X, L.DECK_EDGE_SOUTH_Y
        low, top = -0.3, L.Z_BEARER_TOP                    # from under the ground's own unevenness to the joists' soffit
        centre = model_axes((0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (low + top)))
        probes.append(game_object("Under the deck", components=[comp(
            "AmbientProbe", size=[round(x1 - x0, 3), round(top - low, 3), round(y1 - y0, 3)], offset=[round(v, 3) for v in centre],
            intensity=light, tint=list(tint), fade=fade)]))
    room_things = [interior.objects(game_object, comp, model_axes, quat_y)] if os.path.isdir(os.path.join(assets, interior.FOLDER)) else []
    return game_object("Homestead", (SITE_X, GROUND, SITE_Z), quat_y(YAW), children=parts + yard_trees() + probes + footprints() + room_things), len(parts)


def write_scene(path, assets, showcase, report, cover, changes, ground, variant) -> int:
    """Write the scene of that ``variant`` (of VARIANTS); returns how many models the house has."""
    _next_id[0] = 0
    objects = world(showcase, report, cover, dict(VARIANTS[variant][1], **changes), ground)
    house, count = homestead(assets, variant == "village")
    feet, yaw, _pitch, _fov = view(L.CAMERAS["S1"])
    if variant == "interior":
        # Through the windows there is the yard and the plain; the grass layers and the plants are most of a frame's
        # cost, and a room shows none of them.
        objects = [o for o in objects if o["name"] not in INTERIOR_LEFT_OUT]
        house["children"] = [c for c in house["children"] if c["name"] not in INTERIOR_LEFT_OUT]
        eye, aim = (to_world(p) for p in INTERIOR_START)
        feet, yaw = (eye[0], eye[1] - EYE_HEIGHT, eye[2]), math.degrees(math.atan2(eye[0] - aim[0], eye[2] - aim[2]))
    objects.append(house)
    objects.append({"id": new_id(), "type": "PlayerStart", "name": "PlayerStart", "active": True, "position": [round(v, 3) for v in feet],
                    "rotation": quat_y(math.radians(yaw)), "scale": [1, 1, 1]})
    save_scene(path, {"version": showcase["version"], "objects": objects}, indent=1)
    return count


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=SOURCE_ASSETS, help="assets folder with models/homestead; the scene is written into it")
    ap.add_argument("--set", action="append", default=[], metavar="FIELD=VALUE",
                    help="set a field of the scene's look or day cycle, or Terrain.FIELD or Weather.FIELD, to a JSON value, to try it (may repeat)")
    ap.add_argument("--lookdev-view", action="store_true", help="show it through the look-dev's display transform (with --out), "
                    "to compare a frame with the look-dev's by game_compare.py")
    ap.add_argument("--variant", choices=list(VARIANTS), help="write only this scene (with --out: the hero scene unless given)")
    ap.add_argument("--out", metavar="FILE", help="write the scene to this file and leave the one in the assets folder alone: with --set, "
                    "to try a value without touching the committed scene. Put it in a scenes/ folder the game reads (build/bin/assets/scenes)")
    args = ap.parse_args(argv)
    showcase = load_scene(os.path.join(SOURCE_ASSETS, "scenes", "showcase.json"))
    with open(os.path.join(args.assets, "models", "homestead", "trees.json")) as f:
        report = json.load(f)
    cover = None
    if os.path.isfile(os.path.join(args.assets, "models", "homestead", "cover.json")):
        with open(os.path.join(args.assets, "models", "homestead", "cover.json")) as f:
            cover = json.load(f)
    ground = None
    if os.path.isfile(os.path.join(args.assets, "textures", "homestead", "ground.json")):
        with open(os.path.join(args.assets, "textures", "homestead", "ground.json")) as f:
            ground = json.load(f)
    if args.lookdev_view and not args.out:
        ap.error("--lookdev-view: only with --out (the committed scenes are shown by the engine's tonemapper)")
    changes = dict(LOOKDEV_VIEW if args.lookdev_view else {}, **{k: json.loads(v) for k, v in (item.split("=", 1) for item in args.set)})
    for variant in [args.variant or "hero"] if args.out or args.variant else list(VARIANTS):
        path = args.out or os.path.join(args.assets, "scenes", VARIANTS[variant][0])
        count = write_scene(path, args.assets, showcase, report, cover, changes, ground, variant)
        print("%s: %d homestead models, house turned %.1f degrees" % (os.path.normpath(path), count, math.degrees(YAW)))
    for name in sorted(L.CAMERAS):
        feet, yaw, pitch, fov = view(L.CAMERAS[name])
        print("%-4s --scene scenes/%s SAVANNA_POSE=%.2f,%.2f,%.2f,%.1f,%.1f SAVANNA_FOV=%.1f" % (name, SCENE, *feet, yaw, pitch, fov))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
