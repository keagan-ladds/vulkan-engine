"""
Writes sandbox/assets/scenes/homestead.json: the construction kit
(make_kit.py) put to use.

    python3 tools/blender/construction_kit/make_scene.py     (after the showcase's make_scene.py)

  - A rural homestead built piece by piece on the 2 m grid: foundations,
    floors, corner piers, mud brick walls with a door and windows, plates,
    a corrugated roof with gables, a veranda with steps and railings.
  - The same house in plaster, timber boards and corrugated iron.
  - Every piece of the kit laid out in rows, by kind.

The land, sky and vegetation are the showcase scene's (scenes/showcase.json,
tools/blender/showcase/make_scene.py): its world objects are copied, its
buildings and dressing are not.

house() is the recipe: which piece goes on which cell or edge, turned which
way. Plan coordinates there are the kit's (x right, y back, front towards -y).
"""
import math
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
from convert_biomes import load_scene, save_scene  # noqa: E402  (biomes and plants are files of their own)

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
GROUND = 8.0
FOUND, H = 0.5, 2.5      # as make_kit.py
PLATE = H + 0.16         # what stands on the wall plates (roofs, gables) is this far above the floor
VERANDA = 2.0            # the veranda's plate
next_id = [0]


def new_id():
    next_id[0] += 1
    return f"c0457000{next_id[0]:08x}"


def quat(yaw):
    a = math.radians(yaw) / 2
    return [0.0, round(math.sin(a), 6), 0.0, round(math.cos(a), 6)]


def instance(prefab, x, y, z, yaw=0.0):
    return {"id": new_id(), "prefab": prefab, "position": [round(x, 3), round(y, 3), round(z, 3)], "rotation": quat(yaw), "scale": [1, 1, 1]}


def group(name, children):
    return {"id": new_id(), "type": "GameObject", "name": name, "active": True, "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1.0, 1.0, 1.0],
            "children": children}


def comp(kind, **fields):
    return {"type": kind, "enabled": True, "fields": fields}


class Site:
    """Places pieces given in a building's plan coordinates (x right, y back, z up from its floor)."""

    def __init__(self, x, z, yaw, floor=FOUND):
        self.x, self.z, self.yaw, self.floor = x, z, yaw, floor
        self.out = []

    def world(self, px, py, pz=0.0):
        a = math.radians(self.yaw)
        ex, ez = px, -py  # the engine's z runs towards the viewer: the plan's -y
        return (self.x + ex * math.cos(a) + ez * math.sin(a), GROUND + self.floor + pz, self.z - ex * math.sin(a) + ez * math.cos(a))

    def put(self, piece, px, py, pz=0.0, turn=0.0, folder="kit"):
        """`turn`: degrees counter-clockwise seen from above (0 = the piece's front towards the building's front)."""
        self.out.append(instance(f"prefabs/{folder}/{piece}.prefab", *self.world(px, py, pz), self.yaw + turn))


