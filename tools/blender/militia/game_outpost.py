"""The militia outpost as a sandbox scene: ``scenes/militia_outpost.json``.

The homestead's world as homestead/game_scene.py makes it (the showcase terrain and sky, the
look-dev's colour table, sun, veld tufts, thorn trees and hill ridge), with the outpost standing
where the house stood, turned the same way: the look-dev's sun falls on it as in its frames. The
yard is laid out from the blueprint (blueprint.py): the road and the garage track as dust, the
trodden paths, bare earth round each building, grass kept out of the footprints, and light
probes in the dark insides (the guard post under its sandbag roof, the container, the block room).
The patrol vehicle stands apart from the outpost, drivable: a ve::Vehicle with the sandbox's
DriveSeat ("Drive" beside it). Run game_models.py first (the models), then this:

    python3 game_outpost.py [--assets DIR] [--out FILE]

It prints the SAVANNA_POSE / SAVANNA_FOV of every look-dev camera.
"""
from __future__ import annotations

import argparse
import json
import math
import os
import sys
from types import SimpleNamespace

HERE = os.path.dirname(os.path.abspath(__file__))
HOMESTEAD = os.path.join(os.path.dirname(HERE), "homestead")
for p in (HERE, HOMESTEAD):
    if p not in sys.path:
        sys.path.insert(0, p)

import game_scene as HSC  # noqa: E402  (the homestead's)
import blueprint as M  # noqa: E402

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from convert_biomes import load_scene, save_scene  # noqa: E402  (biomes and plants are files of their own)

SCENE = "militia_outpost.json"
PREFAB = "prefabs/militia/jeep.prefab"   # the drivable jeep (jeep_prefab), placed by the scene
# game_models.py's models: (name, whether the player collides with it)
MODELS = (("guard_post", True), ("gate", True), ("tower", True), ("store", True), ("utility", True), ("garage", True),
          ("fence", False))
# The drivable patrol vehicle (game_models.py's jeep_body and jeep_wheel, built in ve::Vehicle's
# frame: front towards -z, the ground under the tyres at y 0, midway between the axles). The chassis
# is a box round the tub; the wheels are jeep.py's (axles 1.15 m either side, 0.70 m half track,
# 0.385 m tyres). Their suspension tops sit where the springs, at rest under the body's weight
# (Jolt's spring: g / (2 pi f)^2 of sag), hold the tyres where the model has them.
JEEP = {"mass": 1200.0, "box": (1.7, 0.8, 3.9), "box_at": (0.0, 0.78, 0.0), "centre_of_mass": (0.0, -0.4, 0.0), "anti_roll": 5000.0,
        "axle": 1.15, "half_track": 0.70, "radius": 0.385, "width": 0.23, "travel": 0.25, "frequency": 1.5,
        "wheel_y": 0.373, "drop": 0.3}
SITE_CENTRE = (0.0, 5.5)            # layout x, y: the middle of the compound, where the ground is levelled
ROAD_REACH_M = 90.0                 # the road runs this far either side
ROAD = {"width": 4.6, "falloff": 1.2, "biomeStrength": 1.0, "biomeFalloff": 1.6}
TRACK = {"width": 2.6, "falloff": 0.8, "biomeStrength": 0.8, "biomeFalloff": 1.2}
PATH = {"width": 1.2, "falloff": 0.5, "biomeStrength": 0.5, "biomeFalloff": 1.0}
TRODDEN_M = 0.6                     # bare earth this far round each building, fading over as far again
# Light in the dark insides: (name, layout centre x, y, z, size x, y, z, intensity, tint, fade)
PROBES = (("Guard post", 0.0, 0.0, 0.9, 2.3, 1.6, 2.3, 0.18, (1.0, 0.85, 0.7), 0.3),
          ("Store", M.STORE.centre[0], M.STORE.centre[1], 1.45, 5.9, 2.3, 2.4, 0.2, (1.0, 0.85, 0.7), 0.3),
          ("Utility room", 0.5 * (M.UTIL.x0 + M.UTIL.x1), 0.5 * (M.UTIL.y0 + M.UTIL.y1), 1.2,
           M.UTIL.x1 - M.UTIL.x0 - 0.45, M.UTIL.y1 - M.UTIL.y0 - 0.45, 2.3, 0.25, (1.0, 0.88, 0.75), 0.3))


