#!/usr/bin/env python3
"""Brings the finished sets into the game's world, ``scenes/savanna.json``: the savanna vista (vista.py; its light and
grade, grasses, thorn trees, rocks and track, and an escarpment and a butte as terrain stamps, ``terrain/escarpment.png``
and ``terrain/butte.png``), the jungle's and the swamp's plants (``scenes/jungle.json``, ``scenes/swamp_foliage.json``)
and the hero homestead at the camp (``scenes/homestead_hero.json``).

    python3 vista.py && python3 into_game.py [--assets DIR]

It changes the scene in place and can be run again. The world's own land, camp, rivers, roads and other biomes stay, and
so do the names of its layers ("Acacias", "Bushes", "Grass"...): the game looks them up. Needs numpy and
Pillow. docs/21-savanna-foliage.md, "In the game's world".
"""
import argparse
import copy
import hashlib
import json
import math
import os
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vista as V  # noqa: E402

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from convert_biomes import load_scene, save_scene  # noqa: E402  (biomes and plants are files of their own)
import convert_lods  # noqa: E402  (which models have impostors)

CELL = 2.0  #: metres between an image's samples, as the terrain's

#: (name, file, object id, where its middle stands (x, z), the image's side (m), half its length and width at the foot of
#: the walls (m), its height (m), seed). The escarpment stands where the sun sets, seen from the camp.
MESAS = [
    ("Escarpment", "escarpment", "5a7a000000000501", (-790.0, -390.0), 768.0, (215.0, 125.0), 158.0, 41),
    ("Butte", "butte", "5a7a000000000502", (-400.0, -790.0), 384.0, (62.0, 48.0), 82.0, 57),
]

#: the grasses of the vista the world takes: (its layer, the name here). Its thinnest and shortest are left out.
GRASSES = [("Red oat grass", "Grass"), ("Dry tussock", "Dry tussock"), ("Spear grass", "Spear grass"), ("Golden bristle grass", "Golden bristle grass"),
           ("Yellow thatching grass", "Yellow thatching grass"), ("Far grass", "Far grass")]
#: Camp 0: none in the camp itself, but tracks are painted with 45 % of it, and grass keeps the crown between their ruts
#: (0.55 there, over the threshold of 0.5).
GRASS_BIOMES = "*:1, Camp:0, Rocky:-1.2, Swamp:-0.8, Desert:-1.2, Jungle:-0.6"

#: layers of the world that take a plant or rock of the vista: name here -> (its layer, fields kept as the world has them)
PLACED = ("biomes", "biomeThreshold", "environment", "minHeight", "avoid", "seed")
PLANTS = {"Acacias": ("Umbrella thorns", PLACED), "Bushes": ("Raisin bushes", PLACED), "Rocks": ("Rocks", PLACED), "Boulders": ("Large boulders", PLACED)}
#: layers it gains: (the vista's layer, what it avoids)
NEW_PLANTS = [("Dead trees", "Baobabs:8, Acacias:6"), ("Small thorns", "Baobabs:6, Acacias:6"), ("Termite mounds", "Baobabs:6, Acacias:7, Small thorns:3")]
ON_THE_PLAIN = {"biomes": "Savannah:1", "biomeThreshold": 0.65, "minHeight": 0.6, "maxHeight": 45.0}

#: the jungle's layers, in order: (its layer in jungle.json, the name here). The game's tests look up "Jungle trees" and "Palms".
JUNGLE = [("Kapoks", "Kapoks"), ("Limbali", "Jungle trees"), ("Umbrella trees", "Umbrella trees"), ("Oil palms", "Palms"), ("Raffia palms", "Raffia palms"),
          ("Dragon trees", "Dragon trees"), ("Wild bananas", "Wild bananas"), ("Shrubs", "Undergrowth"), ("Wild ginger", "Wild ginger"),
          ("Arrowroot", "Arrowroot"), ("Swamp arums", "Swamp arums"), ("Ferns", "Ferns")]
