"""
The showcase scene: sandbox/assets/scenes/showcase.json, a desert waystation
in late afternoon light, dressed with photoscanned props, rocks and plants
(make_assets.py), on photographed ground (make_ground.py), around the outpost
kit's buildings (tools/blender/outpost_kit).

    python3 tools/blender/showcase/make_scene.py
    ./veplayer ../../sandbox --scene scenes/showcase.json        (from build-vs/veditor)

Everything the scene needs is in the file: its own terrain (one sandy plain
with stonier patches, a hard-packed yard, a gravel road), scattered stones
and scrub (Foliage layers of scanned models), sun and sky (DayNightCycle held
at 17:06), lamps, and a SceneLook (sandbox/src/Props.hpp) that sets fog, haze,
bloom and grading and leaves out the game's HUD and pickups.

Positions are metres, x east and z south; yaw is degrees about the vertical,
0 = a kit building's front faces south (+z). Jitters are seeded: the same
file every run.
"""
import json
import math
import os
import random
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from convert_biomes import save_scene  # noqa: E402  (biomes and plants are files of their own)

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
GROUND = 8.0  # the yard's height
TEX = "textures/showcase/"

rng = random.Random(1726)
next_id = [0]


def new_id():
    next_id[0] += 1
    return f"5c0ca5e00000{next_id[0]:04x}"


def quat(yaw=0.0, pitch=0.0, roll=0.0):
    """Yaw about Y, then pitch about X, then roll about Z (degrees) as x, y, z, w."""
    def axis(ax, deg):
        a = math.radians(deg) / 2
        q = [0.0, 0.0, 0.0, math.cos(a)]
        q[ax] = math.sin(a)
        return q

    def mul(a, b):
        ax, ay, az, aw = a
        bx, by, bz, bw = b
        return [aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx, aw * bz + ax * by - ay * bx + az * bw,
                aw * bw - ax * bx - ay * by - az * bz]

    q = mul(mul(axis(1, yaw), axis(0, pitch)), axis(2, roll))
    return [round(v, 6) for v in q]


def obj(name, x, y, z, rotation=None, scale=1.0, **extra):
    o = {"id": new_id(), "type": "GameObject", "name": name, "active": True, "position": [round(x, 3), round(y, 3), round(z, 3)],
         "rotation": rotation or [0, 0, 0, 1], "scale": [scale, scale, scale]}
    o.update(extra)
    return o


def comp(kind, **fields):
    return {"type": kind, "enabled": True, "fields": fields}


kit, scans = [], []
# Scans that hold several plants / rocks: make_assets.py writes one model per variant.
VARIANTS = {
    "namaqualand_stones_01": "abcde", "namaqualand_rocks_01": "abcd", "namaqualand_boulders_01": "ab", "wild_rooibos_bush": "ace",
    "searsia_lucida": "adf", "didelta_spinosa": ("large", "medium", "small"), "leipoldtia_schultzei": ("large", "medium", "small"),
    "cheiridopsis_succulent": "aceg", "flower_gazania": "aceg", "old_military_crate": "ab", "acacia": "abc",
}


def build(name, x, z, yaw=0.0, y=0.0):
    """A building or prop of the outpost kit."""
    kit.append({"id": new_id(), "prefab": f"prefabs/outpost/{name}.prefab", "position": [round(x, 3), round(GROUND + y, 3), round(z, 3)],
                "rotation": quat(yaw), "scale": [1, 1, 1]})


def put(name, x, z, yaw=None, y=0.0, scale=1.0, pitch=0.0, roll=0.0):
    """A scanned model; yaw None = any way round."""
    if yaw is None:
        yaw = rng.uniform(0, 360)
    if name in VARIANTS:
        name = f"{name}_{rng.choice(VARIANTS[name])}"
    scans.append({"id": new_id(), "prefab": f"prefabs/showcase/{name}.prefab", "position": [round(x, 3), round(GROUND + y, 3), round(z, 3)],
                  "rotation": quat(yaw, pitch, roll), "scale": [scale, scale, scale]})


def ground(name, size, relief=0.05, **more):
    m = {"albedo": f"{TEX}{name}_albedo.jpg", "normal": f"{TEX}{name}_normal.jpg", "roughness": f"{TEX}{name}_roughness.jpg",
         "ao": f"{TEX}{name}_ao.jpg", "height": f"{TEX}{name}_height.jpg", "heightScale": relief, "size": size, "tint": [1, 1, 1], "normalStrength": 1.0, "biomeColor": 0.0}
    m.update(more)
    return m


