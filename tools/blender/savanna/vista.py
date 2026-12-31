#!/usr/bin/env python3
"""Writes the savanna's sunset vista: ``scenes/savanna_vista.json`` and its land, ``terrain/savanna_vista.png``.

    python3 vista.py [--assets DIR] [--preview FILE]

One view, composed to set the standard for the savanna (docs/21-savanna-foliage.md, "The vista"): a track winding
from the player's feet through tall grass, thorn trees in groups, the green line of a dry river across the middle,
and an escarpment with outlying buttes on the horizon beside a low sun. The plants, rocks and grasses are the layers of
``scenes/savanna_foliage.json`` as committed (``game_scene.py`` writes it), changed by ``GRASS`` and ``FOLIAGE``
below. Needs numpy and Pillow.
"""
import argparse
import copy
import math
import os
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from convert_biomes import load_scene, save_scene  # noqa: E402  (biomes and plants are files of their own)

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.abspath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))

SIZE = 2048.0          #: the terrain's side (m); its heightmap has a sample every 2 m
CELLS = 1024
RANGE = (0.0, 260.0)   #: heights of the heightmap's black and white (m)
LOD = 14.0             #: the terrain's lodFactor: the scarp, a kilometre off, keeps its 2 m cells (at 2.5 it is drawn in 16 m ones: a smooth slab)
SEED = 23
PLAIN = 20.0           #: the plain's height (m)

#: where the player stands (x, z), and the way they look: degrees clockwise from north (-z), so -76 is a little north of west
EYE, HEADING = (628.0, 322.5), -78.0
#: x, z along the track (it starts behind the player) and along the dry river
TRACK = [(760, 420), (690, 356), (628, 322), (575, 324), (520, 300), (470, 252), (400, 236), (310, 254), (210, 226), (90, 150), (-60, 118), (-210, 66), (-275, 10), (-298, -70), (-282, -160), (-320, -250)]
RUTS = {"width": 3.4, "biomeStrength": 0.75, "biomeFalloff": 1.6, "material": "materials/savanna_track.material", "uvLength": 2.0,
        "tracks": 2, "trackSpacing": 1.75, "trackWidth": 0.6, "trackDepth": 0.07, "trackEdgeNoise": 0.16}
RIVER = [(330, 1000), (270, 760), (330, 560), (270, 380), (285, 220), (210, 40), (260, -180), (180, -420), (240, -700), (200, -1000)]

#: The sun a hand above the escarpment, left of the middle: 17.25 h is 10 degrees up in the west.
TIME = 17.25
#: ...and its path turned so that it stands well left of the scarp, whose buttresses then have a lit side and a shaded one.
SUN_YAW = 14.0
#: The GT7 grade of the other scenes; the air is what makes the distance here: thin over kilometres, warm, lit by the sun.
LOOK = {"gameProps": False, "hud": False, "fogDensity": 0.00026, "fogHeightFalloff": 0.012, "fogBaseHeight": PLAIN, "fogDistance": 5000.0,
        "fogTint": [1.0, 0.86, 0.7], "sunShafts": 0.7, "haze": 1.2, "multipleScattering": 0.35, "bloom": 0.05, "grading": True, "tonemapper": 8,
        "viewLut": "", "exposureEV": 0.1, "contrast": 1.0, "saturation": 1.05, "vibrance": 0.0, "temperature": -3.0, "clouds": True,
        "cloudScale": 11000.0, "cloudDetail": 0.62, "cloudWisps": 0.9, "cloudOffset": [18220.0, 3900.0], "sunClearing": 3.0, "ambient": 1.9, "giIntensity": 1.6, "groundBounce": 1.7,
        "groundAlbedo": [0.24, 0.15, 0.07], "sunTint": [1.0, 0.94, 0.78], "sunDiskSize": 3.0, "sunDiskBrightness": 6.0, "contactShadows": 0.7}