JUNGLE_GRASS = [("Forest grass", "Jungle grass"), ("Basket grass", "Basket grass"), ("Forest sedge", "Forest sedge"), ("Palm grass", "Palm grass")]
#: the swamp's: (its layer in swamp_foliage.json, the name here)
SWAMP = [("Jackalberries",) * 2, ("Water berries",) * 2, ("Sycamore figs",) * 2, ("Wild date palms",) * 2, ("Fan palms",) * 2, ("Drowned trees",) * 2,
         ("Water figs",) * 2, ("Papyrus clumps",) * 2, ("Reed stands",) * 2, ("Bulrush clumps",) * 2, ("Young fan palms",) * 2, ("Ferns", "Swamp ferns")]
SWAMP_GRASS = [("Reeds",) * 2, ("Papyrus",) * 2, ("Hippo grass",) * 2, ("Bulrushes",) * 2, ("Swamp grass, flooded",) * 2, ("Sedges, flooded",) * 2,
               ("Water lilies",) * 2, ("Sedges",) * 2, ("Swamp grass",) * 2, ("Floodplain lawn",) * 2, ("Guinea grass",) * 2]
#: metres its trees and shrubs may stand higher than there: this basin is small, and its banks climb straight to the plain
SWAMP_BANKS = 2.2
SWAMP_WATER = 10.0  #: m: where the water stands in swamp_foliage.json (0 here): its layers' heights are measured from there

#: The homestead: where it stands (x, z), and the yaw (degrees) that turns its veranda to the campfire.
HOUSE, HOUSE_YAW, GROUND = (9.0, 4.0), 61.0, 3.2
#: its parts that stay behind: the hero frame's own hills, and a thorn tree that would stand in the camp
HOUSE_WITHOUT = {"Hills", "Thorn tree T2"}
#: ground levelled for it: (name, middle in the house's own x and z, radius, falloff (m)). Its kraal and outhouse stand far off.
HOUSE_GROUND = [("Homestead ground", (0.0, 0.0), 11.0, 14.0), ("Kraal ground", (-28.0, -28.0), 7.5, 10.0), ("Outhouse ground", (22.0, -2.0), 3.5, 8.0)]


def id_of(name):
    """An object id of its own for `name`, the same every run."""
    return "5a7b" + hashlib.sha1(name.encode()).hexdigest()[:12]


def ids_used_twice(objects):
    """The ids that more than one object (or child) carries."""
    seen, twice, left = set(), set(), list(objects)
    while left:
        o = left.pop()
        left += o.get("children", [])
        (twice if o.get("id") in seen else seen).add(o.get("id"))
    return twice - {None}


def renamed(avoid, names):
    """A layer's `avoid` list ("Limbali:4, ...") with the layers' names here; what isn't here is dropped."""
    pairs = [a.strip().rsplit(":", 1) for a in avoid.split(",") if a.strip()]
    return ", ".join(f"{names[n]}:{d}" for n, d in pairs if n in names)


def take_layers(scene, wanted, biomes, threshold, water, keep_ids, reach):
    """Foliage layers of another scene, in the order of `wanted`, growing in `biomes` here; heights are taken from `water` (m).

    `reach`: the radius (m) of the land they grow on, for the room each reserves in the shared instance buffer.
    """
    source = {c["name"]: c for o in scene["objects"] if o["type"] == "Foliage" for c in o["children"]}
    names, out = dict(wanted), []
    for theirs, here in wanted:
        layer = copy.deepcopy(source[theirs])
        layer.update(id=keep_ids.get(here, id_of("foliage " + here)), name=here)
        f = layer["components"][0]["fields"]
        f.update(biomes=biomes, biomeThreshold=threshold)
        for k in ("minHeight", "maxHeight"):
            if k in f:
                f[k] = round(f[k] - water, 3)
        if "avoid" in f:
            f["avoid"] = renamed(f["avoid"], names)
        each = f.get("probability", 1.0) * f.get("clusterCoverage", 1.0) / f["spacing"] ** 2
        room = lambda radius: int(1.15 * each * math.pi * min(radius, reach) ** 2) + 50  # noqa: E731
        f["maxInstances"] = room(1.15 * f["viewDistance"] + 96)
        if convert_lods.has_impostor(V.ASSETS, f.get("mesh", "")) and f.get("farDistance", 0) > f["viewDistance"]:
            f["farMaxInstances"] = room(f["farDistance"])
        out.append(layer)
    return out


