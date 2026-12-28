#!/usr/bin/env python3
"""The savanna plant set's leaf and grass atlases (numpy and Pillow; no Blender).

    python3 atlas.py [--sheet] [--only thorn,broad,grass,tall]

The savanna plants are built with the jungle's tools (``../jungle``: ``leaves.py`` packs atlases,
``plants.py`` builds meshes, ``bake.py`` bakes sprays to cards). Importing this module points those tools
at the savanna set: its name, its cache folders, its scans, its drawn sprites and its three atlases.
Every other script here imports it first.

    thorn   thorn trees: drawn feather leaves, thorns, galls and pods, and the baked twig sprays
    broad   broad-leaved trees and shrubs: scanned leaves and bare twigs, baked sprays, succulent leaves
    grass   scanned dry blades, tufts, sprigs and seed heads, drawn seed heads, and the baked tuft cards

A thorn tree's leaf is a feather of feathers a few centimetres long with leaflets of a millimetre or two;
no scan of one is to be had, so they are drawn here (``draw_*``), as the jungle's palm leaflets are. Grass
blades and tufts are Poly Haven scans (CC0) with their dry colour maps.
"""
import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "homestead"))
sys.path.insert(0, os.path.join(HERE, "..", "jungle"))
sys.path.insert(0, HERE)

import leaves as lv  # noqa: E402
from leaves import _noise, _normal_from_height, sprite  # noqa: E402

SS = 4  # drawn sprites are painted this many times larger and scaled down, for soft edges


# ---------------------------------------------------------------------------------------------- painting


