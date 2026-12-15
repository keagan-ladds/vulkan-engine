"""Write the sandbox scene that shows the baked homestead: ``scenes/homestead_hero.json``.

The scene is the showcase scene's world (terrain, grass, foliage, sky) without its waystation, road and
ridges, with the models ``game_export.py`` wrote in its yard, turned so that the engine's afternoon sun
falls on the house as the look-dev's sun does (``layout.SUN_VECTOR``). The yard is the layout's: bare
earth round the house, grass from ``layout.yard()["grass_rule"]`` outwards, the layout's two thorn trees
and small acacias planted by hand. The player starts at the look-dev's hero camera::

    python3 game_scene.py [--assets DIR]

It prints, for every layout camera, the ``SAVANNA_POSE`` and ``SAVANNA_FOV`` that give the same view in
the sandbox. Needs no Blender.
"""
import argparse
import json
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import layout as L      # noqa: E402

SOURCE_ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
SCENE = "homestead_hero.json"
# game_export.py's models: (name, whether the player collides with it)
MODELS = (("walls", True), ("timber", True), ("roof", True), ("openings", True), ("props", True), ("plants", False), ("hills", False))

GROUND = 8.0                    # the showcase yard's level: the layout's Z_GROUND
SITE_X, SITE_Z = 0.0, 0.0       # where the layout's origin stands in the world
EYE_HEIGHT = 1.7                # the sandbox player's eyes above its feet (SAVANNA_POSE gives the feet)
SUN_TILT_DEG = 25.0             # vfx::DayNightCycle::sunDirection: the sun's arc leans this far south

# What the scene's SceneLook is set to (the rest stays as the showcase has it).
LOOK = {"exposureEV": 0.6, "contrast": 1.2, "saturation": 1.06, "vibrance": 0.1, "temperature": 3.0, "bloom": 0.06,
        "giIntensity": 1.0, "fogDensity": 0.0007, "fogHeightFalloff": 0.004,
        # The sun as bright as the sky's own (DAY) and the ground's bounce to match: sunlit and shaded sides
        # stand as far apart as they do outdoors (the showcase's fill light is about three times this).
        "groundBounce": 1.0, "ambient": 0.55}
# ... and its DayNightCycle, besides the time of day.
DAY = {"sunIntensity": 9.0}
DAY_FIELDS = ("timeOfDay", "dayLengthMinutes", "sunIntensity", "moonIntensity", "nightExposure")    # of ``--set``: the rest is the look's
# The showcase's objects that are not part of this scene.
LEFT_OUT = ("Waystation", "Dressing", "Lamps", "PlayerStart", "Road")
# Terrain: the showcase's plain with a lower rim (the look-dev's hills stand on one side only).
TERRAIN = {"borderHeight": 10.0, "borderNoise": 12.0}
YARD_CENTRE = (-1.5, -3.5)      # layout x, y: the middle of the swept apron and the house
YARD_BARE_M = 9.0               # bare earth this far from it, fading into the plain over YARD_FADE_M
YARD_FADE_M = 8.0
# Thorn trees: the showcase's acacia models by variant (0 a, 1 b, 2 c) and their heights at scale 1.
ACACIA_LAYER = "Acacias"
ACACIA_HEIGHT_M = (6.6, 5.9, 7.7)
# The layout's two trees stand in for with (variant, scale, layout x, y): the showcase's acacias are wider than
# the look-dev's for their height, so they are sized by eye and T1 stands further back, clear of the roof.
YARD_TREES = ((1, 1.15, -3.0, 9.5), (2, 1.3, 10.5, 16.0))
# The yard's soil, as terrain biomes after the showcase's Plain and Stony (a later one paints over the earlier ones).
# The scans and tints are the look-dev's (environment.py: BASE_TINT, DUST_TINT, PATH_TINT); game_ground.py fetches
# the dust. (name, texture set, tint, metres per repeat, relief in metres, its mean colour)
SOIL = (
    ("Yard", "textures/showcase/dirt_road", (0.86, 0.68, 0.47), 1.5, 0.04, (0.50, 0.33, 0.20)),     # compacted red earth
    ("Dust", "textures/homestead/yard_dust", (0.81, 0.59, 0.36), 2.53, 0.03, (0.59, 0.42, 0.28)),   # loose, swept dust
    ("Path", "textures/showcase/dirt_road", (1.08, 0.86, 0.60), 1.2, 0.02, (0.57, 0.38, 0.23)),     # trodden paler
)
# Where the dust lies: the layout's swept apron and back yard as discs (layout x, y, radius, fade, strength).
DUST = ((-5.0, -7.2, 2.4, 1.8, 0.55), (-1.4, -7.4, 2.4, 1.8, 0.55), (2.3, -7.2, 2.4, 1.8, 0.55), (-6.7, -1.2, 1.2, 1.2, 0.5),
        (1.0, 5.2, 2.2, 1.2, 0.6))