# =============================================================================
# The settlement
# =============================================================================
# The road runs west-east at z = 9; the buildings stand north of it around a yard.
build("garage", 5.0, -7.5, 2)             # the garage: bay and canopy to the yard, a lean-to on its east side
build("trading_store", -10.5, -8.5, -5)   # the trading store: veranda and steps to the yard
build("shack_long", 17.8, -5.4, -8)       # the house
build("shack_small", -22.0, 4.0, 100)     # store
build("stall", 15.5, 1.5, -24)            # roadside counter
build("shelter", -3.0, 3.6, 4)            # shade over the table
build("watchtower", 23.0, -12.0, -30)
build("water_tank", -17.8, -8.6, 10)
for x in (-34.0, -2.0, 30.0):
    build("utility_pole", x, 5.4, 90)
build("signpost", 21.5, 5.6, -70)
for i, x in enumerate((-25.5, -22.5, -19.5, -16.5, -10.5, -7.5, -4.5, -1.5, 1.5, 4.5, 7.5, 10.5)):
    build("fence_tin", x, -13.4 + 0.25 * math.sin(i * 1.7), 180 + rng.uniform(-3, 3))
for x in (13.6, 16.6):
    build("fence_reed", x, -13.2, 180)
build("sandbag_wall", 26.0, 5.2, 80)
build("sandbag_low", 27.2, 12.6, 95)
build("sandbag_corner", -27.0, 5.0, 200)
build("tyre_stack", 9.6, 4.6, 30)
build("crate_stack", -19.6, 1.9, 15)

# --- The yard, in front of the workshop -------------------------------------------
put("Barrel_01", 7.3, -0.6, 20)
put("Barrel_02", 8.05, -0.75, 140)
put("barrel_03", 7.65, 0.05, 250)
put("Barrel_01", 8.9, 0.3, 75)
put("metal_jerrycan", 6.5, 0.55, 30)
put("metal_jerrycan", 6.15, 0.75, 55)
put("plastic_jerrycan", 6.75, 1.0, 200)
put("portable_generator", 8.4, -3.5, 185)
put("propane_tank", 5.5, -3.8, 40)
put("small_lpg_tank", 5.95, -3.75, 130)
put("old_military_compressor", 10.4, -1.5, 100)
put("hand_truck", 9.9, 1.6, 215)
put("old_tyre", 2.3, 1.9, 0, y=0.08, pitch=90)
put("old_tyre", 2.45, 1.95, 40, y=0.24, pitch=90)
put("old_tyre", 1.55, 2.7, 70, y=0.08, pitch=90)
put("rusted_wheel_rim_01", 3.2, 2.6, 15, y=0.075, pitch=90)
put("wooden_crate_02", 5.6, 2.4, 12)
put("wooden_crate_01", 5.55, 2.35, 30, y=0.46)
put("oil_tin", 5.9, 2.5, 80, y=0.46)
put("cardboard_box_01", 6.6, 3.0, 25)
# Inside the workshop.
put("steel_frame_shelves_01", 5.75, -10.2, 0)
put("metal_tool_chest", 1.6, -10.15, 0)
put("metal_toolbox", 3.9, -10.2, 20, y=0.95)
put("wooden_stool_01", 3.4, -9.3, 50)
put("plastic_crate_03", 8.3, -5.2, 80)
put("plastic_crate_03", 8.25, -5.25, 100, y=0.27)
put("wooden_ladder", 1.75, -6.2, 90)
put("caged_hanging_light", 5.2, -7.6, 0, y=3.45)
put("security_light", 5.75, -4.27, 0, y=2.9)

# --- Under the shelter: a table in the shade ------------------------------------------
put("WoodenTable_03", -3.0, 3.6, 4)
put("plastic_monobloc_chair_01", -3.2, 2.75, 190)
put("plastic_monobloc_chair_01", -2.5, 4.5, 20)
put("plastic_monobloc_chair_01", -4.3, 3.8, 100)
put("ammo_box", -3.3, 3.55, 40, y=0.83)
put("oil_tin", -2.65, 3.7, 0, y=0.83)
put("barrel_stove", -0.4, 5.6, 200)
put("wooden_bucket_01", -1.2, 5.1, 0)