def house(name, x, z, yaw, nx, material, dressing=True):
    """A house nx cells wide and 3 deep, ridge along its width, a veranda across the front."""
    s = Site(x, z, yaw)
    ny = 3
    masonry = material in ("mud", "plaster")
    xs = [(i - (nx - 1) / 2) * 2 for i in range(nx)]
    ys = [(j - (ny - 1) / 2) * 2 for j in range(ny)]
    door_cell = nx // 2
    for cx in xs:
        for cy in ys:
            s.put("foundation", cx, cy)
            s.put("floor_wood", cx, cy)
    # Corners: masonry piers, or the posts of a frame.
    for i in range(nx + 1):
        for j in range(ny + 1):
            if i in (0, nx) or j in (0, ny):
                s.put(f"corner_{material}" if masonry else "post", (i - nx / 2) * 2, (j - ny / 2) * 2)

    def wall(kind, px, py, turn):
        s.put(f"wall_{kind}_{material}", px, py, 0.0, turn)
        s.put("beam", px, py, PLATE, turn)
        if kind == "door":
            s.put("door_wood", px, py, 0.0, turn)
        if kind == "window":
            s.put("window", px, py, 0.0, turn)
            if masonry:
                s.put("shutter", px, py, 0.0, turn)

    for i, cx in enumerate(xs):
        wall("door" if i == door_cell else "window", cx, -ny, 0)
        wall("window" if i == nx - 1 else "full", cx, ny, 180)
    for j, cy in enumerate(ys):
        wall("window" if j == 1 else "full", nx, cy, 90)
        wall("window" if j == 1 else "full", -nx, cy, -90)
    # The roof: a slope, the ridge, a slope; the gable walls under its ends.
    for cx in xs:
        s.put("roof_slope", cx, ys[0], PLATE)
        s.put("roof_gable", cx, ys[1], PLATE + 1.0)
        s.put("roof_slope_eave", cx, ys[2], PLATE, 180)
    for side, turn in ((nx, 90), (-nx, -90)):
        first, last = ("l", "r") if side > 0 else ("r", "l")
        s.put(f"gable_side_{first}_{material}", side, ys[0], PLATE, turn)
        s.put(f"gable_peak_tall_{material}", side, ys[1], PLATE, turn)
        s.put(f"gable_side_{last}_{material}", side, ys[2], PLATE, turn)
    # The veranda: a deck on its own posts, a lean-to roof tucked under the main one.
    vy = -ny - 1
    for i, cx in enumerate(xs):
        s.put("veranda_floor", cx, vy)
        s.put("roof_lean", cx, vy, VERANDA)
        s.put("beam", cx, vy - 1, VERANDA - 0.02)
        if i == door_cell:
            s.put("stairs", cx, vy - 1)
        else:
            s.put("railing", cx, vy - 1)
    for i in range(nx + 1):
        px = (i - nx / 2) * 2
        s.put("post_short", px, vy - 1)
        if i < nx:
            s.put("brace", px, vy - 1, VERANDA)
        if i > 0:
            s.put("brace", px, vy - 1, VERANDA, 180)
    for px, turn in ((nx, 90), (-nx, 90)):
        s.put("railing", px, vy, 0.0, turn)
        s.put("beam", px, vy, VERANDA - 0.02, turn)
    objects = [group(name, s.out)]
    # The room's own ambient light (it would otherwise be as bright as outdoors).
    wx, wy, wz = s.world(0, 0, 0)
    objects.append({"id": new_id(), "type": "GameObject", "name": f"{name}: room", "active": True, "position": [round(wx, 3), round(wy, 3), round(wz, 3)],
                    "rotation": quat(yaw), "scale": [1.0, 1.0, 1.0],
                    "components": [comp("AmbientProbe", size=[2 * nx - 0.3, H + 1.6, 2 * ny - 0.3], offset=[0.0, (H + 1.6) / 2, 0.0], intensity=0.42,
                                        fade=0.25, roofDrop=[1.5, 1.5])]})
    if dressing:
        d = Site(x, z, yaw, floor=0.0)
        d.put("water_tank", nx + 2.6, 1.5, 0.0, 10, "outpost")
        d.put("oil_drums", nx + 2.4, -1.6, 0.0, 30, "outpost")
        d.put("lamp", -nx - 1.6, -ny - 3.4)
        d.put("sign", nx + 1.2, -ny - 4.2, 0.0, -12)
        d.put("Barrel_01", -nx - 0.7, -ny + 0.6, 0.0, 40, "showcase")
        d.put("wooden_bucket_01", -nx - 1.2, -ny + 1.3, 0.0, 0, "showcase")
        d.put("wooden_crate_02", nx - 1.5, -ny - 2.6, 0.0, 15, "showcase")
        v = Site(x, z, yaw)
        v.put("WoodenTable_03", -nx + 1.4, vy + 0.1, 0.05, 90, "showcase")
        v.put("plastic_monobloc_chair_01", -nx + 0.6, vy - 0.3, 0.05, 250, "showcase")
        v.put("satellite_dish", nx - 0.9, 0.7, PLATE + 1.25, -20)
        objects.append(group(f"{name}: dressing", d.out + v.out))
        lx, ly, lz = d.world(-nx - 1.15, -ny - 3.4, 2.15)
        objects.append({"id": new_id(), "type": "GameObject", "name": f"{name}: lamp", "active": True, "position": [round(lx, 3), round(ly, 3), round(lz, 3)],
                        "rotation": [0, 0, 0, 1], "scale": [1.0, 1.0, 1.0],
                        "components": [comp("PointLight", color=[1.0, 0.7, 0.38], intensity=2.0, range=7.0, castShadows=True, sourceRadius=0.05)]})
    return objects


def fence_run(x0, z0, x1, z1, gate_at=None):
    """Fence panels from one point to another (engine x, z), a gate in place of panel `gate_at`."""
    out = []
    n = max(1, round(math.hypot(x1 - x0, z1 - z0) / 2))
    yaw = math.degrees(math.atan2(-(z1 - z0), x1 - x0))
    for i in range(n):
        t = (i + 0.5) / n
        out.append(instance(f"prefabs/kit/{'gate' if i == gate_at else 'fence'}.prefab", x0 + (x1 - x0) * t, GROUND, z0 + (z1 - z0) * t, yaw + 180))
    return out