PATH_WIDTH_M = 1.2              # the layout's 0.5 m paths, as wide and as soft as the terrain's 1 m cells can show
PATH_FADE_M = 1.4
PATH_STRENGTH = 0.5
# The showcase's grass in the look-dev's colours: more gold, less straw (a factor on each layer's two colours).
GRASS_TINT = (0.98, 0.82, 0.57)
# Nothing grows through the house: the deck and the tank tower (layout x0, y0, x1, y1).
FOOTPRINTS = ((L.DECK_EDGE_EAST_X - 0.15, L.DECK_EDGE_FRONT_Y - 0.15, L.DECK_EDGE_WEST_X + 0.15, L.DECK_EDGE_SOUTH_Y + 0.15),
              (L.TOWER_CENTRE[0] - 1.1, L.TOWER_CENTRE[1] - 1.1, L.TOWER_CENTRE[0] + 1.1, L.TOWER_CENTRE[1] + 1.1))
# Plants and stones by soil: what the showcase's layers get in the yard besides their own rule.
YARD_GRASS = "Yard:-1.5, Dust:-3, Path:-3"
YARD_FOLIAGE = "Yard:-3, Dust:-3, Path:-3"
YARD_STONES = "Yard:1, Dust:0.6, Path:0.15"
# Pebbles: the showcase's stone scans, small and close together (the look-dev scatters ten to the square metre).
PEBBLES = {"spacing": 0.34, "probability": 0.85, "minScale": 0.14, "maxScale": 0.55, "seed": 41, "biomes": YARD_STONES,
           "viewDistance": 45, "shadowDistance": 14, "maxInstances": 14000, "sink": 0.01}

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


