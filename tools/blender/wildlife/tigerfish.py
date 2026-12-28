#!/usr/bin/env python3
"""A tigerfish (Hydrocynus vittatus), the shoaling hunter of the Okavango and the Zambezi: 45 cm of silver.

    python3 tigerfish.py [--lookdev DIR]

Writes ``models/wildlife/tigerfish.gltf`` (4 levels of detail), its textures and its material. Everything is drawn here:
the scales are laid like tiles (each overlaps the one behind it) and every one is tilted a little its own way, so the
flank breaks the sun into separate glints.
"""
import argparse
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bpy

from common import (ASSETS, Mesh, export, game_material, lookdev, material, normal_map, profile, save, smoothstep, srgb,
                    value_noise)

NAME = "tigerfish"
BODY = 0.385                    # m from the snout to the root of the tail fin
W, H = 2048, 1024               # px of the textures
BODY_PX = 640                   # rows of the sheet the body's side takes (belly at the bottom); the rest is fins and eye
NOSE_Y = 0.225                  # the snout is this far ahead of the origin (m)
# Over the length (0 snout .. 1 tail root), in body lengths: back above the axis, belly below it, half the width.
TOP = profile([(0, .010), (.025, .030), (.07, .050), (.14, .073), (.24, .100), (.36, .118), (.48, .118), (.62, .102), (.76, .074), (.88, .051), (1, .046)])
BOTTOM = profile([(0, .012), (.025, .034), (.07, .055), (.14, .076), (.24, .099), (.36, .115), (.48, .115), (.62, .097), (.76, .067), (.88, .046), (1, .043)])
WIDTH = profile([(0, .010), (.025, .026), (.07, .037), (.14, .048), (.24, .058), (.36, .064), (.48, .062), (.62, .053), (.76, .038), (.88, .022), (.96, .012), (1, .002)])
GILL = 0.255                    # the gill cover ends here
ROWS, COLUMNS = 13, 43          # scales from belly to back on a side, and from the gill cover to the tail

# Fins and eye in the texture: (left, top, right, bottom) px
FINS = {"tail": (8, 652, 520, 1016), "dorsal": (532, 652, 900, 1016), "anal": (912, 652, 1200, 1016), "pectoral": (1212, 652, 1440, 1016),
        "pelvic": (1452, 652, 1680, 1016), "adipose": (1692, 652, 1812, 820), "eye": (1828, 652, 2036, 860), "tooth": (1700, 840, 1800, 1000)}


def body_point(s, t, side):
    """On the skin: s along (0 snout), t around (0 belly .. 1 back), side -1 / 1."""
    a = np.pi * t
    up = -np.cos(a)                                      # -1 belly .. 1 back
    half = np.where(up > 0, TOP(s), BOTTOM(s))
    # A little flatter on the flanks than an ellipse, and narrower to the belly's keel.
    across = np.abs(np.sin(a)) ** 0.88 * WIDTH(s) * (1 - 0.12 * smoothstep(0.0, 1.0, -up))
    return np.stack([side * across * BODY, NOSE_Y - s * BODY, up * half * BODY], -1)


def body_uv(s, t):
    return np.stack([s, 1 - (BODY_PX * (1 - t)) / H], -1)


def fin_uv(fin, u, v):
    x0, y0, x1, y1 = FINS[fin]
    return np.stack([(x0 + (x1 - x0) * u) / W, 1 - (y1 - (y1 - y0) * v) / H], -1)


def fin(mesh, name, base, tip, cells, bow=0.0, side=0.0):
    """A fin: ``base(u)`` and ``tip(u)`` give the ends of the ray at u (0 front .. 1 back)."""
    u, v = np.meshgrid(np.linspace(0, 1, cells[0] + 1), np.linspace(0, 1, cells[1] + 1))
    a, b = base(u), tip(u)
    p = a + (b - a) * v[..., None]
    p[..., 0] += side * bow * np.sin(np.pi * v)
    mesh.grid(p, fin_uv(name, u, v))


def points(x, y, z):
    x, y, z = np.broadcast_arrays(x, y, z)
    return np.stack([x, y, z], -1).astype(float)


def along(s):
    return NOSE_Y - s * BODY