def display(x, z):
    """Every piece, in rows by kind (as on the box of a construction set)."""
    with open(os.path.join(ASSETS, "models", "kit", "kit.json")) as f:
        names = list(json.load(f))
    rows = [
        ["foundation", "foundation_raised", "floor_tile", "floor_wood", "veranda_floor", "stairs", "railing"],
        ["post", "post_short", "beam", "brace", "lintel", "corner_mud", "corner_plaster"],
        [n for n in names if n.endswith("_mud") and not n.startswith("corner")],
        [n for n in names if n.endswith("_plaster") and not n.startswith("corner")],
        [n for n in names if n.endswith("_timber")],
        [n for n in names if n.endswith("_tin")],
        ["roof_flat", "roof_slope", "roof_slope_eave", "roof_lean", "roof_gable", "roof_hip"],
        ["door_wood", "door_metal", "window", "shutter", "fence", "gate", "lamp", "sign", "satellite_dish"],
    ]
    out = []
    for r, row in enumerate(rows):
        for c, name in enumerate(row):
            lift = FOUND if name.startswith(("foundation", "veranda", "stairs")) else 0.25 if name.startswith(("roof", "beam", "brace", "gable")) else 0.02
            if name.startswith("brace"):
                lift = 1.0
            out.append(instance(f"prefabs/kit/{name}.prefab", x + c * 3.0, GROUND + lift, z - r * 3.2, 0))
    return out, len(rows[2]) * 3.0, len(rows) * 3.2


def stamp(name, x, z, radius):
    return {"id": new_id(), "type": "GameObject", "name": name, "active": True, "position": [x, GROUND, z], "rotation": [0, 0, 0, 1], "scale": [1.0, 1.0, 1.0],
            "components": [comp("TerrainStamp", mode=0, radius=radius, falloff=radius * 0.6, noiseAmplitude=0.0, biome="Yard", biomeRadius=radius,
                                biomeFalloff=radius * 0.5, biomeStrength=0.9),
                           comp("FoliageExclusion", radius=radius + 1, falloff=4, foliage=True, grass=True)]}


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


def main():
    world = load_scene(os.path.join(ASSETS, "scenes", "showcase.json"))
    objects = [o for o in world["objects"] if o["name"] not in ("Waystation", "Dressing", "Lamps", "PlayerStart")]
    relook(objects, {"timeOfDay": 15.4, "haze": 1.1, "exposureEV": 0.1})   # mid afternoon: the kit in plain daylight

    objects += house("Homestead", 0.0, -4.0, 0.0, 3, "mud")
    objects += house("Plaster house", -15.0, -7.0, 22.0, 2, "plaster", dressing=False)
    objects += house("Timber house", 14.0, -8.0, -18.0, 2, "timber", dressing=False)
    objects += house("Iron house", 1.0, -21.0, 4.0, 2, "tin", dressing=False)
    pieces, width, depth = display(26.0, 4.0)
    objects.append(group("The pieces", pieces))
    yard = fence_run(-9.0, 6.6, 9.0, 6.6, gate_at=4) + fence_run(-9.0, 6.6, -9.0, 0.6) + fence_run(9.0, 6.6, 9.0, 0.6)
    yard.append(instance("prefabs/outpost/sandbag_wall.prefab", 11.5, GROUND, 7.5, 80))
    yard.append(instance("prefabs/outpost/watchtower.prefab", -22.0, GROUND, 4.0, 30))
    objects.append(group("Yard", yard))
    for o in objects:
        if o["name"] == "Terrain":
            o["children"].append(stamp("Display ground", 26.0 + width / 2 - 1.5, 4.0 - depth / 2 + 1.6, max(width, depth) * 0.62))
            o["children"].append(stamp("Back yard", 1.0, -20.0, 9.0))
    a = math.radians(-39.0) / 2
    objects.append({"id": new_id(), "type": "PlayerStart", "name": "PlayerStart", "active": True, "position": [-9.0, GROUND, 8.5],
                    "rotation": [0.0, round(math.sin(a), 6), 0.0, round(math.cos(a), 6)], "scale": [1, 1, 1]})
    path = os.path.join(ASSETS, "scenes", "homestead.json")
    save_scene(path, {"version": world["version"], "objects": objects}, indent=1)
    placed = sum(len(o.get("children", [])) for o in objects if o["name"] in ("Homestead", "Plaster house", "Timber house", "Iron house", "The pieces", "Yard"))
    print(f"{os.path.normpath(path)}: {placed} kit pieces placed")


if __name__ == "__main__":
    main()