# --- By the house and the store --------------------------------------------------------
put("old_military_crate", -14.4, -2.3, 8)
put("wooden_military_crate", -15.3, -1.5, 100)
put("wooden_crate_01", -6.3, -2.9, 100)
put("industrial_pastic_container", -17.1, -6.3, 30)
put("wooden_bucket_01", -16.4, -10.5, 0)
put("plastic_jerrycan", -16.5, -7.2, 60)
put("utility_box_01", -2.0, 5.15, 0)
put("covered_car", 3.3, -7.4, 3)   # in the garage bay
put("cardboard_box_01", 15.2, 1.6, 60, y=0.0)
put("Barrel_02", 17.3, 2.2, 0)
# The road's checkpoints.
put("concrete_road_barrier", 25.4, 6.4, 84)
put("concrete_road_barrier", 26.6, 11.6, 97)
put("concrete_road_barrier", -27.6, 11.9, 88)
put("concrete_road_barrier", -28.6, 6.2, 99)

# --- Rocks and plants placed by hand around the yard -------------------------------------
put("acacia_b", -7.4, 7.4, 40)
put("acacia_c", 21.5, -9.5, 200)
put("acacia_a", -25.0, -18.0, 170)
put("acacia_a", 9.0, 19.5, 80, scale=0.9)
put("namaqualand_boulder_04", 12.8, 6.0, 70, y=-0.12)
put("namaqualand_boulder_05", 11.2, 6.9, 200, y=-0.03)
put("namaqualand_boulder_06", 13.9, 7.3, 10, y=-0.04)
put("namaqualand_boulder_03", -27.5, -9.5, 120, y=-0.2, scale=1.4)
put("namaqualand_boulder_02", 20.5, 15.0, 30, y=-0.1, scale=1.3)
put("namaqualand_boulder_04", -12.5, 16.5, 250, y=-0.2, scale=1.5)
put("namaqualand_boulder_05", -11.0, 14.8, 90, y=-0.05, scale=1.3)
put("namaqualand_boulders_01", 3.0, 6.6)
put("namaqualand_boulders_01", -8.4, -2.4)
put("namaqualand_rocks_01", 8.2, 6.5)
put("namaqualand_rocks_01", -17.4, 6.0)
put("namaqualand_stones_01", 0.9, 3.9)
put("namaqualand_stones_01", 10.6, 2.9)
put("namaqualand_stones_01", -9.9, 1.2)
# A broken ridge of granite behind the settlement and across the road.
put("namaqualand_cliff_02", -6.0, -33.0, 8, y=-0.6, scale=1.7)
put("namaqualand_cliff_02", 27.0, -30.0, 205, y=-0.8, scale=1.5)
put("namaqualand_cliff_01", -36.0, -22.0, 60, y=-0.6, scale=1.9)
put("namaqualand_cliff_01", 41.0, -13.0, 250, y=-0.5, scale=1.6)
# Scrub against the walls and fences.
for (name, x, z, s) in (("leipoldtia_schultzei", -13.6, -3.4, 1.0), ("leipoldtia_schultzei", 7.6, -7.0, 1.2), ("cheiridopsis_succulent", -22.4, 0.9, 1.0),
                        ("wild_rooibos_bush", 1.2, -7.0, 1.1), ("wild_rooibos_bush", -5.4, -8.6, 1.0), ("cheiridopsis_succulent", 17.6, 4.6, 0.9),
                        ("didelta_spinosa", -31.0, -3.0, 1.0), ("didelta_spinosa", 31.0, -5.0, 0.9), ("searsia_lucida", -20.0, -19.0, 1.0),
                        ("searsia_lucida", 33.0, 17.0, 1.1), ("wild_rooibos_bush", 14.0, -11.6, 1.2), ("flower_gazania", -7.6, 7.4, 1.0),
                        ("flower_gazania", 4.6, 6.9, 1.0), ("leipoldtia_schultzei", -24.2, 4.6, 1.1)):
    put(name, x, z, scale=s)

