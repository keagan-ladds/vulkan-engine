"""Where things stand in the main menu's scene (metres, the game's axes: +X right, +Y up, the camera looks along -Z).

The picture: a man on a hill at sunset, his camp on the left, below him the homestead by a winding river, a granite
mountain in the middle of the horizon and the sun going down right of it.
"""
import math

TERRAIN_SIZE = 1536.0
HEIGHT_RANGE = (-20.0, 60.0)

VALLEY = 10.0                       # height of the plain
SWELLS = 11.0                       # how high the ground rolls away from the hill
RIVER_LEVEL = 7.6                   # and about that of the water
CAMP_LEVEL = 22.0                   # the ground the man stands on
EYE = (0.0, CAMP_LEVEL + 1.45, 600.0)
FOV, PITCH = 36.0, -2.9             # degrees; the horizon lies over the middle


def seen(angle, distance):
    """The point ``angle`` degrees right of straight ahead, ``distance`` metres from the camera: (x, z)."""
    a = math.radians(angle)
    return EYE[0] + distance * math.sin(a), EYE[2] - distance * math.cos(a)


MAN = (seen(-14.0, 5.8)[0], CAMP_LEVEL, seen(-14.0, 5.8)[1])
MAN_YAW = -8.0                      # he looks into the picture, a little to the right
HOUSE = (seen(15.5, 57.0)[0], 12.0, seen(15.5, 57.0)[1])
HOUSE_YAW = -38.0                   # its deck looks at the camera and to the left

HILL = (-9.0, 598.0)                # the middle of the hill's top
HILL_FLAT, HILL_FOOT = 8.9, 37.0

SUN_AT = 23.5                       # degrees right of straight ahead
CLOUDS = (18220.0, 3900.0)          # metres the cloud layer is moved, for a gap in front of the sun

# The river from where it leaves the picture on the right: (degrees, metres, width)
RIVER = ((52, 118, 24), (38, 112, 24), (26, 104, 25), (15, 110, 24), (5, 120, 24), (-3, 132, 25), (-8, 152, 26), (-7, 180, 28), (0, 206, 28),
         (7, 236, 28), (10, 275, 28), (5, 322, 32), (-3, 366, 36), (-6, 425, 42), (1, 480, 50), (12, 520, 56), (22, 560, 62), (30, 640, 64), (33, 760, 64))


def river_points():
    return [seen(a, d) + (w,) for a, d, w in RIVER]


# The mountain: a grid of MOUNTAIN_SIZE metres, its middle this far away; peaks (x, z, height, half width).
MOUNTAIN_SIZE = 1500.0
MOUNTAIN_AT = seen(5.6, 2150.0)
MOUNTAIN_SCALE = 1.35
MOUNTAIN_PEAKS = ((-10, 0, 118, 205), (-105, 30, 78, 150), (80, 20, 92, 150), (165, 50, 66, 150), (240, 70, 42, 130), (-200, 40, 36, 140), (-45, -160, 80, 220))

RANGES_FROM, RANGES_TO, RANGES_TO_SIDE = 1130.0, 7600.0, 70.0
# Ranges one behind the other: (metres off, half depth, height, size of its summits, seed).
RANGES = ((1750.0, 230.0, 34.0, 380.0, 71), (2500.0, 300.0, 78.0, 560.0, 61), (3500.0, 380.0, 135.0, 760.0, 64), (4800.0, 480.0, 215.0, 1050.0, 62), (6500.0, 560.0, 330.0, 1500.0, 63))

# (degrees, metres, height)
TREES = ((-20.3, 44, 4.6), (28.3, 43, 6.3), (7.1, 74, 5.2), (10.4, 88, 6.5), (-2.4, 99, 3.5), (1.8, 95, 3.3), (5.7, 145, 5.0), (28.7, 226, 9.0), (24.5, 60, 4.0),
         (-6.0, 175, 7.0), (13.0, 200, 7.0), (18.0, 180, 6.0), (-1.0, 260, 8.0), (8.0, 330, 8.0), (24.0, 150, 6.0))
JEEP = (11.8, 49.0, 118.0)          # degrees, metres, yaw
SHED = (22.7, 47.0, -30.0)
SMOKE = (19.7, 66.0)
FENCES = {"Fence left": ((3.5, 58), (7.0, 50), (10.0, 45)), "Kraal front": ((16.7, 43.5), (21.0, 41.5), (27.0, 42)), "Kraal side": ((16.7, 43.5), (18.0, 50)),
          "Fence back": ((1.0, 64), (5.0, 70), (9.0, 76))}
CAMP_TREE = (-25.5, 13.5, 5.75)      # degrees, metres, height: it stands behind the lean-to, its long arm reaching into the picture
# name, model, degrees, metres, height over the ground, yaw, scale
CAMP = (("Lean-to", "menu/leanto", -24.8, 8.6, 0.0, 0.0, 1.0), ("Camp chair", "menu/camp_chair", -22.6, 8.9, 0.0, -35.0, 1.0),
        ("Boulder", "showcase/namaqualand_boulder_02", 6.0, 4.4, -0.55, 160.0, 1.35),
        ("Slab", "showcase/namaqualand_boulder_03", 14.0, 5.2, -0.95, 40.0, 0.7),
        ("Table", "showcase/WoodenTable_03", -28.6, 6.6, -0.02, 6.0, 0.74),
        ("Chest", "showcase/wooden_military_crate", -23.5, 6.0, 0.07, 8.0, 0.64),
        ("Gas bottle", "showcase/propane_tank", -19.6, 6.4, 0.01, 30.0, 0.66),
        ("Lantern", "interior/Lantern_01/Lantern_01", -26.3, 6.45, 0.615, 20.0, 1.0), ("Flame", "menu/lantern_flame", -26.3, 6.45, 0.70, 0.0, 1.0),
        ("Map", "menu/camp_map", -28.1, 6.55, 0.60, 14.0, 0.9), ("Flask", "interior/plastic_thermos/plastic_thermos", -29.3, 6.72, 0.595, 40.0, 0.85),
        ("Rope", "menu/rope_coil", -24.4, 5.95, 0.365, 25.0, 0.9), ("Bedroll", "menu/bedroll", -21.7, 7.4, 0.0, -28.0, 1.0),
        ("Ammunition", "showcase/ammo_box", -20.6, 5.75, 0.0, 62.0, 1.15), ("Bucket", "showcase/wooden_bucket_01", -21.4, 8.0, 0.0, -20.0, 0.75))
# Lights that help the evening, none with a shadow: name -> (x, height, z), colour, brightness, reach, size. Everything the
# camera sees of the camp and the yard is their shaded side; the fills are what the land behind the camera throws back.
LIGHTS = {"Camp fill": ((seen(12.0, 1.6)[0], CAMP_LEVEL + 2.3, seen(12.0, 1.6)[1]), (1.0, 0.70, 0.46), 4.5, 9.0, 0.8),
          "Edge light": ((seen(-6.8, 6.35)[0], CAMP_LEVEL + 1.45, seen(-6.8, 6.35)[1]), (1.0, 0.52, 0.20), 8.0, 2.4, 0.15),   # (along the sun's side of him)
          "Yard fill": ((seen(15.0, 30.0)[0], CAMP_LEVEL + 9.0, seen(15.0, 30.0)[1]), (1.0, 0.72, 0.48), 260.0, 70.0, 2.0)}