def _spline(name, points, fields):
    world = [HSC.to_world((x, y, 0.0)) for x, y in points]
    return {"id": HSC.new_id(), "type": "TerrainSpline", "name": name, "active": True, "position": [0, 0, 0],
            "rotation": [0, 0, 0, 1], "scale": [1, 1, 1], "fields": dict(fields, flatten=False, biome=HSC.PATH_SOIL),
            "components": [HSC.comp("Spline", closed=False, points=[[round(w[0], 2), 0, round(w[2], 2), 0] for w in world])]}


def footprints():
    """Layout boxes (x0, x1, y0, y1) round the buildings and the vehicle: no grass, no stones."""
    u, ga = M.UTIL, M.GARAGE
    out = _boxes_static()
    out += [(u.x0 - 0.1, u.x1 + 0.1, u.y0 - 0.1, u.y1 + 0.1), (u.gen_shelter[0], u.gen_shelter[1], u.gen_shelter[2], u.gen_shelter[3]),
            (ga.slab[0], ga.slab[1], ga.slab[2], ga.slab[3])]
    cs = M.JEEP.corners()
    out.append((min(c[0] for c in cs) + 0.3, max(c[0] for c in cs) - 0.3, min(c[1] for c in cs) + 0.3, max(c[1] for c in cs) - 0.3))
    return out


def _boxes_static():
    g, w, s = M.GP, M.WT, M.STORE
    return [(-g.out_x - 0.3, g.out_x + 0.3, -g.out_y - 0.3, g.baffle_y + 0.4),
            (w.centre[0] - 1.6, w.centre[0] + 1.6, w.centre[1] - 1.6, w.centre[1] + 1.6),
            (s.centre[0] - 3.2, s.centre[0] + 3.2, s.centre[1] - 1.4, s.centre[1] + 1.4)]


def yard():
    """The level site and its soils: the road, the garage track, the paths, bare earth round the buildings."""
    out = [HSC.stamp("Site", SITE_CENTRE[0], SITE_CENTRE[1], radius=40, falloff=60)]
    for i, (x0, x1, y0, y1) in enumerate(footprints()):
        r = 0.5 * min(x1 - x0, y1 - y0)                  # a round patch: the long sides keep their grass
        out.append(HSC.stamp("Trodden %d" % (i + 1), 0.5 * (x0 + x1), 0.5 * (y0 + y1), biome="Yard", biomeRadius=r + TRODDEN_M,
                             biomeFalloff=TRODDEN_M, biomeStrength=0.8))
    return out


def splines():
    import outpost as op
    out = [_spline("Road", [(-ROAD_REACH_M, M.ROAD_Y), (0.0, M.ROAD_Y), (ROAD_REACH_M, M.ROAD_Y)], ROAD),
           _spline("Garage track", list(op.TRACK), TRACK)]
    for i, line in enumerate(op.PATHS):
        out.append(_spline("Path %d" % (i + 1), list(line), PATH))
    return out


# Potholes in the road (game_decals.py's texture set, a DecalProjector with parallax occlusion):
# (layout x, y, width, length in metres, spin in degrees, parallax depth in metres)
POTHOLES = ((-5.5, M.ROAD_Y + 0.6, 1.5, 1.1, 20.0, 0.14), (3.8, M.ROAD_Y - 0.9, 1.1, 0.9, -50.0, 0.11))


def potholes():
    """Decals projecting straight down onto the road: dips with a puddle, all in the textures."""
    out = []
    down = (-math.sqrt(0.5), 0.0, 0.0, math.sqrt(0.5))         # -90 degrees about x: the box's -Z points down
    for i, (x, y, w, l, spin, depth) in enumerate(POTHOLES):
        a = math.radians(spin) + HSC.YAW
        turn = (0.0, math.sin(a / 2.0), 0.0, math.cos(a / 2.0))
        # turn * down (x, y, z, w)
        tx, ty, tz, tw = turn
        dx, dy, dz, dw = down
        q = (tw * dx + tx * dw + ty * dz - tz * dy, tw * dy - tx * dz + ty * dw + tz * dx,
             tw * dz + tx * dy - ty * dx + tz * dw, tw * dw - tx * dx - ty * dy - tz * dz)
        o = HSC.game_object("Pothole %d" % (i + 1), HSC.to_world((x, y, 0.0)), [round(v, 6) for v in q], components=[HSC.comp(
            "DecalProjector", albedo="textures/decals/pothole_albedo.png", mask="textures/decals/pothole_mask.png",
            height="textures/decals/pothole_height.png", parallaxDepth=depth, parallaxShadow=1.0,
            roughness=0.95, roughnessOpacity=1.0, normalOpacity=1.0, angleFadeStart=50.0, angleFadeEnd=75.0,
            depthFade=0.2, drawDistance=80.0)])
        o["scale"] = [w, l, 0.8]                                # (the box: 0.4 m above and below the road)
        out.append(o)
    return out