# =============================================================================
# Lamps
# =============================================================================
lights = [
    obj("Stove fire", -0.4, GROUND + 0.75, 5.6, components=[comp("PointLight", color=[1.0, 0.52, 0.2], intensity=9.0, range=7.0, castShadows=True,
                                                                   sourceRadius=0.15)]),
    obj("Workshop lamp", 5.2, GROUND + 2.65, -7.6, components=[comp("PointLight", color=[1.0, 0.78, 0.5], intensity=10.0, range=8.5, castShadows=True,
                                                                     sourceRadius=0.06)]),
    obj("Yard lamp", 5.75, GROUND + 2.85, -4.1, rotation=quat(0, -62), components=[comp("SpotLight", color=[1.0, 0.86, 0.66], intensity=30.0, range=12.0,
                                                                                         innerAngle=24.0, outerAngle=44.0, castShadows=True)]),
    obj("Store lamp", -11.6, GROUND + 2.85, -8.4, components=[comp("PointLight", color=[1.0, 0.8, 0.55], intensity=7.0, range=7.5, castShadows=False,
                                                                 sourceRadius=0.06)]),
]

# =============================================================================
# The world
# =============================================================================
SAND, STONY, YARD, ROAD = ([0.42, 0.36, 0.2], [0.4, 0.24, 0.16], [0.42, 0.25, 0.15], [0.48, 0.3, 0.18])
terrain = {
    "id": new_id(), "type": "Terrain", "name": "Terrain", "active": True, "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1],
    "fields": {
        "seed": 9, "size": 1024.0, "cellSize": 1.0, "baseHeight": 9.0, "noiseFrequency": 0.004, "noiseAmplitude": 4.5, "noiseOctaves": 4,
        "waves": [1.5, 0.011, 0.017], "waterLevel": -50.0,
        "borderStart": 380.0, "borderEnd": 510.0, "borderHeight": 45.0, "borderNoise": 30.0, "borderRockStart": 380.0, "borderRockEnd": 480.0,
        "steepStart": 0.22, "steepEnd": 0.42, "brightnessVariation": 0.12, "detailTexture": "textures/ground_detail.png",
        "biomes": [
            {"name": "Plain", "color": SAND, "color2": SAND, "material": ground("dry_grass", 2.51, 0.03, tint=[1.45, 1.25, 0.85])},
            {"name": "Stony", "color": STONY, "color2": STONY, "coverage": 0.3, "coverageFrequency": 0.017, "coverageSeed": 5,
             "material": ground("laterite", 2.0, 0.05, tint=[0.9, 0.93, 0.95])},
            {"name": "Yard", "color": YARD, "color2": YARD, "coverage": 0.0, "material": ground("red_earth", 1.8, 0.05, tint=[0.8, 0.9, 0.95])},
            {"name": "Road", "color": ROAD, "color2": ROAD, "coverage": 0.0, "material": ground("dirt_road", 1.8, 0.04, tint=[0.88, 0.92, 0.94])},
        ],
        "rockMaterial": ground("rock_face", 4.0, 0.0),
    },
    "children": [
        obj("Yard", 0, GROUND, 0, components=[
            comp("TerrainStamp", mode=0, radius=58, falloff=75, noiseAmplitude=0.0, biome="Yard", biomeRadius=19, biomeFalloff=13, biomeStrength=0.9),
            comp("FoliageExclusion", radius=20, falloff=5, foliage=True, grass=True)]),
        obj("Ridge north", -40, 0, -150, components=[comp("TerrainStamp", mode=1, radius=40, falloff=120, height=20.0, exponent=1.6, ridgeAmount=0.5)]),
        obj("Ridge east", 170, 0, -60, components=[comp("TerrainStamp", mode=1, radius=30, falloff=110, height=15.0, exponent=1.8, ridgeAmount=0.6)]),
    ],
}

road = {
    "id": new_id(), "type": "TerrainSpline", "name": "Road", "active": True, "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1],
    # A two-track: ruts worn into the plain, the painted Road biome a faint band under them.
    "fields": {"width": 4.2, "falloff": 7.0, "smoothing": 30.0, "biome": "Road", "biomeStrength": 0.7, "biomeFalloff": 2.5,
               "material": "materials/showcase_road.material", "uvLength": 2.0, "tracks": 2, "trackSpacing": 1.75, "trackWidth": 0.55,
               "trackDepth": 0.06, "trackEdgeNoise": 0.16},
    "components": [
        comp("Spline", closed=False, points=[[x, 0, z, 0] for (x, z) in ((-260, 34), (-170, 20), (-95, 10), (-40, 9), (0, 9), (40, 9), (95, 6),
                                                                          (170, -8), (260, -30))]),
        comp("FoliageExclusion", spline=True, tracks=True, width=4.6, falloff=0.6, foliage=True, grass=True),
    ],
}


