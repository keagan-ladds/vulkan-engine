#!/usr/bin/env python3
"""A cattle egret (Bubulcus ibis): the white heron that follows the herds and flies home to roost at dusk.

    python3 cattle_egret.py [--lookdev DIR]

Writes ``models/wildlife/cattle_egret.gltf`` (4 levels of detail), its textures and its material. As it flies: neck
drawn back, legs trailing, wings spread level (92 cm). Every flight feather is drawn on its own; light comes through
them (the ``thin`` map), so a flock against a low sun glows at the edges.
"""
import argparse
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bpy

from common import (ASSETS, Mesh, export, game_material, lookdev, material, normal_map, profile, save, smoothstep, srgb,
                    value_noise)

NAME = "cattle_egret"
SIZE = 1024
SPAN, SHOULDER = 0.46, 0.030    # m from the middle to the wing tip, and to where the wing starts
#: (left, top, right, bottom) px. The wing is drawn to scale: PX pixels a metre.
WING = (8, 8, 1016, 560)
PX = (WING[2] - WING[0]) / 0.47
PARTS = {"body": (8, 572, 700, 836), "tail": (712, 572, 1016, 836), "bill": (8, 848, 260, 916), "leg": (272, 848, 700, 916), "eye": (712, 848, 776, 912)}
WING_FRONT = 0.112              # y of the drawing's upper edge (m)

# The body from the bill's root (0) to the tail's root (1): height of its middle, half its height and half its width (m).
LENGTH, FRONT = 0.285, 0.150
MIDDLE = profile([(0, .016), (.10, .018), (.20, .012), (.32, .000), (.50, -.004), (.70, .000), (.88, .004), (1, .006)])
TALL = profile([(0, .007), (.05, .017), (.12, .0215), (.20, .025), (.32, .041), (.48, .047), (.66, .040), (.84, .024), (.95, .011), (1, .001)])
WIDE = profile([(0, .006), (.05, .013), (.12, .0165), (.20, .021), (.32, .038), (.48, .042), (.66, .036), (.84, .022), (.95, .012), (1, .001)])

# The wing from the shoulder (0) to the tip (1): its front edge and the line its feathers' tips reach (y, m).
LEAD = profile([(0, .048), (.15, .066), (.30, .092), (.44, .104), (.60, .092), (.78, .058), (.92, .010), (1, -.040)])
TRAIL = profile([(0, -.125), (.2, -.128), (.42, -.116), (.6, -.118), (.8, -.120), (.93, -.112), (1, -.085)])


def part_uv(name, u, v):
    x0, y0, x1, y1 = PARTS[name]
    return np.stack(np.broadcast_arrays((x0 + (x1 - x0) * u) / SIZE, 1 - (y1 - (y1 - y0) * v) / SIZE), -1)


def points(x, y, z):
    return np.stack(np.broadcast_arrays(x, y, z), -1).astype(float)


