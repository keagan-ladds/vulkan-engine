"""Write the sandbox scene that shows the baked homestead: ``scenes/homestead_hero.json``.

The scene is the showcase scene's world (terrain, grass, foliage, sky) with its waystation taken out
and the models ``game_export.py`` wrote put in its yard, turned so that the engine's afternoon sun
falls on the house as the look-dev's sun does (``layout.SUN_VECTOR``). The player starts at the
look-dev's hero camera::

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
MODELS = ("walls", "timber", "roof", "openings", "props")      # game_export.py's models, in drawing order

GROUND = 8.0                    # the showcase yard's level: the layout's Z_GROUND
SITE_X, SITE_Z = 0.0, 0.0       # where the layout's origin stands in the world
EYE_HEIGHT = 1.7                # the sandbox player's eyes above its feet (SAVANNA_POSE gives the feet)
SUN_TILT_DEG = 25.0             # vfx::DayNightCycle::sunDirection: the sun's arc leans this far south

# What the scene's SceneLook is set to (the rest stays as the showcase has it).
LOOK = {"exposureEV": 0.25, "contrast": 1.12, "saturation": 1.06, "vibrance": 0.1, "temperature": 8.0, "haze": 1.2, "bloom": 0.06,
        "giIntensity": 1.3, "fogDensity": 0.0016}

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


def relook(node, values):
    """Overwrite the named fields wherever they are in the copied world objects."""
    if isinstance(node, dict):
        for k in node:
            if k in values:
                node[k] = values[k]
            else:
                relook(node[k], values)
    elif isinstance(node, list):
        for n in node:
            relook(n, values)


def homestead(assets):
    parts = [game_object(m.capitalize(), components=[comp("ModelInstance", path="models/homestead/%s.gltf" % m, staticColliders=True)])
             for m in MODELS if os.path.exists(os.path.join(assets, "models", "homestead", m + ".gltf"))]
    # The room: the inside of the walls, floor to wall plate (layout axes -> the model's).
    room = (2.0 * L.HOUSE_HALF_X - 0.3, 2.5, 2.0 * L.HOUSE_HALF_Y - 0.3)
    probe = game_object("Room light", components=[comp("AmbientProbe", size=list(room), offset=[0.0, L.Z_FLOOR + room[1] / 2.0, 0.0],
                                                       intensity=0.35, tint=[1.0, 0.9, 0.78])])
    return game_object("Homestead", (SITE_X, GROUND, SITE_Z), quat_y(YAW), children=parts + [probe]), len(parts)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=SOURCE_ASSETS, help="assets folder with models/homestead; the scene is written into it")
    args = ap.parse_args(argv)
    with open(os.path.join(SOURCE_ASSETS, "scenes", "showcase.json")) as f:
        world = json.load(f)
    objects = [o for o in world["objects"] if o.get("name") not in ("Waystation", "Dressing", "Lamps", "PlayerStart")]
    relook(objects, dict(LOOK, timeOfDay=round(TIME_OF_DAY, 3)))
    house, count = homestead(args.assets)
    objects.append(house)
    feet, yaw, pitch, fov = view(L.CAMERAS["S1"])
    objects.append({"id": new_id(), "type": "PlayerStart", "name": "PlayerStart", "active": True, "position": [round(v, 3) for v in feet],
                    "rotation": quat_y(math.radians(yaw)), "scale": [1, 1, 1]})
    path = os.path.join(args.assets, "scenes", SCENE)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        json.dump({"version": world["version"], "objects": objects}, f, indent=1)
        f.write("\n")
    print("%s: %d homestead models, sun at %.2f h, house turned %.1f degrees" % (os.path.normpath(path), count, TIME_OF_DAY, math.degrees(YAW)))
    for name in sorted(L.CAMERAS):
        feet, yaw, pitch, fov = view(L.CAMERAS[name])
        print("%-4s SAVANNA_SCENE=scenes/%s SAVANNA_POSE=%.2f,%.2f,%.2f,%.1f,%.1f SAVANNA_FOV=%.1f" % (name, SCENE, *feet, yaw, pitch, fov))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