def scatter(name, mesh, seed, spacing, probability, scale, **more):
    meshes = [f"{mesh}_{v}" for v in VARIANTS[mesh]] if mesh in VARIANTS else [mesh]
    fields = {"mesh": "; ".join(f"models/showcase/{m}.gltf" for m in meshes), "spacing": spacing, "probability": probability, "minScale": scale[0], "maxScale": scale[1],
              "jitter": 1.0, "tint": 0.06, "sink": 0.02, "alignToNormal": 0.6, "seed": seed, "biomes": "*:1", "maxSlope": 0.3,
              "viewDistance": 140, "shadowDistance": 60, "maxInstances": 5000, "colliderDistance": 0}
    fields.update(more)
    return obj(name, 0, 0, 0, components=[comp("FoliageType", **fields)])


foliage = {
    "id": new_id(), "type": "Foliage", "name": "Foliage", "active": True, "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1],
    "fields": {"edgeMargin": 20, "colliderFocus": "Player", "preload": True},
    "children": [
        scatter("Stones", "namaqualand_stones_01", 11, 3.2, 0.5, (0.7, 1.8), alignToNormal=1.0, viewDistance=60, shadowDistance=20,
                biomes="*:0.3, Stony:1, Yard:0.6"),
        scatter("Rocks", "namaqualand_rocks_01", 12, 4.5, 0.5, (0.7, 2.0), alignToNormal=1.0, viewDistance=90, shadowDistance=30,
                biomes="*:0.3, Stony:1"),
        scatter("Small boulders", "namaqualand_boulders_01", 13, 9.0, 0.5, (0.8, 2.4), viewDistance=140, biomes="*:0.3, Stony:1"),
        scatter("Boulders a", "namaqualand_boulder_05", 14, 30.0, 0.45, (0.8, 2.0), sink=0.06, viewDistance=260, shadowDistance=120),
        scatter("Boulders b", "namaqualand_boulder_06", 15, 36.0, 0.45, (1.0, 2.6), sink=0.06, viewDistance=260, shadowDistance=120),
        scatter("Big boulders", "namaqualand_boulder_04", 16, 60.0, 0.5, (0.9, 2.0), sink=0.15, viewDistance=420, shadowDistance=160,
                clusterFrequency=0.01, clusterCoverage=0.5, maxSlope=0.5),
        # Kopjes: piles of house-sized boulders (closed scans: the cliff scans are one-sided faces).
        scatter("Kopjes", "namaqualand_boulder_03", 18, 16.0, 0.6, (3.0, 6.5), sink=0.35, alignToNormal=0.1, viewDistance=900, shadowDistance=220,
                maxSlope=0.6, clusterFrequency=0.007, clusterCoverage=0.16, colliderDistance=80),
        scatter("Kopje boulders", "namaqualand_boulder_04", 19, 9.0, 0.5, (1.5, 3.5), sink=0.3, alignToNormal=0.3, viewDistance=700,
                shadowDistance=200, maxSlope=0.6, clusterFrequency=0.007, clusterCoverage=0.2, colliderDistance=80),
        # Bush: thickets of dry-country shrubs, thinning out into the open grass.
        scatter("Bushes", "searsia_lucida", 25, 13.0, 0.5, (0.9, 1.9), viewDistance=420, shadowDistance=120, alignToNormal=0.0,
                clusterFrequency=0.012, clusterCoverage=0.45),
        scatter("Shrubs", "didelta_spinosa", 24, 21.0, 0.5, (0.7, 1.3), viewDistance=260, shadowDistance=80, clusterFrequency=0.02,
                clusterCoverage=0.5),
        # Umbrella thorns, standing apart with the odd grove (tools/blender/showcase/make_acacia.py).
        scatter("Acacias", "acacia", 27, 44.0, 0.55, (0.85, 1.35), viewDistance=1100, shadowDistance=260, alignToNormal=0.0, sink=0.05,
                maxSlope=0.25, tint=0.1, colliderDistance=60, clusterFrequency=0.006, clusterCoverage=0.7),
    ],
}