def build(rings, around, across, chord, details):
    m = Mesh()
    s, a = np.meshgrid(np.linspace(0, 1, rings + 1), np.linspace(0, np.pi, around + 1), indexing="ij")
    for side in (-1, 1):
        skin = points(side * np.sin(a) * WIDE(s), FRONT - s * LENGTH, MIDDLE(s) - np.cos(a) * TALL(s))
        m.grid(skin, part_uv("body", s, a / np.pi), flip=side < 0)

        # The wing: an upper and a lower sheet, thick at the front where the bones are, one feather thin behind.
        r = np.linspace(0, 1, across + 1)
        c = np.linspace(0, 1, chord + 1) ** 1.4
        rr, cc = np.meshgrid(r, c, indexing="ij")
        x = SHOULDER * 0.5 + rr * (SPAN - SHOULDER * 0.5)
        y = LEAD(rr) + 0.002 + (TRAIL(rr) - 0.006 - LEAD(rr)) * cc
        thick = 0.013 * (1 - 0.85 * rr) * np.sqrt(np.clip(cc, 0, 1)) * np.exp(-cc * 5.0) * 2.6
        camber = 0.018 * (1 - 0.5 * rr) * np.sin(np.pi * np.clip(cc, 0, 1) ** 0.6) - 0.010 * smoothstep(0.4, 1, cc)
        base = 0.012 - 0.006 * rr
        uv = np.stack([(WING[0] + x * PX) / SIZE, 1 - (WING[1] + (WING_FRONT - y) * PX) / SIZE], -1)
        m.grid(points(side * x, y, base + camber + thick), uv, flip=side > 0)
        if details:
            m.grid(points(side * x, y, base + camber - thick * 0.6 - 0.0004), uv, flip=side < 0)

        if details:     # an eye on each side
            t = np.linspace(0, 2 * np.pi, 9)
            q, tt = np.meshgrid([0.0, 1.0], t, indexing="ij")
            cy, cz = FRONT - 0.075 * LENGTH, MIDDLE(0.075) + 0.004
            m.grid(points(side * (WIDE(0.075) * 0.985 + 0.0012 * (1 - q)), cy + 0.0036 * q * np.cos(tt), cz + 0.0036 * q * np.sin(tt)),
                   part_uv("eye", 0.5 + 0.5 * q * np.cos(tt), 0.5 + 0.5 * q * np.sin(tt)), flip=side > 0)

    def tube(name, path, sizes, sides):
        """A bill or a leg: rings along ``path``."""
        t = np.linspace(0, 2 * np.pi, sides + 1)
        rows, uvs = [], []
        for k, (p, (w, h)) in enumerate(zip(path, sizes)):
            rows.append(points(p[0] + w * np.cos(t), p[1], p[2] + h * np.sin(t)))
            uvs.append(part_uv(name, np.full(len(t), k / (len(path) - 1)), np.abs(np.linspace(-1, 1, len(t)))))
        m.grid(np.array(rows), np.array(uvs))
    if around >= 4:
        n = 6 if details else 3
        tube("bill", [(0, FRONT - 0.004, .0165), (0, FRONT + .025, .0145), (0, FRONT + .058, .0110)], [(.0062, .0072), (.0038, .0046), (.0004, .0005)], n)
        for side in (-1, 1):
            tube("leg", [(side * .010, -.095, -.014), (side * .008, -.165, -.010), (side * .006, -.225, -.010), (side * .006, -.262, -.014)],
                 [(.0050, .0050), (.0026, .0026), (.0030, .0024), (.0060, .0010)], n)
    # The tail: a short fan, a little cupped.
    u, v = np.meshgrid(np.linspace(0, 1, 5 if details else 3), np.linspace(0, 1, 3), indexing="ij")
    angle = (u - 0.5) * 0.95
    reach = 0.012 + 0.088 * v
    tail = points(np.sin(angle) * reach, FRONT - LENGTH + 0.030 - np.cos(angle) * reach, 0.007 - 0.006 * np.abs(u - 0.5) * v)
    m.grid(tail, part_uv("tail", u, v))
    return m


class Sheet:
    """The drawing: layers of feathers laid over each other."""

    def __init__(self):
        n = (SIZE, SIZE)
        self.albedo, self.alpha = np.full(n + (3,), 0.80) * np.array([1.0, 0.985, 0.95]), np.zeros(n)
        self.height, self.thin = np.zeros(n), np.zeros(n)
        self.ao, self.rough = np.ones(n), np.full(n, 0.62)

    def feather(self, root, tip, width, tone=1.0, thin=0.8, blunt=0.5, lift=0.0004, split=0.0, seed=0, curve=0.0):
        """One feather of the wing from ``root`` to ``tip`` (x, y in metres on the wing), drawn over what is there."""
        rng = np.random.default_rng(seed)
        root, tip = np.array(root, float), np.array(tip, float)
        length = np.linalg.norm(tip - root)
        d = (tip - root) / length
        n = np.array([-d[1], d[0]])
        lo, hi = np.minimum(root, tip) - width, np.maximum(root, tip) + width
        x0, x1 = (int(np.clip(WING[0] + v * PX, 0, SIZE)) for v in (lo[0], hi[0]))
        y0, y1 = (int(np.clip(WING[1] + (WING_FRONT - v) * PX, 0, SIZE)) for v in (hi[1], lo[1]))
        if x1 <= x0 or y1 <= y0:
            return
        py, px = np.mgrid[y0:y1, x0:x1]
        x, y = (px + 0.5 - WING[0]) / PX - root[0], WING_FRONT - (py + 0.5 - WING[1]) / PX - root[1]
        u = (x * d[0] + y * d[1]) / length
        v = (x * n[0] + y * n[1]) / width - curve * u * u
        # Sides nearly straight, the end round; the vane is wider on the inner side of the shaft.
        end = np.sqrt(np.clip(1 - np.clip((u - (1 - blunt * width / length)) / (blunt * width / length), 0, 1) ** 2, 0, 1))
        half = np.where(v > 0, 0.60, 0.40) * end * (0.55 + 0.45 * smoothstep(0.0, 0.25, u))
        inside = smoothstep(-0.02, 0.02, half - np.abs(v)) * smoothstep(-0.02, 0.0, u)
        barbs = np.sin((np.abs(v) * width * 0.9 + u * length) * 2600 + rng.uniform(0, 6))
        for _ in range(int(split * 3 + rng.random())):         # the vane comes apart here and there
            at, side = rng.uniform(0.35, 0.95), rng.choice([-1, 1])
            line = u - at + 0.55 * np.abs(v) * width / length * 1.2
            inside *= 1 - (np.abs(line) < 0.0011 / length * (1 + 3 * np.abs(v))) * (v * side > 0.08) * 0.9
        shaft = np.exp(-(v * width / 0.0009) ** 2)
        rim = 1 - smoothstep(0.0, 0.10, half - np.abs(v))
        box = (slice(y0, y1), slice(x0, x1))
        k = inside[..., None]
        tint = np.array([0.80, 0.79, 0.765]) * tone * (1 - 0.05 * rng.random())
        colour = tint * (1 - 0.10 * rim[..., None] + 0.015 * barbs[..., None]) * (1 - 0.16 * shaft[..., None])
        # The feather over it shades this one's edge; it lies a little higher.
        self.albedo[box] = self.albedo[box] * (1 - k) + colour * k
        self.height[box] = self.height[box] * (1 - inside) + (lift * (1 + 0.8 * v) + 0.00022 * shaft + 0.000012 * barbs + 0.0002 * u) * inside
        layered = np.maximum(self.alpha[box], 0) > 0.5
        self.thin[box] = self.thin[box] * (1 - inside) + thin * (1 - 0.55 * shaft) * np.where(layered & (thin > 0), 0.55, 1.0) * inside
        self.ao[box] = self.ao[box] * (1 - inside) + (1 - 0.22 * rim) * inside
        self.alpha[box] = np.maximum(self.alpha[box], inside)