#: what the grass layers change: lit like upright blades (golden at a low sun), glowing against it, drawn further out
GRASS_ALL = {"bladeLight": 0.8, "backlight": 1.8, "selfShade": 0.35, "colorA": [0.95, 0.88, 0.8], "colorB": [0.86, 0.76, 0.68]}
GRASS = {
    "Red oat grass": {"radius": 170.0, "patchOffset": 0.15},
    "Golden bristle grass": {"radius": 180.0, "fadeStart": 60.0, "patchOffset": -0.1},
    # Plain blades from where the others thin out to where the haze takes over: no edge where the grass stops.
    "Far grass": {"spacing": 1.5, "radius": 620.0, "fadeStart": 200.0, "farDensity": 0.45, "minHeight": 1.0, "maxHeight": 1.5,
                  "patchOffset": 0.5, "castShadows": False, "seed": 230},
    "Yellow thatching grass": {"radius": 190.0, "fadeStart": 70.0, "patchOffset": -0.42},
}
#: what the foliage layers change (all of them stay off the scarp: up there a trunk is thinner than a pixel, and the
#: crowns would float over the skyline): the umbrella thorns stand in groups with open grass between, not on an even grid
FOLIAGE = {
    "Umbrella thorns": {"spacing": 30, "probability": 0.55, "clusterFrequency": 0.0055, "clusterCoverage": 0.4, "viewDistance": 1200},
    "Fever trees": {"viewDistance": 1200}, "Sycamore figs": {"viewDistance": 1200},
    "Dead trees": {"spacing": 140, "probability": 0.25},
}

#: trees set by hand for the picture: (layer, degrees right of the view's middle, metres away, scale, variant). One big
#: thorn frames the right, a pair and a group step back along the track, and dead wood leads the eye to them.
TREES = [
    ("Umbrella thorns", 27, 44, 1.2, 0), ("Umbrella thorns", 12, 128, 1.1, 1), ("Umbrella thorns", 15, 146, 0.95, 0), ("Umbrella thorns", 8.5, 170, 1.05, 1),
    ("Umbrella thorns", -30, 118, 1.1, 1), ("Umbrella thorns", -26, 150, 1.0, 0), ("Umbrella thorns", -35, 165, 1.15, 0), ("Dead trees", 19, 78, 1.0, 0),
    ("Umbrella thorns", -6, 262, 1.1, 0), ("Umbrella thorns", -3, 285, 1.0, 1), ("Umbrella thorns", 1, 270, 1.15, 0), ("Umbrella thorns", 23, 240, 1.1, 1),
    ("Umbrella thorns", 26, 262, 1.0, 0), ("Small thorns", -22, 60, 1.1, 0), ("Small thorns", -19, 66, 0.9, 1), ("Small thorns", 33, 70, 1.0, 1),
    ("Sicklebush", -24, 27, 1.1, 0), ("Termite mounds", -25, 52, 1.2, 0),
]
#: a flock of egrets crossing below the sun to its roost by the river: degrees right of the middle, metres away, metres up
BIRDS = (-1.0, 34.0, 8.0)


def seen_at(degrees, distance):
    """World (x, z) of a point ``degrees`` right of the view's middle, ``distance`` metres from the player."""
    a = math.radians(HEADING + degrees)
    return EYE[0] + math.sin(a) * distance, EYE[1] - math.cos(a) * distance


def smoothstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def fbm(x, z, size, seed, octaves=5, ridged=False, gain=0.5):
    """Gradient-free value noise at world points, features of ``size`` metres: about -1..1 (ridged: 0..1, crests at 1)."""
    out, weight, amp = np.zeros(np.broadcast(x, z).shape), 0.0, 1.0
    rng = np.random.default_rng(seed)
    for o in range(octaves):
        g = rng.random((256, 256)) * 2 - 1
        a = rng.uniform(0, 6.28)
        u = (np.cos(a) * x - np.sin(a) * z) / size * 2**o + rng.uniform(0, 256)
        v = (np.sin(a) * x + np.cos(a) * z) / size * 2**o + rng.uniform(0, 256)
        i, j = np.floor(u).astype(int), np.floor(v).astype(int)
        f, h = u - i, v - j
        f, h = f**3 * (f * (f * 6 - 15) + 10), h**3 * (h * (h * 6 - 15) + 10)
        n = (g[i % 256, j % 256] * (1 - f) + g[(i + 1) % 256, j % 256] * f) * (1 - h) + (g[i % 256, (j + 1) % 256] * (1 - f) + g[(i + 1) % 256, (j + 1) % 256] * f) * h
        out += amp * ((1 - np.abs(n) * 1.6) if ridged else n)
        weight += amp
        amp *= gain
    return out / weight


