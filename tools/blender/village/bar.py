#!/usr/bin/env python3
"""The Dusty Heron, a roadside bar: ``models/village/dusty_heron.gltf`` and its signs (docs/25-village-kit.md).

    python3 bar.py [--assets DIR] [--no-bake]

A long low roadhouse: a hall behind a stepped front, a brick kitchen leaning on its right end, a terrace under
patched iron on gum poles at its left with a serving hatch into the bar, a water tank on a timber tower, and by
the road a pylon with a neon heron. Its walls, joinery and steel are the village's shared textures (``textures.py``);
its own are one 1024 px sheet of painted lettering. The name, the lettering and the heron are made up for it.

The origin is the middle of the hall's front on the ground, the front looks along -Y (the game's +Z).
Needs Blender's bpy module. ``layout()`` lists the lamps for the scene.
"""
import argparse
import json
import math
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import numpy as np                                          # noqa: E402
from PIL import Image, ImageDraw, ImageFilter, ImageFont    # noqa: E402

ASSETS = os.path.abspath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
FONT = "AlfaSlabOne-Regular.ttf"    # Google Fonts, OFL; only the painted picture ships

# ---- plan (m) ---------------------------------------------------------------------------------
HALL_X, HALL_Y = (-5.0, 5.0), 7.0
FLOOR = 0.25
DADO = 1.15
FRONT_STEPS = [(0.0, 3.5), (2.4, 4.15), (3.6, 4.95), (7.4, 4.15), (8.4, 3.5)]   # u from the left corner -> height
DOOR = (5.0, 6.5, FLOOR, 2.5)                                                   # openings of the front, in the same u
WINDOWS = [(1.1, 2.7, 1.2, 2.35), (7.9, 9.3, 1.2, 2.35)]
KITCHEN_X, KITCHEN_Y, KITCHEN_TOP = (5.0, 8.6), (1.3, 6.0), 2.75
TERRACE_X, TERRACE_Y = (-11.2, -5.0), (-0.9, 6.4)
HATCH = (7.0 - 4.6, 7.0 - 1.6, 1.15, 2.3)                                       # in the left wall, u from its back corner
PYLON = (-8.2, -5.2)
TANK = (10.6, 5.2)
LAMPS = {"heron": (PYLON[0], PYLON[1] - 0.9, 6.0), "beak": (PYLON[0] - 1.0, PYLON[1] - 0.6, 7.0), "hatch": (-4.4, 3.0, 2.15),
         "terrace_front": (-8.0, 0.4, 2.25), "terrace_back": (-8.0, 4.2, 2.35), "door": (0.75, -0.75, 2.6)}

SIGNS = {"name": (0.0, 0.5, 1.0, 1.0), "drinks": (0.0, 0.25, 0.5, 0.5), "meals": (0.5, 0.25, 1.0, 0.5), "kitchen": (0.0, 0.125, 0.5, 0.25),
         "board": (0.5, 0.0, 1.0, 0.25)}

FOLDERS = {"village_wall_ochre": "materials/village/village_wall_ochre.material", "village_wall_lime": "materials/village/village_wall_lime.material",
           "village_wall_turquoise": "materials/village/village_wall_turquoise.material", "village_trim": "materials/village/village_trim.material",
           "village_roof_rust": "materials/village/village_roof_rust.material", "village_roof_iron": "materials/village/village_roof_iron.material",
           **{n: f"materials/village/{n}.material" for n in ("dusty_heron_signs", "dusty_heron_glass", "dusty_heron_neon_blue",
                                                            "dusty_heron_neon_amber", "dusty_heron_bulb", "dusty_heron_bottles")}}


def layout():
    """Lamp name -> position, in the model's glTF axes (Y up)."""
    return {name: (x, z, -y) for name, (x, y, z) in LAMPS.items()}