def take_grass(scene, wanted, biomes, threshold, water, keep_ids):
    """Grass layers of another scene, as take_layers()."""
    source = {o["name"]: o for o in scene["objects"] if o["type"] == "GrassLayer"}
    out = []
    for theirs, here in wanted:
        layer = copy.deepcopy(source[theirs])
        layer.update(id=keep_ids.get(here, id_of("grass " + here)), name=here)
        f = layer["fields"]
        f.update(biomes=biomes, biomeThreshold=threshold)
        for k in ("minGroundHeight", "maxGroundHeight"):
            if k in f:
                f[k] = round(f[k] - water, 3)
        out.append(layer)
    return out


def replaced(objects, names, layers, before):
    """`objects` without those called `names`, with `layers` in front of the first one called `before`."""
    rest = [o for o in objects if o.get("name") not in names]
    at = next(i for i, o in enumerate(rest) if o.get("name") == before)
    return rest[:at] + layers + rest[at:]


def other_biomes(world, scenes):
    """The jungle's and the swamp's plants, and the savanna's own fever trees along the water."""
    def load(name):
        return load_scene(os.path.join(scenes, name))
    jungle, swamp, savanna = load("jungle.json"), load("swamp_foliage.json"), load("savanna_foliage.json")
    by_name = {o["name"]: o for o in world["objects"]}
    foliage = by_name["Foliage"]
    ids = {c["name"]: c["id"] for c in foliage["children"]}
    plants = take_layers(jungle, JUNGLE, "Jungle:1", 0.5, 0.0, ids, 1000) + take_layers(swamp, SWAMP, "Swamp:1", 0.2, SWAMP_WATER, ids, 150)
    for layer in plants:
        f = layer["components"][0]["fields"]
        if f["biomes"] == "Swamp:1" and f.get("maxHeight", 0) > 0.6:
            f["maxHeight"] = round(f["maxHeight"] + SWAMP_BANKS, 3)
        if layer["name"] == "Drowned trees":
            f.update(spacing=20, clusterCoverage=0.9, maxInstances=200, farMaxInstances=200)
    foliage["children"] = replaced(foliage["children"], {p["name"] for p in plants}, plants, "Quiver trees")
    # The basin's water is one wide outline with islands and banks in it: the layers' heights keep plants out of the
    # water, as in the swamp's own scene, not the outline.
    delta = next(o for o in swamp["objects"] if o["type"] == "Lake")["fields"]
    by_name["Swamp water"]["fields"].update({k: delta[k] for k in ("clearFoliage", "clearGrass", "absorption", "rippleStrength", "shoreFoam",
                                                                   "deepColor", "shallowColor")})
    fever = next(c for c in foliage["children"] if c["name"] == "Fever trees")["components"][0]
    model = next(c for o in savanna["objects"] if o["type"] == "Foliage" for c in o["children"] if c["name"] == "Fever trees")
    kept = {k: v for k, v in fever["fields"].items() if k in PLACED + ("maxHeight", "maxInstances", "farMaxInstances")}
    fever["fields"] = dict(model["components"][0]["fields"], **kept, spacing=9)

    ids = {o["name"]: o["id"] for o in world["objects"] if o["type"] == "GrassLayer"}
    grass = take_grass(jungle, JUNGLE_GRASS, "Jungle:1", 0.4, 0.0, ids) + take_grass(swamp, SWAMP_GRASS, "Swamp:1", 0.4, SWAMP_WATER, ids)
    # Along the rivers: the swamp's reed at the water's edge, in patches, as the old one stood.
    reed = next(o for o in swamp["objects"] if o["name"] == "Reeds")["fields"]
    river = by_name["River reeds"]
    place = {k: river["fields"][k] for k in ("inWater", "minWaterDepth", "maxWaterDepth", "patchFrequency", "patchContrast", "patchOffset")}
    river["fields"] = dict({k: v for k, v in reed.items() if k != "biomes"}, **place)
    world["objects"] = replaced(world["objects"], {g["name"] for g in grass}, grass, "River reeds")