#: the scarp's beds of sandstone from the talus up: (share of its height, metres the bed stands back from the one below)
BEDS = [(0.14, 0), (0.07, 14), (0.22, 8), (0.05, 24), (0.24, 7), (0.06, 14)]


def scarp(d, height, joints, wear):
    """A sandstone scarp ``d`` metres inside its foot: a concave talus apron, then ``BEDS``, each a wall with a ledge on
    top. ``joints``: metres the walls stand in or out (the cracks they break along); ``wear``: -1..1, how the ledges
    widen and pinch out along the scarp."""
    land = 0.22 * smoothstep(-120, 14, d) ** 2.2
    at = 8.0
    for k, (share, back) in enumerate(BEDS):
        at += back * (1 + 0.9 * wear * (-1) ** k)
        wall = 3.0 + 14.0 * share
        land = land + share * np.clip((d + joints - at) / wall, 0, 1)
        at += wall
    return height * land


def heights(x, z):
    """The land at world points: its height (m), and how much of that is scarp, butte or hill rather than plain (m)."""
    # (It rolls: each swell hides the ground behind it, so the eye goes from grass to grass and never sees where it ends.)
    h = PLAIN + 7.0 * fbm(x, z, 330, SEED, 3) + 0.5 * fbm(x, z, 60, SEED + 1, 3)
    # A low rise under the player, so the eye looks over the grass and down the track.
    h += 5.0 * np.exp(-(((x - EYE[0] - 25) / 95) ** 2 + ((z - EYE[1]) / 120) ** 2))
    # Buttresses and gullies: the scarp's foot wanders in bays, cut by steep gullies.
    bays = 120 * fbm(x, z, 520, SEED + 2, 3)
    ribs = 260 * (fbm(x, z, 230, SEED + 3, 3, ridged=True, gain=0.4) - 0.55)
    joints = 26 * (fbm(x, z, 48, SEED + 4, 2, ridged=True) - 0.5) + 13 * fbm(x, z, 17, SEED + 7, 2)
    wear = np.clip(1.6 * fbm(x, z, 170, SEED + 8, 2), -1, 1)
    # The escarpment runs down the west: highest right of the sun, stepping down to its left (south), and ending in a
    # headland to the right (north), where the outliers stand against the sky.
    inside = -430 - 0.16 * (z - 100) - x + bays + ribs - 520 * smoothstep(-330, -560, z)
    tall = 96 + 62 * smoothstep(260, -120, z) - 48 * smoothstep(240, 620, z) + 34 * fbm(x, z, 330, SEED + 5, 3)
    land = scarp(inside, tall, joints, wear)
    # Outliers in front of it: two buttes and a worn-down hill.
    for bx, bz, radius, top in ((-170, -610, 62, 112), (20, -640, 26, 78), (-190, 330, 34, 30)):
        land = np.maximum(land, scarp(1.9 * (radius - np.hypot(x - bx, (z - bz) * 0.8)) + 0.25 * ribs, top, joints, wear))
    rough = smoothstep(2, 25, land)
    return h + land + rough * 1.4 * fbm(x, z, 22, SEED + 6, 3), land


def without_needles(h, cells=6, taller=10.0):
    """``h`` with spikes narrower than ``2 * cells`` samples cut to the land around them if they stand ``taller`` metres over it."""
    def spread(a, pick):
        for axis in (0, 1):
            a = pick([np.roll(a, k, axis) for k in range(-cells, cells + 1)], axis=0)
        return a
    opened = spread(spread(h, np.min), np.max)
    return np.where(h - opened > taller, opened, h)


def softened(h):
    """``h`` blurred over one sample: a wall that crosses the grid at a slant is a row of teeth otherwise."""
    for axis in (0, 1):
        h = 0.25 * np.roll(h, 1, axis) + 0.5 * h + 0.25 * np.roll(h, -1, axis)
    return h