# ---- the sign writer's work ------------------------------------------------------------------------
def signs(path, font_path):
    """Lettering on nothing (alpha), worn as paint on a wall wears."""
    n = 1024
    image = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)

    def text(line, box, colour, shadow=None):
        x0, y0, x1, y1 = box
        size = 400
        while True:
            font = ImageFont.truetype(font_path, size)
            l, t, r, b = draw.textbbox((0, 0), line, font=font)
            if r - l <= x1 - x0 and b - t <= y1 - y0:
                break
            size -= 4
        at = ((x0 + x1 - (r - l)) / 2 - l, (y0 + y1 - (b - t)) / 2 - t)
        if shadow:
            draw.text((at[0] + 7, at[1] + 7), line, font=font, fill=shadow)
        draw.text(at, line, font=font, fill=colour)

    red, cream, teal = (132, 34, 22, 255), (236, 220, 184, 255), (20, 92, 90, 255)
    text("THE DUSTY", (150, 24, 874, 180), teal)
    text("HERON", (90, 200, 924, 440), red, cream)
    draw.rectangle((90, 466, 924, 478), fill=teal)
    text("COLD DRINKS", (20, 540, 492, 640), cream)
    text("ALL DAY & HALF THE NIGHT", (20, 664, 492, 740), cream)
    text("HOT PLATES", (532, 540, 1004, 640), cream)
    text("STEW  FISH  FLATBREAD", (532, 664, 1004, 740), cream)
    text("KITCHEN", (30, 780, 480, 880), red)
    draw.rectangle((512, 768, 1023, 1023), fill=(28, 74, 72, 255))
    draw.rectangle((524, 780, 1011, 1011), outline=cream, width=6)
    text("ROOMS  FUEL  ICE", (548, 800, 988, 880), cream)
    text("LAST STOP BEFORE THE PANS", (548, 905, 988, 990), (232, 178, 70, 255))
    a = np.asarray(image, np.float32) / 255
    rng = np.random.default_rng(12)
    noise = np.zeros((n, n), np.float32)
    for size, amount in ((8, 0.3), (24, 0.35), (90, 0.35), (300, 0.25)):
        layer = Image.fromarray((rng.random((size, size)) * 255).astype(np.uint8)).resize((n, n), Image.BICUBIC)
        noise += amount * (np.asarray(layer, np.float32) / 255 - 0.5)
    alpha = np.clip(a[..., 3] * np.clip((noise + 0.42) * 6, 0, 1), 0, 1)
    colour = Image.fromarray((a[..., :3] * 255).astype(np.uint8))
    solid = Image.fromarray((a[..., 3] * 255).astype(np.uint8))
    spread = np.asarray(colour.filter(ImageFilter.MaxFilter(9)), np.float32) / 255     # no dark fringe round the letters
    rgb = np.where(np.asarray(solid)[..., None] > 200, a[..., :3], spread) * (1 + 0.35 * noise[..., None])
    Image.fromarray((np.clip(np.dstack([rgb, alpha]), 0, 1) * 255).astype(np.uint8)).save(path)


def materials():
    glow = {"version": 1, "roughness": 0.3, "metallic": 0.0}
    own = {
        "dusty_heron_signs": {"version": 1, "mode": "Cutout", "albedo": "textures/village/dusty_heron_signs.png", "roughness": 0.85, "metallic": 0.0,
                              "alphaCutoff": 0.45},
        "dusty_heron_glass": {"version": 1, "baseColor": [0.012, 0.014, 0.014, 1.0], "roughness": 0.12, "metallic": 0.0},
        "dusty_heron_bottles": {"version": 1, "baseColor": [0.05, 0.12, 0.04, 1.0], "roughness": 0.08, "metallic": 0.0},
        "dusty_heron_neon_blue": {**glow, "baseColor": [0.3, 0.8, 0.8, 1.0], "emissive": [0.02, 0.75, 0.68], "emissiveIntensity": 3.5},
        "dusty_heron_neon_amber": {**glow, "baseColor": [0.9, 0.6, 0.3, 1.0], "emissive": [1.0, 0.24, 0.02], "emissiveIntensity": 3.5},
        "dusty_heron_bulb": {**glow, "baseColor": [1.0, 0.9, 0.7, 1.0], "emissive": [1.0, 0.62, 0.28], "emissiveIntensity": 8.0},
    }
    return {name: {**m, "vertexColorWeight": 0.0} for name, m in own.items()}      # (the vertex colour is the building shader's paint)


# ---- the neon: (tube, points across and up in metres), the heron looks left ------------------------------
HERON = [
    ("blue", [(0.62, 2.78), (0.82, 2.92), (1.0, 2.84), (0.98, 2.62), (0.80, 2.36), (0.80, 2.14), (0.98, 1.92), (1.35, 1.76), (1.75, 1.42), (2.1, 1.02)]),
    ("blue", [(0.64, 2.62), (0.72, 2.48), (0.55, 2.2), (0.62, 1.93), (0.78, 1.68), (0.9, 1.4), (1.2, 1.12), (1.6, 1.06), (2.1, 1.02)]),
    ("blue", [(1.0, 1.6), (1.35, 1.52), (1.6, 1.36), (1.82, 1.14)]),
    ("blue", [(0.98, 2.8), (1.2, 2.72), (1.4, 2.54)]),
    ("amber", [(0.6, 2.76), (0.3, 2.68), (0.02, 2.58), (0.3, 2.6), (0.62, 2.64)]),
    ("amber", [(1.26, 1.06), (1.25, 0.6), (1.28, 0.12)]),
    ("amber", [(1.42, 1.04), (1.62, 0.78), (1.36, 0.56)]),
    ("blue", [(0.5, 0.06), (0.75, 0.12), (1.0, 0.04), (1.25, 0.1), (1.5, 0.03), (1.75, 0.1), (2.0, 0.04)]),
]


def curve(points, step=0.05):
    """A smooth line through ``points`` (Catmull-Rom)."""
    p = [np.array(q, float) for q in points]
    p = [2 * p[0] - p[1]] + p + [2 * p[-1] - p[-2]]
    line = []
    for a, b, c, d in zip(p, p[1:], p[2:], p[3:]):
        n = max(2, int(np.linalg.norm(c - b) / step))
        for k in range(n):
            t = k / n
            line.append(0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t ** 3))
    return line + [p[-2]]