# The checkpoint road sign (game_sign.py's model, retro-reflective): up the western approach on the far
# side of the road from the compound, facing the traffic coming in (-x), turned 15 degrees towards
# the road. (layout x, y, turn in degrees from facing -x, towards the road)
ROAD_SIGN = (-22.0, M.ROAD_Y - M.ROAD_HALF_WIDTH - 1.3, 15.0)


def road_sign(assets):
    if not os.path.exists(os.path.join(assets, "models", "militia", "road_sign.gltf")):
        return []
    x, y, turn = ROAD_SIGN
    t = math.radians(turn)
    d = (-math.cos(t), math.sin(t))                            # where its face looks, in the layout
    phi = math.atan2(d[0], -d[1])                              # the model's front (+z) turned onto it (model axes: z = -y)
    return [HSC.game_object("Road sign", HSC.to_world((x, y, M.ground_z(x, y))), HSC.quat_y(HSC.YAW + phi), components=[
        HSC.comp("ModelInstance", path="models/militia/road_sign.gltf", staticColliders=True)])]


# NPCs (docs/19-npc-architecture.md): the navmesh they walk on, round the site, and the garrison.
NAV_SIZE = (160.0, 400.0, 160.0)    # m: x, y, z of the navmesh's box, centred on the compound
NAV_STREAM = 320.0  # m: navmesh tiles exist this far round the camera (past the AI director's 300 m sleep range), so NPCs walk anywhere
# A foot patrol inside the fence, round the compound (layout x, y), anticlockwise from the gate.
PERIMETER_PATROL = ((9.5, 0.4), (14.6, 0.6), (14.6, 11.2), (-15.4, 11.2), (-15.4, 0.4), (1.5, 0.2))
ROAD_PATROL = ((-55.0, M.ROAD_Y), (55.0, M.ROAD_Y))   # the road patrol drives between these (layout x, y), out through the gate


def navigation():
    """A NavMeshSurface over the site, set up like the savanna's (scenes/savanna.json)."""
    c = HSC.to_world((SITE_CENTRE[0], SITE_CENTRE[1], 0.0))
    return HSC.game_object("Navigation", (c[0], 0.0, c[2]), components=[HSC.comp(
        "NavMeshSurface", size=list(NAV_SIZE), agentRadius=0.35, agentHeight=1.8, agentMaxClimb=0.45, maxSlopeDegrees=40.0,
        cellSize=0.2, tileSize=32.0, maxWaterDepth=0.3, includeTerrain=True, includeStaticBodies=True, includeFoliage=True,
        streamRadius=NAV_STREAM, showDebug=False)])


def vehicle_navigation():
    """A second NavMeshSurface for drivers: 1.2 m clearance, so a path fits the jeep (NavMeshSurface::find(scene, 1.2))."""
    c = HSC.to_world((SITE_CENTRE[0], SITE_CENTRE[1], 0.0))
    return HSC.game_object("Vehicle navigation", (c[0], 0.0, c[2]), components=[HSC.comp(
        "NavMeshSurface", size=list(NAV_SIZE), agentRadius=1.2, agentHeight=2.0, agentMaxClimb=0.3, maxSlopeDegrees=25.0,
        cellSize=0.4, tileSize=32.0, maxWaterDepth=0.3, includeTerrain=True, includeStaticBodies=True, includeFoliage=True,
        streamRadius=NAV_STREAM, showDebug=False)])