def wing(sheet):
    span = SPAN - SHOULDER * 0.5
    X = lambda r: SHOULDER * 0.5 + r * span
    # Primaries: ten, fanned from the hand to the tip. Outermost last (it lies on top from below; from above, first under).
    for i in range(10):
        q = i / 9                                              # 0 the outermost .. 1 next to the secondaries
        root = (X(0.60 - 0.14 * q), 0.060 - 0.012 * q)
        r_tip = 0.995 - 0.38 * q ** 0.92
        tip = (X(r_tip), float(TRAIL(r_tip)) + (0.046 if i == 0 else 0.022 if i == 1 else 0.004) - 0.002 * i)
        sheet.feather(root, tip, 0.034 - 0.004 * (1 - q), 0.985, 0.85, 0.9, seed=100 + i, split=0.7, curve=-0.10)
    # Secondaries: eleven, along the forearm, straight back.
    for i in range(12):
        q = i / 11
        x = X(0.585 - 0.50 * q)
        r = (x - SHOULDER * 0.5) / span
        sheet.feather((x - 0.006, 0.030), (x + 0.012 * (1 - q), float(TRAIL(r)) + 0.004), 0.041, 0.98, 0.8, 0.75, seed=200 + i, split=0.4, curve=-0.05)
    # Tertials by the body.
    for i in range(4):
        x = X(0.12 - 0.05 * i)
        sheet.feather((x + 0.01, 0.02), (x, -0.118 + 0.004 * i), 0.046, 0.97, 0.45, 0.8, seed=230 + i)
    # Coverts: rows of shorter ones over the roots of those, down to scallops at the front edge.
    rows = [(0.026, 0.080, 0.032, 34, 0.45), (0.046, 0.056, 0.026, 40, 0.3), (0.061, 0.040, 0.021, 50, 0.18), (0.074, 0.030, 0.017, 60, 0.1),
            (0.086, 0.024, 0.014, 70, 0.05), (0.098, 0.020, 0.012, 80, 0.05), (0.110, 0.018, 0.011, 84, 0.0)]
    rng = np.random.default_rng(8)
    for k, (front, long, width, count, thin) in enumerate(rows):
        for i in range(count):
            r = 0.93 * (1 - (i + 0.5) / count) + rng.uniform(-0.003, 0.003)
            y = float(LEAD(r)) - (0.104 - front) * (1 - 0.45 * smoothstep(0.5, 1.0, r))
            if y > float(LEAD(r)) + 0.004:
                continue
            lean = 0.35 * smoothstep(0.45, 0.95, r)
            size = (1 - 0.35 * smoothstep(0.55, 1.0, r)) * rng.uniform(0.92, 1.08)
            sheet.feather((X(r), y), (X(r) + long * size * np.sin(lean), y - long * size * np.cos(lean)), width * size, 0.97 + 0.03 * rng.random(), thin, 0.95,
                          lift=0.0005, seed=300 + 100 * k + i)
    # The front edge itself: skin and down.
    x0, y0, x1, y1 = WING
    py, px = np.mgrid[y0:y1, x0:x1]
    r = np.clip(((px + 0.5 - x0) / PX - SHOULDER * 0.5) / span, 0, 1)
    y = WING_FRONT - (py + 0.5 - y0) / PX
    front = np.asarray(LEAD(r)) + 0.004
    down = 1 - smoothstep(front - 0.001, front + 0.001, y)
    band = down * smoothstep(front - 0.022, front - 0.010, y) * ((px + 0.5 - x0) / PX < SPAN * 0.985)
    box = (slice(y0, y1), slice(x0, x1))
    fluff = value_noise(r.shape, (40, 70), 5)
    sheet.alpha[box] = np.maximum(sheet.alpha[box], band) * np.where(y > front, 1 - smoothstep(front, front + 0.002, y), 1)
    sheet.albedo[box] = sheet.albedo[box] * (1 - band[..., None]) + np.array([0.80, 0.78, 0.74]) * (0.93 + 0.1 * fluff[..., None]) * band[..., None]
    sheet.height[box] += 0.0003 * fluff * band
    sheet.thin[box] *= 1 - band