def soil_biome(name, textures, tint, metres, relief, colour):
    return {"name": name, "color": list(colour), "color2": list(colour), "coverage": 0.0,
            "material": dict({k: "%s_%s.jpg" % (textures, k) for k in ("albedo", "normal", "roughness", "ao", "height")},
                             heightScale=relief, size=metres, tint=list(tint), normalStrength=1.0, biomeColor=0.0)}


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
                    "fields": {"width": PATH_WIDTH_M, "falloff": 0.5, "flatten": False, "biome": "Path", "biomeStrength": PATH_STRENGTH,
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
    """A layer's biome rule with the yard's soils set to ``more`` ("Yard:0, Dust:0")."""
    soils = {b[0] for b in SOIL}
    kept = [r.strip() for r in (biomes or "*:1").split(",") if r.strip() and r.split(":")[0].strip() not in soils]
    return ", ".join(kept + [more])


def trees():
    """The layout's trees as hand-placed instances of the showcase's acacias (FoliageEdits.added)."""
    out = []
    for variant, scale, x, y in YARD_TREES:
        w = to_world((x, y, 0.0))
        out.append({"layer": ACACIA_LAYER, "x": round(w[0], 2), "z": round(w[2], 2), "yaw": round(0.9 * len(out) + 0.4, 2),
                    "scale": scale, "variant": variant})
    for i, (x, y, height) in enumerate(L.SMALL_ACACIAS):
        variant = i % 2
        w = to_world((x, y, 0.0))
        out.append({"layer": ACACIA_LAYER, "x": round(w[0], 2), "z": round(w[2], 2), "yaw": round(1.7 * i, 2),
                    "scale": round(height / ACACIA_HEIGHT_M[variant], 2), "variant": variant})
    return out


def world(showcase, tries=None):
    """The showcase's world objects, reshaped for the homestead. ``tries``: fields to set besides (``--set``)."""
    objects = [o for o in showcase["objects"] if o.get("name") not in LEFT_OUT]
    tries = dict(tries or {})
    named = {k: v for k, v in tries.items() if "." in k}          # "Terrain.borderHeight": a field of the object of that name
    for o in objects:
        if o["type"] == "SceneLook":
            o["fields"].update(LOOK)
            o["fields"].update({k: v for k, v in tries.items() if k not in DAY_FIELDS and k not in named})
        elif o["type"] == "DayNightCycle":
            o["fields"].update(dict(DAY, timeOfDay=round(TIME_OF_DAY, 3)))
            o["fields"].update({k: v for k, v in tries.items() if k in DAY_FIELDS})
    for o in objects:
        if o["name"] == "Terrain":
            o["fields"].update(TERRAIN)
            o["fields"].update({k.split(".", 1)[1]: v for k, v in named.items() if k.split(".", 1)[0] == "Terrain"})
            o["fields"]["biomes"] = [b for b in o["fields"]["biomes"] if b["name"] in ("Plain", "Stony")] + [soil_biome(*b) for b in SOIL]
            o["children"] = yard()
        elif o["type"] == "GrassLayer":
            o["fields"]["biomes"] = "Plain:1, Stony:0.35, " + YARD_GRASS
            for key in ("colorA", "colorB"):
                o["fields"][key] = [round(c * t, 4) for c, t in zip(o["fields"][key], GRASS_TINT)]
        elif o["name"] == "Foliage":
            o.setdefault("components", []).append(comp("FoliageEdits", removed=[], added=trees()))
            for layer in o["children"]:
                fields = layer["components"][0]["fields"]
                fields["biomes"] = with_rule(fields.get("biomes", ""), YARD_STONES if layer["name"] == "Stones" else YARD_FOLIAGE)
            stones = next(c for c in o["children"] if c["name"] == "Stones")
            pebbles = json.loads(json.dumps(stones))
            pebbles.update(id=new_id(), name="Pebbles")
            pebbles["components"][0]["fields"].update(PEBBLES)
            o["children"].append(pebbles)
    return objects + paths()


def homestead(assets):
    parts = [game_object(m.capitalize(), components=[comp("ModelInstance", path="models/homestead/%s.gltf" % m, staticColliders=solid)])
             for m, solid in MODELS if os.path.exists(os.path.join(assets, "models", "homestead", m + ".gltf"))]
    # The room: the inside of the walls, floor to wall plate (layout axes -> the model's).
    room = (2.0 * L.HOUSE_HALF_X - 0.3, 2.5, 2.0 * L.HOUSE_HALF_Y - 0.3)
    probe = game_object("Room light", components=[comp("AmbientProbe", size=list(room), offset=[0.0, L.Z_FLOOR + room[1] / 2.0, 0.0],
                                                       intensity=0.35, tint=[1.0, 0.9, 0.78])])
    return game_object("Homestead", (SITE_X, GROUND, SITE_Z), quat_y(YAW), children=parts + [probe] + footprints()), len(parts)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=SOURCE_ASSETS, help="assets folder with models/homestead; the scene is written into it")
    ap.add_argument("--set", action="append", default=[], metavar="FIELD=VALUE",
                    help="set a field of the scene's look or day cycle, or Terrain.FIELD, to a JSON value, to try it (may repeat)")
    args = ap.parse_args(argv)
    with open(os.path.join(SOURCE_ASSETS, "scenes", "showcase.json")) as f:
        showcase = json.load(f)
    objects = world(showcase, {k: json.loads(v) for k, v in (item.split("=", 1) for item in args.set)})
    house, count = homestead(args.assets)
    objects.append(house)
    feet, yaw, pitch, fov = view(L.CAMERAS["S1"])
    objects.append({"id": new_id(), "type": "PlayerStart", "name": "PlayerStart", "active": True, "position": [round(v, 3) for v in feet],
                    "rotation": quat_y(math.radians(yaw)), "scale": [1, 1, 1]})
    path = os.path.join(args.assets, "scenes", SCENE)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        json.dump({"version": showcase["version"], "objects": objects}, f, indent=1)
        f.write("\n")
    print("%s: %d homestead models, sun at %.2f h, house turned %.1f degrees" % (os.path.normpath(path), count, TIME_OF_DAY, math.degrees(YAW)))
    for name in sorted(L.CAMERAS):
        feet, yaw, pitch, fov = view(L.CAMERAS[name])
        print("%-4s SAVANNA_SCENE=scenes/%s SAVANNA_POSE=%.2f,%.2f,%.2f,%.1f,%.1f SAVANNA_FOV=%.1f" % (name, SCENE, *feet, yaw, pitch, fov))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