def route(name, points, loop=True, pause=3.0, mode=0, actions=""):
    """A patrol route: a Spline through the waypoints (layout x, y) and a Route. `actions`: waypoint
    actions (sandbox/src/ai/Route.hpp), e.g. "0: dismount 10"."""
    world = [HSC.to_world((x, y, M.ground_z(x, y))) for x, y in points]
    fields = dict(mode=mode, loop=loop, pause=pause)
    if actions:
        fields["actions"] = actions
    return HSC.game_object(name, components=[
        HSC.comp("Spline", closed=loop, points=[[round(w[0], 2), round(w[1], 2), round(w[2], 2), 1] for w in world]),
        HSC.comp("Route", **fields)])


def npc(name, archetype, at, route_name="", squad="", seed=1):
    """An Npc (sandbox/src/ai/Npc.hpp) standing at layout `at` (x, y)."""
    w = HSC.to_world((at[0], at[1], M.ground_z(*at)))
    o = HSC.game_object(name, w)
    o["type"] = "Npc"
    o["fields"] = {"archetype": archetype, "route": route_name, "squad": squad, "seed": seed}
    return o


def squad(name, route_name, spacing=3.0, vehicle=""):
    """A Squad (sandbox/src/ai/Squad.hpp): its members name it in their `squad` field. `vehicle` names
    the object (with a DriveSeat) it drives on a vehicle route."""
    o = HSC.game_object(name, [0.0, 0.0, 0.0])
    o["type"] = "Squad"
    o["fields"] = {"route": route_name, "spacing": spacing, "vehicle": vehicle}
    return o


def site(name, faction, at, squads, radius=25.0):
    """A Site (sandbox/src/ai/Site.hpp): the ground a faction holds round layout `at`, and its garrison."""
    o = HSC.game_object(name, HSC.to_world((at[0], at[1], M.ground_z(*at))))
    o["type"] = "Site"
    o["fields"] = {"faction": faction, "squads": ", ".join(squads), "radius": radius}
    return o


def garrison():
    """The outpost (a Site) and its garrison: the perimeter section (two riflemen walking the fence
    line, Dube leading), the road patrol (two in the jeep, up and down the road) and the gate guard
    (two at the boom gate, the reserve)."""
    first = PERIMETER_PATROL[0]
    return [navigation(), vehicle_navigation(), route("Perimeter patrol", PERIMETER_PATROL, loop=True, pause=4.0),
            squad("Perimeter section", "Perimeter patrol"),
            npc("Rifleman Dube", "militia_rifleman", first, squad="Perimeter section", seed=7),
            npc("Rifleman Khumalo", "militia_rifleman", (first[0] - 2.0, first[1] + 1.0), squad="Perimeter section", seed=8),
            # The road patrol: two take the jeep out of the gate and drive the road back and forth,
            # getting out at the west end to look round (a checkpoint).
            route("Road patrol", ROAD_PATROL, loop=False, pause=6.0, mode=1, actions="0: dismount 10"),
            squad("Road patrol section", "Road patrol", vehicle="Jeep"),
            npc("Corporal Mokoena", "militia_rifleman", (M.JEEP.centre[0] + 2.5, M.JEEP.centre[1] - 2.0), squad="Road patrol section", seed=11),
            npc("Rifleman Sithole", "militia_rifleman", (M.JEEP.centre[0] + 4.0, M.JEEP.centre[1] - 1.0), squad="Road patrol section", seed=12),
            # Two at the boom gate: the post's reserve, sent wherever it is attacked.
            reserve("Gate guard"),
            npc("Rifleman Ndlovu", "militia_rifleman", (M.GATE.pivot[0] + 1.2, M.GATE.pivot[1] + 0.75), squad="Gate guard", seed=13),
            npc("Rifleman Zulu", "militia_rifleman", (M.GATE.pivot[0] + 2.5, M.GATE.pivot[1] + 0.95), squad="Gate guard", seed=14),
            site("Ridge outpost", "ridge_volunteers", (0.0, 5.5), ("Perimeter section", "Road patrol section", "Gate guard"))]


def reserve(name):
    """A reserve Squad (no route): it stays put until its Site sends it."""
    o = squad(name, "")
    o["fields"]["reserve"] = True
    return o


def exclusions():
    out = []
    for i, (x0, x1, y0, y1) in enumerate(footprints()):
        c = HSC.model_axes((0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.0))
        out.append(HSC.game_object("Footprint %d" % (i + 1), components=[HSC.comp(
            "FoliageExclusion", box=True, size=[round(x1 - x0, 3), round(y1 - y0, 3)], offset=[round(c[0], 3), round(c[2], 3)],
            falloff=0.3, foliage=True, grass=True)]))
    return out