def fallen_rocks(x, z, land):
    """Boulders broken from the walls, as FoliageEdits additions: thick at the foot of the walls, thinning out down the
    talus to a few on the plain, the big ones the furthest down."""
    rng = np.random.default_rng(SEED + 9)
    out = []
    for name, count, low, high, small, big in (("Large boulders", 420, 0.4, 24, 1.3, 4.0), ("Boulders", 620, 0.3, 28, 1.2, 3.4), ("Rocks", 500, 0.2, 28, 1.2, 2.6)):
        here = (land > low) & (land < high) & (x > -520) & (x < 80) & (z > -460) & (z < 380)
        here[:4], here[-4:], here[:, :4], here[:, -4:] = False, False, False, False
        clumps = np.clip(fbm(x, z, 70, SEED + 10, 2) + 0.35, 0.02, 1) ** 2
        chance = np.where(here, clumps * (0.25 + land / high), 0).ravel()
        for i in rng.choice(chance.size, count, replace=False, p=chance / chance.sum()):
            size = small + (big - small) * rng.random() ** 3
            out.append({"layer": name, "x": round(float(x.flat[i] + rng.uniform(-1, 1)), 2), "z": round(float(z.flat[i] + rng.uniform(-1, 1)), 2),
                        "yaw": round(float(rng.uniform(0, 6.28)), 2), "scale": round(float(size), 2), "variant": int(rng.integers(0, 3))})
    return out


def layer(o, changes):
    """``o`` with its layer's fields changed (a GrassLayer's own, a FoliageType's component)."""
    o = copy.deepcopy(o)
    fields = o["fields"] if o["type"] == "GrassLayer" else o["components"][0]["fields"]
    fields.update(changes)
    return o


def spline(o, points):
    """``o`` with its Spline through ``points`` (x, z)."""
    o = copy.deepcopy(o)
    next(c for c in o["components"] if c["type"] == "Spline")["fields"]["points"] = [[x, 0, z, 1] for x, z in points]
    return o