def build(rings, around, fins, details):
    m = Mesh()
    # The body: both sides share the texture. Rings are closer together at the head.
    s = np.linspace(0, 1, rings + 1) ** 1.25
    t = np.linspace(0, 1, around + 1)
    ss, tt = np.meshgrid(s, t, indexing="ij")
    for side in (-1, 1):
        m.grid(body_point(ss, tt, side), body_uv(ss, tt), flip=side < 0)
        # The snout's end is closed by its first ring.
        first = body_point(np.zeros_like(t), t, side)
        middle = np.repeat(np.array([[0, NOSE_Y + 0.004, 0]]), len(t), 0)
        m.grid(np.stack([middle, first]), np.stack([body_uv(np.zeros_like(t), t)] * 2), flip=side < 0)

    root = along(1.0) + 0.020
    # Tail: deeply forked. Its rays fan out from the root.
    def tail_base(u):
        return points(0, root - 0.004 * np.sin(np.pi * u), (0.5 - u) * 0.034)

    def tail_tip(u):
        out = np.abs(u - 0.5) * 2
        return points(0, root - 0.036 - 0.066 * out**1.3, np.sign(0.5 - u) * 0.066 * out**0.95)
    fin(m, "tail", tail_base, tail_tip, (8 * fins, 2 * fins))
    # Dorsal: high in front, over the middle of the body.
    fin(m, "dorsal", lambda u: points(0, along(0.46 + 0.125 * u), TOP(0.46 + 0.125 * u) * BODY - 0.004),
        lambda u: points(0, along(0.545 + 0.13 * u + 0.02 * np.sin(np.pi * u)), TOP(0.5) * BODY + 0.046 * (1 - u) ** 0.8 + 0.010), (3 * fins, fins))
    fin(m, "anal", lambda u: points(0, along(0.73 + 0.13 * u), -BOTTOM(0.73 + 0.13 * u) * BODY + 0.004),
        lambda u: points(0, along(0.80 + 0.10 * u), -BOTTOM(0.73) * BODY - 0.036 * (1 - u) ** 0.9 - 0.004), (3 * fins, fins))
    if details:
        fin(m, "adipose", lambda u: points(0, along(0.83 + 0.02 * u), TOP(0.84) * BODY - 0.002),
            lambda u: points(0, along(0.865 + 0.022 * u), TOP(0.84) * BODY + 0.013 - 0.004 * u), (1, 1))
    for side in (-1, 1):
        # Pectorals behind the gill cover, low; pelvics under the dorsal. Both lie back along the body.
        root_x = side * WIDTH(0.29) * BODY * 0.62
        fin(m, "pectoral", lambda u: points(root_x, along(0.285 + 0.012 * u), -BOTTOM(0.29) * BODY * (0.66 + 0.16 * u)),
            lambda u: points(side * (0.045 - 0.018 * u), along(0.425 - 0.07 * u), -BOTTOM(0.29) * BODY * (1.02 + 0.10 * u)), (2 * fins, fins), 0.004, side)
        fin(m, "pelvic", lambda u: points(side * WIDTH(0.5) * BODY * (0.42 - 0.1 * u), along(0.49 + 0.02 * u), -BOTTOM(0.5) * BODY * 0.93),
            lambda u: points(side * (0.026 - 0.010 * u), along(0.60 - 0.035 * u), -BOTTOM(0.5) * BODY - 0.020 + 0.004 * u), (2 * fins, fins), 0.002, side)
    if details:
        for side in (-1, 1):
            # The eye: a shallow dome set into the head.
            centre = body_point(np.array(0.093), np.array(0.60), side)
            a = np.linspace(0, 2 * np.pi, 13)
            r = np.array([0.0, 0.55, 0.85, 1.0])
            rr, aa = np.meshgrid(r, a, indexing="ij")
            radius = 0.0098
            dome = points(centre[0] + side * (0.0030 * np.sqrt(np.clip(1 - (rr * 0.98) ** 2, 0, 1)) - 0.0008), centre[1] + radius * rr * np.cos(aa),
                          centre[2] + radius * rr * np.sin(aa))
            m.grid(dome, fin_uv("eye", 0.5 + 0.5 * rr * np.cos(aa), 0.5 + 0.5 * rr * np.sin(aa)), flip=side > 0)
            # The teeth that name it: they lock outside the lips.
            for n in range(6):
                sn = 0.012 + 0.0098 * n
                for jaw in (-1, 1):
                    q = body_point(np.array(sn + 0.0045 * (jaw < 0)), np.array(MOUTH(sn)), side)
                    long = (0.0068 - 0.0006 * n) * jaw
                    w = 0.0016
                    ring = [(-w, 0), (0, side * w), (w, 0), (0, -side * w * 0.2), (-w, 0)]
                    foot = np.array([[q[0] + dx, q[1] + dy, q[2] - 0.0012 * jaw] for dy, dx in ring])
                    top = np.repeat(np.array([[q[0] + side * 0.0006, q[1], q[2] + long]]), 5, 0)
                    uv = fin_uv("tooth", np.linspace(0, 1, 5), np.zeros(5)), fin_uv("tooth", np.linspace(0, 1, 5), np.ones(5))
                    m.grid(np.stack([foot, top]), np.stack(uv), flip=(side * jaw) < 0)
    return m