def probes():
    out = []
    for name, x, y, z, sx, sy, sz, light, tint, fade in PROBES:
        c = HSC.model_axes((x, y, z))
        out.append(HSC.game_object(name + " light", components=[HSC.comp(
            "AmbientProbe", size=[sx, sz, sy], offset=[round(v, 3) for v in c], intensity=light, tint=list(tint), fade=fade)]))
    return out


def outpost(assets):
    models = [HSC.game_object(m.replace("_", " ").capitalize(), components=[HSC.comp(
        "ModelInstance", path="models/militia/%s.gltf" % m, staticColliders=solid)])
              for m, solid in MODELS if os.path.exists(os.path.join(assets, "models", "militia", m + ".gltf"))]
    hills = [HSC.game_object("Hills", components=[HSC.comp("ModelInstance", path="models/homestead/hills.gltf", staticColliders=False)])]
    return HSC.game_object("Outpost", (HSC.SITE_X, HSC.GROUND, HSC.SITE_Z), HSC.quat_y(HSC.YAW),
                           children=models + hills + probes() + exclusions()), len(models)


def jeep(assets):
    """The patrol vehicle (an instance of the jeep prefab), parked where the look-dev has it: dropped
    from a little above the yard, so its springs settle it."""
    if not all(os.path.exists(os.path.join(assets, "models", "militia", m + ".gltf")) for m in ("jeep_body", "jeep_wheel")):
        return None
    j, v = M.JEEP, JEEP
    a = math.radians(j.yaw_deg)
    at = HSC.to_world((j.centre[0], j.centre[1], 0.0))
    ahead = HSC.to_world((j.centre[0] + math.cos(a), j.centre[1] + math.sin(a), 0.0))
    d = (ahead[0] - at[0], ahead[2] - at[2])
    yaw = math.atan2(-d[0], -d[1])                         # its front (-z) along the layout's heading
    return {"id": HSC.new_id(), "prefab": PREFAB, "position": [round(at[0], 3), round(at[1] + v["drop"], 3), round(at[2], 3)],
            "rotation": HSC.quat_y(yaw), "scale": [1, 1, 1]}


def jeep_prefab():
    """The drivable jeep at the origin, as ``prefabs/militia/jeep.prefab`` holds it."""
    v = JEEP
    sag = 9.81 / (2.0 * math.pi * v["frequency"]) ** 2     # the springs' rest below full extension
    top = v["wheel_y"] + 0.05 + v["travel"] - sag          # (ve::Vehicle: 0.05 m above the travel)
    wheel = HSC.comp("ModelInstance", path="models/militia/jeep_wheel.gltf", staticColliders=False)
    wheels = []
    for name, x, z in (("WheelFL", -1, -1), ("WheelFR", 1, -1), ("WheelRL", -1, 1), ("WheelRR", 1, 1)):
        tyre = HSC.game_object("Tyre", rotation=HSC.quat_y(math.pi) if x < 0 else (0.0, 0.0, 0.0, 1.0), components=[wheel])
        wheels.append(HSC.game_object(name, (x * v["half_track"], v["wheel_y"], z * v["axle"]), children=[tyre]))
    body = HSC.game_object("Jeep body", components=[HSC.comp("ModelInstance", path="models/militia/jeep_body.gltf",
                                                             staticColliders=False)])
    return HSC.game_object("Jeep", components=[
        HSC.comp("Rigidbody", type=2, shape=1, shapeSize=list(v["box"]), shapeOffset=list(v["box_at"]), mass=v["mass"],
                 centerOfMassOffset=list(v["centre_of_mass"]), friction=0.6, surface="Metal"),
        HSC.comp("Vehicle", frontAxle=-v["axle"], rearAxle=v["axle"], halfTrack=v["half_track"], wheelHeight=round(top, 3),
                 wheelRadius=v["radius"], wheelWidth=v["width"], suspensionTravel=v["travel"],
                 suspensionFrequency=v["frequency"], maxSteerAngle=32.0, frontDrive=True, rearDrive=True,
                 antiRollStiffness=v["anti_roll"],
                 maxEngineTorque=420.0, maxRpm=5200.0),
        HSC.comp("DriveSeat", exitOffset=[1.6, 0.0, -0.2], cameraTarget=[0.0, 1.3, 0.0], cameraDistance=6.0,
                 cameraHeight=1.4, reach=3.5)], children=[body] + wheels)