class Paint:
    """A sprite being drawn: colour with coverage, and a height picture for its normal map.

    Coordinates are pixels of the finished sprite, x from the left and y **up from the bottom** (the stalk
    end), as floats. Colours are 0..1 as shown on screen.
    """

    def __init__(self, w, h, ground=(0.4, 0.42, 0.25)):
        self.w, self.h = w, h
        g = tuple(int(c * 255) for c in ground)
        self.im = Image.new("RGBA", (w * SS, h * SS), g + (0,))   # the ground colour bleeds into soft edges
        self.hi = Image.new("L", (w * SS, h * SS), 0)
        self.d, self.dh = ImageDraw.Draw(self.im), ImageDraw.Draw(self.hi)

    def _p(self, p):
        return (p[0] * SS, (self.h - p[1]) * SS)

    @staticmethod
    def _c(colour):
        return tuple(int(max(0.0, min(1.0, c)) * 255) for c in colour) + (255,)

    def line(self, pts, width, colour, height=0.5):
        """A stroke through ``pts``, ``width`` pixels wide."""
        q = [self._p(p) for p in pts]
        self.d.line(q, fill=self._c(colour), width=max(1, round(width * SS)), joint="curve")
        self.dh.line(q, fill=int(height * 255), width=max(1, round(width * SS)), joint="curve")

    def poly(self, pts, colour, height=0.5):
        q = [self._p(p) for p in pts]
        self.d.polygon(q, fill=self._c(colour))
        self.dh.polygon(q, fill=int(height * 255))

    def oval(self, centre, length, width, angle, colour, height=0.5):
        """An ellipse ``length`` by ``width`` pixels, its long axis at ``angle`` radians from +x."""
        c, s = math.cos(angle), math.sin(angle)
        pts = []
        for k in range(14):
            a = 2 * math.pi * k / 14
            x, y = 0.5 * length * math.cos(a), 0.5 * width * math.sin(a)
            pts.append((centre[0] + x * c - y * s, centre[1] + x * s + y * c))
        self.poly(pts, colour, height)

    def result(self, rough=0.5, bump=0.8, grain=0.12, seed=1):
        """colour, alpha, normal, orm arrays of the finished size."""
        rgba = np.asarray(self.im.resize((self.w, self.h), Image.BOX), dtype=np.float32) / 255.0
        height = np.asarray(self.hi.filter(ImageFilter.GaussianBlur(SS * 0.8)).resize((self.w, self.h), Image.BOX), dtype=np.float32) / 255.0
        rng = np.random.default_rng(seed)
        fine = _noise((self.h, self.w), (max(2, self.h // 5), max(2, self.w // 5)), rng)
        colour = rgba[..., :3] * (1.0 - grain + 2 * grain * fine[..., None])
        normal = _normal_from_height(height * 4.0, bump)
        orm = np.dstack([np.ones_like(fine), rough + 0.1 * (fine - 0.5), np.zeros_like(fine)]).astype(np.float32)
        return np.clip(colour, 0, 1), rgba[..., 3].copy(), normal, orm


def _vary(rng, colour, amount=0.12):
    """``colour`` a little lighter or darker and a little warmer or cooler."""
    v = 1.0 + rng.uniform(-amount, amount)
    return (colour[0] * v * (1.0 + rng.uniform(-0.05, 0.05)), colour[1] * v, colour[2] * v * (1.0 + rng.uniform(-0.08, 0.08)))


def _mix(a, b, t):
    return tuple(a[i] * (1 - t) + b[i] * t for i in range(3))


# ----------------------------------------------------------------------------------- drawn: thorn trees

LEAF_GREEN = (0.26, 0.33, 0.15)


def draw_feather_leaf(seed=1, pairs=5, leaflets=9, w=88, h=112, green=LEAF_GREEN):
    """A thorn tree's leaf: a stalk with ``pairs`` side feathers, each lined with tiny leaflets."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=green)
    cx = w * 0.5
    top = h * 0.9
    p.line([(cx, 0), (cx, top)], 1.2, (0.46, 0.47, 0.24), 0.7)
    for i in range(pairs):
        t = (i + 0.6) / pairs
        y = top * (0.2 + 0.8 * t)
        reach = w * 0.47 * (0.72 + 0.28 * math.sin(math.pi * min(1.0, t * 1.15) ** 0.8))
        for side in (-1, 1):
            ang = math.radians(rng.uniform(52, 66))          # from the stalk
            dx, dy = side * math.sin(ang), math.cos(ang)
            tip = (cx + dx * reach, y + dy * reach)
            p.line([(cx, y), tip], 0.7, (0.44, 0.46, 0.24), 0.6)
            for k in range(leaflets):
                f = (k + 0.7) / (leaflets + 0.4)
                at = (cx + dx * reach * f, y + dy * reach * f)
                size = reach / leaflets * 2.3 * (1.0 - 0.3 * f)
                for s2 in (-1, 1):                            # a leaflet to each side of the feather's rib
                    a2 = math.atan2(dy, dx) + s2 * math.radians(rng.uniform(55, 75))
                    c = (at[0] + math.cos(a2) * size * 0.45, at[1] + math.sin(a2) * size * 0.45)
                    p.oval(c, size, size * 0.42, a2, _vary(rng, green, 0.16), 0.9)
    return p.result(rough=0.5, bump=0.5, seed=seed)


def draw_thorn(seed=1, w=20, h=160):
    """A straight white spine, browner at its tip."""
    p = Paint(w, h, ground=(0.8, 0.78, 0.7))
    for k in range(24):
        f0, f1 = k / 24, (k + 1) / 24
        half0, half1 = w * 0.36 * (1 - f0) ** 0.8 + 0.5, w * 0.36 * (1 - f1) ** 0.8 + 0.5
        col = _mix((0.84, 0.82, 0.73), (0.42, 0.27, 0.17), max(0.0, (f0 - 0.72) / 0.28))
        col = _mix((0.6, 0.57, 0.5), col, min(1.0, f0 / 0.08))
        p.poly([(w / 2 - half0, f0 * h), (w / 2 + half0, f0 * h), (w / 2 + half1, f1 * h), (w / 2 - half1, f1 * h)], col, 0.9)
    return p.result(rough=0.35, bump=1.2, grain=0.05, seed=seed)


def draw_twig(seed=1, w=28, h=384, colour=(0.36, 0.31, 0.27), knots=7):
    """A strip of twig bark to wrap round a thin tube: full width, with leaf scars along it."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=colour)
    p.poly([(0, 0), (w, 0), (w, h), (0, h)], colour, 0.5)
    for k in range(knots):
        y = h * (k + rng.uniform(0.2, 0.8)) / knots
        p.oval((rng.uniform(0.2, 0.8) * w, y), w * 0.5, 3.0, 0.0, _mix(colour, (0.16, 0.13, 0.11), 0.6), 0.9)
    colour_a, alpha, normal, orm = p.result(rough=0.7, bump=1.0, grain=0.2, seed=seed)
    streak = _noise((h, w), (30, 5), rng)
    return np.clip(colour_a * (0.82 + 0.36 * streak[..., None]), 0, 1), np.ones_like(alpha), normal, orm


def draw_gall(seed=1, w=64, h=64):
    """A whistling thorn's swollen thorn base: a hollow black-brown bulb the ants live in."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=(0.14, 0.10, 0.08))
    for k in range(12, 0, -1):
        f = k / 12
        p.oval((w / 2, h / 2), w * 0.9 * f, h * 0.84 * f, 0.0, _mix((0.26, 0.15, 0.10), (0.10, 0.07, 0.06), f ** 0.7), 1.0 - 0.8 * f * f)
    for _ in range(3):  # the ants' doors
        p.oval((w * rng.uniform(0.3, 0.7), h * rng.uniform(0.3, 0.7)), 3.5, 3.5, 0.0, (0.03, 0.02, 0.02), 0.2)
    return p.result(rough=0.45, bump=1.5, grain=0.2, seed=seed)


def draw_pod(seed=1, w=96, h=96):
    """An umbrella thorn's pod: a pale flat band wound into a loose spiral."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=(0.62, 0.52, 0.34))
    pts = []
    for k in range(40):
        a = k / 39 * 3.6 * math.pi + rng.uniform(-0.05, 0.05)
        r = w * (0.12 + 0.3 * k / 39)
        pts.append((w / 2 + r * math.cos(a), h / 2 + r * math.sin(a) * 0.9))
    p.line(pts, 6.5, (0.66, 0.56, 0.36), 0.8)
    p.line(pts, 2.0, (0.74, 0.65, 0.44), 1.0)
    return p.result(rough=0.6, bump=1.0, grain=0.18, seed=seed)


def draw_puff(seed=1, w=40, h=40, colour=(0.93, 0.9, 0.7)):
    """A thorn tree's flower: a small ball of stamens."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=colour)
    for _ in range(90):
        a, r = rng.uniform(0, 2 * math.pi), w * 0.42 * math.sqrt(rng.uniform(0, 1))
        c = (w / 2 + r * math.cos(a), h / 2 + r * math.sin(a))
        p.line([(w / 2, h / 2), c], 0.6, _vary(rng, colour, 0.08), 0.8)
        p.oval(c, 2.0, 2.0, 0.0, _vary(rng, colour, 0.1), 1.0)
    return p.result(rough=0.7, bump=0.6, grain=0.05, seed=seed)


# ------------------------------------------------------------------------------- drawn: succulent leaves


def draw_succulent(seed=1, w=72, h=420, colour=(0.34, 0.44, 0.33), edge=(0.5, 0.28, 0.18), teeth=16, bands=0, taper=1.4):
    """A thick stiff leaf: an aloe's (toothed red-brown edges) or, with ``bands``, a wild sisal's (cross bands)."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=colour)
    rows = 40
    for k in range(rows):
        f0, f1 = k / rows, (k + 1) / rows
        h0, h1 = [w * 0.44 * (min(1.0, 0.75 + f * 2.0) * (1.0 - f ** taper) + 0.02) for f in (f0, f1)]
        base = colour
        if bands:
            base = _mix(colour, (colour[0] * 0.55, colour[1] * 0.6, colour[2] * 0.55), 0.5 + 0.5 * math.sin(f0 * bands * 2 * math.pi + rng.uniform(-0.6, 0.6)))
        base = _mix(base, edge, max(0.0, (f0 - 0.9) / 0.1) * 0.8)
        p.poly([(w / 2 - h0, f0 * h), (w / 2 + h0, f0 * h), (w / 2 + h1, f1 * h), (w / 2 - h1, f1 * h)], _vary(rng, base, 0.05), 0.4)
        p.line([(w / 2 - h0, f0 * h), (w / 2 - h1, f1 * h)], 1.2, edge, 0.9)
        p.line([(w / 2 + h0, f0 * h), (w / 2 + h1, f1 * h)], 1.2, edge, 0.9)
    for k in range(teeth):
        f = (k + 0.5) / teeth * 0.92
        half = w * 0.44 * (min(1.0, 0.75 + f * 2.0) * (1.0 - f ** taper) + 0.02)
        for side in (-1, 1):
            x = w / 2 + side * half
            p.poly([(x, f * h - 3), (x + side * 3.2, f * h + 1.5), (x, f * h + 4)], edge, 1.0)
    colour_a, alpha, normal, orm = p.result(rough=0.35, bump=0.8, grain=0.06, seed=seed)
    x = np.linspace(-1, 1, w, dtype=np.float32)[None, :]
    colour_a *= (0.86 + 0.14 * (1 - x * x))[..., None]      # a rounded section: darker towards the edges
    return np.clip(colour_a, 0, 1), alpha, normal, orm


def draw_rib(seed=1, w=64, h=256, colour=(0.33, 0.43, 0.27)):
    """The skin of one side of a candelabra euphorbia's rib: the valley at the left edge, the spiny ridge at the right."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=colour)
    for k in range(w):
        f = k / (w - 1)
        col = _mix((colour[0] * 0.62, colour[1] * 0.66, colour[2] * 0.62), (colour[0] * 1.12, colour[1] * 1.1, colour[2] * 0.95), f ** 0.8)
        p.line([(k + 0.5, 0), (k + 0.5, h)], 1.0, col, 0.2 + 0.7 * f)
    p.line([(w - 2.5, 0), (w - 2.5, h)], 3.0, (0.55, 0.5, 0.36), 1.0)      # the horny ridge
    for k in range(8):
        y = h * (k + 0.5) / 8
        for dy in (-3.0, 3.0):
            p.line([(w - 3, y + dy), (w - 9, y + dy * 2.2)], 1.3, (0.26, 0.2, 0.16), 1.0)   # paired spines
        p.oval((w - 3.5, y), 6, 4, 0, (0.4, 0.33, 0.24), 1.0)
    colour_a, alpha, normal, orm = p.result(rough=0.45, bump=1.0, grain=0.1, seed=seed)
    blotch = _noise((h, w), (9, 3), rng)
    return np.clip(colour_a * (0.9 + 0.2 * blotch[..., None]), 0, 1), np.ones_like(alpha), normal, orm


# -------------------------------------------------------------------------------------- drawn: seed heads

STRAW = (0.76, 0.64, 0.38)
RUST = (0.50, 0.27, 0.14)
AWN = (0.22, 0.13, 0.08)


def draw_culm(seed=1, w=20, h=512, colour=STRAW, node=(0.45, 0.3, 0.18), nodes=4):
    """A grass stem to wrap round a thin tube: straw, with darker joints."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=colour)
    p.poly([(0, 0), (w, 0), (w, h), (0, h)], colour, 0.5)
    for k in range(nodes):
        y = h * (k + 0.5 + rng.uniform(-0.15, 0.15)) / nodes
        p.poly([(0, y - 5), (w, y - 5), (w, y + 5), (0, y + 5)], node, 0.9)
        p.poly([(0, y + 5), (w, y + 5), (w, y + 60), (0, y + 60)], _mix(colour, (0.82, 0.74, 0.5), 0.6), 0.6)   # the leaf sheath above it
    colour_a, alpha, normal, orm = p.result(rough=0.45, bump=0.8, grain=0.1, seed=seed)
    streak = _noise((h, w), (40, 4), rng)
    return np.clip(colour_a * (0.88 + 0.24 * streak[..., None]), 0, 1), np.ones_like(alpha), normal, orm


def _stalk(p, pts, width, colour):
    p.line(pts, width, colour, 0.7)


def draw_red_oat(seed=1, w=176, h=300):
    """Red oat grass's seed head: nodding wedge-shaped clusters of rusty spikelets with dark bent awns, each
    in the lap of a boat-shaped red-brown leaf."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=RUST)
    cx = w * 0.5
    spine = [(cx + 10 * math.sin(k / 10 * 1.6 + seed), h * k / 10 * 0.93) for k in range(11)]
    _stalk(p, spine, 1.6, (0.62, 0.42, 0.24))
    n = 9
    for i in range(n):
        f = 0.3 + 0.66 * (i + rng.uniform(0.2, 0.8)) / n
        j = min(9, int(f * 10))
        at = spine[j]
        side = 1 if i % 2 else -1
        reach = rng.uniform(26, 44)
        droop = rng.uniform(0.25, 0.75)                     # how far the cluster hangs
        mid = (at[0] + side * reach * 0.55, at[1] + reach * 0.35)
        end = (at[0] + side * reach, at[1] + reach * (0.35 - droop))
        _stalk(p, [at, mid, end], 1.0, (0.58, 0.38, 0.22))
        ang = math.atan2(end[1] - mid[1], end[0] - mid[0])
        p.oval((mid[0] + math.cos(ang) * 9, mid[1] + math.sin(ang) * 9 + 2), 28, 5, ang, _vary(rng, (0.5, 0.3, 0.18), 0.1), 0.6)   # the spathe
        for s in range(rng.integers(4, 8)):
            a2 = ang + rng.uniform(-0.45, 0.45)
            c = (end[0] + math.cos(a2) * 9, end[1] + math.sin(a2) * 9)
            p.oval(c, 20, 5.5, a2, _vary(rng, (0.44, 0.22, 0.12), 0.16), 0.9)
            tip = (c[0] + math.cos(a2) * 9, c[1] + math.sin(a2) * 9)
            knee = (tip[0] + math.cos(a2) * 16, tip[1] + math.sin(a2) * 16)
            a3 = a2 + rng.uniform(-0.9, 0.9)
            p.line([tip, knee, (knee[0] + math.cos(a3) * 26, knee[1] + math.sin(a3) * 26)], 0.7, AWN, 0.8)
    return p.result(rough=0.55, bump=0.9, seed=seed)


def draw_thatch(seed=1, w=200, h=460):
    """Thatching grass's seed head: a loose, open plume of paired woolly spikes on hair-thin stalks, each pair
    out of a narrow reddish leaf."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=(0.7, 0.55, 0.36))
    cx = w * 0.5
    spine = [(cx + 8 * math.sin(k / 12 * 2.2 + seed * 1.7), h * k / 12 * 0.95) for k in range(13)]
    _stalk(p, spine, 1.5, (0.66, 0.46, 0.27))

    def pair(at, ang, size):
        for da in (-0.32, 0.32):
            a2 = ang + da + rng.uniform(-0.12, 0.12)
            pts = [(at[0] + math.cos(a2) * size * k / 5, at[1] + math.sin(a2) * size * k / 5) for k in range(6)]
            p.line(pts, 2.6, _vary(rng, (0.80, 0.72, 0.56), 0.08), 0.9)
            for q in pts[1:]:
                a3 = a2 + rng.uniform(-1.0, 1.0)
                p.line([q, (q[0] + math.cos(a3) * 9, q[1] + math.sin(a3) * 9)], 0.5, (0.36, 0.24, 0.15), 0.7)   # awns
                p.line([q, (q[0] + math.cos(a2 + 1.4) * 3, q[1] + math.sin(a2 + 1.4) * 3)], 0.5, (0.9, 0.86, 0.74), 0.9)  # hairs

    n = 9
    for i in range(n):
        f = 0.2 + 0.78 * (i + rng.uniform(0.2, 0.8)) / n
        j = min(11, int(f * 12))
        at = spine[j]
        side = 1 if i % 2 else -1
        a = math.pi / 2 - side * math.radians(rng.uniform(18, 42))
        reach = rng.uniform(28, 56) * (1.15 - 0.5 * f)
        tip = (at[0] + math.cos(a) * reach, at[1] + math.sin(a) * reach)
        p.oval(((at[0] + tip[0]) / 2, (at[1] + tip[1]) / 2), reach * 1.05, 2.8, a, _vary(rng, (0.62, 0.45, 0.28), 0.1), 0.6)   # the spathe
        _stalk(p, [at, tip], 0.7, (0.6, 0.42, 0.25))
        pair(tip, a + rng.uniform(-0.3, 0.3), rng.uniform(15, 22))
        if rng.random() < 0.6:
            a2 = a + side * rng.uniform(0.3, 0.7)
            t2 = (at[0] + math.cos(a2) * reach * 0.6, at[1] + math.sin(a2) * reach * 0.6)
            _stalk(p, [at, t2], 0.6, (0.6, 0.42, 0.25))
            pair(t2, a2, rng.uniform(13, 18))
    return p.result(rough=0.6, bump=0.8, seed=seed)


def draw_spear(seed=1, w=120, h=380):
    """Spear grass's seed head: one narrow spike of overlapping spikelets whose long dark awns twist together
    into a tangled tail past its tip."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=(0.5, 0.42, 0.25))
    cx = w * 0.5
    spike_top = h * 0.56
    lean = rng.uniform(-0.12, 0.12)
    _stalk(p, [(cx, 0), (cx + lean * spike_top, spike_top)], 1.5, (0.66, 0.56, 0.32))
    for k in range(20):
        f = (k + 0.5) / 20
        y = h * 0.1 + (spike_top - h * 0.1) * f
        side = 1 if k % 2 else -1
        p.oval((cx + lean * y + side * 2.5, y), 22, 4.2, math.pi / 2 - side * 0.14, _vary(rng, _mix((0.55, 0.47, 0.27), (0.48, 0.32, 0.19), f), 0.1), 0.9)
    awns = 9
    for k in range(awns):
        y0 = h * 0.1 + (spike_top - h * 0.1) * (0.35 + 0.65 * k / awns)
        pts = [(cx + lean * y0, y0)]
        ph, amp = rng.uniform(0, 6), rng.uniform(5, 16)
        for s in range(1, 15):
            f = s / 14
            y = y0 + (h * 0.97 - y0) * f
            pts.append((cx + lean * spike_top + amp * f * math.sin(f * 7.0 + ph) + 18 * f * f * math.sin(seed * 2.1), y))
        p.line(pts, 0.9, _vary(rng, AWN, 0.2), 0.8)
    return p.result(rough=0.55, bump=0.9, seed=seed)


def draw_cat_tail(seed=1, w=44, h=400, colour=(0.38, 0.33, 0.2)):
    """A dropseed's seed head: a long narrow dark spike, like a cat's tail."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=colour)
    p.line([(w / 2, 0), (w / 2, h * 0.98)], 1.2, (0.6, 0.52, 0.3), 0.5)
    for k in range(150):
        f = rng.uniform(0.08, 1.0)
        half = w * 0.3 * (1.0 - f ** 2.5) * min(1.0, 0.4 + f * 4)
        x = w / 2 + rng.uniform(-1, 1) * half
        p.oval((x, f * h * 0.98), 7, 2.4, math.pi / 2 + rng.uniform(-0.35, 0.35), _vary(rng, colour, 0.25), 0.9)
    return p.result(rough=0.6, bump=1.0, seed=seed)


def draw_bristle(seed=1, w=56, h=190, colour=(0.62, 0.52, 0.44)):
    """A wire grass's seed head: a short spike in a fuzz of fine bristles."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=colour)
    p.line([(w / 2, 0), (w / 2, h * 0.9)], 1.2, (0.6, 0.5, 0.32), 0.5)
    for k in range(130):
        f = rng.uniform(0.22, 0.97)
        y = f * h
        a = math.pi / 2 + rng.choice((-1, 1)) * rng.uniform(0.25, 0.75)
        r = rng.uniform(8, 20) * (1.0 - 0.5 * f)
        p.line([(w / 2, y), (w / 2 + math.cos(a) * r, y + math.sin(a) * r)], 0.55, _vary(rng, (0.72, 0.62, 0.5), 0.12), 0.8)
    for k in range(40):
        f = rng.uniform(0.22, 0.95)
        p.oval((w / 2 + rng.uniform(-3, 3), f * h), 7, 3.0, math.pi / 2, _vary(rng, (0.5, 0.4, 0.3), 0.15), 1.0)
    return p.result(rough=0.6, bump=0.8, seed=seed)


# --------------------------------------------------------------------------------------- the savanna set


_alphas, _seeds = {}, None
_SEEDS = os.path.join(HERE, ".cache", "seeds.json")


def _largest(src, rect):
    """A pixel (x, y) of the largest opaque piece inside ``rect`` of a scan: the ``seed`` of a thin, bent
    leaf whose bounding box's middle is empty. Kept in ``.cache/seeds.json`` (finding them takes a while)."""
    global _seeds
    import json
    if _seeds is None:
        _seeds = json.load(open(_SEEDS)) if os.path.exists(_SEEDS) else {}
    key = f"{src}:{','.join(str(v) for v in rect)}"
    if key in _seeds:
        return tuple(_seeds[key])
    if src not in _alphas:
        _alphas[src] = lv._load(src)[1]
    alpha = _alphas[src]
    x0, y0, x1, y1 = rect
    m = alpha[y0:y1:4, x0:x1:4] > 0.4
    h, w = m.shape
    best, best_n = None, 0
    for y in range(h):
        for x in np.nonzero(m[y])[0]:
            if not m[y, x]:
                continue
            stack, n, first = [(y, x)], 0, (int(x), int(y))
            m[y, x] = False
            while stack:
                cy, cx = stack.pop()
                n += 1
                for ny in (cy - 1, cy, cy + 1):
                    for nx in (cx - 1, cx, cx + 1):
                        if 0 <= ny < h and 0 <= nx < w and m[ny, nx]:
                            m[ny, nx] = False
                            stack.append((ny, nx))
            if n > best_n:
                best, best_n = first, n
    _seeds[key] = [x0 + best[0] * 4, y0 + best[1] * 4]
    os.makedirs(os.path.dirname(_SEEDS), exist_ok=True)
    json.dump(_seeds, open(_SEEDS, "w"), indent=1, sort_keys=True)
    return tuple(_seeds[key])


def scan(name, src, rect, **kw):
    """A sprite cut from a scan as its largest connected piece inside ``rect``."""
    return sprite(name, src, rect, seed=_largest(src, rect), **kw)


def drawn(name, cell):
    return sprite(name, "proc:" + name, None, cell=cell, whole=True)


def baked(name, cell):
    """A card baked by sprays.py. ``cell`` gives its area in the atlas; its shape follows the baked picture."""
    path = os.path.join(HERE, ".cache", "bakes", name + "_albedo.png")
    if os.path.exists(path):
        w, h = Image.open(path).size
        area = cell[0] * cell[1]
        cell = (int(round(math.sqrt(area * w / h) / 2) * 2), int(round(math.sqrt(area * h / w) / 2) * 2))
    return sprite(name, "bake:" + name, None, cell=cell, whole=True)


lv.SET = "savanna"
lv.DEFAULT_OUT = os.path.join(HERE, ".cache", "textures")
lv.BAKES = os.path.join(HERE, ".cache", "bakes")

lv.SOURCES = {
    "blades": ("grass_medium_02", "grass_medium_02", True, "dry_diff"),
    "tufts": ("grass_medium_01", "grass_medium_01", True, "dry_diff"),
    "lawn": ("grass_bermuda_01", "grass_bermuda_01", True),
    "oval": ("searsia_lucida", "searsia_lucida", True),
    "twigs": ("searsia_burchellii", "searsia_burchellii", True),
    "small": ("shrub_04", "shrub_04", True),
    "narrow": ("shrub_02", "shrub_02", True),
}

lv.PROCEDURAL = {
    "feather_a": lambda: draw_feather_leaf(1, pairs=4, leaflets=8),
    "feather_b": lambda: draw_feather_leaf(2, pairs=5, leaflets=9),
    "feather_long_a": lambda: draw_feather_leaf(3, pairs=9, leaflets=11, w=96, h=176, green=(0.30, 0.38, 0.16)),
    "feather_long_b": lambda: draw_feather_leaf(4, pairs=11, leaflets=12, w=96, h=176, green=(0.32, 0.39, 0.15)),
    "thorn": lambda: draw_thorn(1),
    "thorn_green": lambda: tuple(a * np.array([0.62, 0.8, 0.5], np.float32) if i == 0 else a for i, a in enumerate(draw_thorn(2))),
    "twig_grey": lambda: draw_twig(1),
    "twig_red": lambda: draw_twig(2, colour=(0.42, 0.26, 0.2)),
    "twig_green": lambda: draw_twig(3, colour=(0.38, 0.46, 0.24), knots=5),
    "twig_yellow": lambda: draw_twig(4, colour=(0.62, 0.62, 0.3), knots=5),
    "gall_a": lambda: draw_gall(1),
    "gall_b": lambda: draw_gall(2),
    "pod": lambda: draw_pod(1),
    "puff_cream": lambda: draw_puff(1),
    "puff_yellow": lambda: draw_puff(2, colour=(0.95, 0.8, 0.25)),
    "aloe_leaf": lambda: draw_succulent(1),
    "sisal_leaf": lambda: draw_succulent(2, w=64, h=480, colour=(0.3, 0.42, 0.26), edge=(0.5, 0.42, 0.25), teeth=0, bands=7, taper=3.0),
    "rib": lambda: draw_rib(1),
    "culm": lambda: draw_culm(1),
    "culm_red": lambda: draw_culm(2, colour=(0.66, 0.44, 0.26), node=(0.36, 0.2, 0.14)),
    "red_oat_a": lambda: draw_red_oat(1),
    "red_oat_b": lambda: draw_red_oat(2),
    "thatch_a": lambda: draw_thatch(1),
    "thatch_b": lambda: draw_thatch(2),
    "spear_a": lambda: draw_spear(1),
    "spear_b": lambda: draw_spear(2),
    "cat_tail": lambda: draw_cat_tail(1),
    "bristle": lambda: draw_bristle(1),
}

DRY = (1.0, 0.94, 0.8)      # a scan's green taken towards the dry season

lv.ATLASES = {
    "thorn": dict(size=2048, sprites=[
        drawn("feather_a", (88, 112)), drawn("feather_b", (88, 112)), drawn("feather_long_a", (96, 176)), drawn("feather_long_b", (96, 176)),
        drawn("thorn", (20, 160)), drawn("twig_grey", (28, 384)), drawn("twig_red", (28, 384)), drawn("twig_yellow", (28, 384)), drawn("gall_a", (64, 64)), drawn("gall_b", (64, 64)),
        drawn("pod", (96, 96)), drawn("puff_cream", (40, 40)), drawn("puff_yellow", (40, 40)),
        baked("spray_umbrella_a", (560, 560)), baked("spray_umbrella_b", (560, 560)), baked("spray_umbrella_c", (480, 480)),
        baked("spray_feather_a", (520, 560)), baked("spray_feather_b", (520, 560)),
        baked("spray_whistle_a", (360, 520)), baked("spray_whistle_b", (360, 520)),
        baked("spray_bare_a", (440, 520)), baked("spray_bare_b", (440, 520)),
    ]),
    "broad": dict(size=2048, sprites=[
        scan("oval_a", "oval", (1032, 56, 1204, 416), cell=(110, 220)),
        scan("oval_b", "oval", (64, 424, 356, 800), cell=(170, 220)),
        scan("oval_c", "oval", (368, 476, 664, 812), cell=(170, 200)),
        scan("oval_d", "oval", (112, 156, 392, 436), cell=(170, 170)),
        scan("small_a", "small", (268, 204, 464, 660), cell=(90, 200)),
        scan("small_b", "small", (1084, 156, 1256, 792), cell=(70, 240)),
        scan("small_c", "small", (480, 1312, 676, 1880), cell=(80, 220)),
        scan("small_d", "small", (768, 1432, 984, 1904), cell=(96, 200)),
        scan("small_e", "small", (1128, 1400, 1308, 1808), cell=(90, 200)),
        scan("small_dry_a", "small", (884, 820, 1100, 1292), cell=(96, 200)),
        scan("small_dry_b", "small", (108, 1476, 304, 1932), cell=(90, 200)),
        scan("narrow_a", "narrow", (1456, 56, 1668, 884), cell=(80, 300), open_px=8),
        scan("narrow_b", "narrow", (1656, 64, 2048, 900), cell=(130, 300), open_px=8),
        scan("narrow_c", "narrow", (1064, 596, 1396, 1864), cell=(100, 360), open_px=8),
        scan("twig_a", "twigs", (40, 772, 520, 2012), cell=(230, 590)),
        scan("twig_b", "twigs", (564, 1004, 956, 2024), cell=(220, 560)),
        scan("twig_c", "twigs", (976, 1356, 1188, 2020), cell=(130, 400)),
        drawn("thorn_green", (20, 160)), drawn("twig_green", (28, 384)), drawn("aloe_leaf", (72, 420)), drawn("sisal_leaf", (64, 480)), drawn("rib", (64, 256)),
        baked("spray_oval_a", (460, 520)), baked("spray_oval_b", (460, 520)), baked("spray_fig", (500, 540)),
        baked("spray_croton_a", (440, 520)), baked("spray_croton_b", (440, 520)),
        baked("spray_date_a", (460, 520)), baked("spray_date_b", (460, 520)),
        baked("spray_sausage", (540, 540)), baked("spray_cork_a", (420, 480)), baked("spray_cork_b", (420, 480)),
    ]),
    "grass": dict(size=2048, sprites=[
        scan("blade_a", "blades", (64, 68, 344, 1984), cell=(66, 440)),
        scan("blade_b", "blades", (1784, 68, 2012, 2048), cell=(56, 440)),
        scan("blade_c", "blades", (300, 332, 624, 2000), cell=(86, 420)),
        scan("blade_d", "blades", (1368, 348, 1704, 1836), cell=(96, 400)),
        scan("blade_e", "blades", (920, 112, 1260, 1568), cell=(100, 400)),
        scan("blade_f", "blades", (736, 472, 840, 1492), cell=(44, 380)),
        scan("blade_g", "blades", (1624, 532, 1748, 1276), cell=(56, 300)),
        scan("blade_h", "blades", (1124, 912, 1300, 1652), cell=(76, 300)),
        scan("scan_tuft_a", "tufts", (428, 1516, 1020, 1800), cell=(450, 220)),
        scan("scan_tuft_b", "tufts", (1216, 1548, 1700, 1776), cell=(400, 190)),
        scan("scan_tuft_c", "tufts", (488, 1808, 1020, 2010), cell=(450, 180)),
        scan("scan_tuft_d", "tufts", (1176, 1764, 1624, 2010), cell=(380, 210)),
        scan("scan_tuft_e", "tufts", (64, 1780, 420, 2000), cell=(330, 210)),
        sprite("plume_a", "tufts", (1700, 30, 1840, 345), cell=(110, 240), whole=True),
        sprite("plume_b", "tufts", (1880, 30, 2020, 480), cell=(110, 340), whole=True),
        sprite("plume_c", "tufts", (1935, 485, 2048, 1000), cell=(90, 380), whole=True),
        scan("sprig_a", "lawn", (88, 324, 640, 596), cell=(300, 150), tint=DRY),
        scan("sprig_b", "lawn", (1396, 220, 1948, 492), cell=(300, 150), tint=DRY),
        scan("sprig_c", "lawn", (572, 824, 948, 1108), cell=(220, 170), tint=DRY),
        scan("sprig_d", "lawn", (1100, 736, 1472, 1124), cell=(200, 210), tint=DRY),
        scan("sprig_e", "lawn", (104, 856, 388, 1116), cell=(170, 160), tint=DRY),
        scan("shoot_a", "lawn", (468, 1288, 796, 2024), cell=(150, 330), tint=DRY),
        scan("shoot_b", "lawn", (864, 1400, 1264, 2036), cell=(190, 300), tint=DRY),
        scan("shoot_c", "lawn", (1428, 1360, 1776, 2032), cell=(160, 300), tint=DRY),
        drawn("culm", (20, 512)), drawn("culm_red", (20, 512)),
        drawn("red_oat_a", (176, 300)), drawn("red_oat_b", (176, 300)), drawn("thatch_a", (200, 460)), drawn("thatch_b", (200, 460)),
        drawn("spear_a", (120, 380)), drawn("spear_b", (120, 380)), drawn("cat_tail", (44, 400)), drawn("bristle", (56, 190)),
        baked("tuft_lawn_a", (420, 150)), baked("tuft_lawn_b", (420, 150)), baked("tuft_lawn_top", (300, 300)),
        baked("tuft_red_oat_a", (400, 440)), baked("tuft_red_oat_b", (400, 440)),
        baked("tuft_spear", (360, 380)), baked("tuft_wire", (380, 300)), baked("tuft_dropseed", (320, 460)),
        baked("tuft_thatch_a", (420, 800)), baked("tuft_thatch_b", (420, 800)),
    ]),
    # the tall grasses' tufts (sprays.py), on a sheet of their own: the grass sheet is full
    "tall": dict(size=2048, sprites=[
        baked("tuft_elephant_a", (520, 940)), baked("tuft_elephant_b", (520, 940)),
        baked("tuft_yellow_thatch_a", (440, 880)), baked("tuft_yellow_thatch_b", (440, 880)),
        baked("tuft_guinea_a", (480, 620)), baked("tuft_guinea_b", (480, 620)),
        baked("tuft_bristle_a", (430, 560)), baked("tuft_bristle_b", (430, 560)),
    ]),
    # the forest's grasses (the jungle scene): green, broad-bladed tufts
    "forest": dict(size=2048, sprites=[
        baked("tuft_palm_grass_a", (660, 700)), baked("tuft_palm_grass_b", (660, 700)),
        baked("tuft_forest_a", (520, 560)), baked("tuft_forest_b", (520, 560)),
        baked("tuft_sedge_a", (600, 400)), baked("tuft_sedge_b", (600, 400)),
        baked("tuft_basket_a", (520, 240)), baked("tuft_basket_b", (520, 240)),
    ]),
}


if __name__ == "__main__":
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--sheet", action="store_true", help="also write an outlined sheet per atlas")
    ap.add_argument("--only", default=None, help="comma list of atlases")
    args = ap.parse_args()
    lv.build(None, args.sheet, args.only.split(",") if args.only else None)