#: height of the mouth's line (t) along the head
MOUTH = profile([(0, .50), (.03, .475), (.06, .44), (.085, .40), (.10, .38)])


def draw():
    """The textures: linear albedo with alpha, height in metres, extra tilt, occlusion, roughness, metal, translucency."""
    albedo, alpha = np.zeros((H, W, 3)), np.zeros((H, W))
    height, tilt = np.zeros((H, W)), [np.zeros((H, W)), np.zeros((H, W))]
    ao, rough, metal, thin = np.ones((H, W)), np.full((H, W), 0.45), np.zeros((H, W)), np.zeros((H, W))
    rng = np.random.default_rng(4)

    # ---------------------------------------------------------------- the body's side
    rows = slice(0, BODY_PX)
    s = np.repeat(((np.arange(W) + 0.5) / W)[None], BODY_PX, 0)
    t = np.repeat((1 - (np.arange(BODY_PX) + 0.5) / BODY_PX)[:, None], W, 1)
    girth = (TOP(s) + BOTTOM(s)) * BODY * 1.12                    # m from belly to back along the skin, about
    cloud = value_noise((BODY_PX, W), (3, 10), 1)
    fine = value_noise((BODY_PX, W), (40, 130), 2, 3)

    # Scales: a pixel shows the foremost scale that reaches it. A scale's free edge is round.
    cu, cv = (s - GILL + 0.02) / (1.02 - GILL) * COLUMNS, t * ROWS
    size_u = BODY * (1.02 - GILL) / COLUMNS                       # m from one scale to the next along the body
    best = np.full(s.shape, 1e9)                                  # column of the scale showing
    lx, ly = np.zeros(s.shape), np.zeros(s.shape)                 # where on it: 0 its hidden root .. 1 its edge, -1 .. 1 across
    row_of = np.zeros(s.shape, int)
    for dr in (-1, 0, 1):
        r = np.floor(cv).astype(int) + dr
        across = (cv - (r + 0.5)) / 0.98
        inside = np.abs(across) < 1
        reach = np.where(inside, 1.0 * np.sqrt(np.clip(1 - across**2, 0, 1)), 0)       # how far back of its middle the edge is
        # the foremost column c (middle at c + 0.5 * (r odd)) with middle + reach >= cu
        c = np.ceil(cu - reach - 0.5 * (r % 2))
        middle = c + 0.5 * (r % 2)
        front = np.where(inside, middle, 1e9)
        nearer = front < best
        best = np.where(nearer, front, best)
        lx = np.where(nearer, (cu - middle + 1) / 2, lx)
        ly = np.where(nearer, across, ly)
        row_of = np.where(nearer, r, row_of)
    column_of = (best * 2).astype(int)
    lots = rng.random((ROWS + 4, 4 * COLUMNS + 200, 4))
    own = lots[np.clip(row_of + 1, 0, ROWS + 3), np.clip(column_of + 20, 0, lots.shape[1] - 1)]
    edge_reach = np.sqrt(np.clip(1 - ly**2, 0, 1))
    to_edge = np.clip(edge_reach - (lx * 2 - 1), 0, 2)            # how far from the free edge (in columns)
    scaled = smoothstep(GILL + 0.004, GILL + 0.02, s) * (1 - smoothstep(0.985, 1.0, s))
    # Every tile rises towards its edge and drops to the next; thin growth rings follow the edge.
    lift = 0.00042 * (1 - smoothstep(0.0, 1.0, to_edge)) - 0.0005 * (1 - smoothstep(0.0, 0.07, to_edge))
    rings = 0.000010 * np.sin(to_edge * 70 + own[..., 3] * 6)
    h = (lift + rings) * scaled
    tx, ty = (own[..., 0] - 0.5) * 0.17 * scaled, (own[..., 1] - 0.5) * 0.17 * scaled
    gap = (1 - smoothstep(0.0, 0.09, to_edge)) * scaled

    # Colours, linear. Steel back, silver flank, white belly.
    back = smoothstep(0.62, 0.90, t + 0.05 * (cloud - 0.5))
    belly = 1 - smoothstep(0.10, 0.30, t + 0.05 * (cloud - 0.5))
    silver = np.array([0.80, 0.81, 0.79])
    colour = silver * (0.90 + 0.12 * own[..., 2:3]) * (1 - back[..., None]) + np.array([0.145, 0.170, 0.150]) * (0.8 + 0.5 * own[..., 2:3]) * back[..., None]
    colour = colour * (1 - belly[..., None]) + np.array([0.80, 0.79, 0.75]) * belly[..., None]
    # The stripes: dark marks in the middle of the scales of every row on the flank, joined up into lines.
    on_flank = smoothstep(0.30, 0.38, t) * (1 - smoothstep(0.84, 0.92, t)) * scaled
    line = (1 - smoothstep(0.20, 0.42, np.abs(ly) + 0.10 * (fine - 0.5))) * (0.86 + 0.14 * smoothstep(0.1, 0.5, to_edge)) * on_flank
    line *= 0.75 + 0.25 * smoothstep(0.3, 0.6, cloud + 0.15)
    colour *= 1 - 0.90 * line[..., None]
    colour *= 1 - 0.55 * (gap * (1 - 0.6 * belly))[..., None]
    # Warm tint low behind the gills and towards the tail.
    warm = (smoothstep(0.86, 1.0, s) * 0.55 + 0.12 * belly)[..., None]
    colour = colour * (1 - warm) + colour * np.array([1.05, 0.70, 0.36]) * warm
    shine = np.clip(0.93 - 0.42 * back - 0.62 * belly, 0, 1) * (1 - 0.6 * line)
    dull = 0.25 + 0.14 * back + 0.13 * belly + 0.10 * line + 0.22 * gap + 0.08 * (fine - 0.5)

    # The head: bare bone plates under thin skin, smooth, no scales.
    head = 1 - smoothstep(GILL + 0.004, GILL + 0.014, s + 0.018 * np.sin(np.pi * t))
    bone = value_noise((BODY_PX, W), (14, 34), 7, 4)
    plate = np.array([0.66, 0.66, 0.61]) * (0.72 + 0.45 * bone[..., None])
    top = smoothstep(0.66, 0.80, t + 0.08 * (bone - 0.5))[..., None]
    plate = plate * (1 - top) + np.array([0.105, 0.120, 0.100]) * (0.7 + 0.6 * bone[..., None]) * top
    throat = (1 - smoothstep(0.12, 0.30, t))[..., None]
    plate = plate * (1 - throat) + np.array([0.74, 0.71, 0.66]) * throat
    # Pores and dark flecks over the bone, thickest on the brow.
    flecks = smoothstep(0.56, 0.72, value_noise((BODY_PX, W), (60, 150), 9, 3)) * smoothstep(0.35, 0.75, t)
    plate = plate * (1 - 0.6 * flecks[..., None]) * (0.8 + 0.35 * cloud[..., None])
    # Seams: around the gill cover, across the cheek, the lips.
    def seam(d, width):
        return np.exp(-(d / width) ** 2)
    curve = GILL - 0.030 * (2 * t - 0.95) ** 2 * 1.3
    cheek = 0.165 - 0.030 * (2 * t - 0.95) ** 2
    seams = 0.8 * seam(s - cheek, 0.0028) * smoothstep(0.18, 0.3, t) * (1 - smoothstep(0.75, 0.85, t))
    seams += 0.5 * seam((t - 0.42) - 0.25 * (s - 0.2), 0.012) * smoothstep(0.166, 0.176, s) * (1 - smoothstep(0.235, 0.25, s))
    gill_shadow = smoothstep(-0.004, 0.0, s - curve) * (1 - smoothstep(0.0, 0.016, s - curve)) * smoothstep(0.06, 0.2, t) * (1 - smoothstep(0.86, 0.96, t))
    mouth = seam(t - MOUTH(s), 0.012) * (1 - smoothstep(0.098, 0.106, s))
    ring = np.hypot((s - 0.093) * BODY, (t - 0.60) * girth)       # m from the eye's middle
    socket = seam(ring - 0.0104, 0.0010)
    nostril = seam(np.hypot((s - 0.040) * BODY, (t - 0.70) * girth), 0.0014)
    plate = plate * (1 - 0.75 * np.clip(seams + socket + 1.2 * nostril, 0, 1))[..., None]
    plate = plate * (1 - 0.92 * mouth[..., None])
    h_head = 0.00060 * bone - 0.00012 * flecks - 0.0007 * np.clip(seams, 0, 1) - 0.0016 * mouth - 0.0008 * socket - 0.001 * nostril

    k = head[..., None]
    albedo[rows] = (colour * (1 - k) + plate * k) * (1 - 0.8 * gill_shadow[..., None])
    height[rows] = h * (1 - head) + h_head * head - 0.0016 * gill_shadow
    tilt[0][rows], tilt[1][rows] = tx * (1 - head), ty * (1 - head)
    metal[rows] = (shine * (1 - head) + (0.72 - 0.50 * top[..., 0] - 0.40 * throat[..., 0] - 0.3 * flecks) * (1 - mouth) * head) * (1 - gill_shadow)
    rough[rows] = dull * (1 - head) + (0.27 + 0.30 * bone + 0.15 * flecks + 0.2 * mouth) * head + 0.2 * gill_shadow
    ao[rows] = 1 - 0.35 * gap * (1 - head) - 0.6 * gill_shadow - 0.5 * mouth * head - 0.3 * np.clip(seams, 0, 1) * head
    alpha[rows] = 1

    # ---------------------------------------------------------------- fins
    red, amber, dark = np.array([0.62, 0.085, 0.022]), np.array([0.70, 0.30, 0.055]), np.array([0.020, 0.018, 0.018])
    for name, rays, tint in (("tail", 19, None), ("dorsal", 9, 0.35), ("anal", 11, 0.8), ("pectoral", 11, 0.25), ("pelvic", 9, 0.5), ("adipose", 0, 0.4)):
        x0, y0, x1, y1 = FINS[name]
        fw, fh = x1 - x0, y1 - y0
        u = np.repeat(((np.arange(fw) + 0.5) / fw)[None], fh, 0)
        v = np.repeat((1 - (np.arange(fh) + 0.5) / fh)[:, None], fw, 1)
        # Rays: jointed bone rods that split towards the edge, thin skin between them.
        wobble = 0.012 * (value_noise((fh, fw), (3, 3), 11) - 0.5) * v
        q = (u + wobble) * max(rays, 1)
        d = np.abs(q - np.floor(q) - 0.5) * 2                     # 0 on a ray .. 1 between two
        split = smoothstep(0.35, 0.6, v)
        d2 = np.abs((q * 2) - np.floor(q * 2) - 0.5) * 2
        rod = (1 - smoothstep(0.10, 0.45, d)) * (1 - split) + (1 - smoothstep(0.12, 0.55, d2)) * split
        if not rays:
            rod *= 0
        joints = 0.5 + 0.5 * np.sin(v * 95 + np.floor(q) * 2.1)
        speck = value_noise((fh, fw), (6, 6), 13 + rays)
        if name == "tail":                                       # the lower lobe is the red one; both end in black
            lower = smoothstep(0.30, 0.72, u)[..., None]
            base = amber * (1 - lower) + red * lower
            rim = smoothstep(0.70, 0.93, v + 0.14 * (speck - 0.5))
        else:
            base = amber * (1 - tint) + red * tint
            rim = smoothstep(0.82, 1.0, v + 0.2 * (speck - 0.5)) * (0.9 if name == "dorsal" else 0.35)
        base = base * (0.65 + 0.6 * speck[..., None])
        base = base * (1 - 0.35 * rod[..., None] * (1 - 0.5 * joints[..., None]))
        root = 1 - smoothstep(0.0, 0.22, v)
        base = base * (1 - 0.5 * root[..., None]) + np.array([0.42, 0.40, 0.34]) * 0.5 * root[..., None]
        base = base * (1 - rim[..., None]) + dark * rim[..., None]
        # The edge frays between the rays, with a nick here and there.
        nicks = value_noise((fh, fw), (1, 24), 17 + rays, 2)
        limit = 1 - 0.045 * smoothstep(0.2, 1, d2) - 0.10 * smoothstep(0.62, 0.8, nicks) - 0.02
        corner = 0.10
        limit -= corner * (smoothstep(0.93, 1.0, u) + (1 - smoothstep(0.0, 0.05, u)))
        inside = smoothstep(-0.006, 0.006, limit - v)
        # (bleed the colour past the edge: the small mips mix with it)
        box = (slice(y0, y1), slice(x0, x1))
        albedo[box], alpha[box] = base, inside
        height[box] = 0.00035 * rod * (0.75 + 0.25 * joints)
        rough[box] = 0.42 - 0.08 * rod
        metal[box] = 0.0
        thin[box] = (0.75 - 0.45 * rod) * (1 - 0.6 * rim) * (1 - 0.6 * root)
        ao[box] = 1 - 0.25 * (1 - rod) * root

    # ---------------------------------------------------------------- eye: a wide black pupil in a silver-gold iris
    x0, y0, x1, y1 = FINS["eye"]
    n = x1 - x0
    yy, xx = np.mgrid[0:n, 0:n] / (n - 1) * 2 - 1
    r, a = np.hypot(xx, yy), np.arctan2(yy, xx)
    streak = value_noise((n, n), (12, 12), 23)
    iris = np.array([0.50, 0.44, 0.25]) * (0.65 + 0.7 * streak[..., None])
    iris = iris * (1 - 0.6 * smoothstep(0.80, 0.98, r))[..., None] * (1 - 0.55 * np.exp(-((yy + 0.75) / 0.35) ** 2))[..., None]
    pupil = (1 - smoothstep(0.47, 0.52, r + 0.03 * np.cos(a)))[..., None]
    box = (slice(y0, y0 + n), slice(x0, x1))
    albedo[box] = iris * (1 - pupil) + 0.004 * pupil
    alpha[box], rough[box], metal[box] = 1, 0.06, 0.55 * (1 - pupil[..., 0]) * (1 - smoothstep(0.85, 1, r))
    x0, y0, x1, y1 = FINS["tooth"]
    box = (slice(y0, y1), slice(x0, x1))
    albedo[box], alpha[box], rough[box] = np.array([0.78, 0.74, 0.62]), 1, 0.22
    return albedo, alpha, height, tilt, ao, rough, metal, thin