def world(showcase, report, cover, ground):
    """The homestead's world without the house's own yard: its cover, stamps and paths go."""
    objects = HSC.world(showcase, report, cover, {}, ground)
    objects = [o for o in objects if o.get("type") != "TerrainSpline" and o.get("name") != "Yard cover"]
    site = [(x0 - 3, x1 + 3, y0 - 3, y1 + 3) for x0, x1, y0, y1 in [(-17.5, 17.0, -6.5, 13.5)]]
    for o in objects:
        if o["name"] == "Terrain":
            o["children"] = yard()
        elif o["name"] == "Foliage":
            for c in o.get("components", []):
                if c["type"] == "FoliageEdits":            # the house's hand-placed cover goes; trees off the site
                    keep = []
                    for e in c["fields"]["added"]:
                        if e["layer"] != HSC.ACACIA_LAYER:
                            continue
                        lx, ly = _to_layout(e["x"], e["z"])
                        if not any(x0 < lx < x1 and y0 < ly < y1 for x0, x1, y0, y1 in site):
                            keep.append(e)
                    c["fields"]["added"] = keep
    return objects + splines()


def _to_layout(wx, wz):
    """A world point (x, z) back in layout x, y (the inverse of homestead/game_scene.to_world on the ground)."""
    dx, dz = wx - HSC.SITE_X, wz - HSC.SITE_Z
    c, s = math.cos(HSC.YAW), math.sin(HSC.YAW)
    mx, mz = dx * c - dz * s, dx * s + dz * c
    return mx, -mz


def view(cam):
    return HSC.view(SimpleNamespace(pos=cam.pos, aim=cam.aim, focal_mm=cam.focal_mm, sensor_mm=36.0, resolution=(1280, 720)))


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=HSC.SOURCE_ASSETS, help="assets folder with models/militia; the scene is written into it")
    ap.add_argument("--out", metavar="FILE", help="write the scene here instead of the assets folder's scenes/")
    args = ap.parse_args(argv)

    def load(*parts):
        path = os.path.join(args.assets, *parts)
        if not os.path.isfile(path):
            path = os.path.join(HSC.SOURCE_ASSETS, *parts)
        if parts[0] == "scenes":
            return load_scene(path)
        with open(path) as f:
            return json.load(f)
    showcase = load("scenes", "showcase.json")
    objects = world(showcase, load("models", "homestead", "trees.json"), load("models", "homestead", "cover.json"),
                    load("textures", "homestead", "ground.json"))
    site, count = outpost(args.assets)
    objects.append(site)
    if (vehicle := jeep(args.assets)) is not None:
        objects.append(vehicle)
    feet, yaw, pitch, fov = view(M.CAMERAS["hero"])
    objects.append({"id": HSC.new_id(), "type": "PlayerStart", "name": "PlayerStart", "active": True,
                    "position": [round(v, 3) for v in feet], "rotation": HSC.quat_y(math.radians(yaw)), "scale": [1, 1, 1]})
    prefab = os.path.join(args.assets, PREFAB)
    os.makedirs(os.path.dirname(prefab), exist_ok=True)
    with open(prefab, "w") as f:
        json.dump({"version": 2, "object": jeep_prefab()}, f, indent=1)
        f.write("\n")
    objects += potholes()  # (after the prefab: new ids, the prefab's stay as they were)
    objects += road_sign(args.assets)
    objects += garrison()
    path = args.out or os.path.join(args.assets, "scenes", SCENE)
    save_scene(path, {"version": showcase["version"], "objects": objects}, indent=1)
    print("%s: %d outpost models, sun at %.2f h, turned %.1f degrees" % (os.path.normpath(path), count, HSC.TIME_OF_DAY, math.degrees(HSC.YAW)))
    for name in M.CAMERAS:
        feet, yaw, pitch, fov = view(M.CAMERAS[name])
        print("%-10s --scene scenes/%s SAVANNA_POSE=%.2f,%.2f,%.2f,%.1f,%.1f SAVANNA_FOV=%.1f"
              % (name, os.path.basename(path), *feet, yaw, pitch, fov))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