def homestead(world, scenes):
    """The hero homestead in place of the camp's huts, on ground of its own, its veranda to the fire."""
    with open(os.path.join(scenes, "homestead_hero.json"), encoding="utf-8") as f:
        house = copy.deepcopy(next(o for o in json.load(f)["objects"] if o["name"] == "Homestead"))
    a = math.radians(HOUSE_YAW)

    def out(x, z):
        """A place in the house's own x and z, in the world's."""
        return HOUSE[0] + x * math.cos(a) + z * math.sin(a), HOUSE[1] - x * math.sin(a) + z * math.cos(a)

    house.update(position=[HOUSE[0], GROUND, HOUSE[1]], rotation=[0, round(math.sin(a / 2), 6), 0, round(math.cos(a / 2), 6)])
    house["children"] = [c for c in house["children"] if c["name"] not in HOUSE_WITHOUT]
    # One lamp lights the room and its windows; the two small ones would each draw the house again for their shadows.
    for part in next(c for c in house["children"] if c["name"] == "Interior")["children"]:
        if part["name"] in ("Lantern light", "Oil lamp light"):
            part["components"][0]["enabled"] = False
    # A trodden yard, and quiet indoors (a box a little smaller than the room; its floor is 0.8 m up).
    house["components"] = [
        {"type": "FoliageExclusion", "enabled": True, "fields": {"radius": 9, "falloff": 5, "foliage": False, "grass": True}},
        {"type": "FoliageExclusion", "enabled": True, "fields": {"radius": 11, "falloff": 0, "foliage": True, "grass": False}}]
    huts = [o for o in world["objects"] if str(o["name"]).startswith("Hut")]
    zone = copy.deepcopy(huts[0]["children"][0] if huts else
                         next(c for o in world["objects"] if o["name"] == "Homestead" for c in o["children"] if c["name"] == "HouseZone"))
    zone.update(id=id_of("HouseZone"), name="HouseZone", position=[0, 0.8, 0])
    zone["components"][0]["fields"].update({"shape": 0, "halfExtents": [2.8, 2.0, 1.8]})
    house["children"].append(zone)
    world["objects"] = replaced(world["objects"], {"Hut", "Hut (open)", "Wall crack", "Homestead"}, [house], "Campfire")

    terrain = next(o for o in world["objects"] if o["type"] == "Terrain")
    names = {g[0] for g in HOUSE_GROUND}
    terrain["children"] = [c for c in terrain["children"] if c["name"] not in names]
    for name, at, radius, falloff in HOUSE_GROUND:
        x, z = out(*at)
        terrain["children"].append({
            "id": id_of(name), "type": "GameObject", "name": name, "active": True, "position": [round(x, 2), GROUND, round(z, 2)], "rotation": [0, 0, 0, 1],
            "scale": [1, 1, 1], "components": [
                {"type": "TerrainStamp", "enabled": True, "fields": {"mode": 0, "radius": radius, "falloff": falloff, "biome": "Camp", "biomeRadius": radius * 0.6,
                                                                     "biomeFalloff": radius * 0.6, "biomeStrength": 0.8}},
                {"type": "FoliageExclusion", "enabled": True, "fields": {"radius": radius * 0.7, "falloff": 2, "foliage": True, "grass": True}}]})
    # The torches by the huts' doors: two at the foot of the veranda, one where the two-track comes in.
    torches = [o for o in world["objects"] if o["name"] == "Torch"]
    for torch, (x, z) in zip(torches, (out(-4.6, 6.6), out(2.8, 6.6), (32.5, 6.0))):
        torch["position"] = [round(x, 2), GROUND, round(z, 2)]