def textures():
    albedo, alpha, height, tilt, ao, rough, metal, thin = draw()
    # Metres a pixel covers: along the body, and around it at its deepest (fins: about the same).
    px = (0.235 * BODY * 1.12 / BODY_PX, BODY / W)
    out = os.path.join(ASSETS, "textures", "wildlife")
    files = {k: os.path.join(out, f"{NAME}_{k}.{e}") for k, e in (("albedo", "png"), ("normal", "jpg"), ("orm", "jpg"), ("thin_mask", "jpg"))}
    save(files["albedo"], np.dstack([srgb(albedo), alpha]))
    save(files["normal"], normal_map(height, px, (tilt[0], tilt[1])))
    save(files["orm"], np.dstack([ao, np.clip(rough, 0.05, 1), np.clip(metal, 0, 1)]))
    save(files["thin_mask"], np.clip(thin, 0, 1)[::2, ::2])
    return files


def main():
    args = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    args.add_argument("--lookdev", help="also render it with Cycles into this folder")
    options = args.parse_args()
    bpy.ops.wm.read_factory_settings(use_empty=True)
    files = textures()
    look = material(NAME, files)
    levels = [build(34, 14, 2, True), build(18, 8, 1, False), build(9, 4, 1, False), build(5, 3, 1, False)]
    objects = [m.object(f"{NAME}_LOD{i}", look) for i, m in enumerate(levels)]
    export(NAME, objects)
    game_material(NAME, iridescence=0.35, iridescenceThickness=235.0, translucency=0.6, translucencyColor=[1.0, 0.75, 0.45],
                  translucencyTexture=f"textures/wildlife/{NAME}_thin_mask.jpg")
    if options.lookdev:
        lookdev(objects, options.lookdev, [("fish_side", (0.75, 0.0, 0.08), (0, -0.02, 0), 55), ("fish_front", (0.28, 0.42, 0.07), (0, 0.08, 0), 55),
                                           ("fish_close", (0.26, 0.05, 0.05), (0, 0.03, 0.0), 50)])


main()