# ---- the bar -------------------------------------------------------------------------------------------
def model():
    from kit import Mesh, fbm, smooth
    rng = random.Random(7)
    m = Mesh()

    def worn(seed, foot, high, top=99.0, spots=()):
        """Paint of a wall: plaster gone in patches at its foot, under its top and at ``spots`` (u, z, radius)."""
        def f(u, z):
            n = fbm(u, z, seed, 1.5)
            value = max(foot * smooth(1.3 - z, 0.0, 1.1), high * smooth(z - top + 0.7, 0, 0.6), 0.0)
            for su, sz, r in spots:
                value = max(value, 1.0 - smooth(math.hypot(u - su, (z - sz) * 1.2), r * 0.55, r))
            return smooth(value + 0.75 * n, 0.45, 0.8)
        return f

    def dusty(seed, top, holes=()):
        """Red dust splashed up its foot, streaks under its top and under the sills."""
        def f(u, z):
            streak = max(0.0, fbm(u * 5, z * 0.35, seed, 0.6))
            value = 0.65 * smooth(0.75 - z + 0.35 * fbm(u, z, seed + 3, 0.5), 0, 0.75) + 0.8 * streak * smooth(z - top + 1.3, 0, 1.3)
            for u0, u1, z0, _ in holes:
                if u0 - 0.1 < u < u1 + 0.1 and z < z0:
                    value += 0.7 * streak * smooth(z, z0 - 1.0, z0)
            return value
        return f

    x0, x1 = HALL_X
    dado = (DADO, "village_wall_turquoise")
    holes = [DOOR, *WINDOWS]
    # hall: front, right, back, left, and the back of the raised front
    m.wall((x0, 0), (x1, 0), 0, FRONT_STEPS, "village_wall_ochre", worn(1, 0.5, 0.45, 4.95, [(9.7, 2.9, 1.0), (0.3, 0.9, 0.9), (3.3, 2.75, 0.55)]),
           dusty(11, 4.4, holes), holes, dado)
    m.wall((x1, 0), (x1, HALL_Y), 0, [(0, 3.5), (2.4, 3.3), (4.8, 3.1)], "village_wall_ochre", worn(2, 0.5, 0.4, 3.4, [(0.4, 1.7, 1.1)]), dusty(12, 3.4), (), dado)
    m.wall((x1, HALL_Y), (x0, HALL_Y), 0, 3.0, "village_wall_ochre", worn(3, 0.7, 0.5, 3.0), dusty(13, 3.0), (), None, cell=0.25)
    m.wall((x0, HALL_Y), (x0, 0), 0, [(0, 3.1), (2.2, 3.3), (4.6, 3.5)], "village_wall_ochre", worn(4, 0.35, 0.3, 3.5, [(1.2, 0.6, 0.8)]), dusty(14, 3.5, [HATCH]),
           [HATCH], dado)
    m.wall((x1, 0.24), (x0, 0.24), 2.6, [(0, 3.5), (1.6, 4.15), (2.6, 4.95), (6.4, 4.15), (7.6, 3.5)], "village_wall_lime", lambda u, z: 0, dusty(15, 4.6), cell=0.4)
    edges = FRONT_STEPS + [(10.0, 0)]
    for k, ((u0, h), (u1, after)) in enumerate(zip(edges, edges[1:])):      # concrete coping along the steps
        m.beam((x0 + u0 - 0.06, 0.12, h + 0.04), (x0 + u1 + 0.06, 0.12, h + 0.04), 0.36, 0.09, "concrete", rng, dirt=0.3)
        if k < len(edges) - 2:
            low, high = sorted((h, after))
            m.beam((x0 + u1, 0.12, low + 0.08), (x0 + u1, 0.12, high), 0.26, 0.03, "concrete", rng, up=(1, 0, 0), dirt=0.3)
    for y0, y1, h in ((0.2, 2.4, 3.5), (2.4, 4.8, 3.3), (4.8, 7.0, 3.1)):
        m.beam((x1 - 0.1, y0, h + 0.03), (x1 - 0.1, y1, h + 0.03), 0.28, 0.07, "concrete", rng, dirt=0.3)
        m.beam((x0 + 0.1, y0, h + 0.03), (x0 + 0.1, y1, h + 0.03), 0.28, 0.07, "concrete", rng, dirt=0.3)
    slope = math.atan2(0.45, HALL_Y)

    def roof(left, right, front, back, z_front, z_back, tin=0.25, overhang=0.0, loose=0.1):
        """Iron sheets from the front edge down to the back, lapped, a few askew."""
        length = math.hypot(back - front, z_back - z_front)
        down = np.array([0, back - front, z_back - z_front]) / length
        rows = max(1, round(length / 2.6))
        for r in range(rows):
            x = left
            while x < right - 0.1:
                width = min(0.86, right - x + 0.05)
                old = rng.random() > tin
                at = np.array([x, front, z_front]) + down * (length * (rows - 1 - r) / rows) + np.array([0, 0, 0.012 * (r + 1) + rng.uniform(0, 0.012)])
                turn = rng.uniform(-0.02, 0.02)
                across = (math.cos(turn), math.sin(turn), 0)
                spec = dict(metres=4.0, ridges=61, amplitude=0.008, material="village_roof_rust") if old else \
                    dict(metres=1.8, ridges=16, amplitude=0.012, material="village_roof_iron")
                m.sheet(at, across, down, width, length / rows + 0.18 + (overhang if r == 0 else 0), rng, bend=rng.uniform(0.06, 0.16) if rng.random() < loose else 0, **spec)
                x += 0.78

    roof(x0 + 0.24, x1 - 0.24, 0.3, HALL_Y + 0.1, 3.2, 2.85, overhang=0.35)
    # front: a concrete stoop with a step, door, hood, shuttered windows
    m.slab((x0 - 0.02, -1.45, 0), (x1 + 0.1, 0.05, FLOOR), rng, dirt=0.45)
    m.beam((-0.4, -1.65, 0.07), (1.9, -1.65, 0.07), 0.42, 0.14, "concrete", rng, dirt=0.5)

    def boards(u0, u1, z0, z1, y, band, n, hinge=None, angle=0.0, wall_x=x0):
        """A leaf of upright boards with two ledges, turned about its hinge side (u0 or u1) by ``angle``."""
        width = (u1 - u0) / n
        pivot = wall_x + (hinge if hinge is not None else u0)

        def place(u, dy, z):
            d = wall_x + u - pivot
            return pivot + d * math.cos(angle) - dy * math.sin(angle) * (1 if angle > 0 else 1), y - abs(d) * math.sin(abs(angle)) + dy, z
        for k in range(n):
            u = u0 + width * (k + 0.5)
            m.beam(place(u, 0, z0 + rng.uniform(0, 0.01)), place(u, 0, z1 - rng.uniform(0, 0.015)), width - 0.008, 0.028, band, rng,
                   up=(math.sin(-angle) if angle else 0, -1, 0), ground=0.0)
        for z in (z0 + 0.22, z1 - 0.22):
            m.beam(place(u0 + 0.03, -0.028, z), place(u1 - 0.03, -0.028, z), 0.1, 0.026, band, rng, up=(0, -1, 0))

    d0, d1, dz0, dz1 = DOOR
    boards(d0 + 0.06, (d0 + d1) / 2 - 0.005, dz0 + 0.02, dz1 - 0.06, 0.13, "painted", 4)
    boards((d0 + d1) / 2 + 0.005, d1 - 0.06, dz0 + 0.02, dz1 - 0.06, 0.13, "painted", 4)
    for u in (d0 + 0.03, d1 - 0.03):
        m.beam((x0 + u, 0.08, dz0), (x0 + u, 0.08, dz1), 0.07, 0.16, "beam", rng, up=(0, 1, 0), ground=0.0)
    m.beam((x0 + d0, 0.08, dz1 - 0.03), (x0 + d1, 0.08, dz1 - 0.03), 0.16, 0.07, "beam", rng)
    for side in (-1, 1):    # pull handles
        x = x0 + (d0 + d1) / 2 + side * 0.09
        m.tube([(x, 0.1, 1.2), (x, 0.045, 1.22), (x, 0.045, 1.52), (x, 0.1, 1.54)], 0.011, "rust", 6)
    for sx in (-0.35, 1.85):    # the hood over the door: two steel arms and iron sheets
        m.beam((sx, 0.0, 3.02), (sx, -1.25, 2.8), 0.05, 0.05, "rust", rng)
        m.beam((sx, 0.0, 2.55), (sx, -0.95, 2.83), 0.035, 0.035, "rust", rng)
    m.beam((-0.45, -1.2, 2.84), (1.95, -1.2, 2.84), 0.06, 0.06, "beam", rng)
    for k in range(3):
        m.sheet((-0.55 + 0.84 * k, 0.0, 3.08 + 0.01 * (k % 2)), (1, 0, 0), np.array([0, -1.35, -0.24]) / math.hypot(1.35, 0.24), 0.9, 1.37, rng,
                bend=0.12 if k == 2 else 0)
    for k, (u0, u1, z0, z1) in enumerate(WINDOWS):
        m.picture("dusty_heron_glass", (x0 + u0, 0.2, z0), (1, 0, 0), (0, 0, 1), u1 - u0, z1 - z0, (0, 0, 1, 1))
        for u in (u0 + 0.03, u1 - 0.03, (u0 + u1) / 2):
            m.beam((x0 + u, 0.16, z0), (x0 + u, 0.16, z1), 0.06, 0.06, "painted", rng, up=(0, 1, 0))
        for z in (z0 + 0.03, z1 - 0.03, z0 + 0.72):
            m.beam((x0 + u0, 0.16, z), (x0 + u1, 0.16, z), 0.05, 0.05, "painted", rng)
        m.beam((x0 + u0 - 0.12, -0.03, z0 - 0.05), (x0 + u1 + 0.12, -0.03, z0 - 0.05), 0.34, 0.09, "concrete", rng, dirt=0.35)
        for b in range(7):      # burglar bars
            x = x0 + u0 + (u1 - u0) * (b + 0.5) / 7
            m.tube([(x, 0.05, z0), (x, 0.05, z1)], 0.009, "rust", 6, caps=False)
        half = (u1 - u0) / 2
        for hinge, side in ((u0, -1), (u1, 1)):     # shutters folded back on the wall, one hanging half open
            if (k, side) == (1, -1):
                a = math.radians(55)
                for b in range(4):
                    s = half * (b + 0.5) / 4
                    p = (x0 + hinge - s * math.cos(a), -0.03 - s * math.sin(a))
                    m.beam((*p, z0 + 0.02 - 0.03 * s), (*p, z1 - 0.02 - 0.03 * s), half / 4 - 0.008, 0.026, "painted", rng, up=(math.sin(a), -math.cos(a), 0))
                for z in (z0 + 0.2, z1 - 0.2):
                    m.beam((x0 + hinge, -0.055, z), (x0 + hinge - half * math.cos(a), -0.055 - half * math.sin(a), z - 0.02), 0.09, 0.024, "painted", rng,
                           up=(math.sin(a), -math.cos(a), 0))
            else:
                low, high = sorted((hinge, hinge + side * half))
                boards(low + 0.02 * (side > 0), high - 0.02 * (side < 0), z0 + 0.02, z1 - 0.02, -0.03, "painted", 4)
    # kitchen: bricks with a little plaster left
    kx0, kx1 = KITCHEN_X
    ky0, ky1 = KITCHEN_Y
    window = (1.0, 2.0, 1.3, 2.1)

    def bare(seed):
        return lambda u, z: smooth(0.62 + 1.1 * fbm(u, z, seed, 1.7), 0.25, 0.5)
    m.wall((kx0, ky0), (kx1, ky0), 0, KITCHEN_TOP, "village_wall_lime", bare(21), dusty(22, 2.7, [window]), [window])
    m.wall((kx1, ky0), (kx1, ky1), 0, KITCHEN_TOP, "village_wall_lime", bare(23), dusty(24, 2.7), [(1.6, 2.6, 0.05, 2.1)])
    m.wall((kx1, ky1), (kx0, ky1), 0, KITCHEN_TOP, "village_wall_lime", bare(25), dusty(26, 2.7), cell=0.25)
    m.picture("dusty_heron_glass", (kx0 + 1.0, ky0 + 0.2, 1.3), (1, 0, 0), (0, 0, 1), 1.0, 0.8, (0, 0, 1, 1))
    for z in (1.33, 1.7, 2.07):
        m.beam((kx0 + 1.0, ky0 + 0.15, z), (kx0 + 2.0, ky0 + 0.15, z), 0.05, 0.05, "painted", rng)
    m.beam((kx0 + 0.8, ky0 + 0.06, 2.17), (kx0 + 2.2, ky0 + 0.06, 2.17), 0.18, 0.14, "beam", rng)
    for k in range(5):
        y = ky0 + 1.6 + 0.2 * (k + 0.5)
        m.beam((kx1 - 0.12, y, 0.06), (kx1 - 0.12, y, 2.08), 0.192, 0.03, "planks", rng, up=(1, 0, 0), ground=0.0)
    for k in range(6):
        y = ky0 + 0.1 + k * (ky1 - ky0 - 0.2) / 5
        m.beam((kx0 - 0.02, y, KITCHEN_TOP + 0.27), (kx1 + 0.3, y, KITCHEN_TOP + 0.05), 0.07, 0.1, "beam", rng)
    length = kx1 + 0.45 - kx0
    down = np.array([length, 0, -0.23]) / math.hypot(length, 0.23)
    for k in range(7):
        old = rng.random() > 0.35
        spec = {} if old else dict(metres=1.8, ridges=16, amplitude=0.012, material="village_roof_iron")
        m.sheet((kx0, ky0 - 0.28 + 0.78 * k, KITCHEN_TOP + 0.35 + 0.012 * (k % 2)), (0, 1, 0), down, 0.86, length + rng.uniform(-0.05, 0.1), rng,
                bend=0.14 if k == 0 else 0, **spec)
    for k in range(7):      # loose bricks hold the roof down
        x, y, a = kx0 + rng.uniform(0.5, 3.6), ky0 + rng.uniform(0, 4.4), rng.uniform(0, 3)
        z = KITCHEN_TOP + 0.35 - 0.23 * (x - kx0) / length + 0.07
        d = np.array([math.cos(a), math.sin(a), 0]) * 0.15
        m.beam((x - d[0], y - d[1], z), (x + d[0], y + d[1], z), 0.14, 0.1, "concrete", rng, dirt=0.6)
    m.tube([(kx0 + 2.9, 5.2, 2.6), (kx0 + 2.9, 5.2, 4.3)], 0.09, "rust", 10)       # stove pipe
    m.tube([(kx0 + 2.9, 5.2, 4.38), (kx0 + 2.9, 5.2, 4.5)], [0.19, 0.02], "rust", 10)

    # terrace: slab, low wall, gum poles, a patched roof falling away from the hall
    tx0, tx1 = TERRACE_X
    ty0, ty1 = TERRACE_Y
    m.slab((tx0, ty0, 0), (tx1 - 0.03, ty1, 0.2), rng)
    low = 0.95
    for a, b, seed in (((tx0, ty0), (tx0 + 3.1, ty0), 31), ((tx0, ty1), (tx0, ty0), 32)):
        a, b = np.array(a), np.array(b)
        d = (b - a) / np.linalg.norm(b - a)
        out = np.array([d[1], -d[0]])
        m.wall(a, b, 0, low, "village_wall_turquoise", worn(seed, 0.75, 0.3, 0.95), dusty(seed + 5, 0.9))
        m.wall(b - out * 0.2, a - out * 0.2, 0.2, low, "village_wall_lime", worn(seed + 1, 0.5, 0.2, 0.95), dusty(seed + 6, 0.9))
        c0, c1 = a - out * 0.1 - d * 0.04, b - out * 0.1 + d * 0.04
        m.beam((*c0, low + 0.03), (*c1, low + 0.03), 0.28, 0.07, "concrete", rng, dirt=0.3)
        m.beam((*(b - out * 0.1), 0.2), (*(b - out * 0.1), low), 0.2, 0.02, "concrete", rng, up=(*d, 0), dirt=0.4)
    columns, rows = (tx0 + 0.1, -8.1), (ty0 + 0.1, 2.75, ty1 - 0.1)

    def pole(x, y, z0, z1, r=0.075):
        lean = [(x + rng.uniform(-0.025, 0.025), y + rng.uniform(-0.025, 0.025), z0 + (z1 - z0) * k / 4) for k in range(5)]
        m.tube(lean, [r * 1.1, r, r * 0.96, r * 0.95, r * 0.88], "beam", 10, paint=(0.2, 0, 0))

    def height(x):      # of the rafters over the terrace
        return 2.3 + (x - tx0) / (tx1 - tx0) * 0.72
    for x in columns:
        for y in rows:
            pole(x, y, 0.2, height(x) - 0.06)
        m.tube([(x, ty0 - 0.25, height(x)), (x, 2.7, height(x) - 0.02), (x, ty1 + 0.2, height(x))], 0.06, "beam", 8)
    for k in range(6):
        y = ty0 - 0.1 + k * (ty1 - ty0 + 0.2) / 5
        m.tube([(tx0 - 0.35, y, height(tx0 - 0.35) + 0.1), (tx1, y, height(tx1) + 0.1)], 0.045, "beam", 8)
    run = tx1 - tx0 + 0.55
    down = np.array([-run, 0, -0.72 * run / (tx1 - tx0)])
    total = np.linalg.norm(down)
    down = down / total
    for half in range(2):
        for k in range(10):
            if (half, k) == (1, 6):
                continue        # a sheet the wind has taken
            old = rng.random() > 0.4
            spec = {} if old else dict(metres=1.8, ridges=16, amplitude=0.012, material="village_roof_iron")
            at = np.array([tx1, ty0 - 0.35 + 0.785 * k, height(tx1) + 0.165]) + down * (total / 2 * (1 - half)) + np.array([0, 0, 0.013 * half + 0.008 * (k % 2)])
            m.sheet(at, (0, 1, 0), down, 0.86, total / 2 + 0.15 + rng.uniform(-0.05, 0.12), rng, bend=0.13 if (half, k) in ((0, 2), (0, 9)) else 0, **spec)
    # the hatch into the bar: a counter, shelves and bottles in a shallow lit room
    hy0, hy1 = HALL_Y - HATCH[1], HALL_Y - HATCH[0]
    m.beam((x0 - 0.12, hy0 - 0.15, HATCH[2] + 0.03), (x0 - 0.12, hy1 + 0.15, HATCH[2] + 0.03), 0.62, 0.06, "planks", rng)
    for y in (hy0, (hy0 + hy1) / 2, hy1):
        m.beam((x0 - 0.02, y, 0.82), (x0 - 0.36, y, HATCH[2] - 0.02), 0.06, 0.06, "beam", rng)
    for a, b in (((x0 + 0.22, hy1 + 0.4), (x0 + 1.7, hy1 + 0.4)), ((x0 + 1.7, hy1 + 0.4), (x0 + 1.7, hy0 - 0.4)), ((x0 + 1.7, hy0 - 0.4), (x0 + 0.22, hy0 - 0.4))):
        m.wall(a, b, 0.25, 2.8, "village_wall_lime", lambda u, z: 0, lambda u, z: 0.15, cell=0.6)
    for flat, z in ((1, 0.25), (-1, 2.8)):
        q = [(x0 + 0.2, hy0 - 0.4, z), (x0 + 1.7, hy0 - 0.4, z), (x0 + 1.7, hy1 + 0.4, z), (x0 + 0.2, hy1 + 0.4, z)][::flat]
        m.face("village_wall_lime", q, [(p[0], p[1]) for p in q], [(0.4, 0, 0)] * 4)
    for z in (1.35, 1.75, 2.15):
        m.beam((x0 + 1.55, hy0 - 0.2, z), (x0 + 1.55, hy1 + 0.2, z), 0.24, 0.03, "planks", rng)
        y = hy0 - 0.1
        while y < hy1 + 0.1:
            h, r = rng.uniform(0.2, 0.3), rng.uniform(0.03, 0.042)
            if rng.random() < 0.8:
                m.tube([(x0 + 1.52, y, z + 0.015), (x0 + 1.52, y, z + 0.015 + h * 0.62), (x0 + 1.52, y, z + 0.015 + h * 0.78), (x0 + 1.52, y, z + 0.015 + h)],
                       [r, r, r * 0.36, r * 0.36], "beam", 8, material="dusty_heron_bottles")
            y += rng.uniform(0.09, 0.17)
    # tables: oil drums with plank tops, crates to sit on, a bench along the low wall
    for x, y in ((-9.6, 0.9), (-9.5, 4.6), (-7.0, -0.05)):
        m.tube([(x, y, 0.2), (x, y, 0.49), (x, y, 0.5), (x, y, 0.52), (x, y, 0.78), (x, y, 0.79), (x, y, 0.81), (x, y, 1.08)],
               [0.285, 0.285, 0.297, 0.285, 0.285, 0.297, 0.285, 0.285], "steel", 18, paint=(0.25, 0, 0))
        turn = rng.uniform(0, 1.5)
        c, s = math.cos(turn), math.sin(turn)
        for k in range(5):
            t = -0.36 + 0.18 * k
            half = math.sqrt(max(0.05, 0.47 ** 2 - t * t))
            m.beam((x - c * half - s * t, y - s * half + c * t, 1.1), (x + c * half - s * t, y + s * half + c * t, 1.1), 0.172, 0.035, "planks", rng)
        for a in (0.4, 2.3, 4.4):
            if rng.random() < 0.85:
                cx, cy, w = x + 0.85 * math.cos(a), y + 0.85 * math.sin(a), 0.36
                for level in (0.24, 0.36, 0.48, 0.6):
                    for side in (-1, 1):
                        m.beam((cx - w / 2, cy + side * w / 2, level), (cx + w / 2, cy + side * w / 2, level), 0.016, 0.09, "planks", rng)
                        m.beam((cx + side * w / 2, cy - w / 2, level), (cx + side * w / 2, cy + w / 2, level), 0.016, 0.09, "planks", rng)
                for k in range(4):
                    m.beam((cx - w / 2 - 0.01, cy - w * 0.375 + w * 0.25 * k, 0.655), (cx + w / 2 + 0.01, cy - w * 0.375 + w * 0.25 * k, 0.655), w / 4 - 0.008, 0.016, "planks", rng)
        for k in range(rng.randint(1, 3)):
            bx, by = x + rng.uniform(-0.25, 0.25), y + rng.uniform(-0.25, 0.25)
            m.tube([(bx, by, 1.118), (bx, by, 1.28), (bx, by, 1.32), (bx, by, 1.38)], [0.032, 0.032, 0.012, 0.012], "beam", 8, material="dusty_heron_bottles")
    m.beam((-10.75, 2.0, 0.62), (-10.75, 3.9, 0.62), 0.3, 0.05, "planks", rng)
    for y in (2.2, 3.7):
        m.beam((-10.75, y, 0.2), (-10.75, y, 0.6), 0.26, 0.05, "planks", rng, up=(0, 1, 0))
    # bulbs on a sagging wire
    for y in (0.4, 4.2):
        a, b = np.array([columns[0], y, 2.28]), np.array([x0, y, 2.75])
        wire = [a + (b - a) * t - np.array([0, 0, 0.9 * t * (1 - t)]) for t in np.linspace(0, 1, 17)]
        m.tube(wire, 0.006, "rust", 4, caps=False)
        for k in range(2, 16, 3):
            p = wire[k]
            m.tube([p, p - np.array([0, 0, 0.05])], 0.016, "rust", 6)
            m.tube([p - np.array([0, 0, h]) for h in (0.05, 0.075, 0.105, 0.13)], [0.014, 0.03, 0.03, 0.008], "beam", 8, material="dusty_heron_bulb")
    for p in (LAMPS["hatch"], LAMPS["door"]):
        p = np.array(p)
        m.tube([p + np.array([0, 0, 0.65 if p[0] < -1 else 0.3]), p + np.array([0, 0, 0.12])], 0.006, "rust", 4, caps=False)
        m.tube([p + np.array([0, 0, h]) for h in (0.16, 0.12, 0.05)], [0.03, 0.05, 0.15], "steel", 14, caps=False)
        m.tube([p + np.array([0, 0, h]) for h in (0.1, 0.05, 0.01, -0.02)], [0.015, 0.032, 0.032, 0.01], "beam", 8, material="dusty_heron_bulb")
    # lettering, a hair off the plaster
    m.picture("dusty_heron_signs", (-0.98, -0.006, 2.98), (1, 0, 0), (0, 0, 1), 3.36, 1.68, SIGNS["name"])
    m.picture("dusty_heron_signs", (-1.75, -0.006, 0.3), (1, 0, 0), (0, 0, 1), 1.6, 0.8, SIGNS["drinks"])
    m.picture("dusty_heron_signs", (kx0 + 0.75, ky0 - 0.006, 2.28), (1, 0, 0), (0, 0, 1), 1.5, 0.375, SIGNS["kitchen"])
    m.picture("dusty_heron_signs", (tx0 + 0.55, ty0 - 0.006, 0.1), (1, 0, 0), (0, 0, 1), 1.6, 0.8, SIGNS["meals"])

    # pylon: two rusty posts, a lattice, the heron, a board under it
    px, py = PYLON
    for side in (-1, 1):
        m.beam((px + side * 1.05, py, -0.4), (px + side * 1.05, py, 7.55), 0.13, 0.13, "rust", rng, up=(0, 1, 0), ground=0.0)
        m.beam((px + side * 1.05, py + 1.5, -0.3), (px + side * 1.05, py + 0.05, 4.2), 0.08, 0.08, "rust", rng)
        m.beam((px + side * 1.05, py, 0.06), (px + side * 1.05, py + 0.01, 0.2), 0.5, 0.5, "concrete", rng, up=(0, 1, 0), dirt=0.6)
    for z in (2.15, 3.55, 4.05, 5.2, 6.35, 7.5):
        m.beam((px - 1.1, py, z), (px + 1.1, py, z), 0.06, 0.06, "rust", rng)
    m.beam((px - 1.05, py + 0.02, 4.05), (px + 1.05, py + 0.02, 7.5), 0.035, 0.035, "rust", rng)
    for k in range(7):
        z = 2.26 + 0.2 * k
        m.beam((px - 1.25, py - 0.06, z), (px + 1.25, py - 0.06, z), 0.19, 0.03, "painted", rng, up=(0, -1, 0))
    m.picture("dusty_heron_signs", (px - 1.2, py - 0.081, 2.28), (1, 0, 0), (0, 0, 1), 2.4, 1.2, SIGNS["board"])
    for colour, points in HERON:
        line = [(px - 1.1 + q[0], py - 0.16, 4.2 + q[1] * 1.12) for q in curve(points)]
        m.tube(line, 0.018, "beam", 8, material="dusty_heron_neon_" + colour)
        for q in (line[len(line) // 4], line[3 * len(line) // 4]):      # glass stand-offs
            m.tube([q, (q[0], py, q[2])], 0.008, "rust", 5, caps=False)
    m.beam((px + 0.75, py + 0.12, 3.75), (px + 0.75, py + 0.12, 3.98), 0.3, 0.16, "steel", rng, up=(0, 1, 0))     # transformer
    # the tank on its tower
    cx, cy = TANK
    for sx in (-1, 1):
        for sy in (-1, 1):
            m.tube([(cx + sx * 1.15, cy + sy * 1.15, -0.4), (cx + sx * 0.95, cy + sy * 0.95, 4.0)], [0.1, 0.085], "beam", 10, paint=(0.25, 0, 0))
    for level in (1.4, 2.7):
        r = 1.13 - 0.2 * level / 4
        for a, b in (((-r, -r), (r, -r)), ((r, -r), (r, r)), ((r, r), (-r, r)), ((-r, r), (-r, -r))):
            m.beam((cx + a[0], cy + a[1], level), (cx + b[0], cy + b[1], level), 0.05, 0.1, "beam", rng)
            m.beam((cx + a[0], cy + a[1], level + 0.05), (cx + b[0] * 0.95, cy + b[1] * 0.95, level + 1.2), 0.04, 0.08, "beam", rng)
    for k in range(9):
        m.beam((cx - 1.2, cy - 1.12 + 0.28 * k, 4.08), (cx + 1.2, cy - 1.12 + 0.28 * k, 4.08), 0.25, 0.05, "planks", rng)
    m.tube([(cx, cy, z) for z in (4.11, 4.13, 4.7, 4.72, 4.74, 5.3, 5.32, 5.34, 5.9)], [1.02, 1.0, 1.0, 1.02, 1.0, 1.0, 1.02, 1.0, 1.0], "rust", 28,
           paint=(0.12, 0, 0))
    m.tube([(cx, cy, 5.9), (cx, cy, 6.12)], [1.06, 0.08], "steel", 28)
    m.tube([(cx - 0.6, cy - 0.2, 4.1), (cx - 0.6, cy - 0.2, 2.45), (cx - 0.9, cy - 0.2, 2.3), (kx1 - 0.1, cy - 0.2, 2.3)], 0.03, "rust", 8)
    return m


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=ASSETS, help="the game's assets folder")
    ap.add_argument("--font", default=os.path.join(HERE, FONT), help="the sign writer's typeface")
    ap.add_argument("--no-bake", action="store_true", help="leave the occlusion out (quick looks)")
    args = ap.parse_args(argv)
    for folder in ("models/village", "materials/village", "textures/village"):
        os.makedirs(os.path.join(args.assets, folder), exist_ok=True)
    picture = os.path.join(args.assets, "textures", "village", "dusty_heron_signs.png")
    if os.path.exists(args.font):
        signs(picture, args.font)
    elif not os.path.exists(picture):
        sys.exit(f"{args.font} is missing (fonts.google.com, Alfa Slab One): needed to paint the signs")
    for name, material in materials().items():
        with open(os.path.join(args.assets, "materials", "village", name + ".material"), "w") as f:
            json.dump(material, f, indent=2)
            f.write("\n")
    import bpy
    import kit
    bpy.ops.wm.read_factory_settings(use_empty=True)
    mesh = model()
    obj = kit.build(mesh, "dusty_heron")
    if not args.no_bake:
        print("mean openness %.2f" % kit.bake_occlusion(obj))
    path = os.path.join(args.assets, "models", "village", "dusty_heron.gltf")
    kit.export(obj, path, FOLDERS)
    print("%d triangles, %d materials -> %s" % (sum(len(f) - 2 for f in mesh.faces), len(set(mesh.materials)), path))


if __name__ == "__main__":
    main()