def mesa(size, half, height, seed):
    """The heights (m) of a table mountain in the middle of a square ``size`` metres wide, 0 at its edges."""
    V.SEED, before = seed, V.SEED
    axis = (np.arange(int(size / CELL) + 1) * CELL) - size / 2
    x, z = np.meshgrid(axis, axis)
    # Metres inside an ellipse, its outline drawn in and out by bays and gullies.
    r = np.hypot(x / half[0], z / half[1])
    inside = (1 - r) * min(half) * np.where(r > 1, 1.0, 1.35)
    wander = min(half) / 120
    ribs = 150 * wander * (V.fbm(x, z, 190 * wander, seed + 3, 3, ridged=True, gain=0.4) - 0.55) + 40 * wander * V.fbm(x, z, 300, seed + 2, 2)
    joints = 22 * (V.fbm(x, z, 48, seed + 4, 2, ridged=True) - 0.5) + 11 * V.fbm(x, z, 17, seed + 7, 2)
    wear = np.clip(1.6 * V.fbm(x, z, 170, seed + 8, 2), -1, 1)
    land = V.scarp(inside + ribs, height * (0.92 + 0.12 * V.fbm(x, z, 260, seed + 5, 2)), joints, wear)
    land = V.softened(V.without_needles(land + V.smoothstep(2, 25, land) * 1.4 * V.fbm(x, z, 22, seed + 6, 3)))
    V.SEED = before
    edge = size / 2 - np.maximum(abs(x), abs(z))
    return np.clip(land, 0, None) * V.smoothstep(4, 60, edge)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=V.ASSETS, help="the game's assets folder")
    args = ap.parse_args(argv)
    scenes = os.path.join(args.assets, "scenes")
    from_vista = {o["name"]: o for o in load_scene(os.path.join(scenes, "savanna_vista.json"))["objects"]}
    world = load_scene(os.path.join(scenes, "savanna.json"))
    by_name = {o["name"]: o for o in world["objects"]}
    known_twice = ids_used_twice(world["objects"])

    # The land: rock and ground as in the vista, and its mountains.
    terrain, theirs = by_name["Terrain"], from_vista["Terrain"]["fields"]
    fields = terrain["fields"]
    fields.update({"rockMaterial": theirs["rockMaterial"], "rockColor": theirs["rockColor"], "steepStart": 0.09, "steepEnd": 0.2, "lodFactor": 8.0})
    ground = next(b for b in theirs["biomes"] if b["name"] == "Savanna")
    plain = next(b for b in fields["biomes"] if b["name"] == "Savannah")
    plain.update({k: ground[k] for k in ("color", "color2", "patchColor", "patchCoverage", "patchStrength")})
    ids = {m[2] for m in MESAS}
    terrain["children"] = [c for c in terrain["children"] if c.get("id") not in ids]
    for name, file, oid, (x, z), size, half, height, seed in MESAS:
        land = mesa(size, half, height, seed)
        top = float(land.max())
        Image.fromarray(np.round(land / top * 65535).astype(np.uint16)).save(os.path.join(args.assets, "terrain", file + ".png"))
        # (First of the stamps: clearings are flattened over them.)
        terrain["children"].insert(0, {
            "id": oid, "type": "GameObject", "name": name, "active": True, "position": [x, 0, z], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1],
            "components": [{"type": "TerrainStamp", "enabled": True, "fields": {
                "mode": 2, "image": f"terrain/{file}.png", "imageSize": size, "height": round(top, 2), "falloff": 0.0}}]})

    # These grasses stand waist-high: they keep further off the camp, where the game starts, than the short blades did.
    camp = next(c for c in terrain["children"] if c["name"] == "Camp clearing")
    next(c["fields"] for c in camp["components"] if c["type"] == "FoliageExclusion" and c["fields"]["grass"]).update({"radius": 15, "falloff": 5})

    # The light: the vista's, with the game's own props and hud. The day keeps its length and starts at its evening.
    look = dict(from_vista["SceneLook"], id="5a7a000000000503", fields={k: v for k, v in V.LOOK.items() if k not in ("gameProps", "hud", "fogBaseHeight")})
    look["fields"]["ambient"] = 2.4  # (the camp and the hills' long shadows are lived in, not looked at)
    world["objects"] = [o for o in world["objects"] if o["type"] != "SceneLook"]
    world["objects"].insert(next(i for i, o in enumerate(world["objects"]) if o["type"] == "DayNightCycle") + 1, look)
    by_name["DayNight"]["fields"].update({"timeOfDay": V.TIME, "sunPathYaw": V.SUN_YAW, "sunIntensity": 7.0, "nightExposure": 2.4})
    by_name["Weather"]["fields"].update({"startWeather": 0, "coverageScale": 1.32})

    # The plants.
    source = {o["name"]: o for o in from_vista["Foliage"]["children"]}
    foliage = by_name["Foliage"]
    for layer in foliage["children"]:
        own = layer["components"][0]
        if layer["name"] in PLANTS:
            theirs, kept = PLANTS[layer["name"]]
            taken = copy.deepcopy(source[theirs]["components"][0]["fields"])
            for k in ("maxHeight", "avoid"):
                taken.pop(k, None)
            taken.update({k: own["fields"][k] for k in kept if k in own["fields"]})
            own["fields"] = taken
        if "Savannah" in own["fields"].get("biomes", ""):
            own["fields"]["maxHeight"] = ON_THE_PLAIN["maxHeight"]
    gained = {name for name, _ in NEW_PLANTS}
    foliage["children"] = [c for c in foliage["children"] if c["name"] not in gained]
    # (A bright green cone that proves glTF foliage works: kept for that, one in a great while.)
    next(c for c in foliage["children"] if c["name"] == "Test trees (glTF)")["components"][0]["fields"].update({"spacing": 160, "probability": 0.05})
    for name, avoid in NEW_PLANTS:
        layer = copy.deepcopy(source[name])
        layer["components"][0]["fields"].update(ON_THE_PLAIN, avoid=avoid)
        foliage["children"].append(layer)

    # The grass, where the world's one savanna layer was. It keeps the object (its id is what cooked data is kept by).
    names = {here for _, here in GRASSES}
    at = next(i for i, o in enumerate(world["objects"]) if o["name"] == "Grass")
    grass = by_name["Grass"]
    world["objects"] = [o for o in world["objects"] if o["name"] not in names]
    layers = []
    for theirs, here in GRASSES:
        layer = copy.deepcopy(from_vista[theirs])
        layer["fields"].update({"biomes": GRASS_BIOMES, "biomeThreshold": 0.5, "minGroundHeight": 0.25, "tintBiomes": "Swamp:1"})
        layers.append(dict(layer, id=grass["id"] if here == "Grass" else layer["id"], name=here))
    world["objects"][at:at] = layers

    by_name["Two-track"]["fields"]["material"] = V.RUTS["material"]
    other_biomes(world, scenes)
    homestead(world, scenes)
    twice = ids_used_twice(world["objects"]) - known_twice
    if twice:
        sys.exit(f"object ids used twice: {sorted(twice)}")
    grasses = sum(o["type"] == "GrassLayer" for o in world["objects"])
    save_scene(os.path.join(scenes, "savanna.json"), world, indent=2, ensure_ascii=False)
    print(f"{grasses} grasses, {len(foliage['children'])} foliage layers, {len(MESAS)} mountains -> scenes/savanna.json")
    return 0


if __name__ == "__main__":
    sys.exit(main())