def grass(name, seed, **fields):
    base = {"biomes": "Plain:1, Stony:0.35, Yard:-3, Road:-1.5", "biomeThreshold": 0.0, "maxSlope": 0.4, "patchFrequency": 0.03,
            "patchContrast": 1.6, "patchOffset": -0.25, "colorFrequency": 0.02, "heightFrequency": 0.06, "heightVariation": 0.45,
            "colorA": [0.43, 0.33, 0.15], "colorB": [0.33, 0.28, 0.14], "bladeWidth": 0.014, "bladeCurve": 0.4, "maxTilt": 0.35, "seed": seed,
            "fragmentShader": "grass.frag", "castShadows": True, "shadowDistance": 30}
    base.update(fields)
    return {"id": new_id(), "type": "GrassLayer", "name": name, "active": True, "position": [0, 0, 0], "rotation": [0, 0, 0, 1],
            "scale": [1, 1, 1], "fields": base}


scene = {"version": 1, "objects": [
    grass("Savanna grass", 3, spacing=0.36, bladesPerClump=10, clumpRadius=0.3, minHeight=0.45, maxHeight=1.05, radius=160.0, fadeStart=45.0,
          farDensity=0.5),
    # Undergrowth: short, dense, a little greener; it fills the ground between the tall clumps.
    grass("Short grass", 6, spacing=0.3, bladesPerClump=8, clumpRadius=0.26, minHeight=0.12, maxHeight=0.32, radius=60.0, fadeStart=25.0,
          farDensity=0.3, colorA=[0.36, 0.29, 0.1], colorB=[0.27, 0.27, 0.11], bladeSegments=2, castShadows=False),
    grass("Tall grass", 4, spacing=1.1, bladesPerClump=14, clumpRadius=0.25, minHeight=0.9, maxHeight=1.5, patchFrequency=0.03,
          patchContrast=3.0, patchOffset=1.1, colorA=[0.46, 0.34, 0.11], colorB=[0.38, 0.3, 0.1], radius=130.0, fadeStart=40.0, farDensity=0.5),
    terrain,
    {"id": new_id(), "type": "Weather", "name": "Weather", "active": True, "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1],
     "fields": {"startWeather": 0, "windSound": "audio/wind_loop.wav"}},
    {"id": new_id(), "type": "DayNightCycle", "name": "DayNight", "active": True, "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1],
     "fields": {"timeOfDay": 17.1, "dayLengthMinutes": 600.0, "timeKeys": True}},
    {"id": new_id(), "type": "SceneLook", "name": "SceneLook", "active": True, "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1],
     "fields": {"gameProps": False, "hud": False, "fogDensity": 0.0026, "fogHeightFalloff": 0.05, "fogBaseHeight": GROUND, "sunShafts": 1.2,
                "haze": 1.6, "bloom": 0.1, "grading": True, "tonemapper": 8, "viewLut": "", "exposureEV": 0.42, "contrast": 1.0, "saturation": 1.05,
                "vibrance": 0.0, "temperature": -3.0, "clouds": True, "cloudScale": 5200.0, "cloudDetail": 0.62, "depthOfField": False, "aperture": 1.2, "giIntensity": 1.2}},
    foliage,
    road,
    obj("Waystation", 0, 0, 0, children=kit),
    obj("Dressing", 0, 0, 0, children=scans),
    obj("Lamps", 0, 0, 0, children=lights),
    {"id": new_id(), "type": "PlayerStart", "name": "PlayerStart", "active": True, "position": [-11.0, GROUND, 13.0],
     "rotation": quat(-48), "scale": [1, 1, 1]},
]}

with open(os.path.join(ASSETS, "materials", "showcase_road.material"), "w") as f:
    json.dump({"version": 1, "mode": "Ground", "albedo": f"{TEX}dirt_road_albedo.jpg", "normal": f"{TEX}dirt_road_normal.jpg",
               "occlusion": f"{TEX}dirt_road_ao.jpg", "baseColor": [0.8, 0.76, 0.72, 1.0], "roughness": 0.95, "metallic": 0.0,
               "normalStrength": 1.0, "vertexColorWeight": 1.0, "receiveDecals": True, "uvScale": [0.5, 1.0]}, f, indent=2)
    f.write("\n")
path = os.path.join(ASSETS, "scenes", "showcase.json")
save_scene(path, scene, indent=1)
print(f"{os.path.normpath(path)}: {len(kit)} kit pieces, {len(scans)} scanned models, {len(foliage['children'])} scatter layers, {len(lights)} lamps")