def paint_part(sheet, name):
    x0, y0, x1, y1 = PARTS[name]
    h, w = y1 - y0, x1 - x0
    box = (slice(y0, y1), slice(x0, x1))
    u = np.repeat(((np.arange(w) + 0.5) / w)[None], h, 0)
    v = np.repeat((1 - (np.arange(h) + 0.5) / h)[:, None], w, 1)
    return box, u, v, (h, w)


def draw():
    sheet = Sheet()
    wing(sheet)
    # ---- body: small soft feathers in staggered rows, buff on crown, breast and back as in the breeding season
    box, u, v, shape = paint_part(sheet, "body")
    best, edge, across = np.full(shape, 1e9), np.zeros(shape), np.zeros(shape)
    cu, cv = u * 52, v * 20
    wob = (value_noise(shape, (9, 20), 31) - 0.5) * 1.4
    cu, cv = cu + wob, cv + wob * 0.6
    for dr in (-1, 0, 1):
        r = np.floor(cv).astype(int) + dr
        a = (cv - r - 0.5) / 0.95
        reach = np.where(np.abs(a) < 1, 1.3 * np.sqrt(np.clip(1 - a * a, 0, 1)), 0)
        c = np.ceil(cu - reach - 0.5 * (r % 2))
        front = np.where(np.abs(a) < 1, c + 0.5 * (r % 2), 1e9)
        near = front < best
        best, across = np.where(near, front, best), np.where(near, a, across)
        edge = np.where(near, np.clip(front + reach - cu, 0, 2), edge)
    hair = value_noise(shape, (90, 26), 33, 3)
    soft = smoothstep(0.0, 0.5, edge)
    white = np.array([0.80, 0.785, 0.75]) * (0.90 + 0.10 * soft[..., None]) * (0.94 + 0.12 * hair[..., None])
    buff = np.array([0.62, 0.34, 0.13])
    crown = smoothstep(0.62, 0.78, v) * smoothstep(0.02, 0.05, u) * (1 - smoothstep(0.16, 0.27, u))
    breast = (1 - smoothstep(0.16, 0.36, v)) * smoothstep(0.17, 0.27, u) * (1 - smoothstep(0.36, 0.50, u))
    mantle = smoothstep(0.80, 0.95, v) * smoothstep(0.34, 0.46, u) * (1 - smoothstep(0.70, 0.9, u))
    amount = np.clip(0.75 * crown + 0.6 * breast + 0.55 * mantle, 0, 1) * (0.55 + 0.7 * hair)
    lore = np.exp(-((u - 0.03) / 0.03) ** 2 - ((v - 0.52) / 0.16) ** 2)      # bare yellow skin from the bill to the eye
    colour = white * (1 - amount[..., None]) + buff * amount[..., None]
    sheet.albedo[box] = colour * (1 - lore[..., None]) + np.array([0.66, 0.42, 0.06]) * lore[..., None]
    sheet.height[box] = 0.00022 * (1 - smoothstep(0.0, 1.2, edge)) * (1 - lore) + 0.0003 * hair
    sheet.ao[box] = 0.82 + 0.18 * soft
    sheet.rough[box], sheet.alpha[box], sheet.thin[box] = 0.75, 1, 0
    # ---- tail: twelve feathers side by side
    box, u, v, shape = paint_part(sheet, "tail")
    q = u * 9
    d = np.abs(q - np.floor(q) - 0.5) * 2
    n = np.abs(np.floor(q) - 4)
    limit = 0.985 - 0.012 * n - 0.06 * d**3
    sheet.albedo[box] = np.array([0.80, 0.79, 0.765]) * (1 - 0.16 * smoothstep(0.8, 1.0, d) - 0.12 * (d < 0.05))[..., None]
    sheet.alpha[box], sheet.thin[box] = smoothstep(-0.008, 0.008, limit - v), 0.7 * smoothstep(0.35, 0.6, v) * (1 - 0.4 * (d < 0.06))
    sheet.height[box], sheet.ao[box] = 0.0006 * (1 - d) + 0.0002 * (d < 0.06), 1 - 0.2 * smoothstep(0.85, 1, d)
    # ---- bill, legs, eye
    box, u, v, shape = paint_part(sheet, "bill")
    grain = value_noise(shape, (6, 30), 41)
    sheet.albedo[box] = (np.array([0.74, 0.40, 0.045]) * (0.8 + 0.35 * grain[..., None]) * (1 - 0.55 * np.exp(-((v - 0.5) / 0.05) ** 2) * (u < 0.92))[..., None])
    sheet.alpha[box], sheet.rough[box], sheet.thin[box], sheet.height[box] = 1, 0.35, 0, 0
    box, u, v, shape = paint_part(sheet, "leg")
    scale = 0.5 + 0.5 * np.sin(u * 150)
    sheet.albedo[box] = np.array([0.070, 0.066, 0.045]) * (0.7 + 0.6 * scale[..., None]) + np.array([0.18, 0.13, 0.03]) * (1 - smoothstep(0.0, 0.3, u))[..., None]
    sheet.alpha[box], sheet.rough[box], sheet.thin[box], sheet.height[box] = 1, 0.5, 0, 0.0002 * scale
    box, u, v, shape = paint_part(sheet, "eye")
    r = np.hypot(u - 0.5, v - 0.5) * 2
    sheet.albedo[box] = np.where((r < 0.55)[..., None], 0.004, np.array([0.72, 0.52, 0.08]) * (1 - 0.8 * smoothstep(0.85, 1, r))[..., None])
    sheet.alpha[box], sheet.rough[box], sheet.thin[box], sheet.height[box] = 1, 0.08, 0, 0
    return sheet