def scene(assets, rocks):
    """The scene as a dict, made from the savanna foliage scene's layers. ``rocks``: FoliageEdits additions."""
    base = {o["name"]: o for o in load_scene(os.path.join(assets, "scenes", "savanna_foliage.json"))["objects"]}
    terrain = copy.deepcopy(base["Terrain"])
    fields = terrain["fields"]
    fields.update({"size": SIZE, "heightmap": "terrain/savanna_vista.png", "heightRange": list(RANGE), "proceduralOnHeightmap": 0.0, "waterLevel": -50.0, "lodFactor": LOD,
                   "borderStart": SIZE, "borderEnd": SIZE + 1, "borderHeight": 0.0, "borderNoise": 0.0, "borderRockStart": SIZE, "borderRockEnd": SIZE + 1,
                   "steepStart": 0.09, "steepEnd": 0.2, "rockColor": [0.46, 0.27, 0.16]})
    fields["rockMaterial"].update({"albedo": "textures/showcase/rock_face_albedo.jpg", "normal": "textures/showcase/rock_face_normal.jpg",
                                   "roughness": "textures/showcase/rock_face_roughness.jpg", "ao": "textures/showcase/rock_face_ao.jpg",
                                   "size": 14.0, "tint": [1.25, 0.86, 0.6]})
    # Beyond the last grass the ground stands in for it: the colour of the grass from afar, not of bare soil.
    savanna = next(b for b in fields["biomes"] if b["name"] == "Savanna")
    savanna.update({"color": [0.72, 0.47, 0.19], "color2": [0.6, 0.4, 0.16], "patchColor": [0.5, 0.3, 0.15], "patchCoverage": 0.25, "patchStrength": 0.6})
    look = dict(base["SceneLook"], fields=LOOK)
    day = dict(base["DayNight"], fields={"timeOfDay": TIME, "sunPathYaw": SUN_YAW, "dayLengthMinutes": 600.0, "timeKeys": True, "sunIntensity": 7.0, "nightExposure": 2.4})
    weather = copy.deepcopy(base["Weather"])
    weather["fields"].update({"startWeather": 0, "coverageScale": 1.32})
    foliage = copy.deepcopy(base["Foliage"])
    foliage["children"] = [layer(o, {"maxHeight": PLAIN + 22.0, **FOLIAGE.get(o["name"], {})}) for o in foliage["children"]]
    trees = []
    for k, (name, degrees, distance, scale, variant) in enumerate(TREES):
        x, z = seen_at(degrees, distance)
        trees.append({"layer": name, "x": round(x, 2), "z": round(z, 2), "yaw": round(k * 2.4 % 6.28, 2), "scale": scale, "variant": variant})
    foliage["components"] = [{"type": "FoliageEdits", "enabled": True, "fields": {"removed": [], "added": trees + rocks}}]
    x, z = seen_at(*BIRDS[:2])
    ring = [[round(8 * math.cos(a), 2), 0.0, round(17 * math.sin(a), 2), 0.0] for a in np.linspace(0, 2 * math.pi, 10, endpoint=False)]
    birds = {"id": "5a7a000000000401", "type": "Flock", "name": "Egrets", "active": True, "position": [round(x, 2), PLAIN, round(z, 2)],
             "rotation": [0, 0, 0, 1], "scale": [1, 1, 1], "fields": {
                 "model": "models/wildlife/cattle_egret.gltf", "habitat": 1, "count": 15, "seed": 3, "scaleRange": [1.1, 1.4], "height": [BIRDS[2], BIRDS[2] + 5.0], "spread": 5.0,
                 "routeSpeed": 8.5, "cruiseSpeed": 8.5, "burstSpeed": 14.0, "turnRate": 70.0, "spacing": 1.8, "sight": 8.0, "fleeDistance": 0.0,
                 "beatRate": 3.2, "beatSize": 0.6, "viewDistance": 900.0, "shadowDistance": 0.0},
             "components": [{"type": "Spline", "enabled": True, "fields": {"closed": True, "points": ring}}]}
    half = math.radians(HEADING) / 2
    start = dict(base["PlayerStart"], position=[EYE[0], PLAIN, EYE[1]], rotation=[0.0, round(-math.sin(half), 6), 0.0, round(math.cos(half), 6)])
    # Two wheel ruts with grass on the crown between them.
    track = spline(base["Track"], TRACK)
    track["fields"].update(RUTS)
    track["components"][-1]["fields"].update({"tracks": True, "falloff": 0.5})
    paths = [spline(base[n], RIVER) for n in ("Floodplain", "Dry river", "River banks")] + [track]
    base["Far grass"] = dict(copy.deepcopy(base["Golden bristle grass"]), id="5a7a000000000402", name="Far grass")
    grass = [layer(o, {**GRASS_ALL, **GRASS.get(n, {})}) for n, o in base.items() if o["type"] == "GrassLayer"]
    return {"version": 1, "objects": [terrain, weather, day, look, foliage, *paths, *grass, birds, start]}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=ASSETS, help="the game's assets folder")
    ap.add_argument("--preview", help="also write the land seen from above, shaded, to this picture")
    args = ap.parse_args(argv)
    axis = (np.arange(CELLS + 1) / CELLS - 0.5) * SIZE
    x, z = np.meshgrid(axis, axis)     # (rows along z, the first at the lowest)
    h, land = heights(x, z)
    h = softened(without_needles(h))
    if h.min() < RANGE[0] or h.max() > RANGE[1]:
        raise SystemExit(f"the land ({h.min():.0f} to {h.max():.0f} m) leaves the heightmap's range {RANGE}")
    grey = np.round((h - RANGE[0]) / (RANGE[1] - RANGE[0]) * 65535).astype(np.uint16)
    Image.fromarray(grey).save(os.path.join(args.assets, "terrain", "savanna_vista.png"))
    path = os.path.join(args.assets, "scenes", "savanna_vista.json")
    save_scene(path, scene(args.assets, fallen_rocks(x, z, land)), indent=2)
    if args.preview:
        gz, gx = np.gradient(h, SIZE / CELLS)
        light = np.clip((-gx * 0.7 - gz * 0.4 + 0.6) / np.sqrt(gx**2 + gz**2 + 1), 0, 1)
        Image.fromarray((light * 255).astype(np.uint8)).save(args.preview)
    print(f"land {h.min():.1f} to {h.max():.1f} m -> {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