def textures():
    sheet = draw()
    out = os.path.join(ASSETS, "textures", "wildlife")
    files = {k: os.path.join(out, f"{NAME}_{k}.{e}") for k, e in (("albedo", "png"), ("normal", "jpg"), ("orm", "jpg"), ("thin_mask", "jpg"))}
    save(files["albedo"], np.dstack([srgb(sheet.albedo), sheet.alpha]))
    save(files["normal"], normal_map(sheet.height, (1 / PX, 1 / PX)))
    save(files["orm"], np.dstack([sheet.ao, sheet.rough, np.zeros((SIZE, SIZE))]))
    save(files["thin_mask"], sheet.thin[::2, ::2])
    return files


def main():
    args = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    args.add_argument("--lookdev", help="also render it with Cycles into this folder")
    options = args.parse_args()
    bpy.ops.wm.read_factory_settings(use_empty=True)
    files = textures()
    look = material(NAME, files)
    levels = [build(22, 8, 16, 7, True), build(11, 5, 10, 4, False), build(6, 3, 6, 2, False), build(4, 2, 4, 1, False)]
    objects = [m.object(f"{NAME}_LOD{i}", look, weld=2e-5) for i, m in enumerate(levels)]
    export(NAME, objects)
    game_material(NAME, translucency=0.55, translucencyColor=[1.0, 0.97, 0.90], translucencyTexture=f"textures/wildlife/{NAME}_thin_mask.jpg")
    if options.lookdev:
        lookdev(objects, options.lookdev, [("egret_top", (0.35, -0.75, 0.75), (0, 0, 0), 50), ("egret_side", (0.62, 0.42, 0.02), (0, 0, 0), 50)], sun=(50, 0, 160))


main()
